// SPDX-License-Identifier: GPL-3.0-or-later
#define LOG_TAG "idroid-host"

#include "host.h"

#include <string.h>
#include <unistd.h>

#include <android/native_window.h>
#include <binder/IServiceManager.h>
#include <binder/ProcessState.h>
#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>
#include <gui/SurfaceControl.h>
#include <log/log.h>
#include <ui/DisplayMode.h>
#include <ui/PixelFormat.h>
#include <utils/String16.h>
#include <utils/String8.h>

using namespace android;

namespace idroid_host {

struct Display::Impl {
    sp<SurfaceComposerClient> client;
    sp<SurfaceControl> control;
    sp<Surface> surface;
};

bool Display::open(const char* name, int32_t z) {
    ProcessState::self()->startThreadPool();
    defaultServiceManager()->waitForService(String16("SurfaceFlingerAIDL"));

    std::vector<PhysicalDisplayId> ids;
    for (int i = 0; i < 100 && (ids = SurfaceComposerClient::getPhysicalDisplayIds()).empty(); i++) {
        usleep(100000);
    }
    if (ids.empty()) {
        ALOGE("no display");
        return false;
    }
    sp<IBinder> token = SurfaceComposerClient::getPhysicalDisplayToken(ids.front());
    ui::DisplayMode mode;
    if (token == nullptr || SurfaceComposerClient::getActiveDisplayMode(token, &mode) != NO_ERROR) {
        ALOGE("no display mode");
        return false;
    }
    mWidth = mode.resolution.getWidth();
    mHeight = mode.resolution.getHeight();

    auto impl = new Impl;
    impl->client = sp<SurfaceComposerClient>::make();
    impl->control = impl->client->createSurface(String8(name), mWidth, mHeight,
            PIXEL_FORMAT_RGBA_8888, ISurfaceComposerClient::eOpaque);
    if (impl->control == nullptr || !impl->control->isValid()) {
        ALOGE("cannot create a surface");
        delete impl;
        return false;
    }
    SurfaceComposerClient::Transaction t;
    t.setDisplayLayerStack(token, ui::DEFAULT_LAYER_STACK);
    t.setLayerStack(impl->control, ui::DEFAULT_LAYER_STACK).setLayer(impl->control, z)
            .show(impl->control);
    t.apply();
    impl->surface = impl->control->getSurface();
    ANativeWindow_setBuffersGeometry(impl->surface.get(), mWidth, mHeight,
            WINDOW_FORMAT_RGBA_8888);
    mImpl = impl;
    return true;
}

ANativeWindow* Display::window() const {
    return mImpl ? mImpl->surface.get() : nullptr;
}

bool Display::present(const uint32_t* argb, int stridePixels) {
    ANativeWindow* w = window();
    ANativeWindow_Buffer b;
    if (!w || ANativeWindow_lock(w, &b, nullptr) != 0) return false;
    const int width = b.width < mWidth ? b.width : mWidth;
    const int height = b.height < mHeight ? b.height : mHeight;
    for (int y = 0; y < height; y++) {
        const uint32_t* __restrict src = argb + static_cast<size_t>(y) * stridePixels;
        uint32_t* __restrict dst =
                static_cast<uint32_t*>(b.bits) + static_cast<size_t>(y) * b.stride;
        // ARGB to the window's ABGR: red and blue change places.
        for (int x = 0; x < width; x++) {
            const uint32_t p = src[x];
            dst[x] = 0xff000000u | (p & 0x0000ff00u) | ((p >> 16) & 0xffu) | ((p & 0xffu) << 16);
        }
    }
    return ANativeWindow_unlockAndPost(w) == 0;
}

void Display::close() {
    if (!mImpl) return;
    SurfaceComposerClient::Transaction().reparent(mImpl->control, nullptr).apply(true);
    delete mImpl;
    mImpl = nullptr;
}

}  // namespace idroid_host
