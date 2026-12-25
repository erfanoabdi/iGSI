// Host stand-in for pipeline_test.cpp: the fake codec gives no image-data.
#pragma once
#include <cstdint>
namespace android {
struct MediaImage2 {
    enum Type : uint32_t { MEDIA_IMAGE_TYPE_UNKNOWN, MEDIA_IMAGE_TYPE_YUV };
    Type mType;
    uint32_t mNumPlanes, mWidth, mHeight, mBitDepth, mBitDepthAllocated;
    struct PlaneInfo {
        uint32_t mOffset;
        int32_t mColInc, mRowInc;
        uint32_t mHorizSubsampling, mVertSubsampling;
    } mPlane[4];
};
}  // namespace android
