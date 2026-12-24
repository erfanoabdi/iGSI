// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace igsi {

// Starts the binder threads the camera's callbacks arrive on.
void start_binder();
// What cameraserver asks system_server for and audio/services.cpp does not answer: the
// "processinfo" service, without which no camera opens.
void add_process_info();
// Tells cameraserver that user 0 is in front, as system_server does: until then it refuses
// every client that is not a system one. Again before each open, in case it restarted.
void allow_user();

}  // namespace igsi
