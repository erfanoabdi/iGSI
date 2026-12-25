// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace igsi {

// Modes 8 (H.264, Camera's recordings) and 9 (HEVC, the screen iOS sends to an AirPlay
// receiver) of the camera socket, until the guest closes. The caller closes fd.
void serve_encoder(int fd, bool screen);

}  // namespace igsi
