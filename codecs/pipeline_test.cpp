// SPDX-License-Identifier: GPL-3.0-or-later
// The guest's decoder (iDroid's kernel/avc.cpp with patches/idroid) against decoder.cpp, over a
// socket, with a fake codec (test/) and a fake VideoToolbox. Linux, not part of the build:
//
//   g++ -std=gnu++20 -O1 -g -pthread -Itest -I. -I$IDROID -DKERNEL_AVC='"'$IDROID/kernel/avc.cpp'"'
//       pipeline_test.cpp decoder.cpp -o pipeline_test && ./pipeline_test
//
// $IDROID: the source build.sh patched. Also run with -fsanitize=thread or address.
#include <fcntl.h>
#include <sys/mman.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <thread>

#include "fake_media.h"
#include "io.h"
#include KERNEL_AVC

#include "kernel/video_surface.h"

// ikernel's part of a surface transfer (kernel/bsd.cpp).
namespace idroid::trap {
VideoFence::VideoFence() {
    int pair[2];
    if (pipe2(pair, O_CLOEXEC | O_NONBLOCK)) return;
    reader = pair[0];
    writer = pair[1];
}
VideoFence::~VideoFence() {
    if (writer < 0) return;
    if (reader >= 0) ::close(reader);
    ::close(writer);
}
void VideoFence::drop_reader() {
    ::close(reader);
    reader = -1;
}
}  // namespace idroid::trap

namespace {
using namespace idroid::avc;

constexpr int kWidth = 64, kHeight = 32, kPad = 80;  // a padded row
constexpr size_t kSurface = kPad * kHeight * 3 / 2;
constexpr int kBuffers = 16;
int ramFd;
uint8_t* ram;

struct Buffer {
    int id;
};
struct Emitted {
    long frame;
    int rc;
    unsigned flags;
    int value;  // the picture's luma, -1 none
};
std::mutex record;
std::vector<Emitted> emitted;
std::vector<std::thread> daemons;
std::atomic<int> sessions{0}, nextBuffer{0};
std::atomic<bool> invalidateInCallback{false}, releaseInCallback{false};
bool noThreads = false, noSurfaces = false;
int emitMs = 0;  // what delivering a picture costs the guest
std::atomic<Ref> decoderObject;
std::atomic<const Table*> vtable;

size_t count() {
    std::lock_guard lock(record);
    return emitted.size();
}
bool waitFor(size_t n, int ms = 3000) {
    for (int64_t end = igsi::codecs::nowMs() + ms; igsi::codecs::nowMs() < end; usleep(1000))
        if (count() >= n) return true;
    return false;
}

int connectDaemon(const char*, int) {
    int fd[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd));
    sessions++;
    daemons.emplace_back([daemon = fd[1]] {
        if (igsi::codecs::serveDecoder(daemon)) igsi::codecs::writeInt(daemon, 0);
        ::close(daemon);
    });
    uint8_t mask;
    assert(recv(fd[0], &mask, 1, 0) == 1);
    igsi::codecs::timeouts(fd[0], 4, 4);
    return fd[0];
}

int emit(Ref, Ref frame, int rc, unsigned flags, Ref image) {
    Emitted e{reinterpret_cast<long>(frame), rc, flags, -1};
    if (emitMs) usleep(emitMs * 1000);
    if (image) {
        uint8_t* y = ram + static_cast<Buffer*>(image)->id * kSurface;
        e.value = y[0];
        // Every row of both planes, and no byte of the padding.
        for (int row = 0; row < kHeight * 3 / 2; row++) {
            assert(y[row * kPad] == e.value && y[row * kPad + kWidth - 1] == e.value);
            assert(y[row * kPad + kWidth] == 0);
        }
    }
    {
        std::lock_guard lock(record);
        emitted.push_back(e);
    }
    if (invalidateInCallback.exchange(false)) vtable.load()->base->invalidate(decoderObject);
    if (releaseInCallback.exchange(false)) {
        vtable.load()->base->invalidate(decoderObject);
        vtable.load()->base->finalize(decoderObject);
        free(decoderObject);
        decoderObject = nullptr;
    }
    return 0;
}

int condWait(void* cond, void* mutex, const timespec* relative) {
    timespec at{};
    clock_gettime(CLOCK_REALTIME, &at);
    at.tv_sec += relative->tv_sec + (at.tv_nsec + relative->tv_nsec) / 1000000000;
    at.tv_nsec = (at.tv_nsec + relative->tv_nsec) % 1000000000;
    return pthread_cond_timedwait(static_cast<pthread_cond_t*>(cond),
                                  static_cast<pthread_mutex_t*>(mutex), &at);
}

