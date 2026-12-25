// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid (https://github.com/tiann/idroid); changed 2026-12.
//
// igsi-audio: the phone side of ikernel's audio links, over AAudio. The speaker from
// audio.sock, iOS's volume from volume.sock, and the microphone into the two FIFOs beside the
// root. After iDroid's app (https://github.com/tiann/idroid, AudioLink.java, VolumeLink.java
// and MicLink.java, GPL-3.0), without what needs the Android framework.

#define LOG_TAG "igsi-audio"

#include <aaudio/AAudio.h>
#include <android-base/properties.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

#include "call.h"
#include "common.h"

using namespace igsi;

namespace {

int64_t nowMs() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

// ---- volume ----

// iOS's level until it says (what its audio driver starts from).
std::atomic<float> gVolume{0.75f};
// iOS plays to its receiver (the earpiece), not its speaker.
std::atomic<bool> gReceiver{false};

// Android's speaker curve for media: percent of the slider to millibels. iOS's level picks
// the loudness the same step of Android's media volume would have.
float gainFor(float volume) {
    static constexpr float kCurve[][2] = {{1, -5800}, {20, -4000}, {60, -1700}, {100, 0}};
    const float x = std::clamp(volume, 0.0f, 1.0f) * 100;
    if (x < 0.5f) return 0;
    float mb = kCurve[0][1];
    for (int i = 1; i < 4; i++) {
        if (x <= kCurve[i - 1][0]) break;
        const float t = std::min(1.0f, (x - kCurve[i - 1][0]) / (kCurve[i][0] - kCurve[i - 1][0]));
        mb = kCurve[i - 1][1] + t * (kCurve[i][1] - kCurve[i - 1][1]);
    }
    return powf(10, mb / 2000);
}

// The link to the guest's driver, for what it is told (call.h's hostHello).
std::mutex gLinkLock;
int gLink = -1;

igsi::audio::Wired wired() {
    return igsi::audio::parseWired(android::base::GetProperty(igsi::audio::kWiredProperty, ""));
}

void tellGuest() {
    std::lock_guard<std::mutex> hold(gLinkLock);
    if (gLink < 0) return;
    const struct {
        uint32_t magic;
        float value;
    } record = {kVolumeMagic, igsi::audio::hostHello(wired())};
    send(gLink, &record, sizeof record, MSG_DONTWAIT | MSG_NOSIGNAL);
}

void setLink(int fd) {
    std::lock_guard<std::mutex> hold(gLinkLock);
    gLink = fd;
}

// Headphones come and go.
void watchHeadphones() {
    uint32_t serial = 0;
    bool last = wired().any();
    for (;;) {
        __system_property_wait(nullptr, serial, &serial, nullptr);
        const bool now = wired().any();
        if (now != last) tellGuest();
        last = now;
    }
}

void volumeLink(const std::string& path) {
    for (;;) {
        const int fd = connectUnix(path);
        if (fd >= 0) {
            struct {
                uint32_t magic;
                float volume;
            } record;
            setLink(fd);
            tellGuest();
            while (readFully(fd, &record, sizeof record)) {
                if (record.magic != kVolumeMagic && record.magic != kVolumeReplayMagic) continue;
                if (const auto f = igsi::audio::parseCallSpeaker(record.volume)) {
                    android::base::SetProperty(igsi::audio::kSpeakerProperty, f->value ? "1" : "0");
                    ALOGI("call on speaker: %d", f->value);
                    continue;
                }
                if (const auto f = igsi::audio::parseReceiver(record.volume)) {
                    gReceiver = f->value;
                    continue;
                }
                const auto level = igsi::audio::parseLevel(record.volume);
                if (level.percent < 0) continue;
                if (!level.call) gVolume = record.volume;
                // A call's sound does not pass through here: its level is set from this.
                android::base::SetProperty(level.call ? igsi::audio::kCallVolumeProperty
                                                      : igsi::audio::kVolumeProperty,
                                           std::to_string(level.percent));
                ALOGI("%svolume %d%%", level.call ? "call " : "", level.percent);
            }
            setLink(-1);
            close(fd);
        }
        sleep(1);
    }
}

// ---- speaker ----

constexpr int kTargetMs = 25;   // cushion before playing: absorbs a 21.3 ms guest IO cycle
constexpr int kMaxLagMs = 120;  // older samples are dropped beyond this
// The phone's output takes a while to start from standby (650 ms has been seen). What
// iOS sends meanwhile is kept, or the start of every sound is lost, and a short one altogether.
// The lag allowed above applies once this much has been played.
constexpr int kBacklogMs = 1500;
constexpr int kSettleMs = 1000;
constexpr int kIdleMs = 500;    // silence after which the stream stops

// Samples between the socket and AAudio's callback.
struct Speaker {
    std::mutex lock;
    std::vector<float> ring;
    size_t head = 0, count = 0;  // in samples
    int channels = 2;
    size_t target = 0, lag = 0, settle = 0;  // in samples
    size_t pulled = 0;                       // since the stream started
    bool primed = false;
    float gain = -1;
    std::atomic<bool> disconnected{false};
    // Since the stream started, for the log.
    size_t played = 0, dropped = 0, gaps = 0;
    float peak = 0;

