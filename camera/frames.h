// SPDX-License-Identifier: GPL-3.0-or-later
// The parts of the camera that need no Android: sizes, frame layout, tap regions, zoom. Derived
// from iDroid (GPL-3.0, https://github.com/tiann/idroid: CameraLink, CameraYuv, CameraMetering,
// CameraSelection, CameraLensGeometry, AvcProtocol).
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <vector>

namespace igsi {

struct Size {
    int width = 0, height = 0;
    bool operator==(const Size& o) const { return width == o.width && height == o.height; }
    bool empty() const { return width <= 0 || height <= 0; }
};

// The size with the most pixels that survive the guest sensor's 4:3 crop, within the bounds.
inline Size select_size(const std::vector<Size>& sizes, int max_long, int max_short) {
    Size best;
    int64_t best_usable = 0, best_area = INT64_MAX;
    for (const Size& s : sizes) {
        const int lo = std::min(s.width, s.height), hi = std::max(s.width, s.height);
        if (((s.width | s.height) & 1) != 0 || hi > max_long || lo > max_short) continue;
        const int64_t area = static_cast<int64_t>(s.width) * s.height;
        const int64_t usable = static_cast<int64_t>(std::min(hi, lo * 4 / 3)) *
                               std::min(lo, hi * 3 / 4);
        if (usable > best_usable || (usable == best_usable && area < best_area)) {
            best = s;
            best_usable = usable;
            best_area = area;
        }
    }
    return best;
}

// Clockwise by rotation (0, 90, 180, 270). w x h is the source's; the destination is packed.
inline void copy_plane(const uint8_t* src, int src_row, int src_pixel, int w, int h,
                       uint8_t* dst, int step, int rotation) {
    if (rotation == 0 && src_pixel == 1 && step == 1) {
        for (int y = 0; y < h; y++) memcpy(dst + y * w, src + y * src_row, w);
        return;
    }
    int start = 0, dx = step, dy = w * step;
    switch (rotation) {
        case 90:  start = (h - 1) * step; dx = h * step; dy = -step; break;
        case 180: start = (w * h - 1) * step; dx = -step; dy = -w * step; break;
        case 270: start = (w - 1) * h * step; dx = -h * step; dy = step; break;
    }
    for (int y = 0; y < h; y++) {
        const uint8_t* in = src + y * src_row;
        uint8_t* out = dst + start + y * dy;
        for (int x = 0; x < w; x++, in += src_pixel, out += dx) *out = *in;
    }
}

// YUV_420_888 to the guest's NV12, rotated.
inline void to_nv12(uint8_t* dst, int w, int h, int rotation,
                    const uint8_t* y, int y_row, int y_pixel,
                    const uint8_t* u, int u_row, int u_pixel,
                    const uint8_t* v, int v_row, int v_pixel) {
    copy_plane(y, y_row, y_pixel, w, h, dst, 1, rotation);
    copy_plane(u, u_row, u_pixel, w / 2, h / 2, dst + w * h, 2, rotation);
    copy_plane(v, v_row, v_pixel, w / 2, h / 2, dst + w * h + 1, 2, rotation);
}

// The centre of a source of width x height that has the aspect of dw x dh, at even numbers. The
// guest's provider cuts the same out of a frame it scales itself, and meters by it.
struct Crop { int left, top, width, height; };

inline Crop center_crop(int width, int height, int dw, int dh) {
    int cw = width, ch = height;
    if (static_cast<int64_t>(width) * dh > static_cast<int64_t>(height) * dw) {
        cw = static_cast<int>(static_cast<int64_t>(height) * dw / dh) & ~1;
    } else if (static_cast<int64_t>(width) * dh < static_cast<int64_t>(height) * dw) {
        ch = static_cast<int>(static_cast<int64_t>(width) * dh / dw) & ~1;
    }
    return {((width - cw) / 2) & ~1, ((height - ch) / 2) & ~1, cw, ch};
}

// copy_plane's rotation, of only the rectangle left, top, cw x ch of the rotated picture, into
// rows of dst_row bytes.
inline void copy_rect(const uint8_t* src, int src_row, int src_pixel, int w, int h, int rotation,
                      int left, int top, int cw, int ch, uint8_t* dst, int dst_row, int step) {
    int x = left, y = top;                  // the source of the rectangle's first sample
    ptrdiff_t dx = src_pixel, dy = src_row;  // from there, per sample and per row of the output
    switch (rotation) {
        case 90:  x = top; y = h - 1 - left; dx = -src_row; dy = src_pixel; break;
        case 180: x = w - 1 - left; y = h - 1 - top; dx = -src_pixel; dy = -src_row; break;
        case 270: x = w - 1 - top; y = left; dx = src_row; dy = -src_pixel; break;
    }
    const uint8_t* first = src + static_cast<ptrdiff_t>(y) * src_row + x * src_pixel;
    for (int row = 0; row < ch; row++) {
        const uint8_t* in = first + row * dy;
        uint8_t* out = dst + static_cast<ptrdiff_t>(row) * dst_row;
        if (dx == 1 && step == 1) {
            memcpy(out, in, cw);
            continue;
        }
        for (int i = 0; i < cw; i++, in += dx, out += step) *out = *in;
    }
}

// A tap (command byte 128 | u << 3 | v) in the guest's crop of the delivered picture, as a
// square in the sensor's active array.
struct Region { int left, top, size; };

inline Region meter_region(int sensor_w, int sensor_h, int width, int height,
                           int crop_w, int crop_h, int rotation, int point) {
    crop_w = std::min(width, crop_w);
    crop_h = std::min(height, crop_h);
    int x = ((width - crop_w) / 2) & ~1, y = ((height - crop_h) / 2) & ~1;
    double u = ((point >> 3) & 15) / 15.0, v = (point & 7) / 7.0;
    // Undo the rotation for both the crop and the tap.
    for (int angle = rotation; angle > 0; angle -= 90) {
        const int old_x = x, old_width = width, old_crop = crop_w;
        x = y;
        y = old_width - old_x - old_crop;
        width = height;
        height = old_width;
        crop_w = crop_h;
        crop_h = old_crop;
        const double old_u = u;
        u = v;
        v = 1 - old_u;
    }
    // The camera centre-crops the active array to the stream's aspect.
    const double scale = std::min(static_cast<double>(sensor_w) / width,
                                  static_cast<double>(sensor_h) / height);
    const int size = std::max(1, static_cast<int>(std::min<double>(
            std::min(sensor_w, sensor_h) / 8, std::min(crop_w, crop_h) * scale)));
    auto origin = [&](int sensor, int frame, int offset, int crop, double tap) {
        const double start = (sensor - frame * scale) / 2 + offset * scale;
        const double span = crop * scale;
        const double at = start + std::max(0.0, std::min(span - size, tap * span - size / 2.0));
        return std::max(0, std::min(sensor - size, static_cast<int>(lround(at))));
    };
    return {origin(sensor_w, width, x, crop_w, u), origin(sensor_h, height, y, crop_h, v), size};
}

// The Android zoom ratio for the guest's factor, relative to the source's own (base).
inline float zoom_ratio(float base, float guest, float min, float max) {
    if (!(max > 0) || max < min || !isfinite(guest) || guest <= 0) return base;
    return std::max(min, std::min(max, base * guest));
}

inline float max_guest_zoom(float base, float max) {
    const float relative = base > 0 ? max / base : max;
    return isfinite(relative) && relative > 1.0f ? relative : 1.0f;
}

// A telephoto lens of the back camera: from this guest zoom factor on it gives the picture.
struct TeleStep { float from; bool usable; };

// Which of them (ascending) for the guest's factor, -1 for the main lens. The one in use stays a
// little below its factor, or a finger resting there would switch back and forth.
inline int pick_tele(const std::vector<TeleStep>& steps, float guest, int current) {
    int best = -1;
    for (int i = 0; i < static_cast<int>(steps.size()); i++) {
        if (steps[i].usable && guest >= steps[i].from * (i <= current ? 0.95f : 1.0f)) best = i;
    }
    return best;
}

// How much longer than the main lens a camera has to be to count as a telephoto one.
constexpr float kTeleRatio = 1.5f;

// The largest of the sizes of want's shape (to 1%) between least and want, want itself first:
// what a telephoto sensor with fewer pixels takes stills at.
inline Size same_shape(const std::vector<Size>& sizes, Size want, Size least) {
    Size best;
    for (const Size& s : sizes) {
        if (s == want) return s;
        const int64_t a = static_cast<int64_t>(s.width) * want.height;
        const int64_t b = static_cast<int64_t>(s.height) * want.width;
        if (std::abs(a - b) * 100 > b || s.width > want.width || s.width < least.width) continue;
        if (s.width > best.width) best = s;
    }
    return best;
}

// Pixel pitch in micrometres of a width x height output of a sensor of this size in mm.
inline double pixel_size_um(double w_mm, double h_mm, int width, int height) {
    if (!(w_mm > 0) || !(h_mm > 0) || width <= 0 || height <= 0) return 0;
    return 1000.0 * std::min(std::max(w_mm, h_mm) / std::max(width, height),
                             std::min(w_mm, h_mm) / std::min(width, height));
}

// The NAL units of an Annex B buffer, without start codes.
inline std::vector<std::vector<uint8_t>> split_annexb(const uint8_t* data, size_t length) {
    std::vector<std::vector<uint8_t>> units;
    auto next = [&](size_t from) {
        for (size_t i = from; i + 3 <= length; i++)
            if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) return i;
        return length;
    };
    for (size_t at = next(0); at < length;) {
        const size_t begin = at + 3;
        size_t end = next(begin);
        at = end;
        // A four-byte start code's first zero is not the previous unit's.
        while (end > begin && data[end - 1] == 0) --end;
        if (end > begin) units.emplace_back(data + begin, data + end);
    }
    return units;
}

}  // namespace igsi
