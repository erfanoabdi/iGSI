// SPDX-License-Identifier: GPL-3.0-or-later
// The modem iOS's CommCenter drives: the daemon behind the services patches/idroid's ikernel
// publishes for an iPhone's baseband (its kernel/modem.h has the other half).
#pragma once
#include <functional>

#include "dms.h"
#include "phone.h"

namespace igsi::modem {

// What the radio HAL says the modem is. Any thread.
void setIdentity(const Identity& identity);

// What it says of the SIM slots: clients that asked are told of a change. Any thread.
void setPhone(const Phone& phone);

// A message the network sent, as Backend::sendSms has one. Any thread.
void incomingSms(int slot, std::vector<uint8_t> pdu);

// Who dials and sends; to be set before start(), and to live as long.
void setBackend(Backend* backend);

// What iOS wants of mobile data. Any thread.
DataWish dataWish();

// Called, on the server's thread, when the wish has changed or the card's PIN state may have:
// to be set before start().
void setWake(std::function<void()> wake);

// Told of iOS's mute button, for the phone's microphone; to be set before start().
void setMuteListener(std::function<void(bool muted)> listener);

// Listens in the iPhone's root, on a thread of its own. Returns at once.
void start();

}  // namespace igsi::modem