    void push(const float* data, size_t n) {
        std::lock_guard<std::mutex> hold(lock);
        for (size_t i = 0; i < n; i++) {
            // Too far behind: keep only the cushion.
            if (count == ring.size() || (pulled >= settle && count >= lag)) {
                const size_t drop = count - target;
                head = (head + drop) % ring.size();
                count -= drop;
                dropped += drop;
            }
            ring[(head + count) % ring.size()] = data[i];
            count++;
        }
    }

    void pull(float* out, size_t n) {
        const float want = gainFor(gVolume);
        std::lock_guard<std::mutex> hold(lock);
        if (gain < 0) gain = want;
        const float step = (want - gain) / std::max<size_t>(n, 1);  // ramp: no clicks
        pulled += n;
        if (!primed && count >= target) primed = true;
        for (size_t i = 0; i < n; i++) {
            gain += step;
            if (primed && count > 0) {
                out[i] = ring[head] * gain;
                peak = std::max(peak, fabsf(ring[head]));
                played++;
                head = (head + 1) % ring.size();
                count--;
            } else {
                out[i] = 0;
                if (primed) gaps++;
                primed = false;
            }
        }
        gain = want;
    }

    void report(int rate) {
        std::lock_guard<std::mutex> hold(lock);
        ALOGI("played %zu ms, peak %.3f, %zu gaps, %zu ms dropped, volume %.2f",
              played * 1000 / channels / rate, peak, gaps, dropped * 1000 / channels / rate,
              gVolume.load());
        pulled = played = dropped = gaps = 0;
        peak = 0;
    }

    bool empty() {
        std::lock_guard<std::mutex> hold(lock);
        return count == 0;
    }
};

aaudio_data_callback_result_t onData(AAudioStream*, void* user, void* data, int32_t frames) {
    auto* s = static_cast<Speaker*>(user);
    s->pull(static_cast<float*>(data), static_cast<size_t>(frames) * s->channels);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void onError(AAudioStream*, void* user, aaudio_result_t error) {
    ALOGW("speaker stream: %s", AAudio_convertResultToText(error));
    static_cast<Speaker*>(user)->disconnected = true;
}

// For the receiver: the stream of a voice, which audio policy gives to the earpiece (or to
// headphones).
AAudioStream* openSpeaker(Speaker* speaker, int rate, int channels, bool receiver) {
    AAudioStreamBuilder* builder;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) return nullptr;
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setSampleRate(builder, rate);
    AAudioStreamBuilder_setChannelCount(builder, channels);
    AAudioStreamBuilder_setUsage(
            builder, receiver ? AAUDIO_USAGE_VOICE_COMMUNICATION : AAUDIO_USAGE_MEDIA);
    if (receiver) AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_SPEECH);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setDataCallback(builder, onData, speaker);
    AAudioStreamBuilder_setErrorCallback(builder, onError, speaker);
    AAudioStream* stream = nullptr;
    const aaudio_result_t r = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);
    if (r != AAUDIO_OK) {
        ALOGE("cannot open the speaker: %s", AAudio_convertResultToText(r));
        return nullptr;
    }
    return stream;
}

