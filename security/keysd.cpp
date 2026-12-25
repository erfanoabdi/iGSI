// SPDX-License-Identifier: GPL-3.0-or-later
// igsi-keys: iOS's passcode on gatekeeperd and keystore2 (README.md). Both take an AIDL or a
// HIDL HAL, so nothing here depends on which the phone has.
//
//   igsi-keys DIR   answers on init's socket "igsi-keys", with the records in DIR
//   igsi-keys --check   whether this phone can keep a passcode
#define LOG_TAG "igsi-keys"

#include <aidl/android/hardware/security/keymint/ErrorCode.h>
#include <aidl/android/hardware/security/keymint/HardwareAuthenticatorType.h>
#include <aidl/android/hardware/security/keymint/SecurityLevel.h>
#include <aidl/android/system/keystore2/IKeystoreService.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/hardware/gatekeeper/1.0/IGatekeeper.h>
#include <android/hidl/manager/1.0/IServiceManager.h>
#include <android/service/gatekeeper/IGateKeeperService.h>
#include <binder/IServiceManager.h>
#include <cutils/sockets.h>
#include <hidl/ServiceManagement.h>
#include <log/log.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/time.h>

#include "vault.h"

using namespace igsi::keys;
namespace ks2 = aidl::android::system::keystore2;
namespace km = aidl::android::hardware::security::keymint;
namespace gk = android::service::gatekeeper;

namespace {

constexpr uid_t kIkernel = 2900;
constexpr int64_t kNamespace = 0;  // su_key in keystore2_key_contexts: ours is the su domain
constexpr int32_t kMacBits = 128;

km::KeyParameter param(km::Tag tag, km::KeyParameterValue v) { return {.tag = tag, .value = std::move(v)}; }

class Services : public Backend {
  public:
    bool available() override {
        if (ready_) return true;
        // gatekeeperd answers without a HAL too, with the same error as for a wrong passcode.
        if (!AServiceManager_isDeclared("android.hardware.gatekeeper.IGatekeeper/default") &&
            !hidlGatekeeper())
            return false;
        if (!gatekeeper() || !level()) return false;
        // A HAL that is only software, or none, shows in a key: made and thrown away.
        ready_ = makeKey("igsi_passcode_probe", 1);
        deleteKey("igsi_passcode_probe");
        return ready_;
    }

    Status enrol(uint32_t user, const Bytes* handle, const Bytes* passcode, const Bytes& next, Bytes* out,
                 uint32_t* retry_ms) override {
        auto g = gatekeeper();
        if (!g) return kNoHardware;
        gk::GateKeeperResponse r;
        std::optional<Bytes> h, p;
        if (handle) h = *handle;
        if (passcode) p = *passcode;
        const bool sent = g->enroll(user, h, p, next, &r).isOk();
        if (p) wipe(*p);
        if (!sent) return kFailed;
        const Status s = status(r, retry_ms);
        if (s == kOk) *out = r.payload();
        return s == kOk && (out->empty() || out->size() > kMaxHandle) ? kFailed : s;
    }

    uint64_t sid(uint32_t user) override {
        int64_t v = 0;
        auto g = gatekeeper();
        return g && g->getSecureUserId(user, &v).isOk() ? static_cast<uint64_t>(v) : 0;
    }

    void clearUser(uint32_t user) override {
        if (auto g = gatekeeper()) g->clearSecureUserId(user);
    }

