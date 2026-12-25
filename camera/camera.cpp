// SPDX-License-Identifier: GPL-3.0-or-later
// The phone's cameras for iOS, through the NDK's camera API: the far end of ikernel's
// camera.sock, where the guest's ISP provider (iDroid's guest/camera) connects. Stands in for
// iDroid's CameraLink.java and is derived from it (GPL-3.0, https://github.com/tiann/idroid).
//
//   igsi-camera SOCKET                  serve
//   igsi-camera --capabilities FILE     write the lenses, for "fwprep camera"
//
// On the back camera, iOS's zoom goes to the phone's telephoto lenses where it reaches them. A
// logical first camera does that itself. Else the telephoto camera is opened in the main one's
// place from its factor on (find_teles).
//
// A connection's first byte says what it is: 5 back, 6 back at its widest zoom, 7 front,
// 8 and 9 an encoder (encoder.cpp), 10 the back camera's zoom, 11 the surfaces of the current
// stream's frames (surfaces.h).
#define LOG_TAG "igsi-camera"

#include <camera/NdkCameraManager.h>
#include <camera/NdkCameraMetadata.h>
#include <log/log.h>
#include <media/NdkImageReader.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <sys/system_properties.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "../torch/camera_link.h"
#include "encoder.h"
#include "frames.h"
#include "io.h"
#include "services.h"
#include "surfaces.h"

using namespace igsi;

