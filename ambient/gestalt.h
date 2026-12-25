// SPDX-License-Identifier: GPL-3.0-or-later
// Numbers in the CacheExtra dictionary of iOS's MobileGestalt cache, a binary property list.
// Every other object is written back byte for byte.
#pragma once

#include <stdint.h>

#include <optional>
#include <string>
#include <vector>

namespace igsi::gestalt {

class Cache {
  public:
    // False: not a property list this reads whole, or without CacheExtra.
    bool parse(const std::string& file) {
        const auto* p = reinterpret_cast<const uint8_t*>(file.data());
        const size_t size = file.size();
        if (size < 8 + 32 || file.compare(0, 8, "bplist00") != 0) return false;
        const uint8_t* t = p + size - 32;
        const size_t offsetSize = t[6], refSize = t[7];
        const uint64_t count = big(t + 8, 8), table = big(t + 24, 8), end = size - 32;
        top_ = big(t + 16, 8);
        if (!offsetSize || offsetSize > 8 || !refSize || refSize > 8 || !count || count > size ||
            top_ >= count || table > end || count > (end - table) / offsetSize) {
            return false;
        }
        objects_.clear();
        for (uint64_t i = 0; i < count; i++) {
            const uint64_t at = big(p + table + i * offsetSize, offsetSize);
            Object o;
            if (at < 8 || !read(p, at, table, refSize, count, &o)) return false;
            objects_.push_back(std::move(o));
        }
        const std::optional<uint64_t> extra = find(top_, "CacheExtra");
        if (!extra || objects_[*extra].kind != 0xD) return false;
        extra_ = *extra;
        return true;
    }

    enum State { kAbsent, kNumber, kOther };
    // What CacheExtra has for the key; `value` is a number's (a boolean's 0 or 1).
    State get(const std::string& key, uint64_t* value) const {
        const std::optional<uint64_t> at = find(extra_, key);
        if (!at) return kAbsent;
        const std::string& b = objects_[*at].bytes;
        const uint8_t marker = b[0];
        if (marker == 0x08 || marker == 0x09) {
            *value = marker == 0x09;
        } else if (marker >> 4 == 1 && (marker & 15) <= 3) {
            *value = big(reinterpret_cast<const uint8_t*>(b.data()) + 1, b.size() - 1);
        } else {
            return kOther;
        }
        return kNumber;
    }

    // `value` absent: takes the key away. Up to 255.
    void set(const std::string& key, std::optional<uint8_t> value) {
        size_t i = 0;
        const size_t n = objects_[extra_].refs.size() / 2;
        while (i < n && objects_[objects_[extra_].refs[i]].bytes != string(key)) i++;
        if (!value) {
            if (i == n) return;
            auto& refs = objects_[extra_].refs;
            refs.erase(refs.begin() + n + i);
            refs.erase(refs.begin() + i);
            return;
        }
        const uint64_t v = intern(std::string{'\x10', char(*value)});
        if (i < n) {
            objects_[extra_].refs[n + i] = v;
            return;
        }
        const uint64_t k = intern(string(key));
        auto& refs = objects_[extra_].refs;
        refs.push_back(v);
        refs.insert(refs.begin() + n, k);
    }

    std::string write() const {
        const size_t refSize = width(objects_.size());
        std::string out = "bplist00";
        std::vector<uint64_t> offsets;
        for (const Object& o : objects_) {
            offsets.push_back(out.size());
            if (!o.kind) {
                out += o.bytes;
                continue;
            }
            const size_t n = o.kind == 0xD ? o.refs.size() / 2 : o.refs.size();
            out += header(o.kind, n);
            for (uint64_t r : o.refs) put(&out, r, refSize);
        }
        const uint64_t table = out.size();
        const size_t offsetSize = width(table);
        for (uint64_t at : offsets) put(&out, at, offsetSize);
        out.append(6, '\0');
        out += char(offsetSize);
        out += char(refSize);
        put(&out, objects_.size(), 8);
        put(&out, top_, 8);
        put(&out, table, 8);
        return out;
    }

  private:
    struct Object {
        uint8_t kind = 0;            // 0xA array, 0xC set, 0xD dictionary; 0: `bytes`
        std::string bytes;           // with the marker
        std::vector<uint64_t> refs;  // a dictionary's keys, then its values
    };
    std::vector<Object> objects_;
    uint64_t top_ = 0, extra_ = 0;

    static uint64_t big(const uint8_t* p, size_t n) {
        uint64_t v = 0;
        while (n--) v = v << 8 | *p++;
        return v;
    }
    static void put(std::string* out, uint64_t v, size_t n) {
        while (n--) *out += char(v >> (8 * n));
    }
    static size_t width(uint64_t v) { return v < 0x100 ? 1 : v < 0x10000 ? 2 : v >> 32 ? 8 : 4; }
    static std::string header(uint8_t kind, size_t n) {
        std::string h(1, char(kind << 4 | (n < 15 ? n : 15)));
        if (n >= 15) {
            const size_t w = width(n);
            h += char(0x10 | (w == 1 ? 0 : w == 2 ? 1 : w == 4 ? 2 : 3));
            put(&h, n, w);
        }
        return h;
    }
    static std::string string(const std::string& ascii) { return header(5, ascii.size()) + ascii; }

    // The object at `at`, all of it before `end`.
    static bool read(const uint8_t* p, uint64_t at, uint64_t end, size_t refSize, uint64_t count,
                     Object* o) {
        const uint64_t start = at;
        if (at >= end) return false;
        const uint8_t kind = p[at] >> 4;
        uint64_t n = p[at++] & 15, length;
        if (kind >= 4 && kind != 8 && n == 15) {
            if (at >= end || p[at] >> 4 != 1 || (p[at] & 15) > 3) return false;
            const size_t w = size_t(1) << (p[at++] & 15);
            if (w > end - at) return false;
            n = big(p + at, w);
            at += w;
        }
        if (n > end) return false;
        switch (kind) {
        case 0x0: length = 0; break;
        case 0x1: case 0x2: case 0x3: length = n > 4 ? end : uint64_t(1) << n; break;
        case 0x4: case 0x5: case 0x7: length = n; break;
        case 0x6: length = 2 * n; break;
        case 0x8: length = n + 1; break;
        case 0xA: case 0xC: case 0xD: {
            if (kind == 0xD) n *= 2;
            if (n > (end - at) / refSize) return false;
            for (uint64_t i = 0; i < n; i++) {
                o->refs.push_back(big(p + at + i * refSize, refSize));
                if (o->refs.back() >= count) return false;
            }
            o->kind = kind;
            return true;
        }
        default: return false;
        }
        if (length > end - at) return false;
        o->bytes.assign(reinterpret_cast<const char*>(p) + start, at - start + length);
        return true;
    }

    std::optional<uint64_t> find(uint64_t dictionary, const std::string& key) const {
        const Object& d = objects_[dictionary];
        if (d.kind != 0xD) return std::nullopt;
        const size_t n = d.refs.size() / 2;
        for (size_t i = 0; i < n; i++) {
            if (objects_[d.refs[i]].bytes == string(key)) return d.refs[n + i];
        }
        return std::nullopt;
    }

    uint64_t intern(const std::string& bytes) {
        for (size_t i = 0; i < objects_.size(); i++) {
            if (!objects_[i].kind && objects_[i].bytes == bytes) return i;
        }
        objects_.push_back({0, bytes, {}});
        return objects_.size() - 1;
    }
};

}  // namespace igsi::gestalt
