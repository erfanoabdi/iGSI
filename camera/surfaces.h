// SPDX-License-Identifier: GPL-3.0-or-later
// Camera frames written straight into the guest's surfaces. Beside its stream the guest's
// provider opens a second connection (mode 11). With it, a frame on the stream is only a tag (2
// preview, 3 still) and its time, and the provider then says on the second connection what it
// takes:
//
//   4, width, height (big-endian shorts)   the size of the NV12 surface that comes next
//   1 or 3                                 ikernel's avc::write_surface (codecs/surface.h);
//                                          the answer is a big-endian 1 once written, else 0
//   0                                      done, and send the frame's bytes too
//   2                                      done
//
// The exchange ends on the stream, so that the two never disagree about it: a byte, 1 and the
// frame as without surfaces, or 0.
#pragma once

#include <libyuv/convert.h>
#include <libyuv/scale.h>
#include <libyuv/scale_uv.h>

#include <vector>

#include "../codecs/surface.h"
#include "frames.h"
#include "io.h"

namespace igsi {

// A camera's picture as YUV_420_888 has it, before rotation.
struct Picture {
    const uint8_t *y, *u, *v;
    int y_row, y_pixel, u_row, u_pixel, v_row, v_pixel;
    int width, height;
    int rotation;  // clockwise, what the guest's picture needs
};

// The picture at another size, as I420 in `out`: for a still from a sensor with fewer pixels than
// the guest was told. Black if that fails: the size is what the guest's stream is read by.
inline Picture scale_picture(const Picture& p, int width, int height, std::vector<uint8_t>& out,
                             std::vector<uint8_t>& scratch) {
    const int w = p.width, h = p.height;
    scratch.resize(static_cast<size_t>(w) * h * 3 / 2);
    uint8_t* y = scratch.data();
    uint8_t* u = y + static_cast<size_t>(w) * h;
    uint8_t* v = u + static_cast<size_t>(w / 2) * (h / 2);
    out.resize(static_cast<size_t>(width) * height * 3 / 2);
    uint8_t* to_y = out.data();
    uint8_t* to_u = to_y + static_cast<size_t>(width) * height;
    uint8_t* to_v = to_u + static_cast<size_t>(width / 2) * (height / 2);
    if (p.u_pixel != p.v_pixel ||
        libyuv::Android420ToI420(p.y, p.y_row, p.u, p.u_row, p.v, p.v_row, p.u_pixel, y, w, u,
                                 w / 2, v, w / 2, w, h) != 0 ||
        libyuv::I420Scale(y, w, u, w / 2, v, w / 2, w, h, to_y, width, to_u, width / 2, to_v,
                          width / 2, width, height, libyuv::kFilterBilinear) != 0) {
        memset(to_y, 0, static_cast<size_t>(width) * height);
        memset(to_u, 128, out.size() - static_cast<size_t>(width) * height);
    }
    return {to_y, to_u, to_v, width, 1, width / 2, 1, width / 2, 1, width, height, p.rotation};
}

// Centre-crops and scales the picture into an NV12 surface of dw x dh with rows of `stride`
// bytes. One pass over the camera's planes, except to scale a picture that has to be rotated or
// whose chroma is not NV12: that goes through `packed` (9 bytes of header, then the rotated NV12,
// as a frame on the stream), converted once a frame as `converted` says.
inline bool fill_surface(const Picture& p, uint8_t* dst_y, uint8_t* dst_uv, int stride, int dw,
                         int dh, std::vector<uint8_t>& packed, bool& converted) {
    const bool swap = p.rotation == 90 || p.rotation == 270;
    const int w = swap ? p.height : p.width, h = swap ? p.width : p.height;
    const Crop c = center_crop(w, h, dw, dh);
    if (c.width < 2 || c.height < 2) return false;
    const bool nv12 = p.u_pixel == 2 && p.v_pixel == 2 && p.v == p.u + 1 && p.u_row == p.v_row;
    if (c.width == dw && c.height == dh) {
        const int pw = p.width, ph = p.height;
        copy_rect(p.y, p.y_row, p.y_pixel, pw, ph, p.rotation, c.left, c.top, dw, dh, dst_y,
                  stride, 1);
        if (nv12 && p.rotation == 0) {
            copy_rect(p.u, p.u_row, 1, pw, ph / 2, 0, c.left, c.top / 2, dw, dh / 2, dst_uv,
                      stride, 1);
            return true;
        }
        copy_rect(p.u, p.u_row, p.u_pixel, pw / 2, ph / 2, p.rotation, c.left / 2, c.top / 2,
                  dw / 2, dh / 2, dst_uv, stride, 2);
        copy_rect(p.v, p.v_row, p.v_pixel, pw / 2, ph / 2, p.rotation, c.left / 2, c.top / 2,
                  dw / 2, dh / 2, dst_uv + 1, stride, 2);
        return true;
    }
    const uint8_t *y = p.y, *uv = p.u;
    int y_row = p.y_row, uv_row = p.u_row;
    if (p.rotation != 0 || p.y_pixel != 1 || !nv12) {
        uint8_t* out = packed.data() + 9;
        if (!converted) {
            to_nv12(out, p.width, p.height, p.rotation, p.y, p.y_row, p.y_pixel, p.u, p.u_row,
                    p.u_pixel, p.v, p.v_row, p.v_pixel);
            converted = true;
        }
        y = out;
        uv = out + static_cast<size_t>(w) * h;
        y_row = uv_row = w;
    }
    libyuv::ScalePlane(y + static_cast<ptrdiff_t>(c.top) * y_row + c.left, y_row, c.width,
                       c.height, dst_y, stride, dw, dh, libyuv::kFilterBox);
    return libyuv::UVScale(uv + static_cast<ptrdiff_t>(c.top / 2) * uv_row + c.left, uv_row,
                           c.width / 2, c.height / 2, dst_uv, stride, dw / 2, dh / 2,
                           libyuv::kFilterBox) == 0;
}

// One frame's exchange on the surface connection, up to the guest's "done". `payload`: it wants
// the frame's bytes as well. False: the connection is no longer to be used.
inline bool exchange_surfaces(int channel, codecs::Surfaces& surfaces, const Picture& p,
                              std::vector<uint8_t>& packed, bool& converted, bool& payload,
                              int& written, int* first_size = nullptr) {
    payload = false;
    int dw = 0, dh = 0;
    for (int messages = 0; messages < 32; messages++) {
        uint8_t kind = 0;
        int fds[2] = {-1, -1};
        const int count = codecs::Surfaces::receive(channel, &kind, fds);
        if (count == 0 && kind == 0) {
            payload = true;
            return true;
        }
        if (count == 0 && kind == 2) return true;
        if (count == 0 && kind == 4) {
            uint8_t size[4];
            if (!read_full(channel, size, sizeof(size))) return false;
            dw = size[0] << 8 | size[1];
            dh = size[2] << 8 | size[3];
            if (dw < 2 || dh < 2 || ((dw | dh) & 1) || int64_t{dw} * dh > 4096 * 3072) return false;
            continue;
        }
        if (count != 2 || (kind != 1 && kind != 3) || dw == 0) {
            for (int fd : fds)
                if (fd >= 0) close(fd);
            return false;
        }
        bool filled = false;
        const auto result = surfaces.answer(channel, kind, count, fds, dw, dh,
                [&](uint8_t* y, uint8_t* uv, size_t stride) {
                    filled = fill_surface(p, y, uv, static_cast<int>(stride), dw, dh, packed,
                                          converted);
                });
        const bool done = result == codecs::Surfaces::Result::Written && filled;
        if (done && first_size) first_size[0] = dw, first_size[1] = dh;
        const uint8_t ack[4] = {0, 0, 0, static_cast<uint8_t>(done)};
        if (!write_full(channel, ack, sizeof(ack))) return false;
        written += done;
        dw = dh = 0;
    }
    return false;
}

}  // namespace igsi
