// SPDX-License-Identifier: GPL-3.0-or-later
//
// call.h: m igsi-call-audio-test, or with any C++20 compiler on its own.
#include "call.h"

#include <assert.h>
#include <stdio.h>

#include <vector>

using namespace igsi::audio;

struct Log : Policy {
    std::vector<std::string> said;
    void phoneState(bool c) override { said.push_back(c ? "call" : "normal"); }
    void scoDevices(const std::string& a, bool c) override {
        said.push_back((c ? "connect " : "disconnect ") + a.substr(0, 2));
    }
    void wiredDevices(const Wired& w, bool c) override {
        said.push_back((c ? "plug " : "unplug ") + formatWired(w));
    }
    void halParameters(const std::string& p) override { said.push_back(p); }
    void prefer(Output o, const std::string& a) override {
        said.push_back("prefer " + (o == Output::kSpeaker ? "speaker" : a.substr(0, 2)));
    }
    void voiceVolume(int i) override { said.push_back("volume " + std::to_string(i)); }
    void micMute(bool m) override { said.push_back(m ? "mute" : "unmute"); }
    std::vector<std::string> take() {
        std::vector<std::string> r;
        r.swap(said);
        return r;
    }
};

using Said = std::vector<std::string>;

int main() {
    assert(parseSco("").address.empty());
    assert(parseSco("AA:BB:CC:DD:EE:FF").address.empty());
    assert(parseSco("AA:BB:CC:DD:EE:FF xx").address.empty());
    assert((parseSco("AA:BB:CC:DD:EE:FF wb") == Sco{"AA:BB:CC:DD:EE:FF", true}));
    assert(!parseSco("AA:BB:CC:DD:EE:FF nb").wideband);
    assert(parseVolume("") == 75 && parseVolume("x") == 75 && parseVolume("0") == 0);
    assert(parseVolume("500") == 100);
    assert(voiceIndex(-1, 0) == 8 && voiceIndex(-1, 100) == 15 && voiceIndex(-1, 75) == 13);
    assert(voiceIndex(0, 100) == 1 && voiceIndex(100, 0) == 15 && voiceIndex(50, 0) == 8);
    assert(parseCallVolume("") == -1 && parseCallVolume("40") == 40);
    assert(parseLevel(0.5f).percent == 50 && !parseLevel(0.5f).call);
    assert(parseLevel(2.0f).call && parseLevel(2.0f).percent == 0);
    assert(parseLevel(3.0f).call && parseLevel(3.0f).percent == 100);
    assert(parseLevel(1.5f).percent == -1 && parseLevel(-1).percent == -1);
    assert(parseLevel(3.5f).percent == -1 && parseLevel(NAN).percent == -1);

    CallAudio audio;
    Log log;
    State s;
    // The first time, what may be left of an earlier run is taken back.
    audio.apply(s, log);
    assert((log.take() ==
            Said{"normal", "prefer ", "BT_SCO=off", "A2dpSuspended=false", "unmute"}));
    audio.apply(s, log);
    assert(log.take().empty());

    s.call = true;
    audio.apply(s, log);
    assert((log.take() == Said{"volume 13", "call"}));
    s.volume = 100;
    audio.apply(s, log);
    assert((log.take() == Said{"volume 15"}));

    // Mute and back.
    s.muted = true;
    audio.apply(s, log);
    assert((log.take() == Said{"mute"}));
    s.muted = false;
    audio.apply(s, log);
    assert((log.take() == Said{"unmute"}));
    // The level iOS has for calls takes over.
    s.callVolume = 20;
    audio.apply(s, log);
    assert((log.take() == Said{"volume 3"}));
    s.callVolume = -1;
    audio.apply(s, log);
    assert((log.take() == Said{"volume 15"}));

    // A headset joins in the call, wideband.
    s.sco = {"11:22:33:44:55:66", true};
    audio.apply(s, log);
    assert((log.take() == Said{"connect 11", "bt_headset_nrec=on;bt_wbs=on", "A2dpSuspended=true",
                               "BT_SCO=on", "prefer 11", "volume 15"}));
    // Another one takes over, narrowband.
    s.sco = {"22:22:33:44:55:66", false};
    audio.apply(s, log);
    assert((log.take() == Said{"prefer ", "BT_SCO=off", "A2dpSuspended=false", "disconnect 11",
                               "connect 22", "bt_headset_nrec=on;bt_wbs=off",
                               "A2dpSuspended=true", "BT_SCO=on", "prefer 22", "volume 15"}));
    // The call ends muted: the mute goes with it, though the property stays.
    s.muted = true;
    audio.apply(s, log);
    assert((log.take() == Said{"mute"}));
    // Both end: the mode first.
    s.call = false;
    s.sco = {};
    audio.apply(s, log);
    assert((log.take() == Said{"normal", "prefer ", "BT_SCO=off", "A2dpSuspended=false",
                               "disconnect 22", "unmute"}));
    audio.apply(s, log);
    assert(log.take().empty());
    s.muted = false;

    // Both at once: the headset is there when the call starts.
    s.call = true;
    s.sco = {"11:22:33:44:55:66", false};
    audio.apply(s, log);
    Said said = log.take();
    assert(said.front() == "connect 11" && said.back() == "call");

    // A new audioserver is told it all again.
    audio.reset();
    audio.apply(s, log);
    said = log.take();
    assert(said.front() == "prefer " && said.back() == "unmute" && said.size() == 11);
    // ---- headphones ----
    assert(jackOf(false, false, false) == kNoJack && jackOf(true, false, false) == kHeadphones);
    assert(jackOf(true, true, false) == kHeadset && jackOf(false, false, true) == kLineOut);
    assert(jackOf(false, true, false) == kNoJack);
    assert(!parseWired("").any() && !parseWired("9 0 0 0").any());
    assert((parseWired("2 1 0 1") == Wired{kHeadset, 1, 0, true}));
    assert(parseWired(formatWired({kNoJack, 2, 3, false})) == (Wired{kNoJack, 2, 3, false}));
    assert(usbAddress(1, 0) == "card=1;device=0");
    int card, device;
    bool capture;
    assert(parsePcm("pcmC1D0p", &card, &device, &capture) && card == 1 && device == 0 && !capture);
    assert(parsePcm("pcmC12D3c", &card, &device, &capture) && card == 12 && capture);
    assert(!parsePcm("controlC0", &card, &device, &capture));
    assert(!parsePcm("pcmC0D0x", &card, &device, &capture));

    s = {};
    audio.apply(s, log);
    log.take();
    s.wired = {kHeadset, -1, 0, false};
    audio.apply(s, log);
    assert((log.take() == Said{"plug 2 -1 0 0"}));
    // USB beside it, and out again: the jack stays.
    s.wired.card = 1;
    audio.apply(s, log);
    assert((log.take() == Said{"plug 0 1 0 0"}));
    s.wired.card = -1;
    audio.apply(s, log);
    assert((log.take() == Said{"unplug 0 1 0 0"}));
    // A new audioserver hears of it again.
    audio.reset();
    audio.apply(s, log);
    said = log.take();
    assert(std::count(said.begin(), said.end(), "plug 2 -1 0 0") == 1);
    s.wired = {};
    audio.apply(s, log);
    assert((log.take() == Said{"unplug 2 -1 0 0"}));
    // ---- the speaker button ----
    assert(!parseCallSpeaker(0.5f) && !parseCallSpeaker(3) && !parseCallSpeaker(6));
    assert(!parseCallSpeaker(4)->value && parseCallSpeaker(5)->value);
    assert(!parseReceiver(6)->value && parseReceiver(7)->value && !parseReceiver(5));
    assert(parseLevel(4).percent == -1 && parseLevel(7).percent == -1);

    assert(hostHello({}) == 10 && hostHello({kHeadset}) == 11 && hostHello({kNoJack, 1}) == 11);

    audio.reset();
    s = {};
    audio.apply(s, log);
    log.take();
    // Said outside a call: nothing.
    s.speaker = true;
    audio.apply(s, log);
    assert(log.take().empty());
    // In one: before the mode, and back.
    s.call = true;
    audio.apply(s, log);
    assert((log.take() == Said{"prefer speaker", "volume 13", "call"}));
    s.speaker = false;
    audio.apply(s, log);
    assert((log.take() == Said{"prefer "}));
    s.speaker = true;
    audio.apply(s, log);
    assert((log.take() == Said{"prefer speaker"}));
    // A headset takes the call from the speaker, and gives it back when it goes.
    s.sco = {"11:22:33:44:55:66", false};
    audio.apply(s, log);
    said = log.take();
    assert(std::count(said.begin(), said.end(), "prefer 11") == 1 &&
           std::count(said.begin(), said.end(), "prefer speaker") == 0);
    s.sco = {};
    audio.apply(s, log);
    said = log.take();
    assert(said.front() == "prefer " && std::count(said.begin(), said.end(), "prefer speaker") == 1);
    // The call ends: the speaker goes with it, and the level is full again.
    s.call = false;
    audio.apply(s, log);
    assert((log.take() == Said{"normal", "prefer ", "volume 15"}));
    puts("ok");
}
