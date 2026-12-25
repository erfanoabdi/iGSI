// SPDX-License-Identifier: GPL-3.0-or-later
//
// call.h's Policy on audioserver. The call's sound stays in the vendor's audio HAL and DSP:
// audio policy routes the telephony devices (or a headset's) once the phone's state says so,
// whether the HAL is AIDL or HIDL. None of it passes through here.

#define LOG_TAG "igsi-audio-services"

#include "call_policy.h"

#include <log/log.h>
#include <media/AidlConversionCppNdk.h>
#include <media/AudioDeviceTypeAddr.h>
#include <media/AudioSystem.h>
#include <unistd.h>

namespace igsi::audio {

using namespace android;

namespace {

void check(const char* what, status_t status) {
    if (status != OK) ALOGW("%s: %s", what, statusToString(status).c_str());
}

void connectDevice(audio_devices_t type, const char* name, const std::string& address,
                   bool connected) {
    const bool input = audio_is_input_device(type);
    audio_port_v7 port = {};
    port.role = input ? AUDIO_PORT_ROLE_SOURCE : AUDIO_PORT_ROLE_SINK;
    port.type = AUDIO_PORT_TYPE_DEVICE;
    strlcpy(port.name, name, sizeof(port.name));
    port.ext.device.type = type;
    strlcpy(port.ext.device.address, address.c_str(), sizeof(port.ext.device.address));
    const auto aidl = legacy2aidl_audio_port_v7_AudioPort(port, input);
    if (!aidl.ok()) {
        ALOGE("the port of %s: %s", name, statusToString(aidl.error()).c_str());
        return;
    }
    // The vendor's policy has to declare the device: an error here means it does not.
    check((std::string(connected ? "connecting " : "disconnecting ") + name).c_str(),
          AudioSystem::setDeviceConnectionState(
                  connected ? AUDIO_POLICY_DEVICE_STATE_AVAILABLE
                            : AUDIO_POLICY_DEVICE_STATE_UNAVAILABLE,
                  aidl.value(), AUDIO_FORMAT_DEFAULT, false /* deviceSwitch */));
}

class AudioserverPolicy : public Policy {
    void phoneState(bool inCall) override {
        ALOGI("audio mode: %s", inCall ? "in call" : "normal");
        check("setPhoneState", AudioSystem::setPhoneState(
                                       inCall ? AUDIO_MODE_IN_CALL : AUDIO_MODE_NORMAL, getuid()));
    }

    void scoDevices(const std::string& address, bool connected) override {
        ALOGI("Bluetooth voice link %s", connected ? "up" : "down");
        constexpr char kName[] = "Bluetooth headset";
        connectDevice(AUDIO_DEVICE_OUT_BLUETOOTH_SCO_HEADSET, kName, address, connected);
        connectDevice(AUDIO_DEVICE_IN_BLUETOOTH_SCO_HEADSET, kName, address, connected);
    }

    void wiredDevices(const Wired& w, bool connected) override {
        ALOGI("%s %s", w.card >= 0 ? "USB audio" : "the jack", connected ? "in" : "out");
        if (w.card >= 0) {
            const std::string address = usbAddress(w.card, w.device);
            // A headset records too; what only plays may be headphones or speakers.
            connectDevice(w.usbMic ? AUDIO_DEVICE_OUT_USB_HEADSET : AUDIO_DEVICE_OUT_USB_DEVICE,
                          "USB audio", address, connected);
            if (w.usbMic) {
                connectDevice(AUDIO_DEVICE_IN_USB_HEADSET, "USB audio", address, connected);
            }
            return;
        }
        connectDevice(w.jack == kHeadset    ? AUDIO_DEVICE_OUT_WIRED_HEADSET
                      : w.jack == kLineOut ? AUDIO_DEVICE_OUT_LINE
                                           : AUDIO_DEVICE_OUT_WIRED_HEADPHONE,
                      "h2w", "", connected);
        if (w.jack == kHeadset) {
            connectDevice(AUDIO_DEVICE_IN_WIRED_HEADSET, "h2w", "", connected);
        }
    }

    void halParameters(const std::string& pairs) override {
        check(pairs.c_str(), AudioSystem::setParameters(String8(pairs.c_str())));
    }

    void prefer(Output output, const std::string& address) override {
        audio_attributes_t voice = AUDIO_ATTRIBUTES_INITIALIZER;
        voice.usage = AUDIO_USAGE_VOICE_COMMUNICATION;
        voice.content_type = AUDIO_CONTENT_TYPE_SPEECH;
        product_strategy_t strategy;
        const status_t status = AudioSystem::getProductStrategyFromAudioAttributes(voice, strategy);
        if (status != OK) {
            check("the strategy for calls", status);
            return;
        }
        if (output == Output::kDefault) {
            // An error where there was none to clear.
            AudioSystem::clearDevicesRoleForStrategy(strategy, DEVICE_ROLE_PREFERRED);
        } else {
            const audio_devices_t type = output == Output::kSco
                                                 ? AUDIO_DEVICE_OUT_BLUETOOTH_SCO_HEADSET
                                                 : AUDIO_DEVICE_OUT_SPEAKER;
            // No address matches the vendor's speaker, whatever it calls it.
            check(output == Output::kSco ? "preferring the headset" : "preferring the speaker",
                  AudioSystem::setDevicesRoleForStrategy(strategy, DEVICE_ROLE_PREFERRED,
                                                         {AudioDeviceTypeAddr(type, address)}));
        }
    }

    void micMute(bool muted) override {
        check(muted ? "muting the microphone" : "unmuting the microphone",
              AudioSystem::muteMicrophone(muted));
    }

    void voiceVolume(int index) override {
        for (audio_stream_type_t s : {AUDIO_STREAM_VOICE_CALL, AUDIO_STREAM_BLUETOOTH_SCO}) {
            check("call volume",
                  AudioSystem::setStreamVolumeIndex(s, index, false, AUDIO_DEVICE_OUT_DEFAULT));
        }
    }
};

}  // namespace

Policy& audioserverPolicy() {
    static AudioserverPolicy policy;
    return policy;
}

}  // namespace igsi::audio
