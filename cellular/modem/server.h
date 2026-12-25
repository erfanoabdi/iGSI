// SPDX-License-Identifier: GPL-3.0-or-later
// The modem iOS's CommCenter drives: the daemon behind the services patches/idroid's ikernel
// publishes for an iPhone's baseband (its kernel/modem.h has the other half).
#pragma once
#include "dms.h"

namespace igsi::modem {

// What the radio HAL says the modem is. Any thread.
void setIdentity(const Identity& identity);

// Listens in the iPhone's root, on a thread of its own. Returns at once.
void start();

}  // namespace igsi::modem
