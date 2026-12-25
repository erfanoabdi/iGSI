// SPDX-License-Identifier: GPL-3.0-or-later
// A pipelined session (magic bit 29, our patch to ikernel's avc.cpp): the guest sends further
// samples before it has the earlier pictures, so the codec works on one while another is copied.
//
// Every message from the guest starts with a byte: 4, a sample (length, tag, access unit); 5,
// drain; 0 to 3, the answer to the picture last tagged (surface.h). The replies are tag, answer,
// picture, as in a lockstep session, without the 0 that ends each request there; kStillDecoding
// keeps the guest's read alive while the codec has samples and no picture.
//
// Three threads: one reads the socket and never waits for the codec, one feeds the codec, one
// takes its pictures and writes to the socket.
#pragma once

#include <poll.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

#include "protocol.h"
#include "surface.h"

namespace igsi::codecs {

constexpr uint32_t kPipelined = 0x20000000;
constexpr uint8_t kSample = 4, kDrain = 5;
constexpr int32_t kStillDecoding = -1;
constexpr int kPauseMs = 5 * 60 * 1000;
constexpr size_t kMaxPending = 64;

// After a picture's tag: `result` is what became of the guest's surface, `pack` has set
// `packed`. Sends what is left of the picture; false: the session is over.
template <typename Pack>
bool finishPicture(int fd, Surfaces::Result result, size_t row, size_t height, Pack& pack,
                   const bool& packed, Bytes* copy, int64_t* direct) {
    if (result == Surfaces::Result::Failed) return false;
    size_t luma = row * height;
    if (result == Surfaces::Result::Socket) {
        copy->resize(luma * 3 / 2);
        pack(copy->data(), copy->data() + luma, row);
    }
    if (result != Surfaces::Result::Discarded && !packed) {
        LOGW("picture does not fit its buffer");
        return false;
    }
    if (result == Surfaces::Result::Socket) return writeAll(fd, copy->data(), copy->size());
    if (result == Surfaces::Result::Written) {
        if (!writeInt(fd, 1)) return false;
        ++*direct;
    }
    return true;
}

// Codec:
//   size_t prepare(Bytes& sample)  the access unit as the codec takes it, its length returned
//   int input(const uint8_t*, size_t, int64_t pts, bool eos)  1 taken, 0 no room for a few ms, -1
//   int output(int64_t waitUs, bool* eos, Pipeline&)  calls picture() for one; -1 failed
template <typename Codec>
class Pipeline {
  public:
    Pipeline(int fd, Codec& codec, bool hevc) : fd_(fd), codec_(codec), hevc_(hevc) {}

    // Until the guest closes or has had everything it asked to drain: true then.
    bool run() {
        std::thread input([this] { feed(); });
        std::thread output([this] { take(); });
        read();
        bool finished;
        {
            std::lock_guard lock(mutex_);
            finished = drained_;
        }
        if (!finished) abort();
        input.join();
        output.join();
        answer_.close();
        return drained_;
    }

    // The output thread's, from inside Codec::output. `pts` is the sample's.
    template <typename Pack>
    bool picture(int64_t pts, size_t row, size_t height, Pack pack, const bool& packed) {
        {
            std::lock_guard lock(mutex_);
            if (pending_.erase(pts) != 1) return false;
        }
        if (!writeInt(fd_, int32_t(pts / 1000))) return false;
        Surfaces::Answer answer;
        {
            std::unique_lock lock(mutex_);
            if (!changed_.wait_for(lock, std::chrono::seconds(5),
                                   [this] { return closed_ || answered_; }) ||
                !answered_)
                return false;
            answer = answer_;
            answer_ = {};
            answered_ = false;
        }
        Surfaces::Result result = surfaces_.apply(answer, row, height, pack);
        if (!finishPicture(fd_, result, row, height, pack, packed, &copy_, &direct_)) return false;
        delivered_++;
        std::lock_guard lock(mutex_);
        last_ = nowMs();
        return true;
    }

    int64_t submitted() const { return submitted_; }
    int64_t delivered() const { return delivered_; }
    int64_t direct() const { return direct_; }
    // The most samples that were without their picture at once: 1 means nothing overlapped.
    size_t peak() const { return peak_; }

  private:
    struct Sample {
        Bytes data;
        size_t size;
        int64_t pts;
        bool eos;
    };

    void abort() {
        std::lock_guard lock(mutex_);
        closed_ = true;
        shutdown(fd_, SHUT_RDWR);
        changed_.notify_all();
    }

