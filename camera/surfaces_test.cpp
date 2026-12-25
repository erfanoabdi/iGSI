// SPDX-License-Identifier: GPL-3.0-or-later
// surfaces.h against the guest's side of it: the provider's messages and ikernel's
// avc::write_surface. With -DREAL_IKERNEL and ikernel's kernel/ on the include path, that is
// ikernel's own function; else a copy of what it sends.
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <thread>

#include "surfaces.h"

#ifdef REAL_IKERNEL
#include "video_surface.h"
namespace idroid::trap {
VideoFence::VideoFence() {
    int p[2];
    if (!pipe2(p, O_CLOEXEC | O_NONBLOCK)) reader = p[0], writer = p[1];
}
VideoFence::~VideoFence() {
    drop_reader();
    if (writer >= 0) close(writer);
}
void VideoFence::drop_reader() {
    if (reader >= 0) close(reader);
    reader = -1;
}
}  // namespace idroid::trap
#endif

using namespace igsi;

#define CHECK(c) \
    if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); exit(1); }

namespace {

// True: written. False: refused.
bool guest_write(int channel, int ram, uint32_t start, uint32_t uv, uint32_t stride) {
#ifdef REAL_IKERNEL
    const auto result = idroid::avc::write_surface(channel, ram, start, uv, stride);
    CHECK(result != idroid::avc::Transfer::Fallback);
    return result == idroid::avc::Transfer::Complete;
#else
    int fence[2];
    CHECK(!pipe2(fence, O_NONBLOCK));
    const uint8_t token = 1;
    CHECK(write(fence[1], &token, 1) == 1);
    uint8_t kind = stride ? 3 : 1;
    uint32_t offsets[] = {__builtin_bswap32(start), __builtin_bswap32(uv), __builtin_bswap32(stride)};
    const size_t words = stride ? 12 : 8;
    iovec io[] = {{&kind, 1}, {offsets, words}};
    int rights[] = {fence[0], ram};
    alignas(cmsghdr) char data[CMSG_SPACE(sizeof(rights))]{};
    msghdr message{};
    message.msg_iov = io;
    message.msg_iovlen = 2;
    message.msg_control = data;
    message.msg_controllen = sizeof(data);
    cmsghdr* h = CMSG_FIRSTHDR(&message);
    h->cmsg_level = SOL_SOCKET;
    h->cmsg_type = SCM_RIGHTS;
    h->cmsg_len = CMSG_LEN(sizeof(rights));
    memcpy(CMSG_DATA(h), rights, sizeof(rights));
    CHECK(sendmsg(channel, &message, 0) == static_cast<ssize_t>(1 + words));
    uint32_t ack = 0;
    CHECK(recv(channel, &ack, 4, MSG_WAITALL) == 4);
    close(fence[0]);
    close(fence[1]);
    return ack == __builtin_bswap32(1u);
#endif
}

void say_size(int channel, int w, int h) {
    const uint8_t m[] = {4, uint8_t(w >> 8), uint8_t(w), uint8_t(h >> 8), uint8_t(h)};
    CHECK(write_full(channel, m, sizeof(m)));
}
void say(int channel, uint8_t kind) { CHECK(write_full(channel, &kind, 1)); }

// A camera's picture of w x h with padded rows, in one of the three layouts of its chroma.
enum Layout { kI420, kNv12, kNv21 };
struct Camera {
    std::vector<uint8_t> y, c;
    Picture p{};
    Camera(int w, int h, int rotation, Layout layout) {
        const int y_row = w + 8, c_row = (layout == kI420 ? w / 2 : w) + 8;
        y.resize(y_row * h);
        c.resize(c_row * h);
        for (size_t i = 0; i < y.size(); i++) y[i] = i * 7 + i / y_row;
        for (size_t i = 0; i < c.size(); i++) c[i] = i * 13 + i / c_row;
        const uint8_t* u = c.data();
        const uint8_t* v = c.data() + (layout == kI420 ? c_row * h / 2 : 1);
        int pixel = 2;
        if (layout == kI420) pixel = 1;
        if (layout == kNv21) std::swap(u, v);
        p = {y.data(), u, v, y_row, 1, c_row, pixel, c_row, pixel, w, h, rotation};
    }
    // As the stream sends it: rotated NV12 behind 9 bytes.
    std::vector<uint8_t> packed() const {
        std::vector<uint8_t> out(9 + p.width * p.height * 3 / 2);
        to_nv12(out.data() + 9, p.width, p.height, p.rotation, p.y, p.y_row, p.y_pixel, p.u,
                p.u_row, p.u_pixel, p.v, p.v_row, p.v_pixel);
        return out;
    }
};

// What the guest would have made of the bytes without scaling: the centre of the frame.
void check_cut(const Camera& camera, const uint8_t* y, const uint8_t* uv, int stride, int dw,
               int dh) {
    const bool swap = camera.p.rotation == 90 || camera.p.rotation == 270;
    const int w = swap ? camera.p.height : camera.p.width;
    const int h = swap ? camera.p.width : camera.p.height;
    const Crop c = center_crop(w, h, dw, dh);
    CHECK(c.width == dw && c.height == dh);
    const auto frame = camera.packed();
    const uint8_t* src = frame.data() + 9;
    for (int row = 0; row < dh; row++)
        CHECK(!memcmp(y + row * stride, src + (c.top + row) * w + c.left, dw));
    for (int row = 0; row < dh / 2; row++)
        CHECK(!memcmp(uv + row * stride, src + w * h + (c.top / 2 + row) * w + c.left, dw));
}

constexpr size_t kRam = 1 << 20;
constexpr uint8_t kUntouched = 0xEE;

struct Link {
    int fd[2], ram;
    uint8_t* map;
    codecs::Surfaces surfaces;
    std::vector<uint8_t> scratch;
    bool converted = false, payload = false, ok = false;
    int written = 0;
    std::thread host;