namespace {

constexpr int kBack = 5, kWide = 6, kFront = 7, kAvc = 8, kHevc = 9, kZoom = 10, kSurfaces = 11;
constexpr int kClearPoint = 2, kShutter = 1;
constexpr int kLimit = 5;  // timed retries, and hardware errors, without a frame in between

int64_t now_ms() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

// ---- What Android says of the cameras ----------------------------------------------------

struct Metadata {
    ACameraMetadata* data = nullptr;
    ~Metadata() { ACameraMetadata_free(data); }
    ACameraMetadata_const_entry get(uint32_t tag) const {
        ACameraMetadata_const_entry e{};
        if (data == nullptr || ACameraMetadata_getConstEntry(data, tag, &e) != ACAMERA_OK) e.count = 0;
        return e;
    }
    bool has_u8(uint32_t tag, int wanted) const {
        const auto e = get(tag);
        for (uint32_t i = 0; i < e.count; i++) {
            if (e.data.u8[i] == wanted) return true;
        }
        return false;
    }
};

struct Source {
    std::string id;
    std::unique_ptr<Metadata> info;
    std::vector<Size> sizes;
    Size still;
    float zoom = 1.0f;  // the ratio that is this source's 1x: below 1 for the ultra wide
};

// A camera that gives the back camera's picture from the guest's factor `from` on.
struct Tele {
    std::string id;
    float from;
    float zoom;  // its Source's: 1/from of its own lens, 1 of a logical camera that switches
    float max;   // the guest's largest factor on it
    bool flash;
    bool failed = false;
};

struct Rotation {
    int mount;     // clockwise, what the guest's picture needs
    int scaler;    // what the camera is asked to do of it, -1 to leave it alone
    int left;      // and what is left for this process
};

Rotation rotation_of(const Metadata& info) {
    const auto orientation = info.get(ACAMERA_SENSOR_ORIENTATION);
    Rotation r{orientation.count ? (orientation.data.i32[0] + 270) % 360 : 0, -1, 0};
    r.left = r.mount;
    // Always said where there is a choice: the template's AUTO leaves it to cameraserver.
    if (info.get(ACAMERA_SCALER_AVAILABLE_ROTATE_AND_CROP_MODES).count) {
        const int wanted = r.mount / 90;  // NONE, 90, 180, 270
        if (info.has_u8(ACAMERA_SCALER_AVAILABLE_ROTATE_AND_CROP_MODES, wanted)) {
            r.scaler = wanted;
            r.left = 0;
        } else {
            r.scaler = ACAMERA_SCALER_ROTATE_AND_CROP_NONE;
        }
    }
    return r;
}

bool low_memory() {
    struct sysinfo s;
    // 8 GB phones show about 7.5 GiB, 12 GB ones over 10.
    return sysinfo(&s) == 0 &&
           static_cast<uint64_t>(s.totalram) * s.mem_unit <= 9ULL * 1024 * 1024 * 1024;
}

// Android bounds a preview stream by the screen and 1080p; every phone's screen reaches that.
Size preview_size(const std::vector<Size>& sizes) {
    if (!low_memory()) {
        const Size sharp = select_size(sizes, 1920, 1440);
        if (!sharp.empty()) return sharp;
    }
    return select_size(sizes, 1920, 1080);
}

Size still_size(const Metadata& info, const std::vector<Size>& sizes) {
    // A full-size burst stream beside the preview costs hundreds of MB: not on 8 GB phones.
    if (low_memory()) {
        const Size preview = preview_size(sizes);
        return preview.empty() ? select_size(sizes, 4096, 3072) : preview;
    }
    if (info.has_u8(ACAMERA_REQUEST_AVAILABLE_CAPABILITIES,
                    ACAMERA_REQUEST_AVAILABLE_CAPABILITIES_BURST_CAPTURE)) {
        return select_size(sizes, 4096, 3072);
    }
    return preview_size(sizes);
}

std::unique_ptr<Metadata> characteristics(ACameraManager* manager, const char* id) {
    auto m = std::make_unique<Metadata>();
    if (ACameraManager_getCameraCharacteristics(manager, id, &m->data) != ACAMERA_OK) return nullptr;
    return m;
}

std::unique_ptr<Source> make_source(const char* id, std::unique_ptr<Metadata> info, float zoom) {
    auto s = std::make_unique<Source>();
    const auto configs = info->get(ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS);
    for (uint32_t c = 0; c + 3 < configs.count; c += 4) {
        const int32_t* v = configs.data.i32 + c;  // format, width, height, input
        if (v[0] == AIMAGE_FORMAT_YUV_420_888 && v[3] == 0) s->sizes.push_back({v[1], v[2]});
    }
    s->still = still_size(*info, s->sizes);
    if (s->still.empty()) return nullptr;
    s->id = id;
    s->zoom = zoom;
    s->info = std::move(info);
    return s;
}

// The focal length in widths of the sensor: the smaller, the wider the view. 0: not told.
float reach(const Metadata& info) {
    const auto focal = info.get(ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS);
    const auto size = info.get(ACAMERA_SENSOR_INFO_PHYSICAL_SIZE);
    return focal.count && size.count >= 2 && size.data.f[0] > 0 ? focal.data.f[0] / size.data.f[0]
                                                                : 0;
}

// The first camera for the lens, in Android's order. For the wide lens: the rear camera of its
// own with the widest view, clearly wider than the first rear one's; without one, the first
// rear camera whose zoom goes below 1x (a logical one that switches to its ultra wide sensor
// there). Not the other way round: a vendor's logical camera may need its own Android (the test
// phone's HAL reads a system property through a null pointer in it, and dies).
std::unique_ptr<Source> find_source(ACameraManager* manager, int lens) {
    ACameraIdList* ids = nullptr;
    if (ACameraManager_getCameraIdList(manager, &ids) != ACAMERA_OK) return nullptr;
    const int wanted = lens == kFront ? ACAMERA_LENS_FACING_FRONT : ACAMERA_LENS_FACING_BACK;
    std::unique_ptr<Source> found, logical;
    float main = 0, widest = 0;
    for (int i = 0; i < ids->numCameras; i++) {
        auto info = characteristics(manager, ids->cameraIds[i]);
        if (!info) continue;
        const auto facing = info->get(ACAMERA_LENS_FACING);
        if (facing.count == 0 || facing.data.u8[0] != wanted) continue;
        if (lens != kWide) {
            found = make_source(ids->cameraIds[i], std::move(info), 1.0f);
            if (found) break;
            continue;
        }
        const auto range = info->get(ACAMERA_CONTROL_ZOOM_RATIO_RANGE);
        if (range.count >= 2 && range.data.f[0] < 0.95f) {
            const float zoom = range.data.f[0];
            if (!logical) logical = make_source(ids->cameraIds[i], std::move(info), zoom);
            continue;
        }
        const float own = reach(*info);
        if (own <= 0) continue;
        if (main == 0) {  // the lens "Back Camera" is
            main = widest = own;
            continue;
        }
        if (own >= widest || own > 0.8f * main ||
            !info->has_u8(ACAMERA_REQUEST_AVAILABLE_CAPABILITIES,
                          ACAMERA_REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE)) {
            continue;
        }
        auto s = make_source(ids->cameraIds[i], std::move(info), 1.0f);
        if (!s || s->still.width < 1920) continue;  // a macro or depth camera
        widest = own;
        found = std::move(s);
    }
    ACameraManager_deleteCameraIdList(ids);
    return found ? std::move(found) : std::move(logical);
}

// Telephoto cameras that broke (a vendor's HAL can die of one): left alone while this process
// lives. g_camera's.
std::set<std::string> g_broken;

// The back camera's telephoto lenses beyond `main`, ascending: cameras of their own; without
// one, a logical camera with a telephoto sensor that is no camera of its own behind it. Each has
// to stream the preview's size, turned as the main camera's is, for the guest keeps its sizes.
std::vector<Tele> find_teles(ACameraManager* manager, const Source& main, Size preview) {
    std::vector<Tele> teles;
    const float own = reach(*main.info);
    ACameraIdList* ids = nullptr;
    if (own <= 0 || ACameraManager_getCameraIdList(manager, &ids) != ACAMERA_OK) return teles;
    const std::set<std::string> listed(ids->cameraIds, ids->cameraIds + ids->numCameras);

    // The factor of the longest telephoto sensor behind a logical camera, 0 for none.
    auto behind = [&](const Metadata& info, bool hidden_only) {
        size_t count = 0;
        const char* const* physical = nullptr;
        float longest = 0;
        if (!ACameraMetadata_isLogicalMultiCamera(info.data, &count, &physical)) return longest;
        for (size_t i = 0; i < count; i++) {
            if (hidden_only && listed.count(physical[i])) continue;
            const auto p = characteristics(manager, physical[i]);
            if (p && reach(*p) >= kTeleRatio * own) longest = std::max(longest, reach(*p) / own);
        }
        return longest;
    };
    // What a camera can stand in with; nullptr if it cannot.
    auto usable = [&](const char* id) -> std::unique_ptr<Source> {
        auto info = characteristics(manager, id);
        if (!info || id == main.id || g_broken.count(id)) return nullptr;
        const auto facing = info->get(ACAMERA_LENS_FACING);
        if (facing.count == 0 || facing.data.u8[0] != ACAMERA_LENS_FACING_BACK ||
            !info->has_u8(ACAMERA_REQUEST_AVAILABLE_CAPABILITIES,
                          ACAMERA_REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE) ||
            info->get(ACAMERA_CONTROL_ZOOM_RATIO_RANGE).count < 2 ||
            rotation_of(*info).left % 180 != rotation_of(*main.info).left % 180) {
            return nullptr;
        }
        auto s = make_source(id, std::move(info), 1.0f);
        if (!s || std::find(s->sizes.begin(), s->sizes.end(), preview) == s->sizes.end()) {
            return nullptr;
        }
        return s;
    };
    auto add = [&](const Source& s, float from, float zoom) {
        const auto range = s.info->get(ACAMERA_CONTROL_ZOOM_RATIO_RANGE);
        teles.push_back({s.id, from, zoom, max_guest_zoom(zoom, range.data.f[1]),
                         s.info->has_u8(ACAMERA_FLASH_INFO_AVAILABLE,
                                        ACAMERA_FLASH_INFO_AVAILABLE_TRUE)});
    };

    if (behind(*main.info, false) == 0) {  // else the main camera switches to it by itself
        for (int i = 0; i < ids->numCameras; i++) {
            const auto s = usable(ids->cameraIds[i]);
            size_t count = 0;
            const char* const* physical = nullptr;
            if (!s || ACameraMetadata_isLogicalMultiCamera(s->info->data, &count, &physical) ||
                std::none_of(s->sizes.begin(), s->sizes.end(),
                             [](Size size) { return size.width >= 1920; }) ||
                reach(*s->info) < kTeleRatio * own) {
                continue;  // nothing 1920 wide: a macro or depth camera
            }
            const float from = reach(*s->info) / own;
            add(*s, from, 1.0f / from);
        }
        // Only for a sensor nothing else reaches: a vendor's logical camera may need its own
        // Android (find_source).
        for (int i = 0; teles.empty() && i < ids->numCameras; i++) {
            const auto s = usable(ids->cameraIds[i]);
            if (!s) continue;
            const float from = behind(*s->info, true);
            const auto range = s->info->get(ACAMERA_CONTROL_ZOOM_RATIO_RANGE);
            if (from > 0 && range.data.f[1] >= from) add(*s, from, 1.0f);
        }
    }
    ACameraManager_deleteCameraIdList(ids);
    std::sort(teles.begin(), teles.end(),
              [](const Tele& a, const Tele& b) { return a.from < b.from; });
    for (const Tele& t : teles) ALOGI("telephoto: camera %s from %gx", t.id.c_str(), t.from);
    return teles;
}

void lens_fields(FILE* f, const Metadata& info, const Size& still, float focal_scale) {
    const auto focal = info.get(ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS);
    if (focal.count) fprintf(f, ",\"FocalLength\":%g", focal.data.f[0] * focal_scale);
    const auto aperture = info.get(ACAMERA_LENS_INFO_AVAILABLE_APERTURES);
    if (aperture.count) fprintf(f, ",\"LensFNumber\":%g", aperture.data.f[0]);
    const auto physical = info.get(ACAMERA_SENSOR_INFO_PHYSICAL_SIZE);
    if (physical.count >= 2) {
        const double pixel = pixel_size_um(physical.data.f[0], physical.data.f[1],
                                           still.width, still.height);
        if (pixel > 0) fprintf(f, ",\"PixelSize\":%g", pixel);
    }
    const auto focus = info.get(ACAMERA_LENS_INFO_MINIMUM_FOCUS_DISTANCE);
    if (focus.count) fprintf(f, ",\"hasAutoFocus\":%s", focus.data.f[0] > 0 ? "true" : "false");
}

// The physical camera behind a logical one with the shortest focal length below its own: the
// ultra wide sensor, whose optics the ultra wide lens has.
std::unique_ptr<Metadata> widest_physical(ACameraManager* manager, const Metadata& logical) {
    size_t count = 0;
    const char* const* ids = nullptr;
    if (!ACameraMetadata_isLogicalMultiCamera(logical.data, &count, &ids)) return nullptr;
    const auto own = logical.get(ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS);
    float best = own.count ? own.data.f[0] : 1e9f;
    std::unique_ptr<Metadata> widest;
    for (size_t i = 0; i < count; i++) {
        auto info = characteristics(manager, ids[i]);
        if (!info) continue;
        const auto focal = info->get(ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS);
        if (focal.count && focal.data.f[0] < best) {
            best = focal.data.f[0];
            widest = std::move(info);
        }
    }
    return widest;
}

// The inventory fwprep builds iOS's capture profile from, in the app's words.
int write_capabilities(const char* path) {
    ACameraManager* manager = ACameraManager_create();
    const std::string partial = std::string(path) + ".new";
    FILE* f = fopen(partial.c_str(), "w");
    if (f == nullptr) return perror(partial.c_str()), 1;
    int found = 0;
    fputc('{', f);
    const struct { int lens; const char* name; } lenses[] = {
            {kBack, "Back Camera"}, {kFront, "Front Camera"}, {kWide, "Back Ultra Wide Camera"}};
    for (const auto& lens : lenses) {
        const auto s = find_source(manager, lens.lens);
        if (!s) continue;
        fprintf(f, "%s\"%s\":{\"width\":%d,\"height\":%d", found++ ? "," : "", lens.name,
                s->still.width, s->still.height);
        if (lens.lens != kWide || s->zoom == 1.0f) {
            lens_fields(f, *s->info, s->still, 1.0f);
        } else {
            // The logical camera's stream at its widest zoom; the optics are the ultra wide
            // sensor's where Android names it, else left out.
            const auto focal = s->info->get(ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS);
            const auto ultra = widest_physical(manager, *s->info);
            if (ultra) {
                const auto a = ultra->get(ACAMERA_LENS_INFO_AVAILABLE_APERTURES);
                const auto p = ultra->get(ACAMERA_SENSOR_INFO_PHYSICAL_SIZE);
                const auto m = ultra->get(ACAMERA_LENS_INFO_MINIMUM_FOCUS_DISTANCE);
                if (p.count >= 2) {
                    const double pixel = pixel_size_um(p.data.f[0], p.data.f[1], s->still.width,
                                                       s->still.height);
                    if (pixel > 0) fprintf(f, ",\"PixelSize\":%g", pixel);
                }
                if (a.count) fprintf(f, ",\"LensFNumber\":%g", a.data.f[0]);
                if (m.count) fprintf(f, ",\"hasAutoFocus\":%s", m.data.f[0] > 0 ? "true" : "false");
            }
            if (focal.count) fprintf(f, ",\"FocalLength\":%g", focal.data.f[0] * s->zoom);
        }
        fputc('}', f);
    }
    fputs("}\n", f);
    fclose(f);
    ACameraManager_delete(manager);
    // A camera service that was not to be had leaves the last boot's inventory.
    if (found == 0) return unlink(partial.c_str()), 1;
    return rename(partial.c_str(), path) ? 1 : 0;
}

// ---- A stream ----------------------------------------------------------------------------

struct Stream;

// The one stream that has the camera, and the zoom connections to it. A new stream ends the
// one before; g_camera is held by whichever runs.
std::mutex g_lock;
std::mutex g_camera;
Stream* g_current;  // g_lock
std::set<int> g_zoom_peers;  // g_lock

struct Reader {
    Stream* stream = nullptr;
    bool still = false;
    AImageReader* reader = nullptr;
    Size size;  // as the camera delivers it, before rotation
    std::vector<uint8_t> frame;
    std::mutex busy;       // held through on_image
    bool closing = false;  // busy
    ~Reader() { close(); }
    void close() {
        // The delete waits for the callback with the lock held that the callback's calls take.
        {
            std::lock_guard<std::mutex> lock(busy);
            closing = true;
        }
        if (reader != nullptr) AImageReader_delete(reader);
        reader = nullptr;
    }
    bool open(Stream* s, Size wanted, bool for_stills);
};

struct Stream {
    const int fd;
    const int lens;
    std::mutex write;  // the two readers' frames share the socket
    std::atomic<bool> lost{false}, available{false}, dead{false};
    std::atomic<int> errors{0}, retries{0}, wakes{0};
    std::atomic<int> preview_shots{0};  // shutters that the preview's frames answer
    std::atomic<uint8_t> af_state{ACAMERA_CONTROL_AF_STATE_INACTIVE};
    std::atomic<float> guest_zoom{0};  // asked for on a zoom connection, 0 for none
    std::atomic<float> max_zoom{-1};
    std::atomic<int> stills{0};  // still captures whose picture is to come
    std::atomic<bool> framed{false};  // a picture has come since the camera was opened

