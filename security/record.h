// SPDX-License-Identifier: GPL-3.0-or-later
// A passcode's record on disk: ID in the records' directory, replaced only by a rename.
#pragma once
#include <dirent.h>
#include <fcntl.h>
#include <openssl/sha.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "protocol.h"

namespace igsi::keys {

using Bytes = std::vector<uint8_t>;

constexpr uint32_t kFirstUser = 990000;  // gatekeeper's user ids for us (README.md)
constexpr uint32_t kUsers = 100;
constexpr size_t kMaxHandle = 1024;
constexpr size_t kMaxSealed = 256;

struct Record {
    uint32_t slot = 0;
    uint64_t sid = 0;
    Bytes handle;  // gatekeeper's
    Bytes nonce, sealed;
    uint32_t user() const { return kFirstUser + slot; }
};

inline std::string hex(const uint8_t* p, size_t n) {
    std::string s;
    char b[3];
    for (size_t i = 0; i < n; ++i) {
        snprintf(b, sizeof b, "%02x", p[i]);
        s += b;
    }
    return s;
}

inline Bytes encode(const Record& r) {
    Bytes out;
    auto put = [&](const void* p, size_t n) {
        auto* b = static_cast<const uint8_t*>(p);
        out.insert(out.end(), b, b + n);
    };
    auto field = [&](const Bytes& b) {
        const uint32_t n = b.size();
        put(&n, 4);
        put(b.data(), b.size());
    };
    put("IGSIPC01", 8);
    put(&r.slot, 4);
    put(&r.sid, 8);
    field(r.handle);
    field(r.nonce);
    field(r.sealed);
    uint8_t sum[32];
    SHA256(out.data(), out.size(), sum);
    put(sum, sizeof sum);
    return out;
}

inline bool decode(const Bytes& in, Record* r) {
    if (in.size() < 8 + 12 + 12 + 32 || memcmp(in.data(), "IGSIPC01", 8)) return false;
    const size_t end = in.size() - 32;
    uint8_t sum[32];
    SHA256(in.data(), end, sum);
    if (memcmp(sum, in.data() + end, 32)) return false;
    size_t at = 8;
    auto get = [&](void* p, size_t n) {
        if (n > end - at) return false;
        memcpy(p, in.data() + at, n);
        at += n;
        return true;
    };
    auto field = [&](Bytes* b, size_t most) {
        uint32_t n;
        if (!get(&n, 4) || !n || n > most || n > end - at) return false;
        b->assign(in.data() + at, in.data() + at + n);
        at += n;
        return true;
    };
    return get(&r->slot, 4) && r->slot < kUsers && get(&r->sid, 8) && field(&r->handle, kMaxHandle) &&
           field(&r->nonce, 16) && field(&r->sealed, kMaxSealed) && at == end;
}

inline bool readFile(const std::string& path, Bytes* out) {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    out->assign(4096, 0);
    size_t n = 0;
    ssize_t r;
    while (n < out->size() && (r = TEMP_FAILURE_RETRY(read(fd, out->data() + n, out->size() - n))) > 0) n += r;
    close(fd);
    out->resize(n);
    return n > 0 && n < 4096;
}

inline bool syncDir(const std::string& dir) {
    int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = fsync(fd) == 0;
    close(fd);
    return ok;
}

// The new file, on the disk under its own name: rename puts it in use.
inline bool writeNew(const std::string& path, const Bytes& b) {
    unlink(path.c_str());
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    size_t n = 0;
    ssize_t r;
    while (n < b.size() && (r = TEMP_FAILURE_RETRY(write(fd, b.data() + n, b.size() - n))) > 0) n += r;
    bool ok = n == b.size() && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    if (!ok) unlink(path.c_str());
    return ok;
}

inline bool load(const std::string& path, Record* r) {
    Bytes b;
    return readFile(path, &b) && decode(b, r);
}

}  // namespace igsi::keys
