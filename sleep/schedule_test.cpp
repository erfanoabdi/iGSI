// SPDX-License-Identifier: GPL-3.0-or-later
//
// schedule.h, clockstore.h and counter.h against files built here. Runs on the build host:
//   c++ -std=c++17 schedule_test.cpp -lsqlite3 -o /tmp/t && /tmp/t
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <utime.h>

#include <memory>

#include "clockstore.h"
#include "counter.h"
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
        } else if (v.type == Value::kReal) {
            uint64_t bits;
            memcpy(&bits, &v.real, 8);
            o = char(0x23) + be(bits, 8);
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

// A database file, its log left beside it as by a program that still has it open.
static void sql(const std::string& path, const char* text) {
    sqlite3* db = nullptr;
    assert(sqlite3_open(path.c_str(), &db) == SQLITE_OK);
    assert(sqlite3_db_config(db, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, nullptr) == SQLITE_OK);
    char* error = nullptr;
    if (sqlite3_exec(db, text, nullptr, nullptr, &error) != SQLITE_OK) {
        puts(error);
        abort();
    }
    sqlite3_close(db);
}

static Value string(const char* s) {
    Value v;
    v.type = Value::kString;
    v.string = s;
    return v;
}

static void clockStore(time_t now) {
    char dir[] = "/tmp/igsi-sleep-XXXXXX";
    assert(mkdtemp(dir));
    const std::string var = std::string(dir) + "/";
    const std::string group = var + "containers/Shared/SystemGroup/1234";
    assert(clockstore::find(var).empty());
    assert(system(("mkdir -p " + group + "/Library " + var + "copy").c_str()) == 0);
    const std::string about = group + "/.com.apple.mobile_container_manager.metadata.plist";
    std::ofstream(about, std::ios::binary)
            << encode(dict({{"MCMMetadataIdentifier", string("systemgroup.com.apple.mobiletimerd")}}));
    assert(clockstore::find(var).empty());  // no database yet
    const std::string db = group + "/Library/local.sqlite", copy = var + "copy/clock.sqlite";
    // The columns read, as in iOS 27.2.1's.
    sql(db, "PRAGMA journal_mode=WAL;"
            "CREATE TABLE ZMTCDALARM (Z_PK INTEGER PRIMARY KEY, ZENABLED INTEGER, ZHOUR INTEGER,"
            " ZMINUTE INTEGER, ZSNOOZEFIREDATE TIMESTAMP);"
            "CREATE TABLE ZMTCDTIMER (Z_PK INTEGER PRIMARY KEY, ZSTATE INTEGER, ZFIRETIME BLOB);"
            "CREATE TABLE ZAKCDALARM (Z_PK INTEGER PRIMARY KEY, ZDATA BLOB);");
    assert(clockstore::find(var) == db);

    std::string copied;
    auto settle = [&] {  // the files as if last written `n` seconds ago
        static int n = 1000;
        const utimbuf t{time(nullptr) - n, time(nullptr) - n};
        n--;
        assert(utime(db.c_str(), &t) == 0);
        utime((db + "-wal").c_str(), &t);
    };
    auto next = [&](const char** error) {
        settle();
        assert(clockstore::refresh(db, copy, &copied));
        time_t best = schedule::kNever;
        *error = clockstore::next(copy, now, &best);
        return best;
    };
    const char* error;
    assert(!clockstore::refresh(db, copy, &copied));  // written just now
    assert(next(&error) == schedule::kNever && !error);
    // In the log only, so far.
    sql(db, "INSERT INTO ZMTCDALARM VALUES (1, 1, 9, 30, NULL), (2, 0, 8, 1, NULL)");
    struct stat st;
    assert(stat((db + "-wal").c_str(), &st) == 0 && st.st_size > 0);
    assert(next(&error) == now + 5400 && !error);
    assert(stat((db + "-wal").c_str(), &st) == 0 && st.st_size > 0);  // the original as it was
    // Snoozed.
    const std::string at = std::to_string(now + 540 - 978307200);
    sql(db, ("UPDATE ZMTCDALARM SET ZSNOOZEFIREDATE = " + at + " WHERE Z_PK = 2").c_str());
    assert(next(&error) == now + 540 && !error);

    // A stopped timer has an interval, a running one a date.
    auto hex = [](const std::string& s) {
        std::string out;
        char byte[3];
        for (unsigned char c : s) {
            snprintf(byte, sizeof byte, "%02x", c);
            out += byte;
        }
        return "x'" + out + "'";
    };
    auto archive = [&](const char* key, double n) {
        Value v;
        v.type = Value::kReal;
        v.real = n;
        return hex(encode(dict({{"$objects", array({string("$null"), dict({{key, v}})})}})));
    };
    sql(db, ("INSERT INTO ZMTCDTIMER VALUES (1, 1, " + archive("MTTimerTimeInterval", 900) + ")")
                    .c_str());
    assert(next(&error) == now + 540 && !error);
    sql(db, ("UPDATE ZMTCDTIMER SET ZSTATE = 3, ZFIRETIME = " +
             archive("NS.time", now + 300 - schedule::kEpoch2001)).c_str());
    assert(next(&error) == now + 300 && !error);

    // What is not understood is an error.
    sql(db, "UPDATE ZMTCDTIMER SET ZFIRETIME = x'00'");
    next(&error);
    assert(error);
    sql(db, "DELETE FROM ZMTCDTIMER; INSERT INTO ZAKCDALARM VALUES (1, x'00')");
    next(&error);
    assert(error);
    sql(db, "DELETE FROM ZAKCDALARM; UPDATE ZMTCDALARM SET ZHOUR = NULL");
    next(&error);
    assert(error);
    sql(db, "DROP TABLE ZMTCDALARM");
    next(&error);
    assert(error);
    std::ofstream(db, std::ios::binary | std::ios::trunc) << std::string(8192, 'x');
    next(&error);
    assert(error);
    assert(system((std::string("rm -r ") + dir).c_str()) == 0);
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

    assert(schedule::nextAt(9, 30, now) == now + 5400);
    assert(schedule::nextAt(7, 0, now) == now + 23 * 3600);  // tomorrow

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
    clockStore(now);

    // The counter at 26 MHz: on through a suspend of an hour, or not.
    const counter::Sample a{1000, 0, 0}, b{1000 + 26000000, 1000000000, 1000000000};
    const double rate = counter::rate(a, b);
    const int64_t hour = 3600ll * 1000000000;
    const counter::Sample on{b.ticks + 26000000ull * 3601, b.awake + 1000000000, b.boot + 1000000000 + hour};
    const counter::Sample still{b.ticks + 26000000, on.awake, on.boot};
    assert(!counter::stopped(b, on, rate) && counter::stopped(b, still, rate));
    assert(!counter::stopped(a, b, rate) && !counter::stopped(b, still, 0));
    puts("ok");
}
