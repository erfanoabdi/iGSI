// SPDX-License-Identifier: GPL-3.0-or-later
//
// SurfaceFlinger takes a second screen's hotplug by itself, but shows nothing on it until
// someone gives it a layer stack: system_server, which does not run. Android 17 also drops a
// screen that shares another's layer stack, so this one gets its own, holding a mirror of
// igsi-display's layers; the display projection turns and scales what iOS covers of them.
#define LOG_TAG "igsi-display"

#include "extdisplay.h"

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/system_properties.h>

#include <mutex>
#include <thread>
#include <vector>

#include <gui/DisplayEventReceiver.h>
#include <log/log.h>
#include <ui/DisplayMode.h>
#include <ui/LayerStack.h>
#include <ui/StaticDisplayInfo.h>
#include <utils/String8.h>

#include "layout.h"

using namespace android;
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
} g;

bool enabled() {
    char value[PROP_VALUE_MAX] = "";
    __system_property_get("persist.igsi.extdisplay", value);
    return strcmp(value, "0") != 0;
}

// The first external screen with a mode, or null.
sp<IBinder> find(int* width, int* height) {
    if (!enabled()) return nullptr;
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

// Lays the mirror out on the screen (g.lock held).
void apply() {
    if (g.display == nullptr || g.source.isEmpty()) return;
    const Box b = place(g.source.getWidth(), g.source.getHeight(), g.turned, g.width, g.height);
    Transaction t;
    t.setDisplayLayerStack(g.display, kStack);
    // iOS's landscape picture is turned clockwise on the phone's screen (link.c): back again.
    t.setDisplayProjection(g.display, g.turned ? ui::ROTATION_270 : ui::ROTATION_0, g.source,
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
                .show(g.container)
                .reparent(g.mirror, g.container)
                .show(g.mirror)
                .apply();
    }
    apply();
    SurfaceComposerClient::setDisplayPowerMode(g.display, g.powered ? 2 : 0);  // ON, OFF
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
}

void picture(const Rect& on_screen, bool turned) {
    std::lock_guard<std::mutex> hold(g.lock);
    if (on_screen == g.source && turned == g.turned) return;
    g.source = on_screen;
    g.turned = turned;
    apply();
}

void screen(bool on) {
    std::lock_guard<std::mutex> hold(g.lock);
    g.powered = on;
    if (g.display != nullptr) SurfaceComposerClient::setDisplayPowerMode(g.display, on ? 2 : 0);
}

}  // namespace igsi::extdisplay