Ref dummy = &dummy;

Ref resolve(Ref, const char* n) {
    std::string name = n;
#define IS(x, ...) \
    if (name == x) return reinterpret_cast<Ref>(__VA_ARGS__)
    IS("open", &connectDaemon);
    IS("send", +[](int fd, const void* p, Size size, int) -> long { return send(fd, p, size, MSG_NOSIGNAL); });
    IS("read", +[](int fd, void* p, Size size) -> long { return read(fd, p, size); });
    IS("close", +[](int fd) { return close(fd); });
    IS("shutdown", +[](int fd, int how) { return shutdown(fd, how); });
    IS("malloc", &malloc);
    IS("free", &free);
    IS("CFRetain", +[](Ref r) { return r; });
    IS("CFRelease", +[](Ref r) { if (r != dummy) delete static_cast<Buffer*>(r); });
    IS("CFNumberCreate", +[](Ref, long, const void*) { return dummy; });
    IS("CFDictionaryCreate", +[](Ref, Ref*, Ref*, long, Ref, Ref) { return dummy; });
    IS("CMBaseObjectGetDerivedStorage", +[](Ref o) { return static_cast<Video*>(o); });
    IS("CMDerivedObjectCreate", +[](Ref, const Table* t, Ref, Ref* out) {
        vtable = t;
        *out = calloc(1, t->base->size);
        return 0;
    });
    IS("CMVideoFormatDescriptionGetDimensions", +[](Ref) { return Dimensions{kWidth, kHeight}; });
    IS("CMVideoFormatDescriptionGetH264ParameterSetAtIndex",
       +[](Ref, Size i, const uint8_t** data, Size* size, Size* n, int* length) {
           static const uint8_t sps[] = {0x67, 0x42, 0x00, 0x1e}, pps[] = {0x68, 0xce};
           *data = i ? pps : sps;
           *size = i ? sizeof pps : sizeof sps;
           *n = 2;
           *length = 4;
           return 0;
       });
    // A sample is its frame number: one IDR slice whose last byte is that number.
    IS("CMSampleBufferGetDataBuffer", +[](Ref s) { return s; });
    IS("CMBlockBufferGetDataLength", +[](Ref) -> Size { return 7; });
    IS("CMBlockBufferCopyDataBytes", +[](Ref s, Size, Size, void* out) {
        const uint8_t au[] = {0, 0, 0, 3, 0x65, 0x88, uint8_t(reinterpret_cast<long>(s))};
        memcpy(out, au, sizeof au);
        return 0;
    });
    IS("VTVideoDecoderGetClassID", +[]() { return dummy; });
    IS("VTDecoderSessionSetPixelBufferAttributes", +[](Ref, Ref) { return 0; });
    IS("VTDecoderSessionGetPixelBufferPool", +[](Ref) { return dummy; });
    IS("VTDecoderSessionEmitDecodedFrame", &emit);
    IS("CVPixelBufferPoolCreatePixelBuffer", +[](Ref, Ref, Ref* out) {
        auto* b = new Buffer{nextBuffer++ % kBuffers};
        memset(ram + b->id * kSurface, 0, kSurface);
        *out = b;
        return 0;
    });
    IS("CVPixelBufferGetPixelFormatType", +[](Ref) { return k420v; });
    IS("CVPixelBufferGetPlaneCount", +[](Ref) -> Size { return 2; });
    IS("CVPixelBufferLockBaseAddress", +[](Ref, Size) { return 0; });
    IS("CVPixelBufferUnlockBaseAddress", +[](Ref, Size) { return 0; });
    IS("CVPixelBufferGetBaseAddressOfPlane", +[](Ref b, Size p) {
        return ram + static_cast<Buffer*>(b)->id * kSurface + p * kPad * kHeight;
    });
    IS("CVPixelBufferGetBytesPerRowOfPlane", +[](Ref, Size) -> Size { return kPad; });
    IS("CVPixelBufferGetHeightOfPlane", +[](Ref, Size p) -> Size { return p ? kHeight / 2 : kHeight; });
    if (noSurfaces && name == "ioctl") return nullptr;
    IS("CVPixelBufferGetIOSurface", +[](Ref b) { return b; });
    IS("IOSurfaceGetID", +[](Ref) { return 1u; });
    IS("ioctl", +[](int fd, Size, Ref arg, Ref, Ref, Ref, Ref, Ref, Ref) {
        auto* range = static_cast<VideoSurface*>(arg);
        auto result = write_surface(fd, ramFd, uint32_t(range->y - reinterpret_cast<uint64_t>(ram)),
                                    uint32_t(range->uv - range->y), range->stride);
        if (result == Transfer::Fallback) return -1;
        return result == Transfer::Complete ? 0 : 1;
    });
    if (noThreads && name == "pthread_create") return nullptr;
    IS("pthread_create", &pthread_create);
    IS("pthread_join", &pthread_join);
    IS("pthread_detach", &pthread_detach);
    IS("pthread_self", &pthread_self);
    IS("pthread_mutex_init", &pthread_mutex_init);
    IS("pthread_mutex_lock", &pthread_mutex_lock);
    IS("pthread_mutex_unlock", &pthread_mutex_unlock);
    IS("pthread_mutex_destroy", &pthread_mutex_destroy);
    IS("pthread_cond_init", &pthread_cond_init);
    IS("pthread_cond_broadcast", &pthread_cond_broadcast);
    IS("pthread_cond_destroy", &pthread_cond_destroy);
    IS("pthread_cond_timedwait_relative_np", &condWait);
    // Addresses of constants, only handed on.
    return dummy;
#undef IS
}

