// SPDX-License-Identifier: GPL-3.0-or-later
// What would stop iOS on this phone, as iDroid's app finds it (Setup.java, Gpu.java), and the
// firmware that is installed.
#pragma once

#include <string>
#include <vector>

namespace igsi {

enum class Level { kOk, kWarn, kFail };

struct Check {
    std::string name, result;
    Level level;
    std::string details;  // lines: what the phone lacks
};

// The processor, kernel, memory and storage: quick enough for every boot. `data` is
// /data/igsi, `dir` the system's directory, `needed` what installing it takes.
std::vector<Check> phoneChecks(const std::string& data, const std::string& dir, long long needed);
// What an install into `dir` has to itself: the free storage, and what is downloaded already.
long long availableFor(const std::string& data, const std::string& dir);
// Whether the GPU's host comes up on this GPU, with the drivers of the choice
// (persist.igsi.gpu_driver), and records in `dir` the one it came up with, which igsi-boot
// uses. Takes up to 20 seconds for each.
Check gpuCheck(const std::string& dir, const std::string& bin);
// The graphics drivers this phone can be given: "auto", "system", and the bundled ones that
// are for its GPU.
std::vector<std::string> gpuDrivers(const std::string& bin);
std::string gpuDriverName(const std::string& driver);

struct Firmware {
    std::string version, build;  // empty when there is none
};
Firmware installedFirmware(const std::string& dir);

}  // namespace igsi
