// SPDX-License-Identifier: GPL-3.0-or-later
// igsi-recovery: iGSI's first-run setup and its recovery menu, drawn with LVGL on a
// SurfaceFlinger layer of its own, with no Android framework.
//
// It runs at every boot, before iOS (init.igsi.rc starts iOS once it ends). With a system
// installed, the phone passing the checks and Volume Down not pressed, it ends after a moment.
//
//   igsi-recovery [--dir DIR] [--show] [--bin DIR] [--fonts DIR]
//     --dir   instead of /data/igsi, for testing
//     --bin, --fonts  where igsi-setup, fwprep, ikernel and the fonts are
//     --show  as if Volume Down were held

#define LOG_TAG "igsi-recovery"

#include <linux/input-event-codes.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <thread>

#include <android-base/file.h>
#include <android-base/properties.h>
#include <android-base/strings.h>
#include <log/log.h>

#include "adb.h"
#include "checks.h"
#include "client.h"
#include "host.h"
#include "systems.h"
#include "ui.h"

using android::base::GetProperty;
using android::base::SetProperty;
using igsi::Network;
using igsi::System;
using igsi::WifiStatus;

namespace {


igsi_host::Display gDisplay;
igsi_host::Input gInput;
igsi::Setup gSetup;
std::string gDir = "/data/igsi";
std::string gBin = "/system_ext/bin/igsi";
std::string gFonts = "/system_ext/etc/igsi/fonts";
bool gQuit = false;
bool gFirstRun = false;  // the guide, not the menu
std::function<void()> gRefresh;  // what keeps the current screen up to date

// The system the screens are about, and the one that starts (persist.igsi.system, which
// igsi-boot and igsi-display read; with --dir it is only kept here).
const System* gSystem = &igsi::kSystems[0];
std::string gActive;

// The system the image is made for (ro.igsi.system.default, the product makefiles): iOS, or
// iPadOS for tablets, watchOS for watches. It only comes first: what runs is gActive.
const System* gMadeFor = &igsi::kSystems[0];

// Few watches have volume keys: there a finger held on the screen opens Recovery too.
bool forWatch() {
    return !strcmp(gMadeFor->key, "watch");
}

std::string sysDir() {
    return igsi::systemDir(gDir, *gSystem);
}

bool installed(const System& s) {
    return access((igsi::systemDir(gDir, s) + "/root/sbin/launchd").c_str(), F_OK) == 0;
}

bool installed() {
    return installed(*gSystem);
}

bool anyInstalled() {
    for (const auto& s : igsi::kSystems) {
        if (installed(s)) return true;
    }
    return false;
}

void setActive(const System& s) {
    gSystem = &s;
    gActive = s.key;
    if (gDir == "/data/igsi") SetProperty("persist.igsi.system", gActive);
}

// The one that starts is to be one that is there, where any is.
void settleActive() {
    gSystem = &igsi::systemFor(gActive);
    if (installed()) return;
    for (const auto& s : igsi::kSystems) {
        if (installed(s)) {
            setActive(s);
            return;
        }
    }
}

std::vector<igsi::Check> checks() {
    // Before anything is installed, what the smallest system needs will do.
    const long long needed = anyInstalled() ? gSystem->needed : igsi::kLeastNeeded;
    return igsi::phoneChecks(gDir, sysDir(), needed);
}

void wifiScreen();
void checkScreen();
void menuScreen();
void welcomeScreen();
void licenseScreen();
void installScreen();
void developerScreen();
void graphicsScreen();
void powerSheet();
void systemsScreen();
void jailbreakScreen();
bool iosInTheWay();
std::string gigabytes(long long n);

// What setup/jailbreak.go keeps, read for the screens: it alone writes it.
struct Jailbreak {
    bool installed = false;  // the bootstrap is in /var/jb, whole
    bool on = false;         // it is used: the switch is on and it is installed
    bool tweaks = false;
};

Jailbreak jailbreakState() {
    Jailbreak j;
    const std::string jb = gDir + "/root/private/var/jb";
    j.installed = access((gDir + "/.sileo-installing").c_str(), F_OK) != 0 &&
                  (access((jb + "/Library/dpkg/status").c_str(), F_OK) == 0 ||
                   access((jb + "/.installed_dopamine").c_str(), F_OK) == 0);
    std::string words;
    android::base::ReadFileToString(gDir + "/jailbreak", &words);
    const auto lines = android::base::Split(words, "\n");
    auto has = [&lines](const char* w) {
        return std::find(lines.begin(), lines.end(), w) != lines.end();
    };
    j.on = j.installed && has("on");
    j.tweaks = j.on && has("tweaks");
    return j;
}

// Where Developer Options and Graphics Driver lead back to.
std::function<void()> gUp;

void home() {
    if (gFirstRun) welcomeScreen();
    else menuScreen();
}

void show(std::function<void()> refresh) {
    gRefresh = refresh;
    // The argument, not gRefresh: a refresh may show another screen.
    if (refresh) refresh();
}

// ---- Wi-Fi ----

std::string wifiText(const WifiStatus& s) {
    if (s.state == "online") return "Connected to “" + s.ssid + "”";
    if (s.state == "connecting") return "Joining “" + s.ssid + "”…";
    if (s.state == "obtaining") return "Getting an address…";
    if (s.state == "wrong-password") return "The password for “" + s.ssid + "” is incorrect.";
    if (s.state == "failed") return "Could not join “" + s.ssid + "”.";
    if (s.state == "off") return "Turning Wi-Fi on…";
    return "Choose a network.";
}

void passwordScreen(const Network& n) {
    auto p = ui::page("Password", "Wi-Fi", [] { wifiScreen(); });
    ui::paragraph(p.body, "Enter the password for “" + n.ssid + "”.");
    lv_obj_t* c = ui::card(p.body);
    lv_obj_set_style_pad_right(c, ui::pt(16), 0);
    lv_obj_t* text = lv_textarea_create(c);
    lv_obj_remove_style(text, nullptr, LV_PART_MAIN);
    lv_textarea_set_one_line(text, true);
    lv_textarea_set_password_mode(text, true);
    lv_textarea_set_max_length(text, 64);
    lv_textarea_set_placeholder_text(text, "Password");
    lv_obj_set_width(text, LV_PCT(100));
    lv_obj_set_style_text_font(text, ui::fonts().body, 0);
    lv_obj_set_style_pad_ver(text, ui::pt(13), 0);
    lv_obj_add_state(text, LV_STATE_FOCUSED);

    lv_obj_t* toggle = ui::label(p.body, "Show Password", ui::fonts().body, ui::kBlue);
    lv_obj_set_ext_click_area(toggle, ui::pt(10));
    ui::onClick(toggle, [text, toggle] {
        const bool hide = !lv_textarea_get_password_mode(text);
        lv_textarea_set_password_mode(text, hide);
        lv_label_set_text(toggle, hide ? "Show Password" : "Hide Password");
    });
    lv_obj_t* hint = ui::paragraph(p.body, "", ui::fonts().footnote, ui::kRed);

    static std::function<void()> join;
    join = [n, text, hint] {
        const std::string pass = lv_textarea_get_text(text);
        if (n.security == "psk" && pass.size() < 8) {
            lv_label_set_text(hint, "A password has at least 8 characters.");
            return;
        }
        if (igsi::wifiConnect(n.ssid, n.security, pass)) wifiScreen();
        else lv_label_set_text(hint, "Could not join this network.");
    };
    ui::button(p.body, "Join", [] { auto f = join; f(); });

    // The keyboard takes the place of the footer, at the screen's very bottom. On a watch it
    // is one more thing to scroll to.
    lv_obj_t* k = lv_keyboard_create(forWatch() ? p.body : p.screen);
    if (forWatch()) {
        lv_obj_set_size(k, LV_PCT(100), ui::pt(170));
        lv_obj_align(k, LV_ALIGN_DEFAULT, 0, 0);  // lv_keyboard's own place is the bottom
    } else {
        lv_obj_add_flag(k, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_set_size(k, lv_display_get_horizontal_resolution(nullptr), ui::pt(290));
        lv_obj_align(k, LV_ALIGN_BOTTOM_LEFT, -ui::pt(16), 0);
    }
    lv_keyboard_set_textarea(k, text);
    lv_keyboard_set_popovers(k, true);
    lv_obj_set_style_bg_color(k, lv_color_hex(ui::kKeyboard), 0);
    lv_obj_set_style_border_width(k, 0, 0);
    lv_obj_set_style_radius(k, 0, 0);
    lv_obj_set_style_pad_all(k, ui::pt(4), 0);
    if (!forWatch()) lv_obj_set_style_pad_bottom(k, ui::pt(24), 0);
    lv_obj_set_style_pad_gap(k, ui::pt(forWatch() ? 2 : 5), 0);
    // lv_font_montserrat_48 first, for the symbols; it has the letters too.
    lv_obj_set_style_text_font(k, ui::fonts().key, LV_PART_ITEMS);
    lv_obj_set_style_radius(k, ui::pt(6), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(k, lv_color_hex(ui::kCard), LV_PART_ITEMS);
    lv_obj_set_style_text_color(k, lv_color_black(), LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(k, 0, LV_PART_ITEMS);
    lv_obj_set_style_border_width(k, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(k, lv_color_hex(0xACB0B9), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(k, lv_color_black(), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_add_event_cb(k, [](lv_event_t*) { auto f = join; f(); }, LV_EVENT_READY, nullptr);
    lv_obj_add_event_cb(k, [](lv_event_t*) { lv_async_call([](void*) { wifiScreen(); }, nullptr); },
                        LV_EVENT_CANCEL, nullptr);
    show(nullptr);
}

void tapNetwork(const Network& n) {
    const WifiStatus s = igsi::wifiStatus();
    if (s.ssid == n.ssid && s.state == "online") {
        ui::confirm(n.ssid, "Forget this network?", "Forget",
                    [ssid = n.ssid] { igsi::wifiForget(ssid); });
    } else if (n.security == "eap") {
        ui::confirm(n.ssid, "Networks with a user name (802.1X) are not supported.", "OK", [] {});
    } else if (n.security == "open" || n.security == "owe") {
        igsi::wifiConnect(n.ssid, n.security, "");
    } else if (n.saved && !(s.ssid == n.ssid && s.state == "wrong-password")) {
        igsi::wifiConnect(n.ssid, n.security, "");  // the password it was saved with
    } else {
        passwordScreen(n);
    }
}

void wifiScreen() {
    auto p = ui::page("Wi-Fi", gFirstRun ? "Back" : "Recovery", [] { home(); });
    lv_obj_t* status = ui::paragraph(p.body, "");
    lv_obj_t* holder = ui::card(p.body);
    lv_obj_t* next = nullptr;
    if (gFirstRun) next = ui::button(p.footer, "Continue", [] {
        if (igsi::wifiStatus().state == "online") systemsScreen();
    });

    auto shown = std::make_shared<std::string>("?");
    auto ticks = std::make_shared<int>(0);
    show([status, holder, next, shown, ticks] {
        if ((*ticks)++ % 20 == 0) igsi::wifiScan();  // every 10 s
        const WifiStatus s = igsi::wifiStatus();
        lv_label_set_text(status, wifiText(s).c_str());
        lv_obj_set_style_text_color(
                status,
                lv_color_hex(s.state == "wrong-password" || s.state == "failed" ? ui::kRed
                                                                               : ui::kSecondary),
                0);
        if (next) lv_obj_set_style_opa(next, s.state == "online" ? LV_OPA_COVER : LV_OPA_30, 0);
        const auto list = igsi::wifiList();
        std::string key = s.state + s.ssid;
        for (const auto& n : list) key += n.ssid + std::to_string(n.dbm / 15) + n.security + "\n";
        if (key == *shown) return;
        *shown = key;
        lv_obj_clean(holder);
        for (const auto& n : list) {
            const bool current = n.ssid == s.ssid;
            std::string right = n.security == "open" ? "Open  " : "";
            right += n.dbm > -60 ? "●●●" : n.dbm > -72 ? "●●○" : "●○○";
            std::string detail;
            if (current && s.state == "online") detail = "Connected";
            else if (current && (s.state == "connecting" || s.state == "obtaining"))
                detail = "Joining…";
            else if (n.saved) detail = "Saved";
            ui::row(holder, n.ssid, right, [n] { tapNetwork(n); },
                    current && s.state == "online" ? ui::kBlue : ui::kText, detail);
        }
        if (list.empty()) ui::row(holder, "Searching for networks…");
    });
}

// ---- the firmware ----

std::string rounded(long long n) {
    char s[32];
    snprintf(s, sizeof(s), n % 1000000000 ? "%.1f GB" : "%.0f GB", n / 1e9);
    return s;
}

void startSetup() {
    gSetup.start(sysDir(), gBin, gSystem->key);
}

void licenseScreen() {
    auto p = ui::page("License", "Back", [] { systemsScreen(); });
    const System& s = *gSystem;
    ui::paragraph(p.body,
                  "The firmware is downloaded from Apple's servers and prepared once, on this "
                  "device. It is Apple's software: by downloading it you agree to use it under "
                  "Apple's license.",
                  ui::fonts().body, ui::kText);
    ui::paragraph(p.body,
                  std::string(s.name) + " " + s.version + " for " + s.device + " (" + s.build +
                  "). Apple's software license agreements are "
                  "at apple.com/legal/sla.\n\niGSI contains none of Apple's software and is "
                  "not affiliated with Apple or Google.");
    if (*s.note) ui::paragraph(p.body, s.note, ui::fonts().footnote, ui::kText);
    ui::paragraph(p.body,
                  "About " + rounded(s.download) + " is downloaded, and " + rounded(s.needed) +
                  " of free storage is needed. Keep the device connected to power.",
                  ui::fonts().footnote);
    ui::button(p.footer, "Agree and Download", [] {
        if (iosInTheWay()) return;
        startSetup();
        installScreen();
    });
    show(nullptr);
}

// ---- the systems ----

void chooseSystem(const System& s) {
    if (installed(s)) {
        if (s.key == gActive) {
            gSystem = &s;
            menuScreen();
            return;
        }
        if (iosInTheWay()) return;
        ui::confirm(std::string("Switch to ") + s.name + "?",
                    "It starts from now on. The other systems stay installed.", "Switch", [&s] {
                        setActive(s);
                        menuScreen();
                    });
        return;
    }
    const long long have = igsi::availableFor(gDir, igsi::systemDir(gDir, s));
    // An unfinished install's files, and a replaced root's, are freed before it starts over:
    // igsi-setup decides.
    const std::string dir = igsi::systemDir(gDir, s);
    if (have < s.needed && access((dir + "/root.new").c_str(), F_OK) != 0 &&
        access((dir + "/root.old").c_str(), F_OK) != 0) {
        ui::confirm("Not Enough Storage",
                    std::string(s.name) + " needs " + rounded(s.needed) + ", and " +
                    rounded(have / 100000000 * 100000000) + " is free.",
                    "OK", [] {});
        return;
    }
    gSystem = &s;
    licenseScreen();
}

void systemsScreen() {
    auto p = ui::page("Systems", gFirstRun ? "Back" : "Recovery", [] { home(); });
    ui::paragraph(p.body,
                  "Each is installed beside the others, with its own apps and data. One runs "
                  "at a time.",
                  ui::fonts().footnote);
    lv_obj_t* c = ui::card(p.body);
    for (const System* listed : igsi::systemsFrom(*gMadeFor)) {
        const System& s = *listed;
        std::error_code e;
        const std::filesystem::path firmware = igsi::systemDir(gDir, s) + "/firmware";
        const bool begun = std::filesystem::exists(firmware, e) &&
                           !std::filesystem::is_empty(firmware, e) && !e;
        const std::string right = !installed(s)      ? begun ? "Unfinished" : LV_SYMBOL_RIGHT
                                  : s.key == gActive ? "In Use"
                                                     : "Installed";
        ui::row(c, std::string(s.name) + " " + s.version, right, [&s] { chooseSystem(s); },
                ui::kText, std::string(s.support) + " · needs " + rounded(s.needed));
    }
    ui::paragraph(p.body,
                  "Support levels are iDroid's. On iGSI only iOS has been run on a device.",
                  ui::fonts().footnote);
    show(nullptr);
}

std::string gigabytes(long long n) {
    char s[32];
    snprintf(s, sizeof(s), "%.2f GB", n / 1e9);
    return s;
}

void doneScreen() {
    auto p = ui::page("All Set");
    const std::string name = gSystem->name;
    ui::paragraph(p.body, name + " is installed. Its first start takes a few minutes.",
                  ui::fonts().body, ui::kText);
    if (*gSystem->note) ui::paragraph(p.body, gSystem->note, ui::fonts().footnote, ui::kText);
    ui::paragraph(p.body,
                  std::string("To come back to iGSI Recovery, ") +
                  (forWatch() ? "hold a finger on the screen" : "press Volume Down") +
                  " while the device is starting.");
    ui::button(p.footer, "Start " + name, [] { gQuit = true; });
    show(nullptr);
}

void installScreen() {
    auto p = ui::page(std::string("Installing ") + gSystem->name);
    lv_obj_t* what = ui::paragraph(p.body, "Connecting…", ui::fonts().bold, ui::kText);
    lv_obj_t* bar = lv_bar_create(p.body);
    lv_obj_set_size(bar, LV_PCT(100), ui::pt(6));
    lv_bar_set_range(bar, 0, 1000);
    lv_obj_set_style_bg_color(bar, lv_color_hex(ui::kSeparator), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(ui::kBlue), LV_PART_INDICATOR);
    lv_obj_t* detail = ui::paragraph(p.body, "");
    lv_obj_t* problem = ui::paragraph(p.body, "", ui::fonts().footnote, ui::kRed);
    ui::paragraph(p.body,
                  "Keep the device connected to power. An interrupted download goes on from "
                  "where it stopped.",
                  ui::fonts().footnote);
    lv_obj_t* action = ui::button(p.footer, "Pause", [] {
        if (gSetup.finishing()) return;
        if (gSetup.running()) {
            gSetup.stop();
        } else {
            startSetup();
        }
    });
    lv_obj_t* wifi = ui::button(p.footer, "Wi-Fi", [] {
        if (gSetup.finishing()) return;
        gSetup.stop();
        wifiScreen();
    }, false);

    show([what, bar, detail, problem, action, wifi] {
        gSetup.poll();
        if (gSetup.done) {
            setActive(*gSystem);
            // The guest's screen: 1170 wide, an iPhone 14's, and as tall as this one's shape.
            if (!*gSystem->key && GetProperty("persist.igsi.mode", "").empty() &&
                gDir == "/data/igsi") {
                const int h = 1170 * gDisplay.height() / gDisplay.width() & ~1;
                SetProperty("persist.igsi.mode", "1170x" + std::to_string(h));
            }
            doneScreen();
            return;
        }
        std::string title, info;
        int value = lv_bar_get_value(bar);
        if (!gSetup.installing) {
            title = gSetup.step == "verify" ? "Verifying…"
                                            : std::string("Downloading ") + gSystem->name + "…";
            if (gSetup.total > 0) {
                value = static_cast<int>(gSetup.have * 1000 / gSetup.total);
                info = gigabytes(gSetup.have) + " of " + gigabytes(gSetup.total);
                if (gSetup.speed > 1e4 && gSetup.step != "verify") {
                    char s[96];
                    const int left = static_cast<int>((gSetup.total - gSetup.have) / gSetup.speed);
                    snprintf(s, sizeof(s), "\n%.1f MB/s, about %d min left", gSetup.speed / 1e6,
                             left / 60 + 1);
                    info += s;
                }
            }
        } else {
            title = std::string("Preparing ") + gSystem->name + "…";
            // Each step's share of the whole, roughly by how long it takes.
            static const struct { const char* name; int from, to; } kSteps[] = {
                    {"system", 0, 620}, {"cryptex", 620, 900}, {"cache", 900, 930},
                    {"registry", 930, 940}, {"data", 940, 1000},
                    {"finish", 1000, 1000}};
            for (const auto& s : kSteps) {
                if (gSetup.step != s.name) continue;
                double part = 0;
                // The unpacking steps count bytes written; the others "n of t".
                const double whole = gSetup.step == "system" ? gSystem->systemBytes
                                                             : gSystem->cryptexBytes;
                if (gSetup.step == "system" || gSetup.step == "cryptex") {
                    part = std::min(1.0, gSetup.stepDone / whole);
                } else if (gSetup.stepTotal > 0) {
                    part = std::min(1.0, double(gSetup.stepDone) / gSetup.stepTotal);
                }
                value = s.from + static_cast<int>(part * (s.to - s.from));
                info = std::string("Step: ") + s.name;
            }
        }
        std::string trouble;
        if (!gSetup.running()) {
            title = gSetup.error.empty() ? "Paused" : "Setup Stopped";
            trouble = gSetup.error;
        } else if (!gSetup.retry.empty()) {
            title = "Waiting for the Network…";
            trouble = gSetup.retry;
        }
        for (lv_obj_t* b : {action, wifi}) {
            lv_obj_set_style_opa(b, gSetup.finishing() ? LV_OPA_30 : LV_OPA_COVER, 0);
        }
        lv_label_set_text(what, title.c_str());
        lv_bar_set_value(bar, value, LV_ANIM_OFF);
        lv_label_set_text(detail, info.c_str());
        lv_label_set_text(problem, trouble.c_str());
        lv_label_set_text(lv_obj_get_child(action, 0),
                          gSetup.running() ? "Pause" : gSetup.error.empty() ? "Resume"
                                                                            : "Try Again");
    });
}

// ---- the guide's start, and the menu ----

// What has to be in reach before anything is set up, or passes the checks.
void deviceRows(lv_obj_t* parent, std::function<void()> up) {
    lv_obj_t* c = ui::card(parent);
    ui::row(c, "Graphics Driver", LV_SYMBOL_RIGHT, [up] {
        gUp = up;
        graphicsScreen();
    });
    ui::row(c, "Developer Options", LV_SYMBOL_RIGHT, [up] {
        gUp = up;
        developerScreen();
    });
    ui::row(c, "Restart or Power Off", LV_SYMBOL_RIGHT, [] { powerSheet(); });
}

void welcomeScreen() {
    auto p = ui::page("Welcome to iGSI");
    ui::paragraph(p.body, "Apple's systems on this device, on Android's kernel.", ui::fonts().body, ui::kText);
    ui::paragraph(p.body,
                  std::string("Setting up takes three steps: joining a Wi-Fi network, downloading ") +
                  gMadeFor->name + " or another system from Apple, and preparing it.");
    deviceRows(p.body, [] { welcomeScreen(); });
    ui::paragraph(p.body, "iGSI is based on iDroid.", ui::fonts().footnote);
    ui::button(p.footer, "Get Started", [] { checkScreen(); });
    show(nullptr);
}

void power(const char* what) {
    SetProperty("sys.powerctl", what);
}

// ---- the phone's checks ----

bool blocked(const std::vector<igsi::Check>& checks) {
    for (const auto& c : checks) {
        if (c.level == igsi::Level::kFail) return true;
    }
    return false;
}

// The GPU's answer, asked once a driver choice, in a thread: it takes some seconds.
std::atomic<int> gGpu{0};  // 0 not asked, 1 asking, 2 answered
std::atomic<bool> gGpuStale{false};  // the choice changed while asking
igsi::Check gGpuCheck;

void askGpu() {
    int none = 0;
    if (!gGpu.compare_exchange_strong(none, 1)) return;
    std::thread([] {
        gGpuCheck = igsi::gpuCheck(gDir, gBin);
        gGpu = gGpuStale.exchange(false) ? 0 : 2;
    }).detach();
}

void checkScreen() {
    auto p = ui::page("This Phone", gFirstRun ? "Back" : "Recovery", [] { home(); });
    lv_obj_t* holder = ui::card(p.body);
    lv_obj_t* verdict = ui::paragraph(p.body, "", ui::fonts().footnote);
    lv_obj_t* missing = ui::paragraph(p.body, "", ui::fonts().footnote);
    deviceRows(p.body, [] { checkScreen(); });
    lv_obj_t* next = nullptr;
    if (gFirstRun) next = ui::button(p.footer, "Continue", [] {
        if (gGpu == 2 && !blocked(checks()) &&
            gGpuCheck.level != igsi::Level::kFail) {
            wifiScreen();
        }
    });
    auto shown = std::make_shared<int>(-1);
    show([holder, verdict, missing, next, shown] {
        askGpu();
        if (*shown == gGpu) return;
        *shown = gGpu;
        auto found = checks();
        const bool answered = *shown == 2;
        found.push_back(answered ? gGpuCheck
                                  : igsi::Check{"Graphics", "Checking…", igsi::Level::kOk});
        lv_obj_clean(holder);
        bool warned = false;
        for (const auto& c : found) {
            const bool fail = c.level == igsi::Level::kFail;
            warned |= c.level == igsi::Level::kWarn;
            ui::row(holder, c.name, fail ? LV_SYMBOL_CLOSE
                                        : c.level == igsi::Level::kWarn ? LV_SYMBOL_WARNING
                                                                          : LV_SYMBOL_OK,
                    nullptr, fail ? ui::kRed : ui::kText, c.result);
        }
        lv_label_set_text(missing, answered ? gGpuCheck.details.c_str() : "");
        const bool stop = blocked(found) || (answered && gGpuCheck.level == igsi::Level::kFail);
        lv_label_set_text(verdict, stop       ? "This phone cannot run these systems."
                                   : !answered ? ""
                                   : warned    ? "It can run here, with the limits above."
                                               : "This phone can run these systems.");
        if (next) lv_obj_set_style_opa(next, answered && !stop ? LV_OPA_COVER : LV_OPA_30, 0);
    });
}

// ---- upkeep ----

// Under iOS's feet nothing is removed. Recovery runs before iOS; this is for --show by hand.
bool iosInTheWay() {
    if (gDir != "/data/igsi" || GetProperty("init.svc.igsi-kernel", "") != "running") {
        return false;
    }
    ui::confirm("A System Is Running",
                forWatch() ? "Restart and hold a finger on the screen, then try again."
                           : "Restart and hold Volume Down, then try again.",
                "OK", [] {});
    return true;
}

long long bytesUnder(const std::string& path) {
    namespace fs = std::filesystem;
    long long total = 0;
    std::error_code e;
    for (auto i = fs::recursive_directory_iterator(
                 path, fs::directory_options::skip_permission_denied, e);
         !e && i != fs::recursive_directory_iterator(); i.increment(e)) {
        struct stat st;
        if (lstat(i->path().c_str(), &st) == 0) total += st.st_blocks * 512LL;
    }
    return total;
}

// Whether a part of gDir/name is a link: /data/igsi is iDroid's user's to write, and we
// are root, so a link there must not lead a removal elsewhere.
bool throughLink(const std::string& name) {
    for (size_t at = 0; at != std::string::npos;) {
        at = name.find('/', at + 1);
        const std::string part = gDir + "/" + name.substr(0, at);
        struct stat st;
        if (lstat(part.c_str(), &st) == 0 && S_ISLNK(st.st_mode)) {
            ALOGW("%s is a link: left alone", part.c_str());
            return true;
        }
    }
    return false;
}

// Empties gDir/name; the directory stays, with its owner. Links are removed, not followed.
void empty(const std::string& name) {
    if (throughLink(name)) return;
    std::error_code e;
    std::vector<std::filesystem::path> entries;
    for (std::filesystem::directory_iterator i(gDir + "/" + name, e), end; !e && i != end;
         i.increment(e)) {
        entries.push_back(i->path());
    }
    for (const auto& path : entries) {
        std::filesystem::remove_all(path, e);
        if (e) ALOGW("%s: %s", path.c_str(), e.message().c_str());
    }
}

// A name of the system's, as empty() takes it: from gDir.
std::string own(const std::string& name) {
    return *gSystem->key ? std::string(gSystem->key) + "/" + name : name;
}

// Removal of many gigabytes takes a while: in a thread, with the screen saying so.
void working(const std::string& title, std::vector<std::string> names) {
    static std::atomic<bool> done;
    done = false;
    auto p = ui::page(title);
    ui::paragraph(p.body, "This can take a few minutes. Keep the device on.");
    std::thread([names] {
        // First, what says iOS is installed: one cut short must not look like a working iOS.
        for (const auto& name : names) {
            const bool root = name == "root" || android::base::EndsWith(name, "/root");
            if (root && !throughLink(name + "/sbin")) {
                unlink((gDir + "/" + name + "/sbin/launchd").c_str());
            }
        }
        for (const auto& name : names) empty(name);
        sync();
        done = true;
    }).detach();
    show([] {
        if (!done) return;
        gFirstRun = !anyInstalled();
        settleActive();
        home();
    });
}

void storageScreen() {
    auto p = ui::page("Storage", "Recovery", [] { menuScreen(); });
    // Adding up iOS's half a million files takes a while: in a thread, filled in as it comes.
    struct Sizes {
        std::atomic<long long> downloads{-1}, caches{-1}, ios{-1};
    };
    auto sizes = std::make_shared<Sizes>();
    std::thread([sizes, data = gDir, dir = sysDir()] {
        // Of every system: a paused one has no other way out.
        long long left = 0;
        for (const auto& s : igsi::kSystems) {
            for (const char* name : {"/firmware", "/root.new", "/root.old"}) {
                left += bytesUnder(igsi::systemDir(data, s) + name);
            }
        }
        sizes->downloads = left + bytesUnder(data + "/sileo-download");
        sizes->caches = bytesUnder(dir + "/gpu/.cache") + bytesUnder(dir + "/tmp");
        sizes->ios = bytesUnder(dir + "/root") + bytesUnder(dir + "/disks");
    }).detach();

    lv_obj_t* first = ui::card(p.body);
    lv_obj_t* downloads = ui::row(first, "Delete Downloads", "…", [] {
        ui::confirm("Delete Downloads?",
                    "Firmware downloaded so far, and an unfinished install, are removed.",
                    "Delete",
                    [] {
                        std::vector<std::string> names;
                        for (const auto& s : igsi::kSystems) {
                            const std::string in = *s.key ? std::string(s.key) + "/" : "";
                            for (const char* name : {"firmware", "root.new", "root.old"}) {
                                names.push_back(in + name);
                            }
                        }
                        names.push_back("sileo-download");
                        working("Deleting…", names);
                    });
    });
    lv_obj_t* caches = ui::row(first, "Clear Caches", "…", [] {
        if (iosInTheWay()) return;
        ui::confirm("Clear Caches?",
                    "Compiled shaders and logs are removed. The next start of iOS is slower.",
                    "Clear", [] {
                        std::vector<std::string> names = {own("gpu/.cache"), "tmp"};
                        if (*gSystem->key) names.push_back(own("tmp"));
                        working("Clearing…", names);
                    });
    });
    lv_obj_t* second = ui::card(p.body);
    const std::string name = gSystem->name;
    lv_obj_t* ios = ui::row(second, "Erase " + name, "…", [name] {
        if (iosInTheWay()) return;
        ui::confirm("Erase " + name + "?",
                    name + " and everything in it (apps, photos, accounts, settings) is removed. "
                    "This cannot be undone.",
                    "Erase", [name] {
                        ui::confirm("Are You Sure?", "All of " + name + "'s data will be lost.",
                                    "Erase " + name, [] {
                                        working("Erasing…",
                                                {own("root"), own("disks"), own("root.new"),
                                                 own("root.old"), own("tmp"), own("gpu/.cache")});
                                    });
                    });
    }, ui::kRed);
    show([sizes, downloads, caches, ios] {
        auto fill = [](lv_obj_t* row, long long n) {
            if (n >= 0) lv_label_set_text(lv_obj_get_child(row, 0), gigabytes(n).c_str());
        };
        fill(downloads, sizes->downloads);
        fill(caches, sizes->caches);
        fill(ios, sizes->ios);
    });
}

void reinstall(const std::string& question) {
    if (iosInTheWay()) return;
    ui::confirm(question, std::string("This erases all of ") + gSystem->name +
                          "'s apps and data. The firmware is downloaded again.",
                "Erase and Install", [] { licenseScreen(); });
}

void updateScreen() {
    auto p = ui::page("Software Update", "Recovery", [] { menuScreen(); });
    const igsi::Firmware f = igsi::installedFirmware(sysDir());
    lv_obj_t* c = ui::card(p.body);
    ui::row(c, "Installed", f.version.empty() ? "Unknown" : f.version + " (" + f.build + ")");
    const std::string name = gSystem->name;
    ui::row(c, "Available", std::string(gSystem->version) + " (" + gSystem->build + ")");
    if (f.build == gSystem->build) {
        ui::paragraph(p.body, name + " is up to date. Newer versions come with a newer iGSI.");
    } else {
        ui::paragraph(p.body,
                      "Updating installs the new version from scratch: apps and data are not "
                      "kept.");
        ui::button(p.footer, "Update",
                   [name] { reinstall("Update " + name + "?"); });
    }
    show(nullptr);
}

void powerSheet() {
    ui::sheet("Power", {{"Restart", [] { power("reboot"); }},
                        {"Restart to Bootloader", [] { power("reboot,bootloader"); }},
                        {"Restart to Fastbootd", [] { power("reboot,fastboot"); }},
                        {"Restart to Android Recovery", [] { power("reboot,recovery"); }},
                        {"Power Off", [] { power("shutdown"); }}});
}

// The graphics driver (igsi-gpuhost): the choice is kept, and the check made again with it.
void graphicsScreen() {
    auto p = ui::page("Graphics Driver", "Back", [] { gUp(); });
    const std::string set = GetProperty("persist.igsi.gpu_driver", "");
    const auto drivers = igsi::gpuDrivers(gBin);
    lv_obj_t* c = ui::card(p.body);
    for (const auto& d : drivers) {
        const bool on = set == d || (d == "auto" && set.empty());
        ui::row(c, igsi::gpuDriverName(d), on ? LV_SYMBOL_OK : "", [d] {
            SetProperty("persist.igsi.gpu_driver", d == "auto" ? "" : d);
            unlink((gDir + "/gpu-driver").c_str());
            // Asked again with the new choice, after the one that is running where one is.
            gGpuStale = gGpu == 1;
            int answered = 2;
            gGpu.compare_exchange_strong(answered, 0);
            checkScreen();
        }, ui::kText, d == "auto" ? "The phone's own, else one below"
                      : d == "system" ? "Only the one the phone came with"
                                      : "Mesa's, bundled with iGSI");
    }
    ui::paragraph(p.body,
                  "A bundled driver is for phones whose own cannot draw for iOS. It takes "
                  "effect at the next start of iOS.",
                  ui::fonts().footnote);
    show(nullptr);
}

// ---- the jailbreak ----

// igsi-setup -jailbreak `mode`, its progress and its errors; then the jailbreak's screen.
void jailbreakRun(const std::string& mode) {
    const bool installing = mode == "install";
    auto p = ui::page(installing ? "Jailbreaking" : "Jailbreak");
    lv_obj_t* what = ui::paragraph(p.body, "Starting…", ui::fonts().bold, ui::kText);
    lv_obj_t* bar = lv_bar_create(p.body);
    lv_obj_set_size(bar, LV_PCT(100), ui::pt(6));
    lv_bar_set_range(bar, 0, 1000);
    lv_obj_set_style_bg_color(bar, lv_color_hex(ui::kSeparator), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(ui::kBlue), LV_PART_INDICATOR);
    if (!installing) lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t* detail = ui::paragraph(p.body, "");
    lv_obj_t* problem = ui::paragraph(p.body, "", ui::fonts().footnote, ui::kRed);
    static std::string current;
    current = mode;
    lv_obj_t* retry = ui::button(p.footer, "Try Again", [] {
        if (!gSetup.running()) jailbreakRun(std::string(current));
    });
    lv_obj_t* back = ui::button(p.footer, "Cancel", [] {
        // What is half done is finished by the next try.
        gSetup.stop();
        jailbreakScreen();
    }, false);

    gSetup.jailbreak(gDir, gBin, mode);
    show([what, bar, detail, problem, retry, back] {
        gSetup.poll();
        if (gSetup.done) {
            jailbreakScreen();
            return;
        }
        if (gSetup.step == "jailbreak") {
            lv_label_set_text(what, "Installing…");
            lv_bar_set_value(bar, 1000, LV_ANIM_OFF);
            lv_label_set_text(detail, "This can take a minute. Keep the device on.");
        } else if (gSetup.total > 0) {
            lv_label_set_text(what, "Downloading…");
            lv_bar_set_value(bar, static_cast<int>(gSetup.have * 1000 / gSetup.total), LV_ANIM_OFF);
            char s[64];
            snprintf(s, sizeof(s), "%.1f of %.1f MB", gSetup.have / 1e6, gSetup.total / 1e6);
            lv_label_set_text(detail, s);
        }
        const bool failed = !gSetup.running();
        if (failed) {
            lv_label_set_text(what, "Not Done");
            lv_label_set_text(problem, gSetup.error.c_str());
            lv_label_set_text(lv_obj_get_child(back, 0), "Back");
            lv_obj_remove_flag(retry, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(retry, LV_OBJ_FLAG_HIDDEN);
        }
    });
}

void jailbreakScreen() {
    auto p = ui::page("Jailbreak", "Recovery", [] { menuScreen(); });
    const Jailbreak j = jailbreakState();
    ui::paragraph(p.body,
                  "iDroid's jailbreak: Procursus's rootless bootstrap (command line tools, "
                  "dpkg and apt) and the Sileo app store, in /var/jb.",
                  ui::fonts().body, ui::kText);

    // ikernel leaves it when SpringBoard kept crashing with tweaks, and it started without.
    // Read as SafeModeNotice.java reads it.
    std::string note;
    if (android::base::ReadFileToString(gDir + "/root/private/var/idroid/safe-mode.txt", &note)) {
        std::string culprit;
        bool exact = false;
        for (const auto& line : android::base::Split(note, "\n")) {
            if (android::base::StartsWith(line, "culprit=")) {
                culprit = android::base::Trim(line.substr(8));
            } else if (android::base::StartsWith(line, "exact=")) {
                exact = android::base::Trim(line.substr(6)) == "1";
            }
        }
        ui::paragraph(p.body,
                      "SpringBoard crashed repeatedly with tweaks, so it was started without them." +
                              (culprit.empty() || culprit == "unknown"
                                       ? std::string(" Remove recently installed tweaks in Sileo.")
                                       : std::string(exact ? "\nSuspected tweak: "
                                                           : "\nLoaded tweaks: ") + culprit),
                      ui::fonts().footnote, ui::kRed);
    }

    if (j.on) {
        lv_obj_t* c = ui::card(p.body);
        ui::row(c, "Jailbreak", "On");
        ui::row(c, "Tweak Injection", j.tweaks ? "On" : "Off", [on = j.tweaks] {
            if (iosInTheWay()) return;
            if (on) {
                jailbreakRun("no-tweaks");
                return;
            }
            ui::confirm("Enable Tweak Injection?",
                        "Tweaks run inside SpringBoard, apps and system daemons. They can read "
                        "or change your data, cause crashes, or keep iOS from starting. Install "
                        "only tweaks you trust that support this iOS version. To recover, turn "
                        "this off here and remove the tweak in Sileo.",
                        "Enable", [] { jailbreakRun("tweaks"); });
        });
        ui::paragraph(p.body,
                      "Tweaks load only with an injector and tweaks installed from Sileo.",
                      ui::fonts().footnote);
        ui::button(p.footer, "Turn Off Jailbreak", [] {
            if (iosInTheWay()) return;
            ui::confirm("Turn Off Jailbreak?",
                        "As in iDroid, installed packages and icons stay in iOS. Only "
                        "reinstalling iOS removes them.",
                        "Turn Off", [] { jailbreakRun("off"); });
        }, false);
    } else {
        ui::paragraph(p.body,
                      j.installed
                              ? "It is installed and turned off. Turning it on uses what is "
                                "there, without restoring removed packages."
                              : "Sileo and the bootstrap are not part of iGSI: about 23 MB is "
                                "downloaded from their projects (github.com/Sileo and "
                                "apt.procurs.us), under their own licenses.");
        ui::paragraph(p.body,
                      "For educational use only. Only install packages you trust: they can run "
                      "scripts and modify iOS's files. Apps may notice the jailbreak.",
                      ui::fonts().footnote);
        ui::button(p.footer, j.installed ? "Turn On Jailbreak" : "Jailbreak",
                   [there = j.installed] {
            if (iosInTheWay()) return;
            if (!there && igsi::wifiStatus().state != "online") {
                ui::confirm("No Network", "Join a Wi-Fi network first, then try again.", "Wi-Fi",
                            [] { wifiScreen(); });
                return;
            }
            ui::confirm("Jailbreak iOS?",
                        "This changes the installed iOS. It takes effect when iOS starts.",
                        "Jailbreak", [] { jailbreakRun("install"); });
        });
    }
    show(nullptr);
}

// ---- ADB ----

// A computer that asks is answered here: nothing else on this image can.
void trustScreen() {
    auto p = ui::page("Trust a Computer", "Developer", [] { developerScreen(); });
    ui::paragraph(p.body, "Connect the computer and run “adb devices” on it. If nothing shows "
                          "up here, unplug the cable and plug it in again.");
    lv_obj_t* who = ui::paragraph(p.body, "Waiting for a computer…", ui::fonts().body, ui::kText);
    auto approver = std::make_shared<igsi::adb::Approver>();
    auto reply = [approver, who](bool allow) {
        if (approver->poll().empty()) return;
        approver->answer(allow);
        lv_label_set_text(who, allow ? "Trusted." : "Not trusted.");
    };
    lv_obj_t* yes = ui::button(p.footer, "Trust", [reply] { reply(true); });
    lv_obj_t* no = ui::button(p.footer, "Don't Trust", [reply] { reply(false); }, false);
    auto shown = std::make_shared<std::string>();
    show([approver, who, yes, no, shown] {
        const std::string asking = approver->poll();
        for (lv_obj_t* b : {yes, no}) {
            lv_obj_set_style_opa(b, asking.empty() ? LV_OPA_30 : LV_OPA_COVER, 0);
        }
        if (asking == *shown) return;
        *shown = asking;
        if (!asking.empty()) lv_label_set_text(who, asking.c_str());
    });
}

void developerScreen() {
    namespace adb = igsi::adb;
    auto p = ui::page("Developer", "Back", [] { gUp(); });
    const bool on = adb::enabled();
    // Drawn anew after a change, once the tap that made it is over.
    static const auto redraw = [] { lv_async_call([](void*) { developerScreen(); }, nullptr); };

    lv_obj_t* first = ui::card(p.body);
    ui::row(first, "USB Debugging", on ? "On" : "Off", [on] {
        if (on) {
            ui::confirm("Turn Off USB Debugging?",
                        "A connected computer is disconnected. It can be turned on again here.",
                        "Turn Off", [] { adb::setEnabled(false); redraw(); });
        } else {
            ui::confirm("Turn On USB Debugging?",
                        "A computer connected to this device can then control it and read "
                        "everything on it. Turn it on only if you know why you need it.",
                        "Turn On", [] { adb::setEnabled(true); redraw(); });
        }
    });
    lv_obj_t* wifi = nullptr;
    if (on) {
        const bool overWifi = adb::wifi();
        wifi = ui::row(first, "Debugging over Wi-Fi", overWifi ? "On" : "Off", [overWifi] {
            if (overWifi) {
                adb::setWifi(false);
                redraw();
                return;
            }
            ui::confirm("Turn On over Wi-Fi?",
                        adb::authRequired()
                                ? "Trusted computers on the same network can then control this "
                                  "device. The connection is not encrypted."
                                : "ANYONE on the same network can then control this device: this "
                                  "build asks no computer for its key.",
                        "Turn On", [] { adb::setWifi(true); redraw(); });
        }, ui::kText, " ");
    }

    if (adb::authRequired()) {
        lv_obj_t* second = ui::card(p.body);
        if (on) ui::row(second, "Trust a Computer", LV_SYMBOL_RIGHT, [] { trustScreen(); });
        ui::row(second, "Forget Trusted Computers", "", [] {
            ui::confirm("Forget Trusted Computers?", "Each has to be trusted again.", "Forget",
                        [] { adb::forgetComputers(); });
        }, ui::kRed);
    } else {
        ui::paragraph(p.body, "While ADB is on, any computer you plug in has full (root) access.",
                      ui::fonts().footnote, ui::kRed);
    }

    if (!wifi) {
        show(nullptr);
        return;
    }
    show([wifi] {
        const WifiStatus s = igsi::wifiStatus();
        const std::string text = s.state != "online" ? "Wi-Fi is not connected"
                                 : igsi::adb::wifi() ? "adb connect " + s.address + ":5555"
                                                       : "";
        lv_label_set_text(lv_obj_get_child(wifi, -1), text.c_str());
    });
}

void menuScreen() {
    gSystem = &igsi::systemFor(gActive);
    auto p = ui::page("iGSI Recovery");
    lv_obj_t* first = ui::card(p.body);
    lv_obj_t* wifi = ui::row(first, "Wi-Fi", LV_SYMBOL_RIGHT, [] { wifiScreen(); }, ui::kText,
                             " ");
    lv_obj_t* second = ui::card(p.body);
    const std::string name = gSystem->name;
    ui::row(second, "Systems", LV_SYMBOL_RIGHT, [] { systemsScreen(); }, ui::kText,
            installed() ? name + " is in use" : "iOS, iPadOS, macOS, watchOS, tvOS, HomeView");
    if (installed()) {
        const igsi::Firmware f = igsi::installedFirmware(sysDir());
        ui::row(second, "Software Update", LV_SYMBOL_RIGHT, [] { updateScreen(); }, ui::kText,
                f.build == gSystem->build ? name + " " + f.version
                                          : name + " " + gSystem->version + " is available");
        ui::row(second, "Reinstall " + name, LV_SYMBOL_RIGHT,
                [name] { reinstall("Reinstall " + name + "?"); });
    }
    // iDroid offers it for the iPhone's iOS alone.
    if (installed() && !*gSystem->key) {
        const Jailbreak j = jailbreakState();
        ui::row(second, "Jailbreak", LV_SYMBOL_RIGHT, [] { jailbreakScreen(); }, ui::kText,
                j.on ? j.tweaks ? "On, with tweak injection" : "On" : "Off");
    }
    lv_obj_t* third = ui::card(p.body);
    ui::row(third, "Storage", LV_SYMBOL_RIGHT, [] { storageScreen(); });
    ui::row(third, "Check This Phone", LV_SYMBOL_RIGHT, [] { checkScreen(); });
    ui::row(third, "Graphics Driver", LV_SYMBOL_RIGHT, [] {
        gUp = [] { menuScreen(); };
        graphicsScreen();
    });
    ui::row(third, "Developer Options", LV_SYMBOL_RIGHT, [] {
        gUp = [] { menuScreen(); };
        developerScreen();
    });
    ui::row(third, "Power", LV_SYMBOL_RIGHT, [] { powerSheet(); });
    ui::paragraph(p.body,
                  "iGSI is based on iDroid. It is not made or endorsed by the iDroid project.",
                  ui::fonts().footnote);
    if (installed() && !blocked(checks())) {
        ui::button(p.footer, "Start " + name, [] { gQuit = true; });
    }
    show([wifi] {
        const WifiStatus s = igsi::wifiStatus();
        lv_obj_t* l = lv_obj_get_child(wifi, -1);  // the detail, made last
        lv_label_set_text(l, s.state == "online" ? (s.ssid + ", " + s.address).c_str()
                                                 : "Not connected");
    });
}

// ---- the splash ----

// The name in the middle of a black screen: the splash, and what igsi-logo keeps up.
void drawName() {
    lv_obj_t* s = lv_screen_active();
    lv_obj_set_style_bg_color(s, lv_color_black(), 0);
    lv_obj_center(ui::label(s, "iGSI", ui::fonts().largeTitle, 0xFFFFFF));
}

// What every boot shows: how to get to the menu, and a moment for it.
bool recoveryAsked() {
    drawName();
    lv_obj_t* s = lv_screen_active();
    lv_obj_align(ui::label(s, forWatch() ? "Hold for Recovery" : "Press Volume Down for Recovery",
                           ui::fonts().footnote, ui::kSecondary),
                 LV_ALIGN_BOTTOM_MID, 0, -ui::pt(48));
    lv_refr_now(nullptr);
    const uint32_t start = lv_tick_get();
    uint32_t touched = start;  // when the finger that is down went down
    // A finger that is down as the time ends has its second to the end.
    while (lv_tick_elaps(start) < 4000 || (forWatch() && gInput.touching())) {
        gInput.poll(50);
        if (gInput.held(KEY_VOLUMEDOWN) || gInput.everPressed(KEY_VOLUMEDOWN)) return true;
        if (!gInput.touching()) touched = lv_tick_get();
        else if (forWatch() && lv_tick_elaps(touched) >= 1000) return true;
    }
    return false;
}

// ---- LVGL on the host ----

uint32_t millis() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000u + t.tv_nsec / 1000000;
}

void flush(lv_display_t* d, const lv_area_t*, uint8_t* pixels) {
    if (lv_display_flush_is_last(d)) {
        gDisplay.present(reinterpret_cast<const uint32_t*>(pixels), gDisplay.width());
    }
    lv_display_flush_ready(d);
}

void readTouch(lv_indev_t*, lv_indev_data_t* data) {
    static bool owed = false;  // a tap shorter than a read: pressed now, released next
    bool down = gInput.touching();
    if (gInput.takeTap() && !down && !owed) {
        down = owed = true;
    } else {
        owed = false;
    }
    data->point.x = gInput.touchX();
    data->point.y = gInput.touchY();
    data->state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

}  // namespace

int main(int argc, char** argv) {
    bool forced = false, logo = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dir") && i + 1 < argc) gDir = argv[++i];
        else if (!strcmp(argv[i], "--bin") && i + 1 < argc) gBin = argv[++i];
        else if (!strcmp(argv[i], "--fonts") && i + 1 < argc) gFonts = argv[++i];
        else if (!strcmp(argv[i], "--show")) forced = true;
        else if (!strcmp(argv[i], "--logo")) logo = true;
    }
    signal(SIGPIPE, SIG_IGN);
    // For testing from adb: setprop igsi.recovery.show 1.
    forced |= GetProperty("igsi.recovery.show", "") == "1";
    if (gDir == "/data/igsi") gActive = igsi::systemFor(GetProperty("persist.igsi.system", "")).key;
    gMadeFor = &igsi::systemFor(GetProperty("ro.igsi.system.default", ""));
    settleActive();
    gFirstRun = !anyInstalled();
    // Opened first, so that a press while the screen is coming up counts.
    if (!logo) gInput.open(1, 1);
    // The logo lies under the recovery screen: it is what shows once that has ended.
    if (!gDisplay.open(logo ? "iGSILogo" : "iGSIRecovery", logo ? 0x3fffffff : 0x40000001))
        return 1;

    lv_init();
    lv_tick_set_cb(millis);
    lv_display_t* d = lv_display_create(gDisplay.width(), gDisplay.height());
    const size_t size = static_cast<size_t>(gDisplay.width()) * gDisplay.height() * 4;
    void* pixels = aligned_alloc(64, (size + 63) & ~63);
    lv_display_set_buffers(d, pixels, nullptr, size, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    lv_indev_t* touch = lv_indev_create();
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, readTouch);
    if (!ui::init(gDisplay.width(), gDisplay.height(), gFonts.c_str(), forWatch())) return 1;
    if (logo) {
        // Until iOS has drawn (igsi-display) or the menu is up; never for good.
        drawName();
        lv_refr_now(nullptr);
        const uint32_t start = millis();
        while (GetProperty("igsi.boot.ok", "").empty() && millis() - start < 180000)
            usleep(50000);
        gDisplay.close();
        return 0;
    }
    // iOS is not started on a phone that would not run it.
    const bool unfit = !gFirstRun && blocked(checks());
    if (!gFirstRun && !forced && !unfit && !recoveryAsked()) {
        gDisplay.close();
        return 0;
    }
    // The setup or the menu it is: the boot animation under it is only work now.
    SetProperty("service.bootanim.exit", "1");
    // Something the user can work with is up: init may count the boot (igsi-watch).
    if (!unfit) SetProperty("igsi.boot.ok", "recovery");
    lv_obj_clean(lv_screen_active());
    gInput.open(gDisplay.width(), gDisplay.height());
    // A finger wobbles more on a dense screen than LVGL's few pixels.
    lv_indev_set_scroll_limit(touch, ui::pt(8));
    if (unfit) checkScreen();
    else home();
    // What started the phone does not count.
    gInput.takePress(KEY_POWER);

    uint32_t refreshed = millis();
    while (!gQuit) {
        const uint32_t wait = lv_timer_handler();
        gInput.poll(wait > 15 ? 15 : static_cast<int>(wait));
        gSetup.poll();
        // Nothing else answers the power key here.
        if (gInput.takePress(KEY_POWER)) powerSheet();
        if (millis() - refreshed >= 500) {
            refreshed = millis();
            // A copy: it may show another screen, and so another refresh.
            auto f = gRefresh;
            if (f) f();
        }
    }
    gSetup.stop();
    gDisplay.close();
    return 0;
}
