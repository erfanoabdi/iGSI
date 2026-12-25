// SPDX-License-Identifier: GPL-3.0-or-later

#include "cursor.h"

#include <string.h>

#include <android/native_window.h>
#include <gui/Surface.h>
#include <ui/PixelFormat.h>
#include <utils/String8.h>

#include "link.h"

using namespace android;

namespace igsi::input {

void Cursor::start(const sp<SurfaceComposerClient>& client, const sp<SurfaceControl>& parent,
                   int screenWidth, int screenHeight) {
    mClient = client;
    mParent = parent;
    mScreenWidth = screenWidth;
    mScreenHeight = screenHeight;
}

void Cursor::image(const uint8_t* rgba, uint32_t width, uint32_t height) {
    mPixels.resize(size_t(width) * height);
    memcpy(mPixels.data(), rgba, mPixels.size() * 4);
    mWidth = width;
    mHeight = height;
    mDrawn = false;
    place();
}

void Cursor::position(uint32_t at, uint32_t size, uint32_t panel) {
    mX = int16_t(at & 0xffff);
    mY = int16_t(at >> 16);
    mW = size & 0xffff;
    mH = size >> 16;
    mVisible = panel >> 31;
    mPanelWidth = panel & 0xffff;
    mPanelHeight = panel >> 16 & 0x7fff;
    place();
}

void Cursor::hide() {
    mVisible = false;
    place();
}

void Cursor::place() {
    const bool show = mVisible && mWidth && mHeight && mW && mH && mPanelWidth && mPanelHeight;
    if (!show) {
        if (mLayer != nullptr) SurfaceComposerClient::Transaction().hide(mLayer).apply();
        return;
    }
    const bool turned = igsi_rotated(mPanelWidth, mPanelHeight, mScreenWidth, mScreenHeight);
    const uint32_t width = turned ? mHeight : mWidth, height = turned ? mWidth : mHeight;
    if (mLayer == nullptr || width != mLayerWidth || height != mLayerHeight || turned != mTurned) {
        if (mLayer != nullptr) {
            SurfaceComposerClient::Transaction().reparent(mLayer, nullptr).apply();
        }
        mLayer = mClient->createSurface(String8("iGSI cursor"), width, height,
                                        PIXEL_FORMAT_RGBA_8888, 0, mParent->getHandle());
        if (mLayer == nullptr || !mLayer->isValid()) {
            mLayer.clear();
            return;
        }
        mLayerWidth = width;
        mLayerHeight = height;
        mTurned = turned;
        mDrawn = false;
    }
    if (!mDrawn) {
        sp<Surface> surface = mLayer->getSurface();
        ANativeWindow* window = surface.get();
        ANativeWindow_setBuffersGeometry(window, width, height, WINDOW_FORMAT_RGBA_8888);
        ANativeWindow_Buffer b;
        if (ANativeWindow_lock(window, &b, nullptr) != 0) return;
        uint32_t* to = static_cast<uint32_t*>(b.bits);
        for (uint32_t y = 0; y < mHeight; y++) {
            for (uint32_t x = 0; x < mWidth; x++) {
                const uint32_t tx = turned ? mHeight - 1 - y : x, ty = turned ? x : y;
                if (tx < uint32_t(b.width) && ty < uint32_t(b.height)) {
                    to[size_t(ty) * b.stride + tx] = mPixels[size_t(y) * mWidth + x];
                }
            }
        }
        ANativeWindow_unlockAndPost(window);
        mDrawn = true;
    }
    // Where the frame is (link.c), turned with it.
    ARect r;
    igsi_fit(mPanelWidth, mPanelHeight, mScreenWidth, mScreenHeight, &r);
    const float scale = float(r.right - r.left) / (turned ? mPanelHeight : mPanelWidth);
    const float left = r.left + scale * (turned ? mPanelHeight - mY - mH : mX);
    const float top = r.top + scale * (turned ? mX : mY);
    SurfaceComposerClient::Transaction()
            .setLayer(mLayer, 2)  // over the frames' layer (1) and the link's pictures (0)
            .setPosition(mLayer, left, top)
            .setMatrix(mLayer, scale * (turned ? mH : mW) / width, 0, 0,
                       scale * (turned ? mW : mH) / height)
            .show(mLayer)
            .apply();
}

}  // namespace igsi::input
