// SPDX-License-Identifier: GPL-3.0-or-later
//
// A Mac's pointer: macOS draws it on a hardware cursor plane, which the panel link sends
// apart from the frames ('IDCB' its picture, 'IDCP' where it is, to clients that ask with
// 'IDCU'). Shown on a layer of its own over iOS's picture.
#pragma once
#include <stdint.h>

#include <vector>

#include <gui/SurfaceComposerClient.h>
#include <gui/SurfaceControl.h>

namespace igsi::input {

// All of these are the panel link's thread's.
class Cursor {
  public:
    void start(const android::sp<android::SurfaceComposerClient>& client,
               const android::sp<android::SurfaceControl>& parent, int screenWidth,
               int screenHeight);
    // 'IDCB': the picture, width x height RGBA.
    void image(const uint8_t* rgba, uint32_t width, uint32_t height);
    // 'IDCP': the header's three words.
    void position(uint32_t at, uint32_t size, uint32_t panel);
    void hide();

  private:
    void place();

    android::sp<android::SurfaceComposerClient> mClient;
    android::sp<android::SurfaceControl> mParent, mLayer;
    int mScreenWidth = 0, mScreenHeight = 0;
    std::vector<uint32_t> mPixels;  // the picture, as macOS has it
    uint32_t mWidth = 0, mHeight = 0;
    uint32_t mLayerWidth = 0, mLayerHeight = 0;
    bool mTurned = false, mDrawn = false, mVisible = false;
    int mX = 0, mY = 0, mW = 0, mH = 0, mPanelWidth = 0, mPanelHeight = 0;
};

}  // namespace igsi::input
