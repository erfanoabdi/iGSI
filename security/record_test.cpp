// SPDX-License-Identifier: GPL-3.0-or-later
//
// record.h and vault.h with a stand-in for gatekeeperd and keystore2, so neither a HIDL nor an
// AIDL HAL is tested here. m igsi_keys_test, or
//   c++ -std=c++20 record_test.cpp -lcrypto
#include "vault.h"

#undef NDEBUG
#include <assert.h>
#include <stdlib.h>

#include <map>

using namespace igsi::keys;

namespace {

struct Fake : Backend {
    struct User {
        uint64_t sid;
        std::map<Bytes, Bytes> handles;  // every handle ever given stays good, as with a real one
    };
    std::map<uint32_t, User> users;
    std::map<std::string, uint64_t> keys;
    uint64_t next_sid = 77;
    uint32_t wait_ms = 0;
    bool hardware = true, lose_sid = false, break_seal = false, break_open = false;
    int asked = 0;

    bool available() override { return hardware; }
    Status check(uint32_t user, const Bytes& handle, const Bytes& passcode, uint32_t* retry_ms) {
        ++asked;
        if (wait_ms) return *retry_ms = wait_ms, kWait;
        auto u = users.find(user);
        if (u == users.end() || !u->second.handles.count(handle)) return kWrong;
        return u->second.handles[handle] == passcode ? kOk : kWrong;
    }
    Status enrol(uint32_t user, const Bytes* handle, const Bytes* passcode, const Bytes& next, Bytes* out,
                 uint32_t* retry_ms) override {
        if (handle) {
            if (Status s = check(user, *handle, *passcode, retry_ms); s != kOk) return s;
            if (lose_sid) users[user].sid = next_sid++;
        } else {
            users[user] = {next_sid++, {}};
        }
        out->assign(58, 0);
        assert(RAND_bytes(out->data(), out->size()) == 1);
        users[user].handles[*out] = next;
        return kOk;
    }
    uint64_t sid(uint32_t user) override { return users.count(user) ? users[user].sid : 0; }
    void clearUser(uint32_t user) override { users.erase(user); }
    bool makeKey(const std::string& alias, uint64_t sid) override { return keys[alias] = sid, true; }
    void deleteKey(const std::string& alias) override { keys.erase(alias); }
    static Bytes flip(Bytes b) {
        for (auto& c : b) c ^= 0x5a;
        return b;
    }
    Status auth(const std::string& alias, uint32_t user, const Bytes& handle, const Bytes& passcode,
                uint32_t* retry_ms) {
        if (!keys.count(alias)) return kFailed;
        if (Status s = check(user, handle, passcode, retry_ms); s != kOk) return s;
        return keys[alias] == users[user].sid ? kOk : kFailed;
    }
    Status seal(const std::string& alias, uint32_t user, const Bytes& handle, const Bytes& passcode,
                const Bytes& secret, Bytes* nonce, Bytes* sealed, uint32_t* retry_ms) override {
        if (break_seal) return kFailed;
        nonce->assign(12, 1);
        *sealed = flip(secret);
        return auth(alias, user, handle, passcode, retry_ms);
    }
    Status open(const std::string& alias, uint32_t user, const Bytes& handle, const Bytes& passcode, const Bytes&,
                const Bytes& sealed, Bytes* secret, uint32_t* retry_ms) override {
        if (break_open) return kFailed;
        Status s = auth(alias, user, handle, passcode, retry_ms);
        if (s == kOk) *secret = flip(sealed);
        return s;
    }
};

Request ask(Op op, uint8_t id, const char* passcode, const char* next = "") {
    Request q{};
    q.protocol = kProtocol;
    q.op = op;
    memset(q.id, id, sizeof q.id);
    q.passcode_size = strlen(passcode);
    q.next_size = strlen(next);
    memcpy(q.passcode, passcode, q.passcode_size);
    memcpy(q.next, next, q.next_size);
    return q;
}

bool same(const Reply& a, const Reply& b) { return !memcmp(a.secret, b.secret, kSecretSize); }

int files(const std::string& dir) {
    int n = 0;
    DIR* d = opendir(dir.c_str());
    while (dirent* e = readdir(d)) n += e->d_name[0] != '.';
    closedir(d);
    return n;
}

}  // namespace

