// SPDX-License-Identifier: GPL-3.0-or-later
// igsi-usdz FROM SCENE TO NAME: writes TO, a usdz of SCENE (a usda file) with all of the usdz FROM
// behind it. SCENE refers to FROM's first file, NAME: nothing is written where that is another file,
// or where TO is there already and not one of ours.
// igsi-usdz TO: takes such a file away.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <iterator>
#include <string>

constexpr char kName[] = "igsi-scene.usda";
constexpr uint32_t kLocal = 0x04034b50, kCentral = 0x02014b50, kEnd = 0x06054b50;
constexpr size_t kLocalSize = 30, kCentralSize = 46, kEndSize = 22, kAlign = 64;

static uint32_t get(const std::string& s, size_t at, int bytes) {
    uint32_t v = 0;
    for (int i = 0; i < bytes; i++) v |= uint32_t(uint8_t(s[at + i])) << (8 * i);
    return v;
}

static void put(std::string* s, uint32_t v, int bytes) {
    for (int i = 0; i < bytes; i++) *s += char(v >> (8 * i));
}

static uint32_t crc32(const std::string& s) {
    uint32_t c = ~0u;
    for (uint8_t b : s) {
        c ^= b;
        for (int i = 0; i < 8; i++) c = c >> 1 ^ (c & 1 ? 0xedb88320 : 0);
    }
    return ~c;
}

static bool readFile(const char* path, std::string* out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), {});
    return !in.bad();
}

// The first file's name; empty if this is no zip.
static std::string firstName(const std::string& zip) {
    if (zip.size() < kLocalSize || get(zip, 0, 4) != kLocal) return "";
    return zip.substr(kLocalSize, get(zip, 26, 2));
}

// Empty: not a usdz, whose files are all stored uncompressed.
static std::string join(std::string scene, const std::string& zip) {
    if (zip.size() < kEndSize) return "";
    const size_t end = zip.size() - kEndSize;  // a usdz has no comment
    if (get(zip, end, 4) != kEnd || get(zip, end + 20, 2) != 0) return "";
    const uint32_t count = get(zip, end + 10, 2), size = get(zip, end + 12, 4), start = get(zip, end + 16, 4);
    if (!count || count == 0xffff || start > end || size != end - start) return "";

    const std::string name = kName;
    // The scene's bytes, and the first file behind them, begin at a multiple of 64.
    const size_t used = kLocalSize + name.size();
    size_t extra = (kAlign - used % kAlign) % kAlign;
    if (extra && extra < 4) extra += kAlign;
    scene.append((kAlign - scene.size() % kAlign) % kAlign, '\n');
    const uint32_t shift = used + extra + scene.size();

    std::string about;  // the same in both headers
    put(&about, 0, 2 + 2);     // flags, stored
    put(&about, 0x00210000, 4);  // 1980-01-01
    put(&about, crc32(scene), 4);
    put(&about, scene.size(), 4);
    put(&about, scene.size(), 4);
    put(&about, name.size(), 2);

    std::string out;
    put(&out, kLocal, 4);
    put(&out, 10, 2);
    out += about;
    put(&out, extra, 2);
    out += name;
    if (extra) {
        put(&out, 0x1986, 2);  // the padding's tag in USD's own files
        put(&out, extra - 4, 2);
        out.append(extra - 4, '\0');
    }
    out += scene;
    out.append(zip, 0, start);
    const size_t central = out.size();
    put(&out, kCentral, 4);
    put(&out, 10, 2);
    put(&out, 10, 2);
    out += about;
    out.append(2 + 2 + 2 + 2 + 4 + 4, '\0');  // no extra, no comment, the file at 0
    out += name;
    size_t at = start;
    for (uint32_t i = 0; i < count; i++) {
        if (at + kCentralSize > end || get(zip, at, 4) != kCentral) return "";
        const size_t all = kCentralSize + get(zip, at + 28, 2) + get(zip, at + 30, 2) + get(zip, at + 32, 2);
        const uint32_t local = get(zip, at + 42, 4);
        if (all > end - at || get(zip, at + 10, 2) != 0 || local >= start) return "";
        out.append(zip, at, 42);
        put(&out, local + shift, 4);
        out.append(zip, at + kCentralSize, all - kCentralSize);
        at += all;
    }
    if (at != end) return "";
    const size_t length = out.size() - central;
    put(&out, kEnd, 4);
    put(&out, 0, 2 + 2);
    put(&out, count + 1, 2);
    put(&out, count + 1, 2);
    put(&out, length, 4);
    put(&out, central, 4);
    put(&out, 0, 2);
    return out;
}

static bool writeFile(const std::string& path, const std::string& data) {
    const std::string part = path + ".igsi";
    unlink(part.c_str());
    const int fd = open(part.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    bool ok = write(fd, data.data(), data.size()) == ssize_t(data.size());
    ok = fchmod(fd, 0644) == 0 && ok;
    ok = close(fd) == 0 && ok;
    if (ok && rename(part.c_str(), path.c_str()) == 0) return true;
    unlink(part.c_str());
    return false;
}

int main(int argc, char** argv) {
    if (argc != 2 && argc != 5) {
        fprintf(stderr, "usage: igsi-usdz FROM SCENE TO NAME | igsi-usdz TO\n");
        return 2;
    }
    const char* to = argv[argc == 2 ? 1 : 3];
    std::string there, zip, scene;
    struct stat st;
    const bool exists = lstat(to, &st) == 0;
    if (exists && (!S_ISREG(st.st_mode) || !readFile(to, &there) || firstName(there) != kName)) {
        return 0;  // iOS's own: this iPhone has the model
    }
    if (argc == 2) return !exists || unlink(to) == 0 ? 0 : 1;
    if (!readFile(argv[1], &zip) || !readFile(argv[2], &scene) || firstName(zip) != argv[4]) {
        fprintf(stderr, "igsi-usdz: %s is not the one known\n", argv[1]);
        if (exists) unlink(to);
        return 1;
    }
    const std::string out = join(scene, zip);
    if (out.empty()) {
        fprintf(stderr, "igsi-usdz: cannot read %s\n", argv[1]);
        return 1;
    }
    if (out == there) return 0;
    if (writeFile(to, out)) return 0;
    fprintf(stderr, "igsi-usdz: cannot write %s\n", to);
    return 1;
}
