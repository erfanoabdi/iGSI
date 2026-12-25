// SPDX-License-Identifier: GPL-3.0-or-later
// The records' rules, apart from Android's services, which are a Backend (keysd.cpp has the
// real one, record_test.cpp a stand-in).
#pragma once
#include <openssl/crypto.h>
#include <openssl/rand.h>

#include "record.h"

namespace igsi::keys {

struct Backend {
    virtual ~Backend() = default;
    // Whether both services answer, with secure hardware behind them.
    virtual bool available() = 0;
    // gatekeeper: with a handle and its passcode, the new one keeps the secure user id.
    virtual Status enrol(uint32_t user, const Bytes* handle, const Bytes* passcode, const Bytes& next,
                         Bytes* out, uint32_t* retry_ms) = 0;
    virtual uint64_t sid(uint32_t user) = 0;
    virtual void clearUser(uint32_t user) = 0;
    // keystore2: a key that works only with gatekeeper's token for the operation.
    virtual bool makeKey(const std::string& alias, uint64_t sid) = 0;
    virtual void deleteKey(const std::string& alias) = 0;
    virtual Status seal(const std::string& alias, uint32_t user, const Bytes& handle, const Bytes& passcode,
                        const Bytes& secret, Bytes* nonce, Bytes* sealed, uint32_t* retry_ms) = 0;
    virtual Status open(const std::string& alias, uint32_t user, const Bytes& handle, const Bytes& passcode,
                        const Bytes& nonce, const Bytes& sealed, Bytes* secret, uint32_t* retry_ms) = 0;
};

inline void wipe(Bytes& b) {
    if (!b.empty()) OPENSSL_cleanse(b.data(), b.size());
    b.clear();
}

class Vault {
  public:
    Vault(std::string dir, Backend& backend) : dir_(std::move(dir)), b_(backend) {}

    Reply handle(const Request& q) {
        Reply a{};
        a.status = kFailed;
        if (q.protocol != kProtocol || q.passcode_size > kMaxPasscode || q.next_size > kMaxPasscode) return a;
        if (q.op == kProbe) {
            a.status = b_.available() ? kOk : kNoHardware;
            return a;
        }
        const bool old = q.op == kChange || q.op == kVerify || q.op == kForget;
        const bool next = q.op == kEnrol || q.op == kChange;
        if ((old && !q.passcode_size) || (next && !q.next_size)) return a;
        Bytes passcode = digest(q.id, q.passcode, q.passcode_size);
        Bytes wanted = digest(q.id, q.next, q.next_size);
        Bytes secret;
        switch (q.op) {
            case kEnrol: a.status = enrol(q.id, wanted, &secret, &a.retry_ms); break;
            case kChange: a.status = change(q.id, passcode, wanted, &secret, &a.retry_ms); break;
            case kVerify: a.status = verify(q.id, passcode, &secret, &a.retry_ms); break;
            case kForget:
                a.status = verify(q.id, passcode, &secret, &a.retry_ms);
                if (a.status == kOk) forget(q.id);
                break;
        }
        if (a.status == kOk && q.op != kForget) memcpy(a.secret, secret.data(), kSecretSize);
        wipe(passcode);
        wipe(wanted);
        wipe(secret);
        return a;
    }

  private:
    std::string path(const uint8_t* id) const { return dir_ + "/" + hex(id, kIdSize); }
    static std::string alias(const uint8_t* id) { return "igsi_passcode_" + hex(id, kIdSize); }

    // What gatekeeper gets: always as long, so no HAL's limit matters.
    static Bytes digest(const uint8_t* id, const uint8_t* p, size_t n) {
        Bytes out(SHA512_DIGEST_LENGTH);
        SHA512_CTX c;
        SHA512_Init(&c);
        SHA512_Update(&c, "igsi-passcode-1", 15);
        SHA512_Update(&c, id, kIdSize);
        SHA512_Update(&c, p, n);
        SHA512_Final(out.data(), &c);
        OPENSSL_cleanse(&c, sizeof c);
        return out;
    }