    // Told the guest once, at its first open, and kept for every open after.
    std::string camera_id;
    Size sent_preview, sent_still;

    std::unique_ptr<Source> source;
    std::vector<Tele> teles;  // found at the first open
    int tele = -1;            // the one `source` is, -1 for the main camera
    ACameraDevice* device = nullptr;
    ACameraCaptureSession* session = nullptr;
    ACaptureSessionOutputContainer* outputs = nullptr;
    ACaptureSessionOutput* output[2] = {};
    ACameraOutputTarget* target[2] = {};
    Reader preview, still;
    int mount = 0;          // clockwise, what the guest's picture needs
    int scaler_rotate = -1;  // what the camera is asked to do of it, -1 to leave it alone
    int rotation = 0;        // and what is left for this process
    float zoom = 1.0f;

    int torch_fd = -1;  // to igsi-torch while this stream has the LED (torch/camera_link.h)
    bool torch_on = false;

    // Metering, kept across reopens.
    int bias = 0, point = 0, crop_w = 0, crop_h = 0;
    bool scanning = false;
    int64_t scan_end = 0;
    int shots = 0;  // shutters not yet fired: no session, or the focus is moving
    int64_t shots_deadline = 0;

    // The surface connection (surfaces.h): set once, closed with the stream.
    std::atomic<int> channel{-1};
    std::atomic<bool> channel_lost{false};
    codecs::Surfaces surfaces;  // write
    bool said_layout = false;   // write
    int said_width = 0, said_height = 0;  // write: the first surface of each new size
    int surface_frames = 0, byte_frames = 0, surfaces_written = 0;  // write