// One connection: the format, then samples while something plays in iOS.
void playFrom(int fd) {
    uint32_t header[4];
    if (!readFully(fd, header, sizeof header)) return;
    const uint32_t rate = header[1], channels = header[2], bits = header[3];
    if (header[0] != kAudioMagic || (bits != 16 && bits != 32) || channels < 1 || channels > 2 ||
        rate < 8000 || rate > 192000) {
        ALOGE("unexpected format");
        return;
    }
    ALOGI("speaker: %u Hz, %u channels, %u bits", rate, channels, bits);

    Speaker speaker;
    speaker.channels = channels;
    speaker.target = static_cast<size_t>(rate) * kTargetMs / 1000 * channels;
    speaker.lag = static_cast<size_t>(rate) * kMaxLagMs / 1000 * channels;
    speaker.settle = static_cast<size_t>(rate) * kSettleMs / 1000 * channels;
    speaker.ring.resize(static_cast<size_t>(rate) * kBacklogMs / 1000 * channels);
    AAudioStream* stream = nullptr;
    bool playing = false;
    bool receiver = false;  // what `stream` was opened for
    int64_t last = 0;
    std::vector<uint8_t> in(1 << 14);
    std::vector<float> samples;
    size_t held = 0;  // bytes of an incomplete frame
    const size_t frame = channels * bits / 8;

    for (;;) {
        pollfd p = {fd, POLLIN, 0};
        const int ready = poll(&p, 1, playing ? 50 : -1);
        if (ready < 0 && errno != EINTR) break;
        if (ready > 0) {
            const ssize_t n = read(fd, in.data() + held, in.size() - held);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            held += n;
            const size_t whole = held / frame * frame;
            const size_t count = whole / (bits / 8);
            samples.resize(count);
            if (bits == 32) {
                memcpy(samples.data(), in.data(), whole);
            } else {
                const auto* s = reinterpret_cast<const int16_t*>(in.data());
                for (size_t i = 0; i < count; i++) samples[i] = s[i] / 32768.0f;
            }
            memmove(in.data(), in.data() + whole, held - whole);
            held -= whole;
            speaker.push(samples.data(), count);
            last = nowMs();
        }
        // Speaker and receiver are two outputs.
        const bool moved = stream != nullptr && receiver != gReceiver;
        if ((speaker.disconnected.exchange(false) || moved) && stream != nullptr) {
            AAudioStream_close(stream);  // the output changed: open the new one
            stream = nullptr;
            playing = false;
        }
        const bool active = nowMs() - last < kIdleMs || !speaker.empty();
        if (active && !playing) {
            if (stream == nullptr) {
                receiver = gReceiver;
                stream = openSpeaker(&speaker, rate, channels, receiver);
            }
            if (stream != nullptr) {
                const aaudio_result_t r = AAudioStream_requestStart(stream);
                playing = r == AAUDIO_OK;
                if (!playing) {
                    ALOGE("cannot start the speaker: %s", AAudio_convertResultToText(r));
                    AAudioStream_close(stream);
                    stream = nullptr;
                }
            }
        } else if (!active && playing) {
            AAudioStream_requestStop(stream);
            speaker.report(rate);
            playing = false;
        }
    }
    if (stream != nullptr) AAudioStream_close(stream);
}

void speakerLink(const std::string& path) {
    for (;;) {
        const int fd = connectUnix(path);
        if (fd >= 0) {
            playFrom(fd);
            close(fd);
        }
        sleep(1);
    }
}

// ---- microphone ----

// The guest's audio driver offers a microphone only if both FIFOs exist when its audio server
// starts, so they are made as early as this runs. iOS writes to the demand FIFO while it
// records; the phone's microphone is open only then. 48 kHz, 16-bit, the mono capture twice.
bool makeFifo(const std::string& path) {
    if (mkfifo(path.c_str(), 0600) != 0 && errno != EEXIST) return false;
    struct stat st;
    return lstat(path.c_str(), &st) == 0 && S_ISFIFO(st.st_mode) && st.st_uid == getuid() &&
           (st.st_mode & 07777) == 0600;
}

AAudioStream* openMic() {
    AAudioStreamBuilder* builder;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) return nullptr;
    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_INPUT);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setSampleRate(builder, 48000);
    AAudioStreamBuilder_setChannelCount(builder, 1);
    AAudioStreamBuilder_setInputPreset(builder, AAUDIO_INPUT_PRESET_VOICE_RECOGNITION);
    AAudioStreamBuilder_setBufferCapacityInFrames(builder, 3840);
    AAudioStream* stream = nullptr;
    aaudio_result_t r = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);
    if (r == AAUDIO_OK) r = AAudioStream_requestStart(stream);
    if (r != AAUDIO_OK) {
        ALOGE("cannot open the microphone: %s", AAudio_convertResultToText(r));
        if (stream != nullptr) AAudioStream_close(stream);
        return nullptr;
    }
    return stream;
}

