// SPDX-License-Identifier: GPL-3.0-or-later
// How idroid-recovery asks idroid-wifi. One request per connection to the abstract socket
// kSocket, root only. A request is one line, its fields separated by tabs; SSIDs and
// passphrases go as hex, so that no byte of theirs can be a separator.
//
//   SCAN                       starts a scan
//   LIST                    -> NET <dbm> <open|psk|sae|eap|owe> <saved 0|1> <ssid> ... END
//   STATUS                  -> STATE <off|idle|connecting|obtaining|online|wrong-password|failed>
//                                    <ssid or -> <ipv4 or ->
//   CONNECT <ssid> <security> <passphrase or ->
//   FORGET <ssid>
//   LINK                    -> LINK <bssid> <MHz> <dBm> <Mbit/s>, or LINK - when not associated;
//                              a value the supplicant does not give is -
//   APS                     -> AP <bssid> <MHz> <dBm> <ssid> ... END, one per scanned BSSID
#pragma once

#include <string>

namespace idroid {

inline constexpr char kSocket[] = "idroid.wifi";

inline std::string toHex(const std::string& s) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (unsigned char c : s) {
        out += digits[c >> 4];
        out += digits[c & 15];
    }
    return out;
}

inline std::string fromHex(const std::string& s) {
    auto v = [](char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
    std::string out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out += static_cast<char>(v(s[i]) << 4 | v(s[i + 1]));
    return out;
}

}  // namespace idroid
