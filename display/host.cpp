// SPDX-License-Identifier: GPL-3.0-or-later
//
// igsi-display: iOS on the device's own screen, with no Android framework. It does what
// iDroid's app does for the panel: the GPU's frames come over the display link (link.c), the
// rest of the pictures and the panel's power over the panel link (kernel/hostlink.h), and
// touches and the phone's buttons, read from evdev, go back over it. The system that runs
// (persist.igsi.system, recovery/ui/systems.h) says what they mean: a TV takes remote keys,
// a watch's crown is turned by the volume keys, or by the crown or bezel the device has.
//
// The sensors iOS asks for go the same way (sensors/), as do external keyboards, mice,
// trackpads, touchscreens, pens and controllers, and a Mac's cursor comes back (input/).
// An external screen mirrors the phone's, and takes its sound (extdisplay/).
//
//   igsi-display [--socket PATH] [--z N]
//   igsi-display --print-mode      the iOS display mode for this screen
//   igsi-display --print-refresh   the panel's refresh rate
//   igsi-display --print-mac-panel a Mac's panel for this screen, WIDTHxHEIGHT@PPI

#define LOG_TAG "igsi-display"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/system_properties.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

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

#include "aod.h"
#include "backlight.h"
#include "cursor.h"
#include "extdisplay.h"
#include "external.h"
#include "fit.h"
#include "layout.h"
#include "link.h"
#include "sensors.h"

using namespace android;
using Transaction = SurfaceComposerClient::Transaction;