    Stream(int fd, int lens) : fd(fd), lens(lens) {}
    ~Stream() {
        release();
        if (channel >= 0) close(channel);
    }

    void cut() {
        shutdown(fd, SHUT_RDWR);
        if (channel >= 0) shutdown(channel, SHUT_RDWR);
    }

    void detach_torch() {
        if (torch_fd >= 0) close(torch_fd);
        torch_fd = -1;
        torch_on = false;
    }

    int wanted_tele() const {
        std::vector<TeleStep> steps;
        for (const Tele& t : teles) steps.push_back({t.from, !t.failed && (t.flash || !torch_on)});
        return pick_tele(steps, guest_zoom, tele);
    }

    // A still is on its way from this camera: not the time to change it.
    bool still_due() const { return shots > 0 || preview_shots > 0 || stills > 0; }

    void release(bool keep_torch = false) {
        lost = true;  // a still that ends with the session is no reason to cut the guest
        if (session != nullptr) ACameraCaptureSession_close(session);
        if (device != nullptr) ACameraDevice_close(device);
        device = nullptr;
        session = nullptr;
        if (outputs != nullptr) ACaptureSessionOutputContainer_free(outputs);
        outputs = nullptr;
        for (int i = 0; i < 2; i++) {
            if (output[i] != nullptr) ACaptureSessionOutput_free(output[i]);
            if (target[i] != nullptr) ACameraOutputTarget_free(target[i]);
            output[i] = nullptr;
            target[i] = nullptr;
        }
        preview.close();
        still.close();
        scanning = false;
        af_state = ACAMERA_CONTROL_AF_STATE_INACTIVE;
        stills = 0;
        if (!keep_torch) detach_torch();
    }
};

// A frame for a guest with a surface connection (surfaces.h). s.write is held. Deletes `image`.
void send_to_surfaces(Stream& s, Reader& r, AImage* image, const Picture& p, int tag, int64_t ts) {
    const int channel = s.channel;
    uint8_t header[9] = {static_cast<uint8_t>(tag + 2)};
    memcpy(header + 1, &ts, sizeof(ts));
    if (!write_full(s.fd, header, sizeof(header))) {
        AImage_delete(image);
        return s.cut();
    }
    r.frame.resize(9 + static_cast<size_t>(p.width) * p.height * 3 / 2);
    if (!s.said_layout) {
        s.said_layout = true;
        ALOGI("surfaces: camera %dx%d, pixel strides %d/%d, v-u %td, rotation %d", p.width,
              p.height, p.y_pixel, p.u_pixel, p.v - p.u, p.rotation);
    }
    bool converted = false, payload = false;
    int size[2] = {};
    const bool usable = exchange_surfaces(channel, s.surfaces, p, r.frame, converted, payload,
                                          s.surfaces_written, size);
    if (size[0] && (size[0] != s.said_width || size[1] != s.said_height)) {
        s.said_width = size[0];
        s.said_height = size[1];
        ALOGI("surfaces: %dx%d from %dx%d", size[0], size[1], p.width, p.height);
    }
    if (!usable) {
        // Frames go through the stream from the next one on.
        ALOGW("surface connection lost");
        s.channel_lost = true;
        shutdown(channel, SHUT_RDWR);
        // This frame too: iOS waits for a still until it comes.
        payload = true;
    }
    if (payload && !converted) {
        to_nv12(&r.frame[9], p.width, p.height, p.rotation, p.y, p.y_row, p.y_pixel, p.u, p.u_row,
                p.u_pixel, p.v, p.v_row, p.v_pixel);
    }
    AImage_delete(image);  // the camera's again while the guest reads
    (payload ? s.byte_frames : s.surface_frames)++;
    // The verdict, then the pixels where asked for: packed[8] is the verdict's place.
    const uint8_t verdict = payload;
    r.frame[8] = verdict;
    if (!write_full(s.fd, &r.frame[8], payload ? r.frame.size() - 8 : 1)) s.cut();
}

// Runs on the reader's own thread.
void on_image(void* context, AImageReader* reader) {
    Reader& r = *static_cast<Reader*>(context);
    std::lock_guard<std::mutex> busy(r.busy);
    if (r.closing) return;
    Stream& s = *r.stream;
    AImage* image = nullptr;
    // Stills in order and all of them; of the preview only the newest.
    if ((r.still ? AImageReader_acquireNextImage(reader, &image)
                 : AImageReader_acquireLatestImage(reader, &image)) != AMEDIA_OK) {
        return;
    }
    const int w = r.size.width, h = r.size.height;
    int64_t ts = 0;
    AImage_getTimestamp(image, &ts);
    uint8_t* data[3];
    int length[3], row[3], pixel[3];
    bool ok = true;
    for (int i = 0; i < 3; i++) {
        ok = ok && AImage_getPlaneData(image, i, &data[i], &length[i]) == AMEDIA_OK &&
             AImage_getPlaneRowStride(image, i, &row[i]) == AMEDIA_OK &&
             AImage_getPlanePixelStride(image, i, &pixel[i]) == AMEDIA_OK;
    }
    // Not before the guest has been told the sizes.
    std::unique_lock<std::mutex> lock(s.write);
    const bool told = !s.sent_preview.empty();
    const Size still_told = s.sent_still;
    lock.unlock();
    if (ok && told) {
        // A shutter with no still stream takes a preview frame.
        int tag = r.still ? 1 : 0;
        if (!r.still && s.preview_shots > 0) {
            s.preview_shots--;
            tag = 1;
        }
        Picture p{data[0], data[1], data[2], row[0], pixel[0], row[1], pixel[1],
                  row[2],  pixel[2], w,      h,      s.rotation};
        // A still the guest was told is larger than this camera's: a telephoto one's.
        std::vector<uint8_t> scaled, scratch;
        if (tag == 1 && !(r.size == still_told)) {
            p = scale_picture(p, still_told.width, still_told.height, scaled, scratch);
        }
        if (s.channel >= 0 && !s.channel_lost) {
            lock.lock();
            send_to_surfaces(s, r, image, p, tag, ts);
        } else {
            r.frame.resize(9 + static_cast<size_t>(p.width) * p.height * 3 / 2);
            r.frame[0] = tag;
            memcpy(&r.frame[1], &ts, sizeof(ts));
            to_nv12(&r.frame[9], p.width, p.height, p.rotation, p.y, p.y_row, p.y_pixel, p.u,
                    p.u_row, p.u_pixel, p.v, p.v_row, p.v_pixel);
            AImage_delete(image);  // the camera's again while the guest reads
            lock.lock();
            s.byte_frames++;
            if (!write_full(s.fd, r.frame.data(), r.frame.size())) s.cut();
        }
        if (r.still) s.stills--;
        s.framed = true;
        s.retries = 0;
        s.errors = 0;
        s.wakes = 0;
        return;
    }
    AImage_delete(image);
}

bool Reader::open(Stream* s, Size wanted, bool for_stills) {
    close();
    stream = s;
    still = for_stills;
    size = wanted;
    if (AImageReader_new(wanted.width, wanted.height, AIMAGE_FORMAT_YUV_420_888,
                         for_stills ? 2 : 3, &reader) != AMEDIA_OK) {
        reader = nullptr;
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(busy);
        closing = false;
    }
    AImageReader_ImageListener listener{this, on_image};
    return AImageReader_setImageListener(reader, &listener) == AMEDIA_OK;
}

void on_disconnected(void* context, ACameraDevice*) {
    ALOGW("Android took the camera away");
    static_cast<Stream*>(context)->lost = true;
}

void on_error(void* context, ACameraDevice*, int error) {
    Stream& s = *static_cast<Stream*>(context);
    ALOGW("camera error %d", error);
    if (error == ERROR_CAMERA_DEVICE || error == ERROR_CAMERA_SERVICE) s.errors++;
    s.lost = true;
}

void on_result(void* context, ACameraCaptureSession*, ACaptureRequest*,
               const ACameraMetadata* result) {
    ACameraMetadata_const_entry e{};
    if (ACameraMetadata_getConstEntry(result, ACAMERA_CONTROL_AF_STATE, &e) == ACAMERA_OK && e.count) {
        static_cast<Stream*>(context)->af_state = e.data.u8[0];
    }
}

void on_still_failed(void* context, ACameraCaptureSession*, ACaptureRequest*,
                     ACameraCaptureFailure*) {
    Stream& s = *static_cast<Stream*>(context);
    if (!s.lost) s.cut();  // the guest would wait for this frame
}

// One capture request, with everything the stream has been told.
ACaptureRequest* build(Stream& s, ACameraDevice_request_template kind, bool for_still,
                       int trigger) {
    ACaptureRequest* r = nullptr;
    if (ACameraDevice_createCaptureRequest(s.device, kind, &r) != ACAMERA_OK) return nullptr;
    const Metadata& info = *s.source->info;
    auto u8 = [&](uint32_t tag, uint8_t value) { ACaptureRequest_setEntry_u8(r, tag, 1, &value); };
    auto set_mode = [&](uint32_t modes, uint32_t tag, uint8_t value) {
        if (info.has_u8(modes, value)) u8(tag, value);
    };
    if (s.scaler_rotate >= 0) u8(ACAMERA_SCALER_ROTATE_AND_CROP, s.scaler_rotate);
    if (info.get(ACAMERA_CONTROL_ZOOM_RATIO_RANGE).count >= 2) {
        ACaptureRequest_setEntry_float(r, ACAMERA_CONTROL_ZOOM_RATIO, 1, &s.zoom);
    }
    set_mode(ACAMERA_CONTROL_AF_AVAILABLE_MODES, ACAMERA_CONTROL_AF_MODE,
             ACAMERA_CONTROL_AF_MODE_CONTINUOUS_PICTURE);
    set_mode(ACAMERA_CONTROL_AE_AVAILABLE_MODES, ACAMERA_CONTROL_AE_MODE, ACAMERA_CONTROL_AE_MODE_ON);
    set_mode(ACAMERA_CONTROL_AWB_AVAILABLE_MODES, ACAMERA_CONTROL_AWB_MODE,
             ACAMERA_CONTROL_AWB_MODE_AUTO);
    set_mode(ACAMERA_LENS_INFO_AVAILABLE_OPTICAL_STABILIZATION,
             ACAMERA_LENS_OPTICAL_STABILIZATION_MODE, ACAMERA_LENS_OPTICAL_STABILIZATION_MODE_ON);
    if (for_still) {
        set_mode(ACAMERA_EDGE_AVAILABLE_EDGE_MODES, ACAMERA_EDGE_MODE, ACAMERA_EDGE_MODE_HIGH_QUALITY);
        set_mode(ACAMERA_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES,
                 ACAMERA_NOISE_REDUCTION_MODE, ACAMERA_NOISE_REDUCTION_MODE_HIGH_QUALITY);
    }

    const auto range = info.get(ACAMERA_CONTROL_AE_COMPENSATION_RANGE);
    const auto step = info.get(ACAMERA_CONTROL_AE_COMPENSATION_STEP);
    if (s.bias != 0 && range.count >= 2 && step.count && step.data.r[0].numerator > 0) {
        const float ev = static_cast<float>(step.data.r[0].numerator) / step.data.r[0].denominator;
        const int32_t value = std::max(range.data.i32[0], std::min(range.data.i32[1],
                static_cast<int32_t>(lroundf((s.bias - 96) / (6 * ev)))));
        ACaptureRequest_setEntry_i32(r, ACAMERA_CONTROL_AE_EXPOSURE_COMPENSATION, 1, &value);
    }
    // A cancel must still use AUTO after the point has been cleared.
    if (s.scanning) u8(ACAMERA_CONTROL_AF_MODE, ACAMERA_CONTROL_AF_MODE_AUTO);
    const auto sensor = info.get(ACAMERA_SENSOR_INFO_ACTIVE_ARRAY_SIZE);  // left, top, width, height
    if (s.point != 0 && sensor.count >= 4 && sensor.data.i32[2] > 0 && sensor.data.i32[3] > 0) {
        const bool swap = s.rotation == 90 || s.rotation == 270;
        const Region box = meter_region(sensor.data.i32[2], sensor.data.i32[3],
                swap ? s.preview.size.height : s.preview.size.width,
                swap ? s.preview.size.width : s.preview.size.height,
                s.crop_w, s.crop_h, s.mount, s.point);
        const int32_t left = sensor.data.i32[0] + box.left, top = sensor.data.i32[1] + box.top;
        const int32_t region[] = {left, top, left + box.size, top + box.size, 1000};
        const auto max = info.get(ACAMERA_CONTROL_MAX_REGIONS);  // AE, AWB, AF
        if (max.count >= 3 && max.data.i32[0] > 0) {
            ACaptureRequest_setEntry_i32(r, ACAMERA_CONTROL_AE_REGIONS, 5, region);
        }
        if (max.count >= 3 && max.data.i32[2] > 0) {
            ACaptureRequest_setEntry_i32(r, ACAMERA_CONTROL_AF_REGIONS, 5, region);
        }
    }
    if (s.torch_on) u8(ACAMERA_FLASH_MODE, ACAMERA_FLASH_MODE_TORCH);
    if (trigger >= 0) u8(ACAMERA_CONTROL_AF_TRIGGER, trigger);
    ACaptureRequest_addTarget(r, s.target[for_still ? 1 : 0]);
    return r;
}

bool submit(Stream& s, bool repeating, bool for_still, int trigger = -1) {
    ACaptureRequest* r = build(s, for_still ? TEMPLATE_STILL_CAPTURE : TEMPLATE_PREVIEW,
                               for_still, trigger);
    if (r == nullptr) return false;
    ACameraCaptureSession_captureCallbacks callbacks{};
    callbacks.context = &s;
    if (for_still) callbacks.onCaptureFailed = on_still_failed;
    else callbacks.onCaptureCompleted = on_result;
    const camera_status_t status =
            repeating ? ACameraCaptureSession_setRepeatingRequest(s.session, &callbacks, 1, &r, nullptr)
                      : ACameraCaptureSession_capture(s.session, &callbacks, 1, &r, nullptr);
    ACaptureRequest_free(r);
    return status == ACAMERA_OK;
}

// The repeating preview, with a focus scan of the tapped region when `focus`.
void repeat(Stream& s, bool focus) {
    const auto max = s.source->info->get(ACAMERA_CONTROL_MAX_REGIONS);
    const bool scan = focus && max.count >= 3 && max.data.i32[2] > 0 &&
                      s.source->info->has_u8(ACAMERA_CONTROL_AF_AVAILABLE_MODES,
                                             ACAMERA_CONTROL_AF_MODE_AUTO);
    if (scan) {
        s.scanning = true;
        s.scan_end = now_ms() + 3000;
    }
    bool ok = submit(s, true, false);
    if (ok && scan) {
        ok = submit(s, false, false, ACAMERA_CONTROL_AF_TRIGGER_CANCEL) &&
             submit(s, false, false, ACAMERA_CONTROL_AF_TRIGGER_START);
    }
    if (!ok) s.lost = true;
}

void release_focus(Stream& s) {
    submit(s, false, false, ACAMERA_CONTROL_AF_TRIGGER_CANCEL);
    s.scanning = false;
    repeat(s, false);
}

void on_session(void*, ACameraCaptureSession*) {}

// One session of the preview and, where `with_still`, a still stream.
bool configure(Stream& s, Size preview, Size still, bool with_still) {
    if (s.outputs != nullptr) ACaptureSessionOutputContainer_free(s.outputs);
    s.outputs = nullptr;
    for (int i = 0; i < 2; i++) {
        if (s.output[i] != nullptr) ACaptureSessionOutput_free(s.output[i]);
        if (s.target[i] != nullptr) ACameraOutputTarget_free(s.target[i]);
        s.output[i] = nullptr;
        s.target[i] = nullptr;
    }
    s.still.close();
    if (!s.preview.open(&s, preview, false)) return false;
    if (with_still && !s.still.open(&s, still, true)) return false;
    ACaptureSessionOutputContainer_create(&s.outputs);
    for (int i = 0; i < (with_still ? 2 : 1); i++) {
        ANativeWindow* window = nullptr;
        if (AImageReader_getWindow(i ? s.still.reader : s.preview.reader, &window) != AMEDIA_OK ||
            ACaptureSessionOutput_create(window, &s.output[i]) != ACAMERA_OK ||
            ACameraOutputTarget_create(window, &s.target[i]) != ACAMERA_OK) {
            return false;
        }
        ACaptureSessionOutputContainer_add(s.outputs, s.output[i]);
    }
    ACameraCaptureSession_stateCallbacks callbacks{&s, on_session, on_session, on_session};
    return ACameraDevice_createCaptureSession(s.device, s.outputs, &callbacks, &s.session) == ACAMERA_OK;
}

// Tells igsi-torch that this stream takes the LED. Before the open, at which Android takes
// the torch away. Without igsi-torch the stream just has no torch.
void attach_torch(Stream& s) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    strlcpy(address.sun_path, igsi::torch::kCameraSocket, sizeof(address.sun_path));
    std::string hello(1, static_cast<char>(s.source->id.size()));
    hello += s.source->id;
    s.torch_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s.torch_fd < 0 ||
        connect(s.torch_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        !write_full(s.torch_fd, hello.data(), hello.size())) {
        s.detach_torch();
    }
}

