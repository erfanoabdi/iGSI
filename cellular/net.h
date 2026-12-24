// SPDX-License-Identifier: GPL-3.0-or-later
// A data call as netd's default network, and iOS told of it, as igsi-wifi does for Wi-Fi.
#pragma once
#include "radio.h"

namespace igsi::cellular {

// Whether something else than mobile data gives the phone its network (Wi-Fi: recovery/wifi).
bool otherNetworkUp();

bool netUp(const DataCall& call);
void netDown(const std::string& ifname);
// Writes iOS's picture of the network again where something else has emptied it.
void netKeep(const DataCall& call);

}  // namespace igsi::cellular