    bool makeKey(const std::string& alias, uint64_t sid) override {
        auto l = level();
        if (!l) return false;
        using V = km::KeyParameterValue;
        const std::vector<km::KeyParameter> params = {
                param(km::Tag::ALGORITHM, V::make<V::algorithm>(km::Algorithm::AES)),
                param(km::Tag::KEY_SIZE, V::make<V::integer>(256)),
                param(km::Tag::PURPOSE, V::make<V::keyPurpose>(km::KeyPurpose::ENCRYPT)),
                param(km::Tag::PURPOSE, V::make<V::keyPurpose>(km::KeyPurpose::DECRYPT)),
                param(km::Tag::BLOCK_MODE, V::make<V::blockMode>(km::BlockMode::GCM)),
                param(km::Tag::PADDING, V::make<V::paddingMode>(km::PaddingMode::NONE)),
                param(km::Tag::MIN_MAC_LENGTH, V::make<V::integer>(kMacBits)),
                // No AUTH_TIMEOUT: a token is good for the one operation it was made for.
                param(km::Tag::USER_SECURE_ID, V::make<V::longInteger>(static_cast<int64_t>(sid))),
                param(km::Tag::USER_AUTH_TYPE,
                      V::make<V::hardwareAuthenticatorType>(km::HardwareAuthenticatorType::PASSWORD)),
        };
        ks2::KeyMetadata made;
        auto rc = l->generateKey(key(alias), std::nullopt, params, 0, {}, &made);
        if (!ok(rc, "generateKey")) return false;
        // keystore2 calls a software KeyMint the TEE's where there is no other.
        if (made.keySecurityLevel == km::SecurityLevel::TRUSTED_ENVIRONMENT ||
            made.keySecurityLevel == km::SecurityLevel::STRONGBOX) {
            for (const auto& a : made.authorizations)
                if (a.keyParameter.tag == km::Tag::USER_SECURE_ID &&
                    (a.securityLevel == km::SecurityLevel::TRUSTED_ENVIRONMENT ||
                     a.securityLevel == km::SecurityLevel::STRONGBOX))
                    return true;
        }
        ALOGE("the key's binding to the passcode is not in secure hardware");
        deleteKey(alias);
        return false;
    }

    void deleteKey(const std::string& alias) override {
        if (level()) ok(service_->deleteKey(key(alias)), "deleteKey");
    }

    Status seal(const std::string& alias, uint32_t user, const Bytes& handle, const Bytes& passcode,
                const Bytes& secret, Bytes* nonce, Bytes* sealed, uint32_t* retry_ms) override {
        return operate(alias, user, handle, passcode, secret, km::KeyPurpose::ENCRYPT, nonce, sealed, retry_ms);
    }

    Status open(const std::string& alias, uint32_t user, const Bytes& handle, const Bytes& passcode,
                const Bytes& nonce, const Bytes& sealed, Bytes* secret, uint32_t* retry_ms) override {
        Bytes n = nonce;
        return operate(alias, user, handle, passcode, sealed, km::KeyPurpose::DECRYPT, &n, secret, retry_ms);
    }

  private:
    // Whether the vendor declares a HIDL one: it may not have registered yet.
    static bool hidlGatekeeper() {
        using android::hidl::manager::V1_0::IServiceManager;
        const auto manager = android::hardware::defaultServiceManager();
        if (manager == nullptr) return false;
        return manager->getTransport(android::hardware::gatekeeper::V1_0::IGatekeeper::descriptor,
                                     "default")
                       .withDefault(IServiceManager::Transport::EMPTY) !=
               IServiceManager::Transport::EMPTY;
    }

    static ks2::KeyDescriptor key(const std::string& alias) {
        return {.domain = ks2::Domain::SELINUX, .nspace = kNamespace, .alias = alias, .blob = std::nullopt};
    }

    static bool ok(const ndk::ScopedAStatus& rc, const char* what) {
        if (rc.isOk()) return true;
        ALOGE("%s: exception %d, error %d", what, rc.getExceptionCode(), rc.getServiceSpecificError());
        return false;
    }

    static Status status(const gk::GateKeeperResponse& r, uint32_t* retry_ms) {
        switch (r.response_code()) {
            case gk::ResponseCode::OK: return kOk;
            case gk::ResponseCode::RETRY:
                *retry_ms = r.timeout() > 0 ? r.timeout() : 1000;
                return kWait;
            default: return kWrong;
        }
    }

    android::sp<gk::IGateKeeperService> gatekeeper() {
        // Asked for anew each time: gatekeeperd can have been restarted.
        return android::interface_cast<gk::IGateKeeperService>(
                android::defaultServiceManager()->checkService(
                        android::String16("android.service.gatekeeper.IGateKeeperService")));
    }

    std::shared_ptr<ks2::IKeystoreSecurityLevel> level() {
        if (level_ && AIBinder_isAlive(level_->asBinder().get())) return level_;
        level_ = nullptr;
        ndk::SpAIBinder binder(
                AServiceManager_checkService("android.system.keystore2.IKeystoreService/default"));
        service_ = ks2::IKeystoreService::fromBinder(binder);
        if (!service_ ||
            !ok(service_->getSecurityLevel(km::SecurityLevel::TRUSTED_ENVIRONMENT, &level_), "getSecurityLevel"))
            level_ = nullptr;
        return level_;
    }

