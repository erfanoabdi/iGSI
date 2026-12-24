// SPDX-License-Identifier: GPL-3.0-or-later
// ADB from Recovery: the settings init applies (rootdir/init.idroid.rc), and the approval of
// computers, which is system_server's part where there is a framework.
#pragma once

#include <string>

namespace idroid::adb {

bool enabled();
bool wifi();
bool root();
// Whether a computer has to be approved: ro.adb.secure, which only the build sets.
bool authRequired();

void setEnabled(bool on);
void setWifi(bool on);
void setRoot(bool on);
// Removes every computer approved on this device. A key built into the image stays.
void forgetComputers();

// Listens for a computer asking to be approved, on adbd's socket, as system_server would.
class Approver {
public:
    ~Approver();
    // What the computer that waits for an answer calls itself and its key's fingerprint, or "".
    std::string poll();
    void answer(bool allow);

private:
    int mFd = -1;
    std::string mKey;
};

}  // namespace idroid::adb
