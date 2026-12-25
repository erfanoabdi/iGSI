# SPDX-License-Identifier: GPL-3.0-or-later
# Android apps left out of the image: without zygote none of them can run. This module
# installs nothing; it only overrides them.
LOCAL_PATH := $(call my-dir)

# init.vndk-nodef.rc: the stock GSI rule that reboots to the bootloader when the vendor declares no
# VNDK version, which no Android 15+ vendor does.
include $(CLEAR_VARS)
LOCAL_MODULE := IdroidRemovePackages
LOCAL_MODULE_CLASS := APPS
LOCAL_MODULE_TAGS := optional
LOCAL_OVERRIDES_PACKAGES := \
    init.vndk-nodef.rc \
    AccessibilityMenu \
    Aperture \
    AppSearchAiSealConfig \
    AudioFX \
    AvatarPicker \
    Backgrounds \
    BackupRestoreConfirmation \
    BasicDreams \
    BlockedNumberProvider \
    BluetoothMidiService \
    BookmarkProvider \
    Browser2 \
    BuiltInPrintService \
    CalendarProvider \
    CallLogBackup \
    Camelot \
    Camera2 \
    CameraExtensionsProxy \
    Canvas \
    CaptivePortalLogin \
    CarrierConfig \
    CarrierDefaultApp \
    CellBroadcastLegacyApp \
    CertInstaller \
    CompanionDeviceManager \
    Contacts \
    ContactsPicker \
    ContactsProvider \
    CredentialManager \
    CtsShimPrebuilt \
    CtsShimPrivPrebuilt \
    DeskClock \
    DeviceAsWebcam \
    DeviceDiagnostics \
    Dialer \
    DocumentsUI \
    DownloadProvider \
    DownloadProviderUi \
    DynamicSystemInstallationService \
    E2eeContactKeysProvider \
    EasterEgg \
    EmergencyInfo \
    Etar \
    ExactCalculator \
    ExternalStorageProvider \
    ExtShared \
    EyeDropper \
    FusedLocation \
    Glimpse \
    HTMLViewer \
    ImsServiceEntitlement \
    InputDevices \
    IntentResolver \
    Jelly \
    KeyChain \
    LatinIME \
    Launcher3QuickStep \
    LineageBlackTheme \
    LineageParts \
    LineageSettingsProvider \
    LineageSetupWizard \
    LiveWallpapersPicker \
    LocalTransport \
    ManagedProvisioning \
    messaging \
    MmsService \
    ModuleMetadata \
    MtpService \
    MusicFX \
    NetworkStack \
    ONS \
    PackageInstaller \
    PacProcessor \
    PartnerBookmarksProvider \
    PhotoTable \
    PrintRecommendationService \
    PrintSpooler \
    PrivateSpace \
    Profiles \
    Provision \
    ProxyHandler \
    QuickAccessWallet \
    QuickSearchBox \
    Recorder \
    SecureElement \
    Seedvault \
    Settings \
    SettingsIntelligence \
    SettingsProvider \
    SharedStorageBackup \
    Shell \
    SimAppDialog \
    SimpleDeviceConfig \
    SimpleSettingsConfig \
    SoundPicker \
    StatementService \
    Stk \
    StorageManager \
    SystemUI \
    Tag \
    TelecomShim \
    TelephonyProvider \
    TeleService \
    ThemePicker \
    ThemesStub \
    Twelve \
    Updater \
    UserDictionaryProvider \
    VpnDialogs \
    WallpaperBackup \
    WallpaperCropper \
    WAPPushManager \
    webview \

LOCAL_UNINSTALLABLE_MODULE := true
LOCAL_CERTIFICATE := PRESIGNED
LOCAL_SRC_FILES := /dev/null
include $(BUILD_PREBUILT)
