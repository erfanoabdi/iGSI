// SPDX-License-Identifier: GPL-3.0-or-later
//
// schedule.h against property lists built here. Runs on the build host or the phone:
//   c++ -std=c++17 schedule_test.cpp -o /tmp/t && /tmp/t
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include <memory>

#include "schedule.h"

using namespace igsi;
using plist::Value;

// A bplist00 of v, with one-byte references.
static std::string encode(const Value& root) {
    std::vector<std::string> objects;
    auto be = [](uint64_t n, int size) {
        std::string s;
        for (int i = size - 1; i >= 0; i--) s += char(n >> (8 * i));
        return s;
    };
    auto head = [&](int kind, size_t count) {
        if (count < 15) return std::string(1, char(kind << 4 | count));
        return std::string(1, char(kind << 4 | 15)) + char(0x11) + be(count, 2);
    };
    auto add = [&](auto&& self, const Value& v) -> int {
        const size_t index = objects.size();
        objects.emplace_back();
        std::string o;
        if (v.type == Value::kBool) {
            o = char(v.integer ? 9 : 8);
        } else if (v.type == Value::kInt) {
            o = char(0x13) + be(v.integer, 8);
        } else if (v.type == Value::kDate) {
            uint64_t bits;
            memcpy(&bits, &v.real, 8);
            o = char(0x33) + be(bits, 8);
        } else if (v.type == Value::kString) {
            o = head(5, v.string.size()) + v.string;
        } else if (v.type == Value::kArray) {
            o = head(10, v.array.size());
            for (const Value& e : v.array) o += char(self(self, e));
        } else {
            o = head(13, v.dict.size());
            std::string keys, values;
            for (const auto& e : v.dict) {
                Value k;
                k.type = Value::kString;
                k.string = e.first;
                keys += char(self(self, k));
                values += char(self(self, e.second));
            }
            o += keys + values;
        }
        objects[index] = o;
        return index;
    };
    add(add, root);
    assert(objects.size() < 256);
    std::string out = "bplist00", table;
    for (const std::string& o : objects) {
        table += be(out.size(), 2);
        out += o;
    }
    const uint64_t at = out.size();
    out += table + std::string(6, 0) + char(2) + char(1) + be(objects.size(), 8) + be(0, 8) +
           be(at, 8);
    return out;
}

static Value integer(int64_t n, Value::Type t = Value::kInt) {
    Value v;
    v.type = t;
    v.integer = n;
    return v;
}
static Value when(time_t t) {
    Value v;
    v.type = Value::kDate;
    v.real = t - schedule::kEpoch2001;
    return v;
}
static Value dict(std::map<std::string, Value> m) {
    Value v;
    v.type = Value::kDict;
    v.dict = std::move(m);
    return v;
}
static Value array(std::vector<Value> a) {
    Value v;
    v.type = Value::kArray;
    v.array = std::move(a);
    return v;
}
static Value parsed(const Value& v) {
    return plist::parse(encode(v));
}

int main() {
    setenv("TZ", "UTC0", 1);
    tzset();
    const time_t now = 1800000000;  // 08:00:00 UTC
    assert(now % 86400 == 8 * 3600);

    // powerd: the earliest future wake; past ones and power-ons do not count.
    Value events = dict({
            {"wake", array({dict({{"time", when(now - 5)}}), dict({{"time", when(now + 900)}})})},
            {"wakepoweron", array({dict({{"time", when(now + 600)}})})},
            {"poweron", array({dict({{"time", when(now + 60)}})})},
    });
    assert(schedule::autoWake(parsed(events), now) == now + 600);
    assert(schedule::autoWake(parsed(dict({})), now) == schedule::kNever);

    auto alarm = [](bool on, int h, int m) {
        return dict({{"$MTAlarm", dict({{"MTAlarmEnabled", integer(on, Value::kBool)},
                                        {"MTAlarmHour", integer(h)},
                                        {"MTAlarmMinute", integer(m)}})}});
    };
    auto clock = [&](std::vector<Value> alarms, std::vector<Value> timers) {
        return schedule::clockApp(
                parsed(dict({{"MTAlarms", dict({{"MTAlarms", array(std::move(alarms))}})},
                             {"MTTimers", dict({{"MTTimers", array(std::move(timers))}})}})),
                now);
    };
    assert(clock({alarm(true, 9, 30)}, {}) == now + 5400);
    assert(clock({alarm(true, 7, 0)}, {}) == now + 23 * 3600);  // tomorrow
    assert(clock({alarm(false, 9, 0)}, {}) == schedule::kNever);
    assert(clock({alarm(true, 24, 0)}, {}) == schedule::kNever);
    const Value running = dict({{"$MTTimer", dict({{"MTTimerFireTime",
            dict({{"$MTTimerDate", dict({{"MTTimerDate", when(now + 300)}})}})}})}});
    const Value stopped = dict({{"$MTTimer", dict({{"MTTimerFireTime",
            dict({{"$MTTimerTimeInterval", dict({{"MTTimerTimeInterval", integer(900)}})}})}})}});
    assert(clock({alarm(true, 9, 30)}, {stopped, running}) == now + 300);
    assert(clock({}, {stopped}) == schedule::kNever);

    // Damaged files read as nothing, without reading past them.
    const std::string good = encode(events);
    for (size_t n = 0; n < good.size(); n++) {
        std::unique_ptr<std::string> cut(new std::string(good.substr(0, n)));
        assert(schedule::autoWake(plist::parse(*cut), now) == schedule::kNever);
    }
    for (size_t i = 8; i < good.size(); i++) {
        for (int bit = 0; bit < 8; bit++) {
            std::string bad = good;
            bad[i] ^= 1 << bit;
            plist::parse(bad);
        }
    }
    puts("ok");
}
