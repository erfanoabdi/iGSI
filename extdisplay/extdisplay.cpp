// SPDX-License-Identifier: GPL-3.0-or-later
//
// SurfaceFlinger takes a second screen's hotplug by itself, but shows nothing on it until
// someone gives it a layer stack: system_server, which does not run. Android 17 also drops a
// screen that shares another's layer stack, so this one gets its own, holding a mirror of
// igsi-display's layers; the display projection turns and scales what iOS covers of them.
//
// Sound: system_server is also what tells audioserver that an HDMI or DisplayPort output is
// there, after which media goes to it by itself (igsi-audio reopens its stream).
#define LOG_TAG "igsi-display"

#include "extdisplay.h"

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <mutex>
#include <thread>
#include <vector>

#include <gui/DisplayEventReceiver.h>
#include <log/log.h>
#include <media/AudioSystem.h>
#include <ui/DisplayMode.h>
#include <ui/LayerStack.h>
#include <ui/StaticDisplayInfo.h>
#include <utils/String8.h>

#include "layout.h"

using namespace android;
using android::media::audio::common::AudioDevice;
using android::media::audio::common::AudioDeviceDescription;
using android::media::audio::common::AudioDeviceType;
using android::media::audio::common::AudioIoFlags;
using android::media::audio::common::AudioPort;
using android::media::audio::common::AudioPortDeviceExt;
using android::media::audio::common::AudioPortExt;
using Transaction = SurfaceComposerClient::Transaction;

