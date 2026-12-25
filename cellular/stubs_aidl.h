// SPDX-License-Identifier: GPL-3.0-or-later
// Made by gen_stubs.py; do not edit.
#pragma once
#include <aidl/android/hardware/radio/sim/BnRadioSimResponse.h>
#include <aidl/android/hardware/radio/sim/BnRadioSimIndication.h>
#include <aidl/android/hardware/radio/network/BnRadioNetworkResponse.h>
#include <aidl/android/hardware/radio/network/BnRadioNetworkIndication.h>
#include <aidl/android/hardware/radio/modem/BnRadioModemResponse.h>
#include <aidl/android/hardware/radio/modem/BnRadioModemIndication.h>
#include <aidl/android/hardware/radio/data/BnRadioDataResponse.h>
#include <aidl/android/hardware/radio/data/BnRadioDataIndication.h>
#include <aidl/android/hardware/radio/voice/BnRadioVoiceResponse.h>
#include <aidl/android/hardware/radio/voice/BnRadioVoiceIndication.h>
#include <aidl/android/hardware/radio/messaging/BnRadioMessagingResponse.h>
#include <aidl/android/hardware/radio/messaging/BnRadioMessagingIndication.h>

namespace igsi::stubs {

class SimResponse : public ::aidl::android::hardware::radio::sim::BnRadioSimResponse {
  public:
    virtual void onInfo(const ::aidl::android::hardware::radio::RadioResponseInfo&) {}
    ::ndk::ScopedAStatus acknowledgeRequest(int32_t) override { return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus areUiccApplicationsEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus changeIccPin2ForAppResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus changeIccPinForAppResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus enableUiccApplicationsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getAllowedCarriersResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::sim::CarrierRestrictions&, ::aidl::android::hardware::radio::sim::SimLockMultiSimPolicy) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getCdmaSubscriptionResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::string&, const std::string&, const std::string&, const std::string&, const std::string&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getCdmaSubscriptionSourceResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, ::aidl::android::hardware::radio::sim::CdmaSubscriptionSource) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getFacilityLockForAppResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getIccCardStatusResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::sim::CardStatus&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getImsiForAppResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::string&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getSimPhonebookCapacityResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::sim::PhonebookCapacity&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getSimPhonebookRecordsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus iccCloseLogicalChannelResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus iccIoForAppResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::sim::IccIoResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus iccOpenLogicalChannelResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t, const std::vector<uint8_t>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus iccTransmitApduBasicChannelResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::sim::IccIoResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus iccTransmitApduLogicalChannelResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::sim::IccIoResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus reportStkServiceIsRunningResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus requestIccSimAuthenticationResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::sim::IccIoResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendEnvelopeResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::string&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendEnvelopeWithStatusResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::sim::IccIoResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendTerminalResponseToSimResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setAllowedCarriersResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setCarrierInfoForImsiEncryptionResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setCdmaSubscriptionSourceResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setFacilityLockForAppResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setSimCardPowerResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setUiccSubscriptionResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus supplyIccPin2ForAppResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus supplyIccPinForAppResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus supplyIccPuk2ForAppResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus supplyIccPukForAppResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus supplySimDepersonalizationResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, ::aidl::android::hardware::radio::sim::PersoSubstate, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus updateSimPhonebookRecordsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus iccCloseLogicalChannelWithSessionInfoResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
};

