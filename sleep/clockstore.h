// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Clock app's alarms and timers. mobiletimerd keeps them in a Core Data store (iOS 27; its
// preferences file is only what it migrated from), local.sqlite in its system group container.
//
// The live database is never opened: ikernel's locks for the guest are not SQLite's on this
// side, and the last one to close a database in WAL mode folds the log into it. A copy of the
// file and its log is read instead, taken while neither changes.
//
// Whatever cannot be read is an error, never "no alarm": the caller then stays awake.
#pragma once

#include <dirent.h>
#include <fcntl.h>
#include <sqlite3.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <iterator>
#include <string>

#include "schedule.h"

namespace igsi::clockstore {

inline std::string readAll(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// mobiletimerd's container has a name of its own on every installation. "": none.
inline std::string find(const std::string& var) {
    const std::string groups = var + "containers/Shared/SystemGroup/";
    std::string found;
    DIR* dir = opendir(groups.c_str());
    if (!dir) return found;
    while (dirent* e = readdir(dir)) {
        if (e->d_name[0] == '.') continue;
        const std::string group = groups + e->d_name;
        const auto about =
                plist::parse(readAll(group + "/.com.apple.mobile_container_manager.metadata.plist"));
        if (about.get("MCMMetadataIdentifier").string != "systemgroup.com.apple.mobiletimerd") {
            continue;
        }
        const std::string db = group + "/Library/local.sqlite";
        if (access(db.c_str(), F_OK) == 0) found = db;
    }
    closedir(dir);
    return found;
}

// What tells one state of the database from another. Empty: no file, or one still changing.
inline std::string state(const std::string& db) {
    std::string s;
    for (const std::string& path : {db, db + "-wal"}) {
        struct stat st;
        if (stat(path.c_str(), &st) != 0) {
            if (path == db) return "";
            s += "none";
            continue;
        }
#ifdef __APPLE__
        const timespec t = st.st_mtimespec;
#else
        const timespec t = st.st_mtim;
#endif
        // Two writes in one tick of the file system's clock look like one.
        const time_t age = time(nullptr) - t.tv_sec;
        if (age >= 0 && age < 2) return "";
        s += std::to_string(st.st_ino) + ":" + std::to_string(st.st_size) + ":" +
             std::to_string(t.tv_sec) + "." + std::to_string(t.tv_nsec) + " ";
    }
    return s;
}

// Makes `copy` the database's present state. *copied is the state it has.
inline bool refresh(const std::string& db, const std::string& copy, std::string* copied) {
    const std::string before = state(db);
    if (before.empty()) return false;
    if (before == *copied) return true;
    copied->clear();
    unlink((copy + "-shm").c_str());
    unlink((copy + "-wal").c_str());
    for (const char* part : {"", "-wal"}) {
        if (*part && access((db + part).c_str(), F_OK) != 0) continue;
        const std::string data = readAll(db + part);
        std::ofstream out(copy + part, std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.close();
        if (!out) return false;
    }
    if (state(db) != before) return false;
    *copied = before;
    return true;
}

// A timer's ZFIRETIME, an NSKeyedArchiver's: a date for one that runs, else an interval.
// False if there is no date in it.
inline bool fireTime(const std::string& archive, time_t* at) {
    const plist::Value root = plist::parse(archive);
    for (const plist::Value& object : root.get("$objects").array) {
        const plist::Value& t = object.type == plist::Value::kDate ? object : object.get("NS.time");
        if ((t.type != plist::Value::kDate && t.type != plist::Value::kReal) ||
            !std::isfinite(t.real) || std::fabs(t.real) > 4e9) {
            continue;
        }
        *at = static_cast<time_t>(t.real + schedule::kEpoch2001);
        return true;
    }
    return false;
}

// The next alarm or timer in the copy, into *best with what is there already. The error, or
// null.
inline const char* next(const std::string& copy, time_t now, time_t* best) {
    sqlite3* db = nullptr;
    const char* error = nullptr;
    auto rows = [&](const char* sql, auto&& row) {
        sqlite3_stmt* s = nullptr;
        int r = error ? SQLITE_ERROR : sqlite3_prepare_v2(db, sql, -1, &s, nullptr);
        while (r == SQLITE_OK || r == SQLITE_ROW) {
            r = sqlite3_step(s);
            if (r == SQLITE_ROW) row(s);
        }
        if (r != SQLITE_DONE && !error) error = "iOS's alarms cannot be read";
        sqlite3_finalize(s);
    };
    if (sqlite3_open_v2(copy.c_str(), &db, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK) {
        error = "iOS's alarms cannot be opened";
    }
    // A repeating alarm's days are not read: it wakes the phone daily at its time, and on a day
    // off iOS does nothing and the phone sleeps again.
    rows("SELECT ZENABLED, ZHOUR, ZMINUTE, ZSNOOZEFIREDATE FROM ZMTCDALARM", [&](sqlite3_stmt* s) {
        if (sqlite3_column_type(s, 3) != SQLITE_NULL) {
            plist::Value v;
            v.type = plist::Value::kDate;
            v.real = sqlite3_column_double(s, 3);
            schedule::date(best, v, now);
        }
        if (!sqlite3_column_int(s, 0)) return;
        const int hour = sqlite3_column_int(s, 1), minute = sqlite3_column_int(s, 2);
        if (sqlite3_column_type(s, 1) != SQLITE_INTEGER ||
            sqlite3_column_type(s, 2) != SQLITE_INTEGER || hour < 0 || hour > 23 || minute < 0 ||
            minute > 59) {
            error = "an alarm of iOS's has no time";
            return;
        }
        schedule::earliest(best, schedule::nextAt(hour, minute, now), now);
    });
    rows("SELECT ZSTATE, ZFIRETIME FROM ZMTCDTIMER", [&](sqlite3_stmt* s) {
        const char* blob = static_cast<const char*>(sqlite3_column_blob(s, 1));
        time_t at;
        if (fireTime(blob ? std::string(blob, sqlite3_column_bytes(s, 1)) : "", &at)) {
            schedule::earliest(best, at, now);
        } else if (const int state = sqlite3_column_int(s, 0); state != 1 && state != 2) {
            error = "a timer of iOS's has no time";  // neither stopped nor paused
        }
    });
    // AlarmKit's, for other apps: in a form not known here.
    rows("SELECT 1 FROM ZAKCDALARM LIMIT 1", [&](sqlite3_stmt*) { error = "an app's alarm"; });
    sqlite3_close(db);
    return error;
}

}  // namespace igsi::clockstore