namespace igsi::extdisplay {
namespace {

constexpr ui::LayerStack kStack{1};  // the phone's screen has the default, 0

struct State {
    std::mutex lock;
    sp<SurfaceComposerClient> client;
    sp<SurfaceControl> root, container, mirror;
    sp<IBinder> display;  // the external screen's token; null with none
    int width = 0, height = 0;
    Rect source;
    bool turned = false, powered = true;
    int orientation = 0;
    bool playing = false;  // sound goes to the external screen
} g;

// The first external screen with a mode, or null.
sp<IBinder> find(int* width, int* height) {
    for (const PhysicalDisplayId id : SurfaceComposerClient::getPhysicalDisplayIds()) {
        ui::StaticDisplayInfo info;
        if (SurfaceComposerClient::getStaticDisplayInfo(id.value, &info) != NO_ERROR ||
            info.connectionType != ui::DisplayConnectionType::External) {
            continue;
        }
        const sp<IBinder> token = SurfaceComposerClient::getPhysicalDisplayToken(id);
        ui::DisplayMode mode;
        if (token == nullptr ||
            SurfaceComposerClient::getActiveDisplayMode(token, &mode) != NO_ERROR) {
            continue;
        }
        *width = mode.resolution.getWidth();
        *height = mode.resolution.getHeight();
        return token;
    }
    return nullptr;
}

// The panel off blanks the screen. Its link stays up while sound plays: an iPhone locked with
// music on goes on playing through its adapter (g.lock held).
void power() {
    if (g.display == nullptr) return;
    Transaction t;
    if (g.container != nullptr) {
        g.powered ? t.show(g.container) : t.hide(g.container);
        t.apply();
    }
    SurfaceComposerClient::setDisplayPowerMode(g.display, g.powered || g.playing ? 2 : 0);  // ON, OFF
}

// Lays the mirror out on the screen (g.lock held).
void apply() {
    if (g.display == nullptr || g.source.isEmpty()) return;
    const auto [b, turns] = view(g.source.getWidth(), g.source.getHeight(), g.turned, g.orientation,
                                 g.width, g.height);
    Transaction t;
    t.setDisplayLayerStack(g.display, kStack);
    t.setDisplayProjection(g.display, static_cast<ui::Rotation>(turns), g.source,
                           Rect(b.left, b.top, b.right, b.bottom));
    t.apply();
}

void sync() {
    std::lock_guard<std::mutex> hold(g.lock);
    int width = 0, height = 0;
    const sp<IBinder> found = find(&width, &height);
    if (found == nullptr && g.display == nullptr) return;
    g.display = found;
    g.width = width, g.height = height;
    if (found == nullptr) {
        ALOGI("external screen gone");
        return;
    }
    ALOGI("external screen %dx%d", width, height);
    if (g.mirror == nullptr) {
        g.container = g.client->createSurface(String8("iGSI external screen"), 0, 0,
                                              PIXEL_FORMAT_RGBA_8888,
                                              ISurfaceComposerClient::eFXSurfaceContainer);
        g.mirror = g.client->mirrorSurface(g.root.get());
        if (g.container == nullptr || g.mirror == nullptr) {
            ALOGE("external screen: cannot mirror");
            g.mirror.clear();
            g.display.clear();
            return;
        }
        Transaction()
                .setLayerStack(g.container, kStack)
                .setLayer(g.container, 0)
                .reparent(g.mirror, g.container)
                .show(g.mirror)
                .apply();
    }
    apply();
    power();
}

// Tells audioserver that the output is there or gone: HDMI, which is also what Android calls
// DisplayPort's sound.
status_t connectSound(bool connected) {
    AudioDevice device;
    device.type.type = AudioDeviceType::OUT_DEVICE;
    device.type.connection = AudioDeviceDescription::CONNECTION_HDMI();
    AudioPort port;
    port.name = "HDMI";
    port.flags = AudioIoFlags::make<AudioIoFlags::output>(0);
    AudioPortDeviceExt ext;
    ext.device = device;
    port.ext = AudioPortExt::make<AudioPortExt::device>(ext);
    const status_t status = AudioSystem::setDeviceConnectionState(
            connected ? AUDIO_POLICY_DEVICE_STATE_AVAILABLE
                      : AUDIO_POLICY_DEVICE_STATE_UNAVAILABLE,
            port, AUDIO_FORMAT_DEFAULT, false /* deviceSwitch */);
    if (status == NO_ERROR) {
        ALOGI("external screen: sound %s", connected ? "goes to it" : "is back");
    } else {
        ALOGW("external screen: audio output %d", status);
    }
    return status;
}

// Its own thread: audioserver may start late, or again, and calls to it wait for it.
void sound() {
    bool refused = false;
    for (;;) {
        sleep(1);
        bool screen;
        {
            std::lock_guard<std::mutex> hold(g.lock);
            screen = g.display != nullptr;
        }
        if (!screen) refused = false;
        const bool connected = AudioSystem::getDeviceConnectionState(AUDIO_DEVICE_OUT_HDMI, "") ==
                               AUDIO_POLICY_DEVICE_STATE_AVAILABLE;
        // A refusal (no such output on this device) stands until the screen is plugged in again;
        // an audioserver that is not there yet, or ended, is asked again.
        if (screen != connected && !refused) {
            const status_t status = connectSound(screen);
            refused = status != NO_ERROR && status != NO_INIT && status != DEAD_OBJECT;
        }
        bool playing = false;
        // Known before the panel goes off, so that the link never drops under a song.
        if (screen) {
            AudioSystem::isStreamActive(AUDIO_STREAM_MUSIC, &playing, 5000 /* ms, gaps */);
        }
        std::lock_guard<std::mutex> hold(g.lock);
        if (playing == g.playing) continue;
        g.playing = playing;
        power();
    }
}

void watch() {
    DisplayEventReceiver events;
    if (events.initCheck() != NO_ERROR) {
        ALOGE("external screen: no display events");
        return;
    }
    sync();  // one that was there at the start
    pollfd fd{events.getFd(), POLLIN, 0};
    for (;;) {
        if (poll(&fd, 1, -1) < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (fd.revents & (POLLERR | POLLHUP | POLLNVAL)) return;
        bool hotplug = false;
        DisplayEventReceiver::Event e[8];
        ssize_t n;
        while ((n = events.getEvents(e, 8)) > 0) {
            for (ssize_t i = 0; i < n; i++) {
                hotplug |= e[i].header.type == DisplayEventType::DISPLAY_EVENT_HOTPLUG;
            }
        }
        if (hotplug) sync();
    }
}

}  // namespace

bool size(int* width, int* height) {
    return find(width, height) != nullptr;
}

void start(const sp<SurfaceComposerClient>& client, const sp<SurfaceControl>& root) {
    {
        std::lock_guard<std::mutex> hold(g.lock);
        g.client = client;
        g.root = root;
    }
    std::thread(watch).detach();
    std::thread(sound).detach();
}

void picture(const Rect& on_screen, bool turned) {
    std::lock_guard<std::mutex> hold(g.lock);
    if (on_screen == g.source && turned == g.turned) return;
    g.source = on_screen;
    g.turned = turned;
    apply();
}

bool locate(float u, float v, float* x, float* y) {
    std::lock_guard<std::mutex> hold(g.lock);
    if (g.display == nullptr || g.source.isEmpty()) return false;
    unproject(view(g.source.getWidth(), g.source.getHeight(), g.turned, g.orientation, g.width,
                   g.height),
              g.width, g.height, u, v, x, y);
    return true;
}

void screen(bool on) {
    std::lock_guard<std::mutex> hold(g.lock);
    g.powered = on;
    power();
}

void orientation(int value) {
    std::lock_guard<std::mutex> hold(g.lock);
    if (value == g.orientation) return;
    g.orientation = value;
    apply();
}

}  // namespace igsi::extdisplay
