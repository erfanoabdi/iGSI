// SPDX-License-Identifier: GPL-3.0-or-later
// panelsupport.h: m igsi_panelsupport_test. With overlay directories as arguments it says what
// it reads from them.

#include <stdio.h>

#include "panelsupport.h"

using namespace igsi;

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

int main(int argc, char** argv) {
    if (argc > 1) {
        const PanelSupport s = argc > 2 ? readPanelSupport({argv[1], argv[2]})
                                        : readPanelSupport({argv[1]});
        printf("suspend %d, DOZE_SUSPEND %d\n", s.suspend, s.dozeSuspend);
        return 0;
    }
    EXPECT(!overlaid({}));
    EXPECT(overlaid({{0, 1, true}}));
    EXPECT(!overlaid({{0, 1, true}, {0, 2, false}}));
    EXPECT(!overlaid({{0, 2, false}, {0, 1, true}}));
    EXPECT(overlaid({{0, 2, false}, {1, 0, true}}));   // /odm over /vendor
    EXPECT(!overlaid({{0, 2, true}, {0, 2, false}}));  // equals that disagree
    EXPECT(overlaid({{0, 2, true}, {0, 2, true}}));
    EXPECT(overlaid({{0, 2, true}, {0, 2, false}, {0, 3, true}}));

    EXPECT(!panelSupport(false, false, true).suspend);
    EXPECT(!panelSupport(false, true, true).dozeSuspend);
    EXPECT(!panelSupport(true, true, false).suspend);
    EXPECT(!panelSupport(true, true, false).dozeSuspend);
    EXPECT(panelSupport(true, false, true).suspend);
    EXPECT(!panelSupport(true, false, true).dozeSuspend);
    EXPECT(panelSupport(true, true, true).dozeSuspend);
    printf(gFailed ? "%d failed\n" : "passed\n", gFailed);
    return gFailed != 0;
}