    Link() {
        CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, fd));
        timeval limit{2, 0};
        setsockopt(fd[1], SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
        ram = syscall(SYS_memfd_create, "idroid-surfaces", 0);
        CHECK(ram >= 0 && !ftruncate(ram, kRam));
        map = static_cast<uint8_t*>(mmap(nullptr, kRam, PROT_READ | PROT_WRITE, MAP_SHARED, ram, 0));
        CHECK(map != MAP_FAILED);
        memset(map, kUntouched, kRam);
    }
    void frame(const Camera& camera) {
        scratch.assign(9 + camera.p.width * camera.p.height * 3 / 2, 0);
        converted = false;
        written = 0;
        host = std::thread([this, &camera] {
            ok = exchange_surfaces(fd[1], surfaces, camera.p, scratch, converted, payload, written);
        });
    }
};

}  // namespace

int main() {
    // A telephoto camera's still, to the size the guest was told.
    {
        const uint8_t luma[16] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
        const uint8_t chroma[8] = {60, 200, 60, 200, 60, 200, 60, 200};
        const Picture small{luma, chroma, chroma + 1, 4, 1, 4, 2, 4, 2, 4, 4, 90};
        std::vector<uint8_t> out, scratch;
        const Picture big = scale_picture(small, 8, 8, out, scratch);
        if (big.width != 8 || big.height != 8 || big.rotation != 90 || big.u_pixel != 1 ||
            out.size() != 96 || big.y[63] != 9 || big.u[15] != 60 || big.v[15] != 200) {
            fprintf(stderr, "scale_picture\n");
            return 1;
        }
    }
    // The copy, byte for byte against the stream's: every rotation and chroma layout, cut at
    // the sides and at top and bottom, into padded rows.
    for (int rotation : {0, 90, 180, 270}) {
        for (Layout layout : {kI420, kNv12, kNv21}) {
            const bool swap = rotation == 90 || rotation == 270;
            const Camera camera(64, 48, rotation, layout);
            const int w = swap ? 48 : 64, h = swap ? 64 : 48;
            for (const auto& [dw, dh] : {std::pair{w, h}, {w, h - 12}, {w - 8, h}}) {
                const Crop c = center_crop(w, h, dw, dh);
                if (c.width != dw || c.height != dh) continue;  // that would scale
                const int stride = dw + 16;
                std::vector<uint8_t> out(stride * dh * 3 / 2, kUntouched);
                auto scratch = camera.packed();
                bool converted = false;
                CHECK(fill_surface(camera.p, out.data(), out.data() + stride * dh, stride, dw, dh,
                                   scratch, converted));
                CHECK(!converted);
                check_cut(camera, out.data(), out.data() + stride * dh, stride, dw, dh);
                for (int row = 0; row < dh * 3 / 2; row++) CHECK(out[row * stride + dw] == kUntouched);
            }
        }
    }

    Link link;
    const Camera camera(64, 48, 0, kNv12);
    const uint32_t first = 4096, second = 65536;

    // Two surfaces of one frame, one padded and cut, then done.
    link.frame(camera);
    say_size(link.fd[0], 64, 48);
    CHECK(guest_write(link.fd[0], link.ram, first, 64 * 48, 0));
    say_size(link.fd[0], 64, 36);
    CHECK(guest_write(link.fd[0], link.ram, second, 80 * 36, 80));
    say(link.fd[0], 2);
    link.host.join();
    CHECK(link.ok && !link.payload && link.written == 2 && !link.converted);
    check_cut(camera, link.map + first, link.map + first + 64 * 48, 64, 64, 48);
    check_cut(camera, link.map + second, link.map + second + 80 * 36, 80, 64, 36);

    // Scaled, from the camera's planes and, for a rotated picture, through the scratch frame.
    for (int rotation : {0, 180}) {
        Camera flat(64, 48, rotation, kNv12);
        memset(flat.y.data(), 50, flat.y.size());
        for (size_t i = 0; i < flat.c.size(); i++) flat.c[i] = i % 72 % 2 ? 200 : 100;
        link.frame(flat);
        say_size(link.fd[0], 32, 18);
        CHECK(guest_write(link.fd[0], link.ram, first, 32 * 18, 0));
        say(link.fd[0], 2);
        link.host.join();
        CHECK(link.ok && link.written == 1 && link.converted == (rotation != 0));
        CHECK(link.map[first] == 50 && link.map[first + 32 * 18 - 1] == 50);
        CHECK(link.map[first + 32 * 18] == 100 && link.map[first + 32 * 18 + 1] == 200);
    }

    // A range outside the surfaces' RAM is refused; the frame then comes as bytes.
    link.frame(camera);
    say_size(link.fd[0], 64, 48);
    CHECK(!guest_write(link.fd[0], link.ram, kRam - 100, 64 * 48, 0));
    say(link.fd[0], 0);
    link.host.join();
    CHECK(link.ok && link.payload && link.written == 0);

    // A size nobody asked for, nonsense, and a guest that goes away end the connection.
    link.frame(camera);
    say_size(link.fd[0], 63, 48);
    link.host.join();
    CHECK(!link.ok);
    link.frame(camera);
    say(link.fd[0], 1);
    link.host.join();
    CHECK(!link.ok);
    link.frame(camera);
    say_size(link.fd[0], 64, 48);
    close(link.fd[0]);
    link.host.join();
    CHECK(!link.ok);
    puts("ok");
    return 0;
}