    // Begins the operation, has gatekeeper check the passcode for its challenge (gatekeeperd
    // passes the token on to keystore2 itself), and finishes it.
    Status operate(const std::string& alias, uint32_t user, const Bytes& handle, const Bytes& passcode,
                   const Bytes& in, km::KeyPurpose purpose, Bytes* nonce, Bytes* out, uint32_t* retry_ms) {
        auto l = level();
        auto g = gatekeeper();
        if (!l || !g) return kNoHardware;
        using V = km::KeyParameterValue;
        std::vector<km::KeyParameter> params = {
                param(km::Tag::PURPOSE, V::make<V::keyPurpose>(purpose)),
                param(km::Tag::BLOCK_MODE, V::make<V::blockMode>(km::BlockMode::GCM)),
                param(km::Tag::PADDING, V::make<V::paddingMode>(km::PaddingMode::NONE)),
                param(km::Tag::MAC_LENGTH, V::make<V::integer>(kMacBits)),
        };
        if (purpose == km::KeyPurpose::DECRYPT)
            params.push_back(param(km::Tag::NONCE, V::make<V::blob>(*nonce)));
        ks2::CreateOperationResponse op;
        if (!ok(l->createOperation(key(alias), params, false, &op), "createOperation") || !op.iOperation)
            return kFailed;
        if (!op.operationChallenge) {
            ALOGE("the key asks for no passcode");
            op.iOperation->abort();
            return kFailed;
        }
        if (purpose == km::KeyPurpose::ENCRYPT) {
            nonce->clear();
            if (op.parameters)
                for (const auto& p : op.parameters->keyParameter)
                    if (p.tag == km::Tag::NONCE && p.value.getTag() == V::blob) *nonce = p.value.get<V::blob>();
            if (nonce->empty()) {
                op.iOperation->abort();
                return kFailed;
            }
        }
        gk::GateKeeperResponse r;
        Status s = kFailed;
        if (g->verifyChallenge(user, op.operationChallenge->challenge, handle, passcode, &r).isOk())
            s = status(r, retry_ms);
        if (s != kOk) {
            op.iOperation->abort();
            return s;
        }
        std::optional<Bytes> result;
        if (!ok(op.iOperation->finish(in, std::nullopt, &result), "finish") || !result) return kFailed;
        *out = std::move(*result);
        return kOk;
    }

    std::shared_ptr<ks2::IKeystoreService> service_;
    std::shared_ptr<ks2::IKeystoreSecurityLevel> level_;
    bool ready_ = false;
};

void serve(int fd, Vault& vault) {
    ucred peer{};
    socklen_t len = sizeof peer;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) || (peer.uid != kIkernel && peer.uid != 0)) return;
    const timeval limit{2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
    Request q;
    if (TEMP_FAILURE_RETRY(recv(fd, &q, sizeof q, 0)) == sizeof q) {
        Reply a = vault.handle(q);
        ALOGI("request %u: %u", q.op, a.status);
        send(fd, &a, sizeof a, MSG_NOSIGNAL);
        OPENSSL_cleanse(&a, sizeof a);
    }
    OPENSSL_cleanse(&q, sizeof q);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    // Passcodes pass through here: no core, no swap.
    prctl(PR_SET_DUMPABLE, 0);
    mlockall(MCL_CURRENT | MCL_FUTURE);
    ABinderProcess_setThreadPoolMaxThreadCount(0);
    Services services;
    if (!strcmp(argv[1], "--check")) return services.available() ? 0 : 1;
    const std::string dir = argv[1];
    if ((mkdir(dir.c_str(), 0700) && errno != EEXIST) || chmod(dir.c_str(), 0700)) {
        ALOGE("%s: %s", dir.c_str(), strerror(errno));
        return 1;
    }
    const int sock = android_get_control_socket("igsi-keys");
    if (sock < 0 || listen(sock, 8)) {
        ALOGE("no socket from init");
        return 1;
    }
    Vault vault(dir, services);
    for (;;) {
        const int fd = TEMP_FAILURE_RETRY(accept4(sock, nullptr, nullptr, SOCK_CLOEXEC));
        if (fd < 0) return 1;
        serve(fd, vault);
        close(fd);
    }
}