Video& start() {
    emitted.clear();
    Ref object = nullptr;
    assert(create(0x61766331, nullptr, &object) == 0);
    decoderObject = object;
    assert(vtable.load()->video->startSession(decoderObject, dummy, dummy) == 0);
    return *video(decoderObject.load());
}
int push(long frame, unsigned flags = kDecodeAsynchronously) {
    unsigned info = 0;
    return vtable.load()->video->decodeFrame(decoderObject, reinterpret_cast<Ref>(frame),
                                     reinterpret_cast<Ref>(frame), flags, &info);
}
int finishDelayed() { return vtable.load()->video->finishDelayedFrames(decoderObject); }
void end() {
    if (decoderObject) {
        vtable.load()->base->invalidate(decoderObject);
        vtable.load()->base->finalize(decoderObject);
        free(decoderObject);
        decoderObject = nullptr;
    }
    for (auto& d : daemons) d.join();
    daemons.clear();
}
void allArrived(long first, long last) {
    std::lock_guard lock(record);
    assert(emitted.size() == size_t(last - first + 1));
    for (long f = first; f <= last; f++) {
        const Emitted& e = emitted[f - first];
        assert(e.frame == f && e.rc == 0 && e.flags == 0 && e.value == (f & 255));
    }
}

// How long `n` pictures take when pushed as fast as the decoder lets them.
int64_t stream(int n) {
    start();
    int64_t from = igsi::codecs::nowMs();
    for (long f = 1; f <= n; f++) assert(push(f) == 0);
    assert(finishDelayed() == 0 && waitFor(n));
    int64_t took = igsi::codecs::nowMs() - from;
    allArrived(1, n);
    end();
    return took;
}
}  // namespace

