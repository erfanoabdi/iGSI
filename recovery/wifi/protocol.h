// SPDX-License-Identifier: GPL-3.0-or-later
// How igsi-recovery asks igsi-wifi. One request per connection to the abstract socket
// kSocket, root only. A request is one line, its fields separated by tabs; SSIDs and
// passphrases go as hex, so that no byte of theirs can be a separator.
//
//   SCAN                       starts a scan
//   LIST                    -> NET <dbm> <open|psk|sae|eap|owe> <saved 0|1> <ssid> ... END
//   STATUS                  -> STATE <off|idle|connecting|obtaining|online|wrong-password|failed>
//                                    <ssid or -> <ipv4 or ->
//   CONNECT <ssid> <security> <passphrase or ->
//   FORGET <ssid>
//   JOIN <ssid> <security> <passphrase, 64 hex digits of key, or ->
//                           -> CONNECT that costs nothing where it fails: what was saved for the
//                              name is replaced only once the new one is joined, else the radio
//                              goes back to the saved networks
//   JOINED                  -> JOINED <none|pending|ok|wrong-password|failed>, the last JOIN
//   LINK                    -> LINK <bssid> <MHz> <dBm> <Mbit/s> <open|psk|sae|eap|owe>, or
//                              LINK - when not associated; a value the supplicant does not give is -
//   APS                     -> AP <bssid> <MHz> <dBm> <ssid> ... END, one per scanned BSSID
#pragma once

#include <string>

namespace igsi {

inline constexpr char kSocket[] = "igsi.wifi";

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

}  // namespace igsi
