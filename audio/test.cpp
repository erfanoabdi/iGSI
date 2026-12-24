// SPDX-License-Identifier: GPL-3.0-or-later
//
// idroid-audio-test: checks by hand, not part of the image.
//   loopback [amp] [file]  plays 1 kHz and records at once; prints the microphone's level at
//                          1 kHz before and during the tone
//   ikernel DIR [volume]   stands in for ikernel: serves DIR/tmp/audio.sock and
//                          DIR/volume.sock, sends a tone, then asks for the microphone
//   as UID CMD...          runs CMD as UID (from adb root): this image has no su

#define LOG_TAG "idroid-audio-test"

#include <aaudio/AAudio.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/capability.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include <vector>

#include "common.h"

using namespace idroid;

namespace {

constexpr int kRate = 48000;

double level(const std::vector<int16_t>& x, size_t from, size_t to, double hz) {
    double re = 0, im = 0;
    for (size_t i = from; i < to && i < x.size(); i++) {
        const double a = 2 * M_PI * hz * i / kRate;
        re += x[i] * cos(a);
        im += x[i] * sin(a);
    }
    return to > from ? 2 * sqrt(re * re + im * im) / (to - from) : 0;
}

AAudioStream* openStream(bool input) {
    AAudioStreamBuilder* builder;
    AAudio_createStreamBuilder(&builder);
    AAudioStreamBuilder_setDirection(builder,
                                     input ? AAUDIO_DIRECTION_INPUT : AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setSampleRate(builder, kRate);
    AAudioStreamBuilder_setChannelCount(builder, 1);
    if (input) AAudioStreamBuilder_setInputPreset(builder, AAUDIO_INPUT_PRESET_UNPROCESSED);
    AAudioStream* stream = nullptr;
    aaudio_result_t r = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);
    if (r == AAUDIO_OK) r = AAudioStream_requestStart(stream);
    printf("%s: %s\n", input ? "input" : "output", AAudio_convertResultToText(r));
    return r == AAUDIO_OK ? stream : nullptr;
}

int loopback(double amplitude, const char* dump) {
    AAudioStream* in = openStream(true);
    AAudioStream* out = openStream(false);
    if (out == nullptr) return 1;
    std::vector<int16_t> heard, block(480);
    double phase = 0;
    // 0.7 s of silence, 0.7 s of tone, 0.3 s of silence, in 10 ms blocks.
    for (int b = 0; b < 170; b++) {
        const bool tone = b >= 70 && b < 140;
        for (auto& s : block) {
            s = tone ? static_cast<int16_t>(sin(phase) * amplitude * 32767) : 0;
            phase += 2 * M_PI * 1000 / kRate;
        }
        AAudioStream_write(out, block.data(), block.size(), 1000000000);
        if (in != nullptr) {
            int16_t got[4800];
            const aaudio_result_t n = AAudioStream_read(in, got, 4800, 0);
            if (n > 0) heard.insert(heard.end(), got, got + n);
        }
    }
    if (dump != nullptr) {
        FILE* f = fopen(dump, "w");
        if (f != nullptr) {
            fwrite(heard.data(), sizeof(int16_t), heard.size(), f);
            fclose(f);
        }
    }
    printf("frames written %lld, read %lld\n",
           static_cast<long long>(AAudioStream_getFramesWritten(out)),
           static_cast<long long>(heard.size()));
    if (in != nullptr && heard.size() > kRate) {
        int peak = 0;
        for (int16_t s : heard) peak = std::max(peak, abs(s));
        // The tone reaches the microphone later than it was written: take the middle of each.
        printf("microphone peak %d, 1 kHz level: silence %.1f, tone %.1f\n", peak,
               level(heard, kRate / 5, kRate / 2, 1000),
               level(heard, kRate * 9 / 10, kRate * 13 / 10, 1000));
        AAudioStream_close(in);
    }
    AAudioStream_close(out);
    return 0;
}

int listenUnix(const std::string& path) {
    sockaddr_un sa{};
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof sa.sun_path, "%s", path.c_str());
    unlink(path.c_str());
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0 || listen(fd, 1) != 0) {
        perror(path.c_str());
        exit(1);
    }
    return fd;
}