    bool freeSlot(uint32_t* slot) const {
        bool used[kUsers] = {};
        DIR* d = opendir(dir_.c_str());
        if (!d) return false;
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            Record r;
            if (load(dir_ + "/" + e->d_name, &r)) used[r.slot] = true;
        }
        closedir(d);
        for (uint32_t i = 0; i < kUsers; ++i)
            if (!used[i]) {
                *slot = i;
                return true;
            }
        return false;
    }

    Status open(const uint8_t* id, const Record& r, const Bytes& passcode, Bytes* secret, uint32_t* retry_ms) {
        Status s = b_.open(alias(id), r.user(), r.handle, passcode, r.nonce, r.sealed, secret, retry_ms);
        if (s == kOk && secret->size() != kSecretSize) s = kFailed;
        if (s != kOk) wipe(*secret);
        return s;
    }

    // Writes the record beside the one in use, opens what the disk gives back, then renames.
    Status replace(const uint8_t* id, const Record& r, const Bytes& passcode, const Bytes& secret,
                   uint32_t* retry_ms) {
        const std::string next = path(id) + ".new";
        Record back;
        Bytes opened;
        Status s = kFailed;
        if (writeNew(next, encode(r)) && load(next, &back)) s = open(id, back, passcode, &opened, retry_ms);
        // A passcode just enrolled is never the wrong one: that is a fault here.
        if (s == kWrong || (s == kOk && opened != secret)) s = kFailed;
        wipe(opened);
        if (s == kOk && (rename(next.c_str(), path(id).c_str()) || !syncDir(dir_))) s = kFailed;
        if (s != kOk) unlink(next.c_str());
        return s;
    }

    Status enrol(const uint8_t* id, const Bytes& next, Bytes* secret, uint32_t* retry_ms) {
        if (!b_.available()) return kNoHardware;
        struct stat st;
        if (!lstat(path(id).c_str(), &st) || errno != ENOENT) return kFailed;  // never over a record
        Record r;
        if (!freeSlot(&r.slot)) return kFailed;
        Status s = b_.enrol(r.user(), nullptr, nullptr, next, &r.handle, retry_ms);
        if (s != kOk) return s == kWrong ? kFailed : s;
        secret->assign(kSecretSize, 0);
        r.sid = b_.sid(r.user());
        s = kFailed;
        if (r.sid && RAND_bytes(secret->data(), secret->size()) == 1 && b_.makeKey(alias(id), r.sid)) {
            s = b_.seal(alias(id), r.user(), r.handle, next, *secret, &r.nonce, &r.sealed, retry_ms);
            if (s == kOk) s = replace(id, r, next, *secret, retry_ms);
        }
        if (s != kOk) {
            // The rename may have gone through with only the directory's sync failing.
            unlink(path(id).c_str());
            b_.deleteKey(alias(id));
            b_.clearUser(r.user());
            return s == kWrong ? kFailed : s;
        }
        return kOk;
    }

    Status verify(const uint8_t* id, const Bytes& passcode, Bytes* secret, uint32_t* retry_ms) {
        Record r;
        if (!load(path(id), &r)) return kNoRecord;
        return open(id, r, passcode, secret, retry_ms);
    }

    Status change(const uint8_t* id, const Bytes& passcode, const Bytes& next, Bytes* secret,
                  uint32_t* retry_ms) {
        Status s = verify(id, passcode, secret, retry_ms);
        if (s != kOk) return s;
        Record r;
        if (!load(path(id), &r)) return kFailed;
        Bytes handle;
        s = b_.enrol(r.user(), &r.handle, &passcode, next, &handle, retry_ms);
        if (s != kOk) return s == kWrong ? kFailed : s;
        // A gatekeeper that gave the user a new id would leave the key shut to the new passcode.
        // replace() finds out before the old handle goes.
        r.handle = std::move(handle);
        return replace(id, r, next, *secret, retry_ms);
    }

    void forget(const uint8_t* id) {
        Record r;
        const bool known = load(path(id), &r);
        unlink(path(id).c_str());
        syncDir(dir_);
        b_.deleteKey(alias(id));
        if (known) b_.clearUser(r.user());
    }

    const std::string dir_;
    Backend& b_;
};

}  // namespace igsi::keys
