// SPDX-License-Identifier: GPL-3.0-or-later
// Between igsi-torch and igsi-camera. While a stream has the camera with the LED, Android's
// torch mode is not to be had: the stream's capture requests light the LED instead. igsi-camera
// connects, says which camera it streams (one byte of length, then the id) and keeps the
// connection for as long as it does. igsi-torch then sends one byte for each change iOS wants
// (1 on, 0 off), and igsi-camera one byte for what its requests now do.
#pragma once

namespace igsi::torch {

inline constexpr char kCameraSocket[] = "/data/igsi/tmp/torch-camera.sock";

}  // namespace igsi::torch
