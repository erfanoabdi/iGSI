// SPDX-License-Identifier: GPL-3.0-or-later
// mode.h: m igsi_wifi_mode_test, or with any C++17 compiler on its own.

#include <stdio.h>

#include <vector>

#include "mode.h"

enum class Type { STA, AP, P2P };
struct Limit {
    std::vector<Type> types;
};
struct Combination {
    std::vector<Limit> limits;
};
struct Mode {
    int id;
    std::vector<Combination> availableCombinations;
};

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

int main() {
    const Mode sta{0, {{{{{Type::STA}}, {{Type::P2P}}}}}}, ap{1, {{{{{Type::AP}}}}}};
    // One mode for everything, the station in the second combination's second limit.
    const Mode both{7, {{{{{Type::AP}}}}, {{{{Type::P2P}}, {{Type::AP, Type::STA}}}}}};
    auto pick = [](const std::vector<Mode>& modes) {
        const Mode* m = igsi::stationMode(modes, Type::STA);
        return m ? m->id : -1;
    };
    EXPECT(pick({}) == -1);
    EXPECT(pick({ap}) == -1);
    EXPECT(pick({{3, {}}}) == -1);
    EXPECT(pick({sta, ap}) == 0);
    EXPECT(pick({ap, sta}) == 0);
    EXPECT(pick({ap, both, sta}) == 7);
    printf(gFailed ? "%d failed\n" : "all passed\n", gFailed);
    return gFailed != 0;
}