// Serves until a FIFO is gone or an error.
void serveMic(int demand, const std::string& pcmPath) {
    static constexpr int kFrames = 480, kLead = kFrames * 4;
    int16_t samples[kFrames];
    uint8_t data[kLead * 2] = {};
    uint8_t requests[65536];
    AAudioStream* mic = nullptr;
    int pcm = -1, fade = 0;
    int64_t last = 0;
    size_t recorded = 0;  // frames, and the loudest of them, for the log
    int peak = 0;
    read(demand, requests, sizeof requests);  // what piled up while nobody listened
    for (;;) {
        if (last == 0) {
            pollfd p = {demand, POLLIN, 0};
            const int ready = poll(&p, 1, 2000);
            struct stat open, named;
            const std::string demandPath = pcmPath.substr(0, pcmPath.rfind('/')) + "/mic-demand.fifo";
            if (fstat(demand, &open) != 0 || stat(demandPath.c_str(), &named) != 0 ||
                open.st_ino != named.st_ino) {
                break;  // removed: make them again
            }
            if (ready <= 0) continue;
        }
        const int64_t now = nowMs();
        if (read(demand, requests, sizeof requests) > 0) last = now;
        if (last == 0 || now - last > 200) {
            last = 0;
            if (mic != nullptr) {
                AAudioStream_close(mic);
                mic = nullptr;
                close(pcm);
                pcm = -1;
                ALOGI("microphone closed: %zu ms, peak %.3f", recorded / 48, peak / 32768.0f);
                recorded = 0;
                peak = 0;
            }
            continue;
        }
        if (mic == nullptr) {
            pcm = open(pcmPath.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            if (pcm < 0) break;
            read(pcm, requests, sizeof requests);  // frames left over from the last recording
            fade = 0;
            mic = openMic();
            if (mic == nullptr) {
                close(pcm);
                pcm = -1;
                sleep(1);
                continue;
            }
            ALOGI("microphone open");
        }
        const aaudio_result_t n = AAudioStream_read(mic, samples, kFrames, 0);
        if (n < 0) {
            ALOGW("microphone: %s", AAudio_convertResultToText(n));
            AAudioStream_close(mic);
            mic = nullptr;
            close(pcm);
            pcm = -1;
            sleep(1);
            continue;
        }
        if (n == 0) {
            usleep(5000);
            continue;
        }
        recorded += n;
        for (int i = 0; i < n; i++) {
            peak = std::max(peak, abs(samples[i]));
            // iOS applies its own gain to a digital microphone: leave it headroom.
            int v = samples[i] / 8;
            if (fade + i < 48) v = v * (fade + i) / 48;
            const int offset = kLead + 4 * i;
            data[offset] = data[offset + 2] = static_cast<uint8_t>(v);
            data[offset + 1] = data[offset + 3] = static_cast<uint8_t>(v >> 8);
        }
        // The first samples go with 10 ms of silence, so the guest does not run dry at once.
        const int prefix = fade == 0 ? kLead : 0;
        if (write(pcm, data + kLead - prefix, prefix + n * 4) < 0 && errno != EAGAIN) break;
        fade = std::min(48, fade + n);
    }
    if (mic != nullptr) AAudioStream_close(mic);
    if (pcm >= 0) close(pcm);
}

void micLink(const std::string& dir) {
    const std::string pcm = dir + "/mic-pcm.fifo", demand = dir + "/mic-demand.fifo";
    for (;;) {
        if (makeFifo(pcm) && makeFifo(demand)) {
            // Read and write: it stays open while the guest's audio server comes and goes.
            const int fd = open(demand.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            if (fd >= 0) {
                serveMic(fd, pcm);
                close(fd);
            }
        }
        sleep(1);
    }
}

}  // namespace

// igsi-audio [DIR]: DIR holds iDroid's root/ and tmp/ (default /data/igsi).
int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : "/data/igsi";
    signal(SIGPIPE, SIG_IGN);
    umask(077);
    std::thread volume(volumeLink, dir + "/volume.sock");
    std::thread headphones(watchHeadphones);
    std::thread mic(micLink, dir);
    setpriority(PRIO_PROCESS, 0, -16);
    speakerLink(dir + "/tmp/audio.sock");
}