int main() {
    char tmp[] = "/tmp/igsi-keys.XXXXXX";
    assert(mkdtemp(tmp));
    const std::string dir = tmp;
    const std::string first = dir + "/" + std::string(32, '1');  // the record of id 0x11...
    Fake f;
    Vault v(dir, f);
    const Reply none{};

    assert(v.handle(ask(kProbe, 0, "")).status == kOk);
    f.hardware = false;
    assert(v.handle(ask(kProbe, 0, "")).status == kNoHardware);
    assert(v.handle(ask(kEnrol, 0x11, "", "1234")).status == kNoHardware && files(dir) == 0);
    f.hardware = true;
    assert(v.handle(ask(kVerify, 0x11, "1234")).status == kNoRecord);
    assert(v.handle(ask(kEnrol, 0x11, "", "")).status == kFailed);

    // A key that will not seal, or not open again, leaves nothing behind.
    for (bool* fault : {&f.break_seal, &f.break_open}) {
        *fault = true;
        Reply a = v.handle(ask(kEnrol, 0x11, "", "1234"));
        assert(a.status == kFailed && same(a, none));
        assert(files(dir) == 0 && f.keys.empty() && f.users.empty());
        *fault = false;
    }

    const Reply made = v.handle(ask(kEnrol, 0x11, "", "1234"));
    assert(made.status == kOk && !same(made, none));
    assert(f.users.count(kFirstUser) && files(dir) == 1);
    // Never over a record that is there.
    assert(v.handle(ask(kEnrol, 0x11, "", "9999")).status == kFailed);
    Reply a = v.handle(ask(kVerify, 0x11, "1234"));
    assert(a.status == kOk && same(a, made));
    a = v.handle(ask(kVerify, 0x11, "1235"));
    assert(a.status == kWrong && same(a, none));
    f.wait_ms = 30000;
    a = v.handle(ask(kVerify, 0x11, "1234"));
    assert(a.status == kWait && a.retry_ms == 30000 && same(a, none));
    f.wait_ms = 0;

    // A second install has its own user and secret.
    const Reply other = v.handle(ask(kEnrol, 0x22, "", "1234"));
    assert(other.status == kOk && !same(other, made) && f.users.count(kFirstUser + 1));

    // A change keeps the secret; the old passcode ends.
    assert(v.handle(ask(kChange, 0x11, "0000", "5678")).status == kWrong);
    a = v.handle(ask(kChange, 0x11, "1234", "5678"));
    assert(a.status == kOk && same(a, made));
    assert(v.handle(ask(kVerify, 0x11, "1234")).status == kWrong);
    assert(same(v.handle(ask(kVerify, 0x11, "5678")), made));

    // A gatekeeper that loses the secure user id on a change: found before the old handle goes.
    Bytes before, after;
    assert(readFile(first, &before));
    f.lose_sid = true;
    const uint64_t sid = f.users[kFirstUser].sid;
    a = v.handle(ask(kChange, 0x11, "5678", "0000"));
    assert(a.status == kFailed && same(a, none));
    assert(readFile(first, &after) && before == after);
    f.lose_sid = false;
    f.users[kFirstUser].sid = sid;
    assert(same(v.handle(ask(kVerify, 0x11, "5678")), made));

    // What a crash before the rename leaves is not read.
    assert(writeNew(first + ".new", {1, 2, 3}));
    assert(same(v.handle(ask(kVerify, 0x11, "5678")), made));
    assert(same(v.handle(ask(kChange, 0x11, "5678", "2468")), made));
    assert(same(v.handle(ask(kVerify, 0x11, "2468")), made));

    // Forgetting needs the passcode.
    assert(v.handle(ask(kForget, 0x11, "5678")).status == kWrong && files(dir) == 2);
    a = v.handle(ask(kForget, 0x11, "2468"));
    assert(a.status == kOk && same(a, none) && files(dir) == 1);
    assert(v.handle(ask(kVerify, 0x11, "2468")).status == kNoRecord);
    assert(v.handle(ask(kVerify, 0x22, "1234")).status == kOk);

    // A damaged record is no record, at every byte and length.
    const std::string second = dir + "/" + std::string(32, '2');
    Bytes good;
    Record r;
    assert(readFile(second, &good) && decode(good, &r));
    for (size_t i = 0; i < good.size(); ++i) {
        Bytes bad = good;
        bad[i] ^= 1;
        assert(!decode(bad, &r));
        assert(!decode(Bytes(good.begin(), good.begin() + i), &r));
    }

    // Requests that do not hold together are not taken to gatekeeper.
    const int asked = f.asked;
    Request q = ask(kVerify, 0x22, "1234");
    q.passcode_size = kMaxPasscode + 1;
    assert(v.handle(q).status == kFailed);
    q = ask(kVerify, 0x22, "1234");
    q.protocol = 0;
    assert(v.handle(q).status == kFailed);
    assert(v.handle(ask(kVerify, 0x22, "")).status == kFailed && f.asked == asked);

    assert(v.handle(ask(kForget, 0x22, "1234")).status == kOk && files(dir) == 0);
    assert(rmdir(tmp) == 0);
    puts("ok");
}
