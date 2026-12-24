// SPDX-License-Identifier: GPL-3.0-or-later
// detector.h, with the cases of iDroid's HapticDetectorTest.java: m igsi_haptics_test, or with
// any C++17 compiler on its own.

#include <stdio.h>

#include <vector>

#include "detector.h"

using namespace igsi::haptics;

struct Count : Sink {
    int taps = 0, updates = 0, ends = 0;
    float strength = 0, pitch = 0;
    void tap(float s, float hz) override { taps++, strength = s, pitch = hz; }
    void sustain(float, float) override { updates++; }
    void sustainEnd() override { ends++; }
};

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

static std::vector<uint8_t> sine(int samples, int amplitude, int period) {
    std::vector<uint8_t> pcm(2 * samples);
    for (int i = 0; i < samples; i++) {
        const int v = static_cast<int>(amplitude * sin(2 * M_PI * i / period));
        pcm[2 * i] = v & 0xff;
        pcm[2 * i + 1] = (v >> 8) & 0xff;
    }
    return pcm;
}

static Count run(int amplitude, int cycles, bool silence) {
    Count sink;
    Detector d(48000, &sink);
    const auto cycle = sine(256, amplitude, 256);  // one 187.5 Hz cycle
    const std::vector<uint8_t> quiet(1024);
    for (int i = 0; i < cycles; i++) d.feed(cycle.data(), cycle.size());
    if (silence) d.feed(quiet.data(), quiet.size());
    d.end();
    d.end();
    EXPECT(!d.active());
    return sink;
}

int main() {
    for (int amplitude : {0, 500, 1100, 12000}) {
        const Count quiet = run(amplitude, 1, true), idle = run(amplitude, 1, false);
        const int taps = amplitude > 750 ? 1 : 0;
        EXPECT(quiet.taps == taps && idle.taps == taps);
        EXPECT(quiet.strength == idle.strength && quiet.pitch == idle.pitch);
        EXPECT(idle.updates == 0 && idle.ends == 0);
    }
    for (bool silence : {false, true}) {
        const Count buzz = run(12000, 20, silence);
        EXPECT(buzz.taps == 1 && buzz.updates > 0 && buzz.ends == 1);
    }
    {  // a two-cycle thud at 93 Hz, then silence: a tap, not a vibration
        Count sink;
        Detector d(48000, &sink);
        const auto thud = sine(48000 * 2 / 93, 16000, 48000 / 93);
        const std::vector<uint8_t> quiet(1024);
        d.feed(thud.data(), thud.size());
        d.feed(quiet.data(), quiet.size());
        d.end();
        EXPECT(sink.taps == 1 && sink.updates == 0 && sink.ends == 0);
    }
    printf(gFailed ? "%d failed\n" : "all passed\n", gFailed);
    return gFailed != 0;
}