// What iOS wants of the LED, onto the preview's requests.
void torch_command(Stream& s) {
    uint8_t on;
    if (!read_full(s.torch_fd, &on, 1)) return s.detach_torch();
    s.torch_on = on != 0;
    if (s.session == nullptr) return;
    repeat(s, false);
    if (!s.lost && !write_full(s.torch_fd, &on, 1)) s.detach_torch();
}

// A telephoto camera that does not work is left out: for good where it is broken, else for the
// rest of the stream. The main camera comes back by the retries of a lost one, which wait out a
// HAL that died of it. Returns false, for open_camera.
bool without_tele(Stream& s, bool broken) {
    const std::string& id = s.teles[s.tele].id;
    ALOGW("telephoto camera %s failed", id.c_str());
    if (broken) g_broken.insert(id);
    s.teles[s.tele].failed = true;
    s.tele = -1;
    s.errors = 0;
    return false;
}

// Opens the camera and starts the preview. False with s.dead set is for good.
bool open_camera(ACameraManager* manager, Stream& s) {
    s.release(true);
    s.lost = false;
    s.available = false;
    s.framed = false;
    allow_user();
    // The guest has its sizes from the first open: the same camera from then on.
    s.source = find_source(manager, s.lens);
    if (!s.source || (!s.camera_id.empty() && s.camera_id != s.source->id)) {
        ALOGW("no camera for lens %d", s.lens);
        // None at all once the guest has had it: the HAL may be restarting.
        s.dead = s.source || s.camera_id.empty();
        return false;
    }
    if (s.torch_fd < 0 && s.source->info->has_u8(ACAMERA_FLASH_INFO_AVAILABLE,
                                                 ACAMERA_FLASH_INFO_AVAILABLE_TRUE)) {
        attach_torch(s);
    }
    s.tele = s.wanted_tele();
    if (s.tele >= 0) {
        const Tele& t = s.teles[s.tele];
        auto info = characteristics(manager, t.id.c_str());
        auto source = info ? make_source(t.id.c_str(), std::move(info), t.zoom) : nullptr;
        if (!source) return without_tele(s, false);
        s.source = std::move(source);
    }
    const Metadata& info = *s.source->info;
    const Rotation turn = rotation_of(info);
    s.mount = turn.mount;
    s.scaler_rotate = turn.scaler;
    s.rotation = turn.left;
    const auto range = info.get(ACAMERA_CONTROL_ZOOM_RATIO_RANGE);
    const float guest = s.guest_zoom;
    s.zoom = s.source->zoom;
    float max_zoom = 1.0f;
    if (range.count >= 2) {
        max_zoom = max_guest_zoom(s.source->zoom, range.data.f[1]);
        if (guest > 0) s.zoom = zoom_ratio(s.source->zoom, guest, range.data.f[0], range.data.f[1]);
    }

    ACameraDevice_StateCallbacks callbacks{};
    callbacks.context = &s;
    callbacks.onDisconnected = on_disconnected;
    callbacks.onError = on_error;
    const camera_status_t status =
            ACameraManager_openCamera(manager, s.source->id.c_str(), &callbacks, &s.device);
    if (status != ACAMERA_OK) {
        ALOGW("cannot open camera %s: %d", s.source->id.c_str(), status);
        s.device = nullptr;
        const bool busy = status == ACAMERA_ERROR_CAMERA_IN_USE ||
                          status == ACAMERA_ERROR_MAX_CAMERA_IN_USE;
        return s.tele >= 0 ? without_tele(s, !busy) : false;
    }

    const bool first = s.sent_preview.empty();
    Size still = first ? s.source->still : s.sent_still;
    Size preview = first ? preview_size(s.source->sizes) : s.sent_preview;
    if (preview.empty()) preview = still;
    if (s.tele >= 0) {
        // Its own largest still of that shape, scaled up (on_image); without one, a preview's.
        const Size own = same_shape(s.source->sizes, still, preview);
        still = own.empty() ? preview : own;
    }
    bool with_still = !(still == preview);
    bool ok = configure(s, preview, still, with_still);
    if (!ok && first) {
        const Size smaller = select_size(s.source->sizes, 1920, 1080);
        if (!smaller.empty() && !(smaller == preview)) {
            preview = smaller;
            with_still = !(still == preview);
            ok = configure(s, preview, still, with_still);
        }
    }
    // Preview alone, unless the guest has been told of a larger still stream that this camera
    // should have. A telephoto one's stills are scaled anyway (on_image).
    if (!ok && with_still && (first || s.tele >= 0)) {
        with_still = false;
        still = preview;
        ok = configure(s, preview, still, false);
    }
    if (!ok && s.tele >= 0) return without_tele(s, true);
    if (!ok) {
        ALOGW("cannot configure camera %s", s.source->id.c_str());
        // As it would fail again; with a telephoto lens about, the HAL may only be restarting.
        s.dead = first || s.teles.empty();
        return false;
    }

    if (first) {
        const bool swap = s.rotation == 90 || s.rotation == 270;
        const uint32_t sizes[] = {
                static_cast<uint32_t>(swap ? preview.height : preview.width),
                static_cast<uint32_t>(swap ? preview.width : preview.height),
                static_cast<uint32_t>(swap ? still.height : still.width),
                static_cast<uint32_t>(swap ? still.width : still.height)};
        std::lock_guard<std::mutex> lock(s.write);
        // No frame is sent before this: on_image waits for sent_preview.
        if (!write_full(s.fd, sizes, sizeof(sizes))) s.dead = true;
        s.camera_id = s.source->id;
        s.sent_still = still;
        s.sent_preview = preview;
    }
    if (first) {
        // Before the zoom connection reads the largest factor, which the telephoto lenses raise.
        if (s.lens == kBack) s.teles = find_teles(manager, *s.source, preview);
        for (const Tele& t : s.teles) max_zoom = std::max(max_zoom, t.max);
        s.max_zoom = max_zoom;
    }
    ALOGI("camera %s preview %dx%d still %dx%d rotation %d/%d zoom %g", s.source->id.c_str(),
          preview.width, preview.height, still.width, still.height, s.mount, s.rotation, s.zoom);
    repeat(s, s.point != 0);
    return !s.lost;
}

