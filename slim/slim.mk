# SPDX-License-Identifier: GPL-3.0-or-later
# Opt-in slimming, off unless IGSI_SLIM is set in the environment of the build:
#   IGSI_SLIM=all m systemimage             every group but radios and tools
#   IGSI_SLIM="virt mainline" m systemimage  only those (to bisect)
#   IGSI_SLIM="all radios tools" m ...      everything
# Groups: groups.mk, and daemons for the rc that can stop unused services.
include device/igsi/slim/groups.mk

igsi_slim := $(IGSI_SLIM)
ifneq ($(filter all,$(igsi_slim)),)
igsi_slim += virt mainline media art framework fonts daemons
endif
igsi_slim := $(sort $(filter-out all,$(igsi_slim)))

ifneq ($(filter-out $(IGSI_SLIM_GROUPS) daemons,$(igsi_slim)),)
$(error IGSI_SLIM: no such group: $(filter-out $(IGSI_SLIM_GROUPS) daemons,$(igsi_slim)))
endif

PRODUCT_PACKAGES += $(addprefix IdroidSlim-,$(filter $(IGSI_SLIM_GROUPS),$(igsi_slim)))
ifneq ($(filter daemons,$(igsi_slim)),)
PRODUCT_PACKAGES += init.igsi-slim.rc
endif
