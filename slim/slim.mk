# SPDX-License-Identifier: GPL-3.0-or-later
# Opt-in slimming, off unless IDROID_SLIM is set in the environment of the build:
#   IDROID_SLIM=all m systemimage             every group but radios and tools
#   IDROID_SLIM="virt mainline" m systemimage  only those (to bisect)
#   IDROID_SLIM="all radios tools" m ...      everything
# Groups: groups.mk, and daemons for the rc that can stop unused services.
include device/idroid/slim/groups.mk

idroid_slim := $(IDROID_SLIM)
ifneq ($(filter all,$(idroid_slim)),)
idroid_slim += virt mainline media art framework fonts daemons
endif
idroid_slim := $(sort $(filter-out all,$(idroid_slim)))

ifneq ($(filter-out $(IDROID_SLIM_GROUPS) daemons,$(idroid_slim)),)
$(error IDROID_SLIM: no such group: $(filter-out $(IDROID_SLIM_GROUPS) daemons,$(idroid_slim)))
endif

PRODUCT_PACKAGES += $(addprefix IdroidSlim-,$(filter $(IDROID_SLIM_GROUPS),$(idroid_slim)))
ifneq ($(filter daemons,$(idroid_slim)),)
PRODUCT_PACKAGES += init.idroid-slim.rc
endif