int main() {
    ramFd = memfd_create("idroid-surfaces", MFD_CLOEXEC);
    assert(ramFd >= 0 && !ftruncate(ramFd, kSurface * kBuffers));
    ram = static_cast<uint8_t*>(mmap(nullptr, kSurface * kBuffers, PROT_READ | PROT_WRITE, MAP_SHARED, ramFd, 0));
    assert(ram != MAP_FAILED);
    active.resolve = reinterpret_cast<uintptr_t>(resolve);

    puts("one picture, then silence: it still comes (Safari's media source)");
    {
        start();
        assert(video(decoderObject.load())->pipelined);
        for (long f = 1; f <= 30; f++) {
            assert(push(f) == 0);
            assert(waitFor(f, 1000));  // nothing further is sent until it is here
        }
        allArrived(1, 30);
        end();
    }

    puts("a caller without the asynchronous flag has its picture on return");
    {
        start();
        for (long f = 1; f <= 10; f++) {
            assert(push(f, 0) == 0);
            assert(count() == size_t(f));
        }
        allArrived(1, 10);
        end();
    }

    puts("finish mid-stream keeps the session; a pause after it too");
    {
        start();
        for (long f = 1; f <= 20; f++) assert(push(f) == 0);
        assert(finishDelayed() == 0 && count() == 20 && video(decoderObject.load())->fd >= 0);
        sleep(6);  // longer than either side's socket timeout
        for (long f = 21; f <= 40; f++) assert(push(f) == 0);
        assert(finishDelayed() == 0);
        allArrived(1, 40);
        assert(video(decoderObject.load())->fd >= 0);
        end();
    }

    puts("a codec that keeps two pictures back: no deadlock, the drain brings them");
    {
        fake::holds = 2;
        start();
        for (long f = 1; f <= 12; f++) assert(push(f) == 0);
        assert(waitFor(10));
        assert(finishDelayed() == 0);
        allArrived(1, 12);
        int before = sessions;
        for (long f = 13; f <= 16; f++) assert(push(f) == 0);  // reconnects and replays
        assert(sessions == before + 1 && finishDelayed() == 0);
        allArrived(1, 16);
        end();
    }

    puts("a codec that keeps more than the depth back");
    {
        fake::holds = 7;
        start();
        int64_t from = igsi::codecs::nowMs();
        for (long f = 1; f <= 40; f++) assert(push(f) == 0);
        // It waits once for each picture the depth grows by, not for every sample.
        assert(igsi::codecs::nowMs() - from < 4000);
        assert(finishDelayed() == 0);
        allArrived(1, 40);
        end();
        fake::holds = 0;
    }

    puts("a codec that keeps pictures back, asked synchronously: it is not waited for each time");
    {
        fake::holds = 2;
        start();
        int64_t from = igsi::codecs::nowMs();
        for (long f = 1; f <= 30; f++) assert(push(f, 0) == 0);
        assert(igsi::codecs::nowMs() - from < 3000);
        assert(finishDelayed() == 0);
        allArrived(1, 30);
        end();
        fake::holds = 0;
    }

    puts("a codec silent for longer than the guest's socket timeout");
    {
        fake::delayMs = 6000;
        start();
        assert(push(1) == 0 && waitFor(1, 9000));
        allArrived(1, 1);
        end();
        fake::delayMs = 5;
    }

    puts("invalidated with pictures due: every frame is answered once");
    for (int round = 0; round < 40; round++) {
        fake::delayMs = round % 4;
        start();
        for (long f = 1; f <= 4; f++) assert(push(f) == 0);
        usleep(round * 300);
        vtable.load()->base->invalidate(decoderObject);
        assert(count() == 4);
        assert(push(5) != 0);
        {
            std::lock_guard lock(record);
            for (long f = 1; f <= 4; f++)
                assert(std::count_if(emitted.begin(), emitted.end(),
                                     [f](const Emitted& e) { return e.frame == f; }) == 1);
        }
        end();
    }
    fake::delayMs = 5;

    puts("invalidated from another thread while decoding");
    for (int round = 0; round < 20; round++) {
        start();
        std::thread other([round] {
            usleep(round * 1500);
            vtable.load()->base->invalidate(decoderObject);
        });
        for (long f = 1; f <= 40 && push(f) == 0; f++) {
        }
        other.join();
        end();
    }

    puts("invalidated, then released, from the callback itself");
    for (bool release : {false, true}) {
        start();
        (release ? releaseInCallback : invalidateInCallback) = true;
        push(1);
        assert(waitFor(1));
        usleep(100000);
        end();
    }

    puts("the daemon gone: the frames fail");
    {
        fake::delayMs = 200;
        start();
        for (long f = 1; f <= 3; f++) assert(push(f) == 0);
        shutdown(video(decoderObject.load())->fd, SHUT_RD);
        assert(waitFor(3) && emitted[0].rc != 0);
        assert(push(4) != 0);
        end();
        fake::delayMs = 5;
    }

    puts("a guest without the pipelined bit (lockstep), and one without surfaces");
    {
        noThreads = true;
        start();
        assert(!video(decoderObject.load())->pipelined);
        for (long f = 1; f <= 10; f++) assert(push(f) == 0 && count() == size_t(f));
        assert(finishDelayed() == 0);
        allArrived(1, 10);
        end();
        noThreads = false;
        noSurfaces = true;
        start();
        assert(!video(decoderObject.load())->pipelined);
        for (long f = 1; f <= 3; f++) assert(push(f) == 0 && count() == size_t(f));
        end();
        noSurfaces = false;
    }

    // The fake codec works on one picture at a time, 5 ms each: only the rest can overlap.
    fake::delayMs = 8;
    emitMs = 5;
    int64_t pipelined = stream(100);
    noThreads = true;
    int64_t lockstep = stream(100);
    printf("100 pictures, 8 ms to decode and 5 ms to deliver each: pipelined %lld ms, lockstep %lld ms\n",
           static_cast<long long>(pipelined), static_cast<long long>(lockstep));
    puts("ok");
}