class SimIndication : public ::aidl::android::hardware::radio::sim::BnRadioSimIndication {
  public:
    virtual void onType(::aidl::android::hardware::radio::RadioIndicationType) {}
    ::ndk::ScopedAStatus carrierInfoForImsiEncryption(::aidl::android::hardware::radio::RadioIndicationType in_info) override { onType(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus cdmaSubscriptionSourceChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, ::aidl::android::hardware::radio::sim::CdmaSubscriptionSource) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus simPhonebookChanged(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus simPhonebookRecordsReceived(::aidl::android::hardware::radio::RadioIndicationType in_type, ::aidl::android::hardware::radio::sim::PbReceivedStatus, const std::vector<::aidl::android::hardware::radio::sim::PhonebookRecordInfo>&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus simRefresh(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::sim::SimRefreshResult&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus simStatusChanged(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus stkEventNotify(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::string&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus stkProactiveCommand(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::string&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus stkSessionEnd(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus subscriptionStatusChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, bool) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus uiccApplicationsEnablementChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, bool) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
};

class NetworkResponse : public ::aidl::android::hardware::radio::network::BnRadioNetworkResponse {
  public:
    virtual void onInfo(const ::aidl::android::hardware::radio::RadioResponseInfo&) {}
    ::ndk::ScopedAStatus acknowledgeRequest(int32_t) override { return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getAllowedNetworkTypesBitmapResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getAvailableBandModesResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::vector<::aidl::android::hardware::radio::network::RadioBandMode>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getAvailableNetworksResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::vector<::aidl::android::hardware::radio::network::OperatorInfo>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getBarringInfoResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::network::CellIdentity&, const std::vector<::aidl::android::hardware::radio::network::BarringInfo>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getCdmaRoamingPreferenceResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, ::aidl::android::hardware::radio::network::CdmaRoamingType) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getCellInfoListResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::vector<::aidl::android::hardware::radio::network::CellInfo>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getDataRegistrationStateResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::network::RegStateResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getImsRegistrationStateResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool, ::aidl::android::hardware::radio::RadioTechnologyFamily) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getNetworkSelectionModeResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getOperatorResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::string&, const std::string&, const std::string&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getSignalStrengthResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::network::SignalStrength&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getSystemSelectionChannelsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::vector<::aidl::android::hardware::radio::network::RadioAccessSpecifier>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getVoiceRadioTechnologyResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, ::aidl::android::hardware::radio::RadioTechnology) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getVoiceRegistrationStateResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::network::RegStateResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus isNrDualConnectivityEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setAllowedNetworkTypesBitmapResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setBandModeResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setBarringPasswordResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setCdmaRoamingPreferenceResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setCellInfoListRateResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setIndicationFilterResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setLinkCapacityReportingCriteriaResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setLocationUpdatesResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setNetworkSelectionModeAutomaticResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setNetworkSelectionModeManualResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setNrDualConnectivityStateResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setSignalStrengthReportingCriteriaResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setSuppServiceNotificationsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setSystemSelectionChannelsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus startNetworkScanResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus stopNetworkScanResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus supplyNetworkDepersonalizationResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setUsageSettingResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getUsageSettingResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, ::aidl::android::hardware::radio::network::UsageSetting) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setEmergencyModeResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::network::EmergencyRegResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus triggerEmergencyNetworkScanResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus exitEmergencyModeResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus cancelEmergencyNetworkScanResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setNullCipherAndIntegrityEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus isNullCipherAndIntegrityEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus isN1ModeEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setN1ModeEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus isCellularIdentifierTransparencyEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setCellularIdentifierTransparencyEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setSecurityAlgorithmsUpdatedEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus isSecurityAlgorithmsUpdatedEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setSatellitePlmnResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setSatelliteEnabledForCarrierResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus isSatelliteEnabledForCarrierResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
};

class NetworkIndication : public ::aidl::android::hardware::radio::network::BnRadioNetworkIndication {
  public:
    virtual void onType(::aidl::android::hardware::radio::RadioIndicationType) {}
    ::ndk::ScopedAStatus barringInfoChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::network::CellIdentity&, const std::vector<::aidl::android::hardware::radio::network::BarringInfo>&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus cdmaPrlChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, int32_t) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus cellInfoList(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::vector<::aidl::android::hardware::radio::network::CellInfo>&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus currentLinkCapacityEstimate(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::network::LinkCapacityEstimate&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus currentPhysicalChannelConfigs(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::vector<::aidl::android::hardware::radio::network::PhysicalChannelConfig>&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus currentSignalStrength(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::network::SignalStrength&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus imsNetworkStateChanged(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus networkScanResult(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::network::NetworkScanResult&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus networkStateChanged(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus nitzTimeReceived(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::string&, int64_t, int64_t) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus registrationFailed(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::network::CellIdentity&, const std::string&, int32_t, int32_t, int32_t) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus restrictedStateChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, ::aidl::android::hardware::radio::network::PhoneRestrictedState) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus suppSvcNotify(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::network::SuppSvcNotification&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus voiceRadioTechChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, ::aidl::android::hardware::radio::RadioTechnology) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus emergencyNetworkScanResult(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::network::EmergencyRegResult&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus cellularIdentifierDisclosed(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::network::CellularIdentifierDisclosure&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus securityAlgorithmsUpdated(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::network::SecurityAlgorithmUpdate&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
};

class ModemResponse : public ::aidl::android::hardware::radio::modem::BnRadioModemResponse {
  public:
    virtual void onInfo(const ::aidl::android::hardware::radio::RadioResponseInfo&) {}
    ::ndk::ScopedAStatus acknowledgeRequest(int32_t) override { return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus enableModemResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getBasebandVersionResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::string&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getDeviceIdentityResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::string&, const std::string&, const std::string&, const std::string&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getHardwareConfigResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::vector<::aidl::android::hardware::radio::modem::HardwareConfig>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getModemActivityInfoResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::modem::ActivityStatsInfo&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getModemStackStatusResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getRadioCapabilityResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::modem::RadioCapability&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus nvReadItemResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::string&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus nvResetConfigResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus nvWriteCdmaPrlResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus nvWriteItemResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus requestShutdownResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendDeviceStateResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setRadioCapabilityResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::modem::RadioCapability&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setRadioPowerResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getImeiResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_responseInfo, const std::optional<::aidl::android::hardware::radio::modem::ImeiInfo>&) override { onInfo(in_responseInfo); return ::ndk::ScopedAStatus::ok(); }
};

class ModemIndication : public ::aidl::android::hardware::radio::modem::BnRadioModemIndication {
  public:
    virtual void onType(::aidl::android::hardware::radio::RadioIndicationType) {}
    ::ndk::ScopedAStatus hardwareConfigChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::vector<::aidl::android::hardware::radio::modem::HardwareConfig>&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus modemReset(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::string&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus radioCapabilityIndication(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::modem::RadioCapability&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus radioStateChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, ::aidl::android::hardware::radio::modem::RadioState) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus rilConnected(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus onImeiMappingChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::modem::ImeiInfo&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
};

class DataResponse : public ::aidl::android::hardware::radio::data::BnRadioDataResponse {
  public:
    virtual void onInfo(const ::aidl::android::hardware::radio::RadioResponseInfo&) {}
    ::ndk::ScopedAStatus acknowledgeRequest(int32_t) override { return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus allocatePduSessionIdResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus cancelHandoverResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus deactivateDataCallResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getDataCallListResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::vector<::aidl::android::hardware::radio::data::SetupDataCallResult>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getSlicingConfigResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::data::SlicingConfig&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus releasePduSessionIdResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setDataAllowedResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setDataProfileResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setDataThrottlingResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setInitialAttachApnResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setupDataCallResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::data::SetupDataCallResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus startHandoverResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus startKeepaliveResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::data::KeepaliveStatus&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus stopKeepaliveResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
};

class DataIndication : public ::aidl::android::hardware::radio::data::BnRadioDataIndication {
  public:
    virtual void onType(::aidl::android::hardware::radio::RadioIndicationType) {}
    ::ndk::ScopedAStatus dataCallListChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::vector<::aidl::android::hardware::radio::data::SetupDataCallResult>&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus keepaliveStatus(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::data::KeepaliveStatus&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus pcoData(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::data::PcoDataInfo&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus unthrottleApn(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::data::DataProfileInfo&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus slicingConfigChanged(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::data::SlicingConfig&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
};

class VoiceResponse : public ::aidl::android::hardware::radio::voice::BnRadioVoiceResponse {
  public:
    virtual void onInfo(const ::aidl::android::hardware::radio::RadioResponseInfo&) {}
    ::ndk::ScopedAStatus acceptCallResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus acknowledgeRequest(int32_t) override { return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus cancelPendingUssdResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus conferenceResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus dialResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus emergencyDialResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus exitEmergencyCallbackModeResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus explicitCallTransferResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getCallForwardStatusResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::vector<::aidl::android::hardware::radio::voice::CallForwardInfo>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getCallWaitingResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getClipResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, ::aidl::android::hardware::radio::voice::ClipStatus) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getClirResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getCurrentCallsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::vector<::aidl::android::hardware::radio::voice::Call>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getLastCallFailCauseResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::voice::LastCallFailCauseInfo&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getMuteResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getPreferredVoicePrivacyResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getTtyModeResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, ::aidl::android::hardware::radio::voice::TtyMode) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus handleStkCallSetupRequestFromSimResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus hangupConnectionResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus hangupForegroundResumeBackgroundResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus hangupWaitingOrBackgroundResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus isVoNrEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, bool) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus rejectCallResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendBurstDtmfResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendCdmaFeatureCodeResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendDtmfResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendUssdResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus separateConnectionResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setCallForwardResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setCallWaitingResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setClirResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setMuteResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setPreferredVoicePrivacyResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setTtyModeResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setVoNrEnabledResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus startDtmfResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus stopDtmfResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus switchWaitingOrHoldingAndActiveResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
};

class VoiceIndication : public ::aidl::android::hardware::radio::voice::BnRadioVoiceIndication {
  public:
    virtual void onType(::aidl::android::hardware::radio::RadioIndicationType) {}
    ::ndk::ScopedAStatus callRing(::aidl::android::hardware::radio::RadioIndicationType in_type, bool, const ::aidl::android::hardware::radio::voice::CdmaSignalInfoRecord&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus callStateChanged(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus cdmaCallWaiting(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::voice::CdmaCallWaiting&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus cdmaInfoRec(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::vector<::aidl::android::hardware::radio::voice::CdmaInformationRecord>&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus cdmaOtaProvisionStatus(::aidl::android::hardware::radio::RadioIndicationType in_type, ::aidl::android::hardware::radio::voice::CdmaOtaProvisionStatus) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus currentEmergencyNumberList(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::vector<::aidl::android::hardware::radio::voice::EmergencyNumber>&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus enterEmergencyCallbackMode(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus exitEmergencyCallbackMode(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus indicateRingbackTone(::aidl::android::hardware::radio::RadioIndicationType in_type, bool) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus onSupplementaryServiceIndication(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::voice::StkCcUnsolSsResult&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus onUssd(::aidl::android::hardware::radio::RadioIndicationType in_type, ::aidl::android::hardware::radio::voice::UssdModeType, const std::string&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus resendIncallMute(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus srvccStateNotify(::aidl::android::hardware::radio::RadioIndicationType in_type, ::aidl::android::hardware::radio::voice::SrvccState) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus stkCallControlAlphaNotify(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::string&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus stkCallSetup(::aidl::android::hardware::radio::RadioIndicationType in_type, int64_t) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
};

class MessagingResponse : public ::aidl::android::hardware::radio::messaging::BnRadioMessagingResponse {
  public:
    virtual void onInfo(const ::aidl::android::hardware::radio::RadioResponseInfo&) {}
    ::ndk::ScopedAStatus acknowledgeIncomingGsmSmsWithPduResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus acknowledgeLastIncomingCdmaSmsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus acknowledgeLastIncomingGsmSmsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus acknowledgeRequest(int32_t) override { return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus deleteSmsOnRuimResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus deleteSmsOnSimResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getCdmaBroadcastConfigResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::vector<::aidl::android::hardware::radio::messaging::CdmaBroadcastSmsConfigInfo>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getGsmBroadcastConfigResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::vector<::aidl::android::hardware::radio::messaging::GsmBroadcastSmsConfigInfo>&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus getSmscAddressResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const std::string&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus reportSmsMemoryStatusResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendCdmaSmsExpectMoreResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::messaging::SendSmsResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendCdmaSmsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::messaging::SendSmsResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendImsSmsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::messaging::SendSmsResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendSmsExpectMoreResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::messaging::SendSmsResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus sendSmsResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, const ::aidl::android::hardware::radio::messaging::SendSmsResult&) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setCdmaBroadcastActivationResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setCdmaBroadcastConfigResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setGsmBroadcastActivationResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setGsmBroadcastConfigResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus setSmscAddressResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus writeSmsToRuimResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus writeSmsToSimResponse(const ::aidl::android::hardware::radio::RadioResponseInfo& in_info, int32_t) override { onInfo(in_info); return ::ndk::ScopedAStatus::ok(); }
};

class MessagingIndication : public ::aidl::android::hardware::radio::messaging::BnRadioMessagingIndication {
  public:
    virtual void onType(::aidl::android::hardware::radio::RadioIndicationType) {}
    ::ndk::ScopedAStatus cdmaNewSms(::aidl::android::hardware::radio::RadioIndicationType in_type, const ::aidl::android::hardware::radio::messaging::CdmaSmsMessage&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus cdmaRuimSmsStorageFull(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus newBroadcastSms(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::vector<uint8_t>&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus newSms(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::vector<uint8_t>&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus newSmsOnSim(::aidl::android::hardware::radio::RadioIndicationType in_type, int32_t) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus newSmsStatusReport(::aidl::android::hardware::radio::RadioIndicationType in_type, const std::vector<uint8_t>&) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
    ::ndk::ScopedAStatus simSmsStorageFull(::aidl::android::hardware::radio::RadioIndicationType in_type) override { onType(in_type); return ::ndk::ScopedAStatus::ok(); }
};

}  // namespace igsi::stubs