// One command from the guest. False when the connection is over.
bool command(Stream& s) {
    uint8_t c;
    if (!read_full(s.fd, &c, 1)) return false;
    if (c == kShutter) {
        s.shots++;
        return true;
    }
    if (c >= 128) {
        uint8_t size[4];
        if (!read_full(s.fd, size, sizeof(size))) return false;
        const int w = size[0] << 8 | size[1], h = size[2] << 8 | size[3];
        if (w == 0 || h == 0) return true;
        s.point = c;
        s.crop_w = w;
        s.crop_h = h;
        if (s.session != nullptr) repeat(s, true);
    } else if (c >= 64 || c == kClearPoint) {
        if (c == kClearPoint) s.point = 0;
        else s.bias = c;
        if (s.session == nullptr) return true;
        if (c == kClearPoint && s.scanning) release_focus(s);
        else repeat(s, false);
    } else {
        return false;
    }
    return true;
}

// Fires the waiting shutters once the focus stands still, or after 350 ms of waiting for it.
void fire(Stream& s) {
    if (s.shots == 0 || s.session == nullptr) return;
    if (s.still.reader == nullptr) {
        s.preview_shots += s.shots;
        s.shots = 0;
        return;
    }
    const uint8_t af = s.af_state;
    const auto focus = s.source->info->get(ACAMERA_LENS_INFO_MINIMUM_FOCUS_DISTANCE);
    if (focus.count && focus.data.f[0] > 0 &&
        (af == ACAMERA_CONTROL_AF_STATE_PASSIVE_SCAN || af == ACAMERA_CONTROL_AF_STATE_ACTIVE_SCAN)) {
        if (s.shots_deadline == 0) s.shots_deadline = now_ms() + 350;
        if (now_ms() < s.shots_deadline) return;
    }
    s.shots_deadline = 0;
    for (; s.shots > 0; s.shots--) {
        s.stills++;  // before the picture can come
        if (!submit(s, false, true)) {
            s.lost = true;
            return;
        }
    }
}

