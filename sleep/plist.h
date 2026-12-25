// SPDX-License-Identifier: GPL-3.0-or-later
//
// A reader for Apple's binary property lists (bplist00), as far as schedule.h needs one. The
// input is the guest's: everything is bounds checked, and a bad file reads as null.
#pragma once

#include <stdint.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

namespace igsi::plist {

struct Value {
    enum Type { kNull, kBool, kInt, kReal, kDate, kString, kArray, kDict };
    Type type = kNull;
    int64_t integer = 0;  // kBool, kInt
    double real = 0;      // kReal; kDate: seconds since 2001-01-01 UTC
    std::string string;   // kString, ASCII (anything else is not looked for)
    std::vector<Value> array;
    std::map<std::string, Value> dict;

    // The member of a dictionary; null where there is none.
    const Value& get(const std::string& key) const {
        static const Value none;
        const auto it = dict.find(key);
        return it == dict.end() ? none : it->second;
    }
};

class Reader {
  public:
    explicit Reader(const std::string& data) : d_(data) {}

    Value read() {
        if (d_.size() < 40 || d_.compare(0, 8, "bplist00") != 0) return {};
        const size_t trailer = d_.size() - 32;
        offsetSize_ = byte(trailer + 6);
        refSize_ = byte(trailer + 7);
        objects_ = number(trailer + 8, 8);
        table_ = number(trailer + 24, 8);
        if (!offsetSize_ || offsetSize_ > 8 || !refSize_ || refSize_ > 8 || table_ > trailer ||
            objects_ > (trailer - table_) / offsetSize_) {
            return {};
        }
        Value v = object(number(trailer + 16, 8), 0);
        return ok_ ? v : Value{};
    }

  private:
    uint8_t byte(size_t at) const { return static_cast<uint8_t>(d_[at]); }

    uint64_t number(size_t at, size_t size) {
        if (size > 8 || at > d_.size() || size > d_.size() - at) {
            ok_ = false;
            return 0;
        }
        uint64_t n = 0;
        for (size_t i = 0; i < size; i++) n = n << 8 | byte(at + i);
        return n;
    }

    Value object(uint64_t index, int depth) {
        Value v;
        // The budget ends a file whose containers hold each other.
        if (!ok_ || index >= objects_ || depth > 16 || ++visited_ > 100000) {
            ok_ = false;
            return v;
        }
        size_t at = number(table_ + index * offsetSize_, offsetSize_);
        if (at >= table_) {
            ok_ = false;
            return v;
        }
        const uint8_t marker = byte(at++);
        const int kind = marker >> 4;
        uint64_t count = marker & 15;
        if (marker == 0x08 || marker == 0x09) {
            v.type = Value::kBool;
            v.integer = marker == 0x09;
            return v;
        }
        if (kind == 1) {
            v.type = Value::kInt;
            const size_t size = size_t(1) << count;
            v.integer = static_cast<int64_t>(number(size == 16 ? at + 8 : at, size == 16 ? 8 : size));
            return v;
        }
        if (marker == 0x22 || marker == 0x23 || marker == 0x33) {
            v.type = kind == 3 ? Value::kDate : Value::kReal;
            if (marker == 0x22) {
                const uint32_t bits = static_cast<uint32_t>(number(at, 4));
                float f;
                memcpy(&f, &bits, 4);
                v.real = f;
            } else {
                const uint64_t bits = number(at, 8);
                memcpy(&v.real, &bits, 8);
            }
            return v;
        }
        if (kind != 5 && kind != 0xA && kind != 0xD) return v;  // nothing looked for
        if (count == 15) {
            if (at >= table_ || byte(at) >> 4 != 1) {
                ok_ = false;
                return v;
            }
            const size_t size = size_t(1) << (byte(at) & 15);
            count = number(at + 1, size);
            at += 1 + size;
        }
        if (count > d_.size()) {
            ok_ = false;
            return v;
        }
        if (kind == 5) {
            if (at > d_.size() || count > d_.size() - at) {
                ok_ = false;
                return v;
            }
            v.type = Value::kString;
            v.string = d_.substr(at, count);
        } else if (kind == 0xA) {
            v.type = Value::kArray;
            for (uint64_t i = 0; i < count && ok_; i++) {
                v.array.push_back(object(number(at + i * refSize_, refSize_), depth + 1));
            }
        } else {
            v.type = Value::kDict;
            for (uint64_t i = 0; i < count && ok_; i++) {
                const Value key = object(number(at + i * refSize_, refSize_), depth + 1);
                v.dict[key.string] = object(number(at + (count + i) * refSize_, refSize_), depth + 1);
            }
        }
        return v;
    }

    const std::string& d_;
    size_t offsetSize_ = 0, refSize_ = 0;
    uint64_t objects_ = 0, table_ = 0, visited_ = 0;
    bool ok_ = true;
};

inline Value parse(const std::string& data) {
    return Reader(data).read();
}

}  // namespace igsi::plist