int fakeKernel(const std::string& dir, float volume) {
    const int audio = listenUnix(dir + "/tmp/audio.sock");
    const int vol = listenUnix(dir + "/volume.sock");
    const int v = accept(vol, nullptr, nullptr);
    struct {
        uint32_t magic;
        float level;
    } record = {kVolumeMagic, volume};
    write(v, &record, sizeof record);
    const int a = accept(audio, nullptr, nullptr);
    const uint32_t header[4] = {kAudioMagic, kRate, 2, 32};
    write(a, header, sizeof header);
    usleep(300000);
    // 1 s of 1 kHz at -20 dBFS, a 21.3 ms cycle at a time as the guest writes.
    // Paced against the clock, not by sleeping a cycle after each write.
    std::vector<float> cycle(1024 * 2);
    timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    double phase = 0;
    for (int c = 0; c < 47; c++) {
        for (int i = 0; i < 1024; i++) {
            cycle[2 * i] = cycle[2 * i + 1] = static_cast<float>(sin(phase) * 0.1);
            phase += 2 * M_PI * 1000 / kRate;
        }
        write(a, cycle.data(), cycle.size() * sizeof(float));
        next.tv_nsec += 21333333;
        if (next.tv_nsec >= 1000000000) {
            next.tv_sec++;
            next.tv_nsec -= 1000000000;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, nullptr);
    }
    printf("tone sent\n");
    sleep(1);

    const int demand = open((dir + "/mic-demand.fifo").c_str(), O_WRONLY | O_NONBLOCK);
    const int pcm = open((dir + "/mic-pcm.fifo").c_str(), O_RDONLY | O_NONBLOCK);
    if (demand < 0 || pcm < 0) {
        perror("mic fifos");
        return 1;
    }
    size_t bytes = 0;
    int peak = 0;
    for (int i = 0; i < 100; i++) {  // 1 s
        write(demand, "x", 1);
        usleep(10000);
        int16_t got[8192];
        const ssize_t n = read(pcm, got, sizeof got);
        if (n > 0) {
            bytes += n;
            for (ssize_t k = 0; k < n / 2; k++) peak = std::max(peak, abs(got[k]));
        }
    }
    printf("microphone: %zu bytes in 1 s, peak %d\n", bytes, peak);
    return 0;
}

// UID's group and the audio and inet ones, and CAP_SYS_NICE, as init's services have them.
int as(uid_t uid, char** command) {
    const gid_t groups[] = {1005 /* audio */, 3003 /* inet */};
    prctl(PR_SET_KEEPCAPS, 1);
    if (setgroups(2, groups) != 0 || setgid(uid) != 0 || setuid(uid) != 0) {
        perror("as");
        return 1;
    }
    __user_cap_header_struct header = {_LINUX_CAPABILITY_VERSION_3, 0};
    __user_cap_data_struct data[2] = {};
    data[0].effective = data[0].permitted = data[0].inheritable = 1u << CAP_SYS_NICE;
    if (syscall(SYS_capset, &header, data) != 0 ||
        prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_RAISE, CAP_SYS_NICE, 0, 0) != 0) {
        perror("CAP_SYS_NICE");
    }
    execv(command[0], command);
    perror(command[0]);
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc >= 2 && !strcmp(argv[1], "loopback")) return loopback(argc > 2 ? atof(argv[2]) : 0.05, argc > 3 ? argv[3] : nullptr);
    if (argc >= 3 && !strcmp(argv[1], "ikernel")) {
        return fakeKernel(argv[2], argc > 3 ? atof(argv[3]) : 0.6f);
    }
    if (argc >= 4 && !strcmp(argv[1], "as")) return as(atoi(argv[2]), argv + 3);
    fprintf(stderr, "usage: %s loopback [amplitude] | ikernel DIR [volume] | as UID CMD...\n",
            argv[0]);
    return 2;
}