// igsi-display says when iOS has its screen off (display/host.cpp).
bool screen_off() {
    char value[PROP_VALUE_MAX];
    return __system_property_get("igsi.screen", value) > 0 && !strcmp(value, "0");
}

void on_available(void* context, const char*) {
    static_cast<Stream*>(context)->available = true;
}
void on_unavailable(void*, const char*) {}

void end_zoom_peers() {  // g_lock held
    for (int fd : g_zoom_peers) shutdown(fd, SHUT_RDWR);
}

void serve_stream(int fd, int lens) {
    Stream s(fd, lens);
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (g_current != nullptr) g_current->cut();
        g_current = &s;
        end_zoom_peers();
    }
    {
        std::lock_guard<std::mutex> camera(g_camera);
        ACameraManager* manager = ACameraManager_create();
        ACameraManager_AvailabilityCallbacks availability{&s, on_available, on_unavailable};
        ACameraManager_registerAvailabilityCallback(manager, &availability);
        int64_t retry_at = 0;
        bool paused = true;  // no camera yet, or given back while iOS's screen is off
        while (!s.dead) {
            if (screen_off()) {
                // The guest stays connected, as for a lost camera.
                if (!paused) s.release();
                paused = true;
            } else if (paused) {
                paused = false;
                retry_at = 0;
                s.retries = 0;
                s.errors = 0;
                s.wakes = 0;
                if (!open_camera(manager, s)) s.lost = true;
                continue;
            }
            pollfd p[2] = {{fd, POLLIN, 0}, {s.torch_fd, POLLIN, 0}};
            if (poll(p, 2, 30) > 0) {
                if (p[0].revents && !command(s)) break;
                if (p[1].revents && s.torch_fd >= 0) torch_command(s);
            }
            if (paused) continue;
            if (s.lost) {
                // A telephoto camera with an error, or without a single picture: the main one
                // from here on.
                if (s.tele >= 0 && (s.errors > 0 || !s.framed)) without_tele(s, s.errors > 0);
                // The guest stays: iOS does not reconnect a cut stream.
                s.release();
                if (retry_at == 0) {
                    s.available = false;
                    retry_at = s.retries < kLimit ? now_ms() + (500 << s.retries++) : INT64_MAX;
                }
                const bool due = now_ms() >= retry_at;
                if (s.errors < kLimit && (due || (s.available && s.wakes < kLimit))) {
                    // Our own release makes it available too: bounded until a frame comes, and
                    // not one of the timed retries.
                    if (!due) {
                        s.wakes++;
                        if (s.retries > 0) s.retries--;
                    }
                    retry_at = 0;
                    if (!open_camera(manager, s)) s.lost = true;
                }
                continue;
            }
            // The zoom has reached a telephoto lens, or left it.
            if (s.wanted_tele() != s.tele && !s.still_due()) {
                if (!open_camera(manager, s)) s.lost = true;
                continue;
            }
            if (s.scanning && now_ms() >= s.scan_end) release_focus(s);
            const float guest = s.guest_zoom;
            const auto range = s.source->info->get(ACAMERA_CONTROL_ZOOM_RATIO_RANGE);
            if (guest > 0 && range.count >= 2) {
                const float zoom = zoom_ratio(s.source->zoom, guest, range.data.f[0], range.data.f[1]);
                if (fabsf(zoom - s.zoom) >= 0.005f) {
                    s.zoom = zoom;
                    repeat(s, false);
                }
            }
            fire(s);
        }
        s.cut();  // frees a reader blocked on the socket
        ACameraManager_unregisterAvailabilityCallback(manager, &availability);
        s.release();
        ACameraManager_delete(manager);
    }
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_current == &s) {
        g_current = nullptr;
        end_zoom_peers();
    }
    ALOGI("stream ended: %d frames into surfaces only (%d surfaces written), %d with their bytes",
          s.surface_frames, s.surfaces_written, s.byte_frames);
}