namespace {

// Below iDroid Recovery's layer (0x40000001), above the boot animation's.
constexpr int32_t kLayerZ = 0x40000000;
constexpr char kSocket[] = "/data/igsi/tmp/panel.sock";  // ikernel --panel-socket
constexpr uid_t kKernelUid = 2900;                          // ikernel's user (init.igsi.rc)

constexpr uint32_t magic(const char (&s)[5]) {
    return uint32_t(s[0]) | uint32_t(s[1]) << 8 | uint32_t(s[2]) << 16 | uint32_t(s[3]) << 24;
}
constexpr uint32_t kFrame = magic("IDFB"), kPower = magic("IDPW"), kTouch = magic("IDTC"),
                   kTime = magic("IDTM"), kKey = magic("IDKY"), kNoPictures = magic("IDNP"),
                   kSensorRate = magic("IDSR"), kWheel = magic("IDCR"),
                   kCursorOptIn = magic("IDCU"), kCursorImage = magic("IDCB"),
                   kCursorPos = magic("IDCP"), kLeds = magic("IDKL"), kMotors = magic("IDGV");
// A client record: 20 bytes, all but the time's of five words.
struct Record {
    uint32_t magic, a, b, c, d;
};
static_assert(sizeof(Record) == 20);

// The system that runs; "" is the iPhone's iOS. Read once: igsi-display starts after Recovery,
// where it is chosen.
char gSystem[PROP_VALUE_MAX];
bool is(const char* system) {
    return !strcmp(gSystem, system);
}

// ---- the screen ----

sp<SurfaceComposerClient> gClient;
sp<IBinder> gDisplay;
sp<SurfaceControl> gRoot;    // black, the whole screen; hidden until there is a picture
sp<SurfaceControl> gPanel;   // the panel link's pictures (z 0, under the GPU's layer)
sp<Surface> gRootSurface, gPanelSurface;
int gWidth, gHeight;
std::atomic<uint64_t> gPictureSize{0};  // width << 32 | height of iOS's picture; 0: none yet
std::atomic<bool> gShown{false};

void onPicture(uint32_t width, uint32_t height) {
    const uint64_t size = uint64_t(width) << 32 | height;
    if (gPictureSize.exchange(size) != size) {
        ARect r;
        igsi_fit(width, height, gWidth, gHeight, &r);
        // An iPad's on a landscape tablet is not on its side to who holds it: shown as it is there.
        igsi::extdisplay::picture(Rect(r.left, r.top, r.right, r.bottom),
                                  igsi_rotated(width, height, gWidth, gHeight));
    }
    if (gShown.exchange(true)) return;
    Transaction().show(gRoot).apply();
    // Something else draws now: ends the running boot animation, for this boot only.
    __system_property_set("service.bootanim.exit", "1");
    __system_property_set("igsi.boot.ok", "ios");  // init may count the boot (igsi-watch)
    ALOGI("iOS is on the screen, %ux%u", width, height);
}

std::mutex gPowerLock;
bool gPowered = true, gLowPower = false;  // guarded by gPowerLock, as the next four
int gMode = igsi::kPanelOn;               // what SurfaceFlinger was last told
igsi::PanelState gState = igsi::kStateOn;
igsi::PanelSupport gSupport;              // set once, before any thread
int64_t gActivityMs = 0;                  // when what the panel shows last changed
unsigned gRests = 0;                      // times it was left to keep the picture
std::condition_variable gPanelChanged;
float gBacklight = -1;  // the lights HAL's level; negative: the composer has the brightness

int64_t monotonicMs() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

// As Android's draw wake lock: held from when a sleeping panel is to draw again until it rests,
// so that the CPU does not go before igsi-sleep has seen it. It ends by itself.
void drawLock(bool hold) {
    const char* line = hold ? "igsi-aod 3000000000" : "igsi-aod";
    const int fd = open(hold ? "/sys/power/wake_lock" : "/sys/power/wake_unlock",
                        O_WRONLY | O_CLOEXEC);
    if (fd < 0) return;
    // Letting go of a lock that has ended already is refused: nothing to tell.
    if (write(fd, line, strlen(line)) < 0 && hold) ALOGW("wake lock: %s", strerror(errno));
    close(fd);
}

// Puts the panel into the state that is due (aod.h) and tells igsi-sleep, which may let the CPU
// suspend under an Always-On display once the panel keeps the picture. gPowerLock held.
void applyPanel() {
    const igsi::PanelState state = igsi::panelState(gSupport, gPowered, gLowPower,
                                                    monotonicMs() - gActivityMs);
    if (state == gState) return;
    const int mode = igsi::panelMode(gSupport, state);
    // Said before the panel draws again, and after it has stopped.
    const bool drawing = state == igsi::kStateDrawing && gSupport.suspend;
    const bool rest = state == igsi::kStateResting;
    if (drawing) drawLock(true);
    if (!rest) __system_property_set("igsi.aod", drawing ? "1" : "0");
    if (mode != gMode) SurfaceComposerClient::setDisplayPowerMode(gDisplay, mode);
    gMode = mode;
    gState = state;
    if (rest) {
        char value[16];
        snprintf(value, sizeof value, "r%u", ++gRests);
        __system_property_set("igsi.aod", value);
        drawLock(false);
    }
}

// Something new is on its way to the panel.
void panelActivity() {
    std::lock_guard<std::mutex> hold(gPowerLock);
    if (!gLowPower || !gSupport.suspend) return;
    gActivityMs = monotonicMs();
    applyPanel();
    gPanelChanged.notify_one();
}

// Leaves the panel to itself once an Always-On picture has stood still. Only where it can.
void restPanel() {
    std::unique_lock<std::mutex> hold(gPowerLock);
    for (;;) {
        if (gState != igsi::kStateDrawing) {
            gPanelChanged.wait(hold);
            continue;
        }
        const int64_t left = gActivityMs + igsi::kPanelQuietMs - monotonicMs();
        if (left > 0) gPanelChanged.wait_for(hold, std::chrono::milliseconds(left));
        else applyPanel();
    }
}

// iOS's brightness slider (0..1) on the backlight, linear and never below the floor the app
// keeps (WindowBrightness.java). Panel link thread only.
void setBrightness(float slider) {
    static float level = -1;
    const float wanted = std::clamp(slider, 0.04f, 1.f);
    if (wanted == level) return;
    level = wanted;
    panelActivity();
    static bool composer = false;  // it may only know once the panel has been on
    if (!composer) composer = SurfaceComposerClient::getDisplayBrightnessSupport(gDisplay);
    if (!composer) {
        std::lock_guard<std::mutex> hold(gPowerLock);
        gBacklight = level;
        if (!gPowered || igsi::setBacklight(level, true)) return;
        gBacklight = -1;  // no lights HAL either: SurfaceFlinger says what is wrong
    } else {
        std::lock_guard<std::mutex> hold(gPowerLock);
        gBacklight = -1;
    }
    gui::DisplayBrightness b;
    b.sdrWhitePoint = b.displayBrightness = level;
    const status_t status = SurfaceComposerClient::setDisplayBrightness(gDisplay, b);
    if (status != NO_ERROR) ALOGW("brightness %.2f: error %d", level, status);
}

void setPanelPower(bool on) {
    std::lock_guard<std::mutex> hold(gPowerLock);
    if (on == gPowered) return;
    gPowered = on;
    gActivityMs = monotonicMs();
    igsi_link_set_powered(on);
    __system_property_set("igsi.screen", on ? "1" : "0");  // igsi-location
    if (!on && gBacklight >= 0) igsi::setBacklight(gBacklight, false);
    applyPanel();
    if (on && gBacklight >= 0) igsi::setBacklight(gBacklight, true);
    gPanelChanged.notify_one();
    igsi::extdisplay::screen(on);  // last: the phone's own does not wait for it
    ALOGI("panel %s", on ? "on" : "off");
}

// The panel's low-power mode, for iOS's Always-On display. The panel stays on.
void setLowPower(bool low) {
    std::lock_guard<std::mutex> hold(gPowerLock);
    if (low == gLowPower) return;
    gLowPower = low;
    gActivityMs = monotonicMs();
    applyPanel();
    gPanelChanged.notify_one();
    // Without suspend the sensors run on as they did.
    igsi::sensors::alwaysOn(low && gSupport.suspend);
    ALOGI("Always-On display %s", low ? "on" : "off");
}

// iOS's interface orientation, as igsi-ambient writes it; 0 where it has not.
int readOrientation(const char* path) {
    char c = '0';
    const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return 0;
    if (read(fd, &c, 1) != 1) c = '0';
    close(fd);
    return c >= '1' && c <= '4' ? c - '0' : 0;
}

// What igsi-ambient (ambient/guest) says of iOS, in files. It keeps one there while iOS shows
// its Always-On display: as on an iPhone, the panel goes into its low-power mode under it.
// Another holds the interface's orientation, which an external screen is turned by.
void watchGuest() {
    constexpr char kDir[] = "/data/igsi/root/private/var/idroid";
    constexpr char kFile[] = "/data/igsi/root/private/var/idroid/always-on";
    constexpr char kOrientation[] = "/data/igsi/root/private/var/idroid/orientation";
    for (;; sleep(5)) {
        const int fd = inotify_init1(IN_CLOEXEC);
        // iOS makes the directory in its first boot.
        if (fd >= 0 && inotify_add_watch(fd, kDir, IN_CREATE | IN_DELETE | IN_MOVE |
                                                           IN_DELETE_SELF | IN_MOVE_SELF) >= 0) {
            alignas(inotify_event) char events[4096];
            do {
                setLowPower(access(kFile, F_OK) == 0);
                igsi::extdisplay::orientation(readOrientation(kOrientation));
            } while (access(kDir, F_OK) == 0 && read(fd, events, sizeof events) > 0);
        }
        if (fd >= 0) close(fd);
        setLowPower(false);
    }
}

// Whether the screen is a circle. Nothing below the framework says so on every device: on the
// image for watches a square one is taken for it. persist.igsi.round (0, 1) says otherwise.
bool roundScreen() {
    char value[PROP_VALUE_MAX] = "";
    if (__system_property_get("persist.igsi.round", value) > 0) return !strcmp(value, "1");
    __system_property_get("ro.igsi.system.default", value);
    return !strcmp(value, "watch") && gWidth == gHeight;
}

bool openScreen(int32_t z) {
    ProcessState::self()->startThreadPool();
    sp<IBinder> flinger =
            defaultServiceManager()->waitForService(String16("SurfaceFlingerAIDL"));
    // Its layers die with it: end, and init starts this again.
    struct Death : IBinder::DeathRecipient {
        void binderDied(const wp<IBinder>&) override { _exit(1); }
    };
    static sp<Death> death = sp<Death>::make();
    if (flinger != nullptr) flinger->linkToDeath(death);

    std::vector<PhysicalDisplayId> ids;
    for (int i = 0; i < 100 && (ids = SurfaceComposerClient::getPhysicalDisplayIds()).empty(); i++) {
        usleep(100000);
    }
    if (ids.empty()) return false;
    gDisplay = SurfaceComposerClient::getPhysicalDisplayToken(ids.front());
    ui::DisplayMode mode;
    if (gDisplay == nullptr ||
        SurfaceComposerClient::getActiveDisplayMode(gDisplay, &mode) != NO_ERROR) {
        return false;
    }
    gWidth = mode.resolution.getWidth();
    gHeight = mode.resolution.getHeight();
    igsi_link_set_round(roundScreen());

    gClient = sp<SurfaceComposerClient>::make();
    gRoot = gClient->createSurface(String8("iDroid"), gWidth, gHeight, PIXEL_FORMAT_RGBA_8888,
                                   ISurfaceComposerClient::eOpaque |
                                           ISurfaceComposerClient::eHidden);
    if (gRoot == nullptr || !gRoot->isValid()) return false;
    Transaction t;
    t.setDisplayLayerStack(gDisplay, ui::DEFAULT_LAYER_STACK);
    t.setLayerStack(gRoot, ui::DEFAULT_LAYER_STACK).setLayer(gRoot, z);
    t.apply(true);
    gRootSurface = gRoot->getSurface();
    ANativeWindow* window = gRootSurface.get();
    ANativeWindow_setBuffersGeometry(window, gWidth, gHeight, WINDOW_FORMAT_RGBA_8888);
    ANativeWindow_Buffer b;
    if (ANativeWindow_lock(window, &b, nullptr) != 0) return false;
    for (int y = 0; y < b.height; y++) {
        uint32_t* row = static_cast<uint32_t*>(b.bits) + static_cast<size_t>(y) * b.stride;
        std::fill(row, row + b.width, 0xff000000u);
    }
    ANativeWindow_unlockAndPost(window);

    ASurfaceControl* parent = ASurfaceControl_createFromWindow(window, "iDroid GPU host");
    if (!parent) return false;
    Transaction().show(reinterpret_cast<SurfaceControl*>(parent)).setLayer(
            reinterpret_cast<SurfaceControl*>(parent), 1).apply();
    const float rate = mode.peakRefreshRate;
    const int64_t period = rate > 0 ? static_cast<int64_t>(1e9 / rate) : 0;
    ALOGI("screen %dx%d at %.1f Hz", gWidth, gHeight, rate);
    igsi_link_set_on_activity(panelActivity);
    return igsi_link_start(parent, gWidth, gHeight, period, onPicture) == 0;
}

// A picture of the panel link's: RGBA, on a layer of its own size scaled to the screen.
void showPicture(const uint8_t* pixels, uint32_t width, uint32_t height) {
    const uint32_t pictureWidth = width, pictureHeight = height;
    if (const int turns = igsi_turns(width, height, gWidth, gHeight)) {
        // Turned here, by the CPU: these are few (the boot's, and what draws with no GPU).
        static std::vector<uint32_t> turned;
        turned.resize(size_t(width) * height);
        const uint32_t* from = reinterpret_cast<const uint32_t*>(pixels);
        for (uint32_t y = 0; y < height; y++) {
            for (uint32_t x = 0; x < width; x++) {
                const size_t to = turns == 1 ? size_t(x) * height + (height - 1 - y)
                                             : size_t(width - 1 - x) * height + y;
                turned[to] = from[size_t(y) * width + x];
            }
        }
        pixels = reinterpret_cast<const uint8_t*>(turned.data());
        std::swap(width, height);
    }
    static uint32_t layerWidth, layerHeight;
    if (width != layerWidth || height != layerHeight) {
        if (gPanel != nullptr) Transaction().reparent(gPanel, nullptr).apply();
        gPanelSurface.clear();
        gPanel = gClient->createSurface(String8("iDroid panel link"), width, height,
                                        PIXEL_FORMAT_RGBA_8888, ISurfaceComposerClient::eOpaque,
                                        gRoot->getHandle());
        if (gPanel == nullptr || !gPanel->isValid()) {
            gPanel.clear();
            layerWidth = layerHeight = 0;
            return;
        }
        ARect r;
        igsi_fit(pictureWidth, pictureHeight, gWidth, gHeight, &r);
        Transaction()
                .setLayer(gPanel, 0)
                .setPosition(gPanel, r.left, r.top)
                .setMatrix(gPanel, float(r.right - r.left) / width, 0, 0,
                           float(r.bottom - r.top) / height)
                .show(gPanel)
                .apply();
        gPanelSurface = gPanel->getSurface();
        ANativeWindow_setBuffersGeometry(gPanelSurface.get(), width, height,
                                         WINDOW_FORMAT_RGBA_8888);
        layerWidth = width, layerHeight = height;
    }
    panelActivity();
    ANativeWindow_Buffer b;
    if (ANativeWindow_lock(gPanelSurface.get(), &b, nullptr) != 0) return;
    const size_t row = std::min<uint32_t>(width, b.width) * 4u;
    for (uint32_t y = 0; y < height && y < uint32_t(b.height); y++) {
        memcpy(static_cast<uint8_t*>(b.bits) + size_t(y) * b.stride * 4,
               pixels + size_t(y) * width * 4, row);
    }
    ANativeWindow_unlockAndPost(gPanelSurface.get());
    onPicture(pictureWidth, pictureHeight);
}

// ---- the panel link ----

std::mutex gLinkLock;
int gLink = -1;              // guarded by gLinkLock, as the next
uint32_t gConnection = 0;    // counts the connections: a finger is lifted only where it went down

// Returns the connection the records went to, 0 if none. With `only`, to that one alone.
uint32_t sendRecords(const Record* r, size_t count, uint32_t only = 0) {
    std::lock_guard<std::mutex> hold(gLinkLock);
    if (gLink < 0 || (only && only != gConnection)) return 0;
    const size_t size = count * sizeof *r;
    if (send(gLink, r, size, MSG_NOSIGNAL) != ssize_t(size)) {
        shutdown(gLink, SHUT_RDWR);
        return 0;
    }
    return gConnection;
}

// The sensors' and the external devices' records (sensors/, input/), lengths of their own.
void sendVariable(const void* records, size_t size) {
    std::lock_guard<std::mutex> hold(gLinkLock);
    if (gLink >= 0 && send(gLink, records, size, MSG_NOSIGNAL) != ssize_t(size)) {
        shutdown(gLink, SHUT_RDWR);
    }
}

bool receive(int fd, void* to, size_t size) {
    uint8_t* p = static_cast<uint8_t*>(to);
    while (size) {
        ssize_t n = recv(fd, p, size, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= n;
    }
    return true;
}

// ikernel serves only its own user, and judges by who connects: this thread is that user for
// the connect. The bare system call changes one thread's credentials, not the process's.
int connectLink(const char* path) {
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    if (strlcpy(a.sun_path, path, sizeof a.sun_path) >= sizeof a.sun_path) return -1;
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    const uid_t self = geteuid();
    if (syscall(SYS_setresuid, -1, kKernelUid, -1) != 0) ALOGE("setresuid: %s", strerror(errno));
    const bool ok = connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0;
    if (syscall(SYS_setresuid, -1, self, -1) != 0) _exit(1);  // init starts this again
    ucred peer{};
    socklen_t len = sizeof peer;
    if (ok && getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) == 0 && peer.uid == kKernelUid)
        return fd;
    close(fd);
    return -1;
}

void panelLink(const char* path) {
    std::vector<uint8_t> pixels;
    igsi::input::Cursor cursor;
    cursor.start(gClient, gRoot, gWidth, gHeight);
    for (;;) {
        // The guest serves it once its display is up.
        const int fd = connectLink(path);
        if (fd < 0) {
            usleep(500000);
            continue;
        }
        timeval timeout{1, 0};  // input is not to wait on a stuck link
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
        {
            std::lock_guard<std::mutex> hold(gLinkLock);
            gLink = fd;
            if (!++gConnection) ++gConnection;
        }
        ALOGI("panel link connected");
        // The GPU's host shows its own pictures (display link): do not copy them here too.
        const Record none{kNoPictures, 1, 0, 0, 0};
        sendRecords(&none, 1);
        if (is("mac")) {
            const Record cursors{kCursorOptIn, 1, 0, 0, 0};
            sendRecords(&cursors, 1);
        }
        igsi::input::connected();
        uint32_t h[4];
        while (receive(fd, h, sizeof h)) {
            if (h[0] == kPower) {
                setPanelPower(h[1] != 0);
                igsi::sensors::screen(h[1] != 0);
                if (h[1] && h[3]) setBrightness((h[3] - 1) / 65536.f);
            } else if (h[0] == kFrame) {
                if (!h[1] || !h[2] || h[1] > 8192 || h[2] > 8192) break;
                pixels.resize(size_t(h[1]) * h[2] * 4);
                if (!receive(fd, pixels.data(), pixels.size())) break;
                showPicture(pixels.data(), h[1], h[2]);
            } else if (h[0] == kSensorRate) {
                igsi::sensors::rate(h[1], h[2]);
            } else if (h[0] == kCursorImage) {
                if (!h[1] || !h[2] || h[1] > 1024 || h[2] > 1024) break;
                pixels.resize(size_t(h[1]) * h[2] * 4);
                if (!receive(fd, pixels.data(), pixels.size())) break;
                cursor.image(pixels.data(), h[1], h[2]);
            } else if (h[0] == kCursorPos) {
                cursor.position(h[1], h[2], h[3]);
            } else if (h[0] == kLeds || h[0] == kMotors) {
                igsi::input::feedback(h);
            }
            // Anything else is a header for a peripheral this does not have. Colour
            // matrices have payloads, but are only sent on request.
        }
        ALOGI("panel link closed");
        {
            std::lock_guard<std::mutex> hold(gLinkLock);
            gLink = -1;
            close(fd);
        }
        setLowPower(false);
        setPanelPower(true);  // never left dark with nobody to say otherwise
        igsi::sensors::closed();
        igsi::input::closed();
        cursor.hide();
        usleep(500000);
    }
}

// ---- input ----

constexpr int kSlots = 10;
struct Finger {
    bool down = false, changed = false;
    int x = 0, y = 0;
    uint32_t sent = 0;  // the connection its touch-down went to
    bool waking = false;  // it went down on the Always-On display: iOS does not get it
    float px = 0, py = 0;
    // For a TV's remote and a watch's crown: where and when it went down, on the screen.
    bool held = false;
    float sx = 0, sy = 0;
    uint64_t since = 0;
};
struct Device {
    int fd = -1;
    bool touch = false, slots = false;
    input_absinfo x{}, y{};
    int slot = 0;
    Finger fingers[kSlots];
};
struct Button {
    int code;
    uint32_t page, usage;  // HID
    uint32_t held;   // bit per device: some phones report a key on two
};
// The assistant's key is the Action button: a key of the telephony page, beside the ring switch's
// 0x2E. iOS has the button once MobileGestalt says so.
Button gButtons[] = {{KEY_POWER, 0x0C, 0x30, 0},
                     {KEY_VOLUMEUP, 0x0C, 0xE9, 0},
                     {KEY_VOLUMEDOWN, 0x0C, 0xEA, 0},
                     {KEY_ASSISTANT, 0x0B, 0x2D, 0}};

bool bit(const uint8_t* bits, int n) {
    return bits[n / 8] & (1 << (n % 8));
}

std::vector<Device> openInput() {
    std::vector<Device> devices;
    DIR* dir = opendir("/dev/input");
    if (!dir) return devices;
    for (dirent* e; (e = readdir(dir)) && devices.size() < 32;) {
        if (strncmp(e->d_name, "event", 5) != 0) continue;
        char path[280];
        snprintf(path, sizeof path, "/dev/input/%s", e->d_name);
        Device d;
        d.fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (d.fd < 0) continue;
        if (igsi::input::claims(d.fd, gSystem)) {  // input/'s, with hotplug
            close(d.fd);
            continue;
        }
        const int clock = CLOCK_MONOTONIC;  // the clock 'IDTM' is in
        ioctl(d.fd, EVIOCSCLOCKID, &clock);
        uint8_t abs[(ABS_MAX + 8) / 8] = {}, props[(INPUT_PROP_MAX + 8) / 8] = {};
        ioctl(d.fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
        ioctl(d.fd, EVIOCGPROP(sizeof props), props);
        if (bit(props, INPUT_PROP_DIRECT) && bit(abs, ABS_MT_POSITION_X) &&
            ioctl(d.fd, EVIOCGABS(ABS_MT_POSITION_X), &d.x) == 0 &&
            ioctl(d.fd, EVIOCGABS(ABS_MT_POSITION_Y), &d.y) == 0 && d.x.maximum > d.x.minimum &&
            d.y.maximum > d.y.minimum) {
            d.touch = true;
            d.slots = bit(abs, ABS_MT_SLOT);
        }
        devices.push_back(d);
    }
    closedir(dir);
    return devices;
}

// ---- keys made of touches and buttons ----

// A key's press and release: a HID usage page and usage.
void tapKey(uint32_t page, uint32_t usage) {
    const Record r[2] = {{kKey, page, usage, 1, 0}, {kKey, page, usage, 0, 0}};
    sendRecords(r, 2);
}

// iDroid's TvRemote: a TV has no digitizer, its focus moves by keys. A swipe is an arrow, a
// tap selects, a finger held is the TV button.
void tvTouch(Finger& f, float sx, float sy, uint64_t nanos) {
    if (f.down) {
        if (!f.held) f.held = true, f.sx = sx, f.sy = sy, f.since = nanos;
        f.px = sx, f.py = sy;
        return;
    }
    if (!f.held) return;
    f.held = false;
    const float dx = f.px - f.sx, dy = f.py - f.sy;
    if (std::max(fabsf(dx), fabsf(dy)) <= gWidth / 30) {
        if (nanos - f.since >= 500000000) tapKey(0x0C, 0x60);  // TV (Home)
        else tapKey(0x07, 0x28);                               // Select
    } else if (fabsf(dx) > fabsf(dy)) {
        tapKey(0x07, dx > 0 ? 0x4F : 0x50);
    } else {
        tapKey(0x07, dy > 0 ? 0x51 : 0x52);
    }
}

// A Mac's login window wants a password typed, and there is no keyboard: Volume Up held for
// two seconds types the one iDroid's install sets ("darwin", tools/fwprep/macos.go), and Return.
// As the app types on a Mac: 'IDKK' would need its slot announced ('IDKB') by this link.
void typePassword() {
    // HID keyboard usages of d, a, r, w, i, n, Return.
    for (uint32_t usage : {0x07, 0x04, 0x15, 0x1A, 0x0C, 0x11, 0x28}) {
        tapKey(0x07, usage);
        usleep(30000);
    }
}

std::atomic<uint32_t> gVolumeUp{0};  // counts its changes; odd while down

void macVolumeUp(bool down) {
    const uint32_t now = ++gVolumeUp;
    if (!down) return;
    std::thread([now] {
        sleep(2);
        if (gVolumeUp == now) typePassword();
    }).detach();
}

bool lowPower() {
    std::lock_guard<std::mutex> hold(gPowerLock);
    return gLowPower;
}

// Presses the side button if iOS shows its Always-On display; true if it does.
bool wake(uint64_t nanos) {
    if (!lowPower()) return false;
    static std::atomic<uint64_t> pressed{0};
    // Once while iOS is on its way: a second press would lock it again.
    if (nanos > pressed && nanos - pressed > 2000000000) {  // two threads' events
        pressed = nanos;
        tapKey(0x0C, 0x30);
    }
    return true;
}

bool dark() {
    std::lock_guard<std::mutex> hold(gPowerLock);
    return !gPowered;
}

// Under an iPhone's Always-On display the touchscreen only says that it was tapped, and that
// turns the display on. iOS given the touches instead acts on them and stays dimmed: a swipe
// unlocks into a dark home screen. So a finger that goes down there presses the side button,
// which wakes iOS, and is not passed on. True for such a finger, until it lifts.
bool wakingTouch(Finger& f, uint64_t nanos) {
    if (!f.waking) {
        if (!f.down || f.sent || !wake(nanos)) return false;
        f.waking = true;
    }
    if (!f.down) f.waking = false;
    return true;
}

// The fingers that changed in the report just ended, as touch records after their time.
void sendTouches(Device& d, uint64_t nanos) {
    const uint64_t size = gPictureSize;
    if (!size) return;
    ARect r;
    igsi_fit(size >> 32, uint32_t(size), gWidth, gHeight, &r);
    for (int i = 0; i < kSlots; i++) {
        Finger& f = d.fingers[i];
        if (!f.changed) continue;
        f.changed = false;
        if (is("") && wakingTouch(f, nanos)) continue;
        if (!f.down && !f.sent && !f.held) continue;
        const float sx = float(f.x - d.x.minimum) * gWidth / (d.x.maximum - d.x.minimum + 1);
        const float sy = float(f.y - d.y.minimum) * gHeight / (d.y.maximum - d.y.minimum + 1);
        if (is("tv")) {
            // Along the picture's own axes, turned where it is.
            if (igsi_rotated(size >> 32, uint32_t(size), gWidth, gHeight)) {
                tvTouch(f, sy, gWidth - sx, nanos);
            } else {
                tvTouch(f, sx, sy, nanos);
            }
            continue;
        }
        // A finger that went down below a watch's picture presses the Digital Crown.
        if (is("watch")) {
            if (f.down && !f.held && !f.sent) f.held = sy >= r.bottom;
            if (f.held) {
                if (!f.down) f.held = false, tapKey(0x0C, 0x40);
                continue;
            }
        }
        float x, y;
        igsi_fit_point(igsi_turns(size >> 32, uint32_t(size), gWidth, gHeight),
                       std::clamp((sx - r.left) / (r.right - r.left), 0.f, 1.f),
                       std::clamp((sy - r.top) / (r.bottom - r.top), 0.f, 1.f), &x, &y);
        const uint32_t phase = !f.down ? 2 : f.sent ? 1 : 0;  // up, move, down
        Record out[2] = {{kTime, uint32_t(nanos), uint32_t(nanos >> 32), 0, 0},
                         {kTouch, uint32_t(i), phase, 0, 0}};
        memcpy(&out[1].c, &x, 4);
        memcpy(&out[1].d, &y, 4);
        const uint32_t to = sendRecords(out, 2, f.sent);
        f.sent = f.down ? to : 0;
    }
}

// Turns the Digital Crown, by degrees; below 0 is up.
void turnCrown(float degrees) {
    Record r{kWheel, 0, 0, 0, 0};
    memcpy(&r.a, &degrees, 4);
    sendRecords(&r, 1);
}

void inputEvent(Device& d, int index, const input_event& e) {
    // A watch's own crown or bezel, which the kernel has as a wheel (Android's
    // RotaryEncoderInputMapper). How many steps a turn has differs: no device was tried.
    if (e.type == EV_REL) {
        if (is("watch") && e.code == REL_WHEEL) turnCrown(-15.f * e.value);
        return;
    }
    if (e.type == EV_KEY) {
        // A sleeping touchscreen's own word for a tap on it (the power HAL's
        // DOUBLE_TAP_TO_WAKE, which igsi-sleep sets under the Always-On display).
        if (e.code == KEY_WAKEUP) {
            if (is("") && e.value == 1) {
                wake(uint64_t(e.input_event_sec) * 1000000000ull + e.input_event_usec * 1000ull);
            }
            return;
        }
        // A watch has no volume keys: these turn its crown (WatchActivity).
        if (is("watch") && (e.code == KEY_VOLUMEUP || e.code == KEY_VOLUMEDOWN)) {
            if (e.value) turnCrown(e.code == KEY_VOLUMEUP ? -30.f : 30.f);
            return;
        }
        // Nor has an Apple TV sound: Volume Down is Back, Volume Up is Play/Pause.
        if (is("tv") && (e.code == KEY_VOLUMEUP || e.code == KEY_VOLUMEDOWN)) {
            if (e.value == 1) {
                if (e.code == KEY_VOLUMEDOWN) tapKey(0x07, 0x29);
                else tapKey(0x0C, 0xCD);
            }
            return;
        }
        if (is("mac") && e.code == KEY_VOLUMEUP && e.value < 2) macVolumeUp(e.value != 0);
        for (Button& b : gButtons) {
            if (e.code != b.code || e.value > 1) continue;  // 2: auto-repeat
            const uint32_t before = b.held;
            if (e.value) b.held |= 1u << index;
            else b.held &= ~(1u << index);
            if (!before != !b.held) {
                const Record key{kKey, b.page, b.usage, b.held != 0, 0};
                sendRecords(&key, 1);
            }
        }
        // A screen without slots says when its one finger is down with BTN_TOUCH.
        if (d.touch && !d.slots && e.code == BTN_TOUCH) {
            d.fingers[0].down = e.value != 0;
            d.fingers[0].changed = true;
        }
        return;
    }
    if (!d.touch) return;
    if (e.type == EV_ABS) {
        if (e.code == ABS_MT_SLOT) {
            d.slot = e.value;
            return;
        }
        if (d.slot < 0 || d.slot >= kSlots) return;
        Finger& f = d.fingers[d.slot];
        if (e.code == ABS_MT_TRACKING_ID && d.slots) {
            f.down = e.value >= 0;
        } else if (e.code == ABS_MT_POSITION_X) {
            f.x = e.value;
        } else if (e.code == ABS_MT_POSITION_Y) {
            f.y = e.value;
        } else {
            return;
        }
        f.changed = true;
    } else if (e.type == EV_SYN && e.code == SYN_REPORT) {
        sendTouches(d, uint64_t(e.input_event_sec) * 1000000000ull + e.input_event_usec * 1000ull);
    } else if (e.type == EV_SYN && e.code == SYN_DROPPED) {
        for (Finger& f : d.fingers) {  // lifts may be lost: end them all
            if (f.down) f.down = false, f.changed = true;
        }
    }
}

void inputLoop() {
    std::vector<Device> devices = openInput();
    std::vector<pollfd> fds;
    for (const Device& d : devices) fds.push_back({d.fd, POLLIN, 0});
    for (;;) {
        if (poll(fds.data(), fds.size(), -1) < 0) continue;
        for (size_t i = 0; i < fds.size(); i++) {
            if (fds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                close(fds[i].fd);
                fds[i].fd = -1;  // the device went
                continue;
            }
            if (!(fds[i].revents & POLLIN)) continue;
            input_event events[64];
            ssize_t n;
            while ((n = read(fds[i].fd, events, sizeof events)) > 0) {
                for (size_t k = 0; k < n / sizeof events[0]; k++) {
                    inputEvent(devices[i], i, events[k]);
                }
            }
        }
    }
}

// The mode iOS is to draw on this screen: the iPhone 14's width, and the screen's shape. The
// heights ikernel takes for that width are multiples of 6 (even points at 3x) from 2532 to
// 2928 (identity.cpp, configure_display). Prints nothing where there is no screen.
int printMode() {
    ProcessState::self()->startThreadPool();
    const auto ids = SurfaceComposerClient::getPhysicalDisplayIds();
    ui::DisplayMode mode;
    if (ids.empty() ||
        SurfaceComposerClient::getActiveDisplayMode(
                SurfaceComposerClient::getPhysicalDisplayToken(ids.front()), &mode) != NO_ERROR) {
        return 1;
    }
    const int w = mode.resolution.getWidth(), h = mode.resolution.getHeight();
    printf("1170x%d\n", std::clamp(int(lround(195.0 * h / w)) * 6, 2532, 2928));
    return 0;
}

// A Mac's panel, as iDroid's app makes it of the screen (MacDesktop.resolveLocalGeometry):
// the screen lying down, at most 2560 wide.
int printMacPanel() {
    ProcessState::self()->startThreadPool();
    const auto ids = SurfaceComposerClient::getPhysicalDisplayIds();
    ui::DisplayMode mode;
    if (ids.empty() ||
        SurfaceComposerClient::getActiveDisplayMode(
                SurfaceComposerClient::getPhysicalDisplayToken(ids.front()), &mode) != NO_ERROR) {
        return 1;
    }
    int w = std::max(mode.resolution.getWidth(), mode.resolution.getHeight());
    int h = std::min(mode.resolution.getWidth(), mode.resolution.getHeight());
    if (w < 1280 || h < 720) w = 1920, h = 1080;
    if (w > 2560) h = int(lround(h * (2560.0 / w))), w = 2560;
    // A screen plugged in by now: the Mac gets its shape, as in iDroid (pickBootDisplay).
    int externalWidth, externalHeight;
    if (igsi::extdisplay::size(&externalWidth, &externalHeight)) {
        const auto panel = igsi::extdisplay::macPanel(externalWidth, externalHeight);
        printf("%dx%d@%d\n", panel.width, panel.height, panel.ppi);
        return 0;
    }
    char density[PROP_VALUE_MAX] = "";
    __system_property_get("ro.sf.lcd_density", density);
    int ppi = atoi(density);
    if (ppi < 120 || ppi > 1000) ppi = 416;
    printf("%dx%d@%d\n", w & ~1, h & ~1, ppi);
    return 0;
}

int printRefresh() {
    ProcessState::self()->startThreadPool();
    const auto ids = SurfaceComposerClient::getPhysicalDisplayIds();
    ui::DisplayMode mode;
    if (ids.empty() ||
        SurfaceComposerClient::getActiveDisplayMode(
                SurfaceComposerClient::getPhysicalDisplayToken(ids.front()), &mode) != NO_ERROR ||
        mode.peakRefreshRate <= 0) {
        return 1;
    }
    printf("%ld\n", lround(mode.peakRefreshRate));
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && !strcmp(argv[1], "--print-mode")) return printMode();
    if (argc == 2 && !strcmp(argv[1], "--print-refresh")) return printRefresh();
    if (argc == 2 && !strcmp(argv[1], "--print-mac-panel")) return printMacPanel();
    __system_property_get("persist.igsi.system", gSystem);
    __system_property_set("igsi.screen", "1");  // whatever an earlier run left
    __system_property_set("igsi.aod", "0");
    gSupport = igsi::readPanelSupport({"/vendor/overlay", "/odm/overlay"});
    const char* path = kSocket;
    int32_t z = kLayerZ;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--socket")) path = argv[i + 1];
        else if (!strcmp(argv[i], "--z")) z = strtol(argv[i + 1], nullptr, 0);
    }
    // Blocked before any thread starts: one thread takes them, and leaves the panel on.
    sigset_t ends;
    sigemptyset(&ends);
    sigaddset(&ends, SIGTERM);
    sigaddset(&ends, SIGINT);
    pthread_sigmask(SIG_BLOCK, &ends, nullptr);
    if (!openScreen(z)) {
        ALOGE("cannot set up the screen");
        return 1;
    }
    std::thread([ends] {
        int sig;
        sigwait(&ends, &sig);
        setLowPower(false);
        setPanelPower(true);
        _exit(0);
    }).detach();
    igsi::sensors::start(gWidth, gHeight, sendVariable);
    igsi::input::start(
            gSystem, gWidth, gHeight, sendVariable, [] { return gPictureSize.load(); },
            igsi::extdisplay::locate, // The phone's own touchscreen says nothing in the dark; a monitor's goes on.
            [](uint64_t nanos) { return dark() || (is("") && wake(nanos)); });
    igsi::extdisplay::start(gClient, gRoot);
    if (gSupport.suspend) std::thread(restPanel).detach();
    std::thread(panelLink, path).detach();
    if (is("")) std::thread(watchGuest).detach();
    inputLoop();
}
