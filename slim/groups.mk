# SPDX-License-Identifier: GPL-3.0-or-later
# The modules each slimming group leaves out of the image. slim.mk turns groups on;
# Android.mk makes a module per group that overrides these names. Only top-level modules
# belong here: their libraries drop out by themselves, and a library that something kept
# still needs must stay. Check a change with check.sh.

IGSI_SLIM_GROUPS := virt mainline media radios art framework fonts tools

# Virtual machines (pKVM). libavf.so, one of the libraries open to vendors, goes with them.
IGSI_SLIM_virt := \
    com.android.virt \
    com.android.compos \
    com.android.hardware.biometrics.fingerprint.virtual \

# Mainline APEXes that hold Java services and apps.
IGSI_SLIM_mainline := \
    com.android.adservices \
    com.android.apex.cts.shim.v1_prebuilt \
    com.android.appsearch \
    com.android.cellbroadcast \
    com.android.crashrecovery \
    com.android.devicelock \
    com.android.extservices \
    com.android.healthfitness \
    com.android.ipsec \
    com.android.mediaprovider \
    com.android.nfcservices \
    com.android.npumanager \
    com.android.ondevicepersonalization \
    com.android.permission \
    com.android.profiling \
    com.android.rkpd \
    com.android.scheduling \
    com.android.telephonycore \
    com.android.uprobestats \
    com.android.uwb \
    com.android.webapp \

# Software codecs, extractors and transcoding. Sound is PCM and does not use them. Neither does
# iOS's video (codecs/): it takes only the vendor's hardware codecs, with libmediandk and
# mediaserver from the system image, which no group may drop.
IGSI_SLIM_media := \
    com.android.media \
    com.android.media.swcodec \

# The Bluetooth stack and Wi-Fi's framework half. Bluetooth is planned and needs the first.
# Our Wi-Fi uses the vendor's supplicant, neither of these.
IGSI_SLIM_radios := \
    com.android.bt \
    com.android.wifi \

# The Java runtime.
IGSI_SLIM_art := \
    com.android.art \
    com.android.art.debug \
    app_process \
    dirty-image-objects \

# The Java framework, its resources, the shell commands written in Java, the JNI libraries
# only it loads and the last apps.
IGSI_SLIM_framework := \
    framework-minus-apex \
    framework-minus-apex-install-dependencies \
    framework-res \
    framework-graphics \
    framework-location \
    framework-ondeviceintelligence-platform \
    services \
    ext \
    telephony-common \
    ims-common \
    voip-common \
    org.lineageos.platform \
    org.lineageos.platform-res \
    org.apache.http.legacy \
    javax.obex \
    android.hidl.base-V1.0-java \
    android.hidl.manager-V1.0-java \
    android.test.base \
    android.test.mock \
    android.test.runner \
    com.android.future.usb.accessory \
    com.android.location.provider \
    com.android.media.remotedisplay \
    com.android.mediadrm.signer \
    com.android.nfc_extras \
    androidx.window.extensions \
    androidx.window.sidecar \
    SatelliteClient \
    am \
    appops \
    appwidget \
    bmgr \
    bu \
    content \
    device_config \
    dpm \
    hid \
    ime \
    incident-helper-cmd \
    input \
    locksettings \
    monkey \
    pm \
    requestsync \
    settings \
    sm \
    svc \
    telecom \
    tradeinmode \
    uiautomator \
    uinput \
    vr \
    wm \
    libandroid_servers \
    libalarm_jni \
    libaudioeffect_jni \
    libdrmframework_jni \
    libmedia_jni \
    libmonkey_jni \
    librs_jni \
    librtp_jni \
    libsoundpool \
    libvintf_jni \
    libFFTEm \
    libwebviewchromium_loader \
    libwebviewchromium_plat_support \
    hyph-data \
    Traceur \
    UsbDisableDebugger \

# Android's fonts (fonts.mk). iOS has its own, and Recovery carries Inter.
include device/igsi/slim/fonts.mk

# Comforts LineageOS adds for a shell. Not Android overhead; keep them while debugging.
IGSI_SLIM_tools := \
    bash \
    htop \
    nano \
    rsync \
    unrar \
    vim \