// The second connection of the current stream's guest (surfaces.h). True: the stream owns it.
bool attach_surfaces(int fd) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_current == nullptr || g_current->channel >= 0) return false;
    // A guest that stops answering must not hold the stream's frames for good.
    timeval timeout{2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    const uint8_t hello = 1;
    if (!write_full(fd, &hello, 1)) return false;
    g_current->channel = fd;
    return true;
}

// Host to guest: the back camera's largest zoom (float32 LE). Guest to host: [1, factor].
void serve_zoom(int fd) {
    float max = 1.0f;
    bool rear = false;
    // The guest may come before the stream has opened its camera.
    for (int i = 0; i < 60; i++) {
        {
            std::lock_guard<std::mutex> lock(g_lock);
            if (g_current == nullptr || g_current->lens == kFront) break;
            if (g_current->max_zoom > 0) {
                max = g_current->max_zoom;
                rear = true;
                g_zoom_peers.insert(fd);
                break;
            }
        }
        usleep(50000);
    }
    // Without a rear stream there is no zoom to offer: closing has the guest ask again.
    if (write_full(fd, &max, sizeof(max)) && rear) {
        timeval forever{};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &forever, sizeof(forever));
        uint8_t message[5];
        while (read_full(fd, message, sizeof(message)) && message[0] == 1) {
            float zoom;
            memcpy(&zoom, message + 1, sizeof(zoom));
            std::lock_guard<std::mutex> lock(g_lock);
            if (!g_zoom_peers.count(fd) || g_current == nullptr) break;
            if (isfinite(zoom) && zoom > 0) g_current->guest_zoom = zoom;
        }
    }
    std::lock_guard<std::mutex> lock(g_lock);
    g_zoom_peers.erase(fd);
}

void serve(int fd) {
    ucred peer{};
    socklen_t length = sizeof(peer);
    timeval timeout{5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    uint8_t mode = 0;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &length) == 0 && peer.uid == getuid() &&
        read_full(fd, &mode, 1)) {
        if (mode == kSurfaces) {
            if (attach_surfaces(fd)) return;
        } else if (mode == kAvc || mode == kHevc) {
            serve_encoder(fd, mode == kHevc);
        } else if (mode == kZoom) {
            serve_zoom(fd);
        } else if (mode == kBack || mode == kWide || mode == kFront) {
            timeval forever{};
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &forever, sizeof(forever));
            serve_stream(fd, mode);
        }
    }
    close(fd);
}

}  // namespace

int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    start_binder();
    if (argc == 3 && !strcmp(argv[1], "--capabilities")) return write_capabilities(argv[2]);
    if (argc != 2) {
        fprintf(stderr, "usage: %s SOCKET | --capabilities FILE\n", argv[0]);
        return 2;
    }

    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (strlen(argv[1]) >= sizeof(address.sun_path)) return 2;
    strcpy(address.sun_path, argv[1]);
    unlink(argv[1]);
    const int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) ||
        chmod(argv[1], 0600) || listen(listener, 8)) {
        ALOGE("%s: %s", argv[1], strerror(errno));
        return 1;
    }
    for (;;) {
        const int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd >= 0) std::thread(serve, fd).detach();
    }
}