    bool closed() {
        std::lock_guard lock(mutex_);
        return closed_;
    }

    bool message() {
        Surfaces::Answer answer;
        answer.count = Surfaces::receive(fd_, &answer.mode, answer.fds);
        if (answer.count < 0) {
            answer.close();
            return false;
        }
        if (answer.mode < kSample) {
            bool ok = answer.read(fd_);
            std::lock_guard lock(mutex_);
            ok = ok && !answered_;
            if (!ok) {
                answer.close();
                return false;
            }
            answer_ = answer;
            answered_ = true;
            changed_.notify_all();
            return true;
        }
        const uint8_t kind = answer.mode;
        const int count = answer.count;
        answer.close();
        if (count != 0 || (kind != kSample && kind != kDrain) || eosQueued_) return false;
        Sample sample{{}, 0, 0, kind == kDrain};
        if (!sample.eos) {
            int32_t size, tag;
            if (!readInt(fd_, &size) || size < 4 || size_t(size) > kMaxSample ||
                !readInt(fd_, &tag) || uint32_t(tag) != uint64_t(submitted_) + 1)
                return false;
            sample.data.resize(size);
            if (!readAll(fd_, sample.data.data(), size) ||
                !annexB(sample.data.data(), size, hevc_))
                return false;
            sample.size = codec_.prepare(sample.data);
            sample.pts = ++submitted_ * 1000;
        }
        std::lock_guard lock(mutex_);
        if (!sample.eos) {
            if (pending_.size() >= kMaxPending) return false;
            if (pending_.empty()) last_ = nowMs();
            pending_.insert(sample.pts);
            if (pending_.size() > peak_) peak_ = pending_.size();
        }
        eosQueued_ = sample.eos;
        queue_.push_back(std::move(sample));
        changed_.notify_all();
        return true;
    }

    void read() {
        for (;;) {
            // A paused player sends nothing; half a message still times out.
            pollfd input{fd_, POLLIN, 0};
            int ready = poll(&input, 1, kPauseMs);
            if (ready < 0 && errno == EINTR) continue;
            if (ready == 0) {
                std::lock_guard lock(mutex_);
                if (!pending_.empty()) continue;
            }
            if (ready <= 0 || !message()) return;
        }
    }

    void feed() {
        for (;;) {
            Sample sample;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [this] { return closed_ || !queue_.empty(); });
                if (closed_) return;
                sample = std::move(queue_.front());
                queue_.pop_front();
            }
            int64_t deadline = nowMs() + 10000;
            int took;
            while (!(took = codec_.input(sample.data.data(), sample.size, sample.pts, sample.eos)) &&
                   !closed() && nowMs() < deadline) {
            }
            if (took != 1) {
                if (!closed()) LOGW("decoder takes no input");
                abort();
                return;
            }
            if (sample.eos) return;
        }
    }

    void take() {
        int64_t told = 0;
        for (;;) {
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [this] { return closed_ || !pending_.empty() || eosQueued_; });
                if (closed_) return;
            }
            bool eos = false;
            if (codec_.output(10000, &eos, *this) < 0) {
                abort();
                return;
            }
            std::unique_lock lock(mutex_);
            if (eos) {
                drained_ = eosQueued_ && pending_.empty() && !closed_;
                // Wakes the reader; what is still to write goes on.
                if (drained_) shutdown(fd_, SHUT_RD);
                lock.unlock();
                if (!drained_) abort();
                return;
            }
            if (pending_.empty() && !eosQueued_) continue;
            int64_t now = nowMs();
            bool stuck = now - last_ > kPauseMs;
            bool tell = now - last_ >= 1000 && now - told >= 1000;
            lock.unlock();
            if (stuck || (tell && !writeInt(fd_, kStillDecoding))) {
                abort();
                return;
            }
            if (tell) told = now;
        }
    }

    const int fd_;
    Codec& codec_;
    const bool hevc_;
    std::mutex mutex_;
    std::condition_variable changed_;
    // Under mutex_:
    std::deque<Sample> queue_;
    std::set<int64_t> pending_;
    Surfaces::Answer answer_;
    bool answered_ = false, eosQueued_ = false, closed_ = false, drained_ = false;
    int64_t last_ = 0;  // when the codec last gave a picture, or first had a sample
    // The reader's:
    int64_t submitted_ = 0;
    size_t peak_ = 0;
    // The output thread's:
    Surfaces surfaces_;
    Bytes copy_;
    int64_t delivered_ = 0, direct_ = 0;
};

}  // namespace igsi::codecs
