// The data from the player's ROM (rom_import.h). The files are written to <hash>.partial, which nothing reads
// (khdays::vfs::autodetect_data_root), and take their own name once all of them are whole.
#include "rom_import.h"

extern "C" {
#include "../../host/app/import_screen.h"
#include "../../host/screens/ui_text.h"
#include "../../host/posix/ps5.h"
#include "sha256.h"
}

#include "khdays/vfs/filesystem.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<unsigned char>;

constexpr const char *EXTRACTED = "data/extracted";
constexpr std::size_t CHUNK = 1024 * 1024;
constexpr std::size_t HEADER = 0x200;
constexpr std::size_t HEADER_FREE_END = 0x1000; // dumpers fill 0x200-0xfff differently and nothing loads it
constexpr std::uint64_t LARGEST = 512ull << 20; // the largest DS cartridge
constexpr float CHECK_SHARE = 0.4f;             // of the bar; the rest is the writing

// tools/supported_roms.json: each release's whole dump, and the same with 0x200-0xfff as zeroes
struct Release {
    const char *name, *whole, *header_free;
};
constexpr Release RELEASES[] = {
    {"Europe", "1ecf5e7a41a2ae48e7c5fd3f678e5a79e854d843f1a1fa3a952a41b14e51ec4f",
     "d9e103c6ccd39d5b91e44d865983badc5e2af1674db404b3768557712038a373"},
    {"USA", "3cbbe3f15b49fc26f43edaf0050899b3cc1091a25e7a496373409c7c8c6fd0cb",
     "f3ebe95bc6a4fb3b096cefc5cdb54147647889fa7f404818f91d1a226b35e34b"},
};

struct Closed {}; // the player closed the window

void show(int title, float done)
{
    if (!khdays_import_screen(title, TXT_IMPORT_LINE, nullptr, done)) {
        throw Closed{};
    }
}

[[noreturn]] void refuse(const std::string &what)
{
    throw std::runtime_error(what);
}

struct Close {
    void operator()(std::FILE *f) const { std::fclose(f); }
};
using File = std::unique_ptr<std::FILE, Close>;

File open_file(const fs::path &path, const char *mode)
{
    File f{std::fopen(path.string().c_str(), mode)};
    if (!f) {
        refuse(path.string() + ": " + std::strerror(errno));
    }
    return f;
}

std::uint32_t le32(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | static_cast<std::uint32_t>(p[3]) << 24;
}

struct Rom {
    fs::path path;
    std::uint64_t size;
    File file;

    void read(std::uint64_t at, void *out, std::size_t count)
    {
        if (at > size || count > size - at || std::fseek(file.get(), static_cast<long>(at), SEEK_SET) != 0 ||
            std::fread(out, 1, count, file.get()) != count) {
            refuse(path.string() + " could not be read");
        }
    }
    Bytes read(std::uint64_t at, std::size_t count)
    {
        if (at > size || count > size - at) {
            refuse(path.string() + " is cut short");
        }
        Bytes bytes(count);
        if (count != 0) {
            read(at, bytes.data(), count);
        }
        return bytes;
    }
};

std::string hex(KhdaysSha256 &s)
{
    unsigned char digest[32];
    char text[65];
    khdays_sha256_end(&s, digest);
    for (int i = 0; i < 32; ++i) {
        std::snprintf(text + 2 * i, 3, "%02x", digest[i]);
    }
    return text;
}

// The ROM's hash when it is a release the port knows, else empty. A trimmed dump is hashed with the cartridge's 0xff
// padding put back (tools/extract_data.py, whole_dump_sha256).
std::string known(Rom &rom)
{
    if (rom.size < HEADER_FREE_END || rom.size > LARGEST) {
        return {};
    }
    const Bytes header = rom.read(0, HEADER);
    if (std::memcmp(header.data() + 0x0c, "YKG", 3) != 0) {
        return {}; // another game: not worth reading whole
    }
    std::uint64_t whole = rom.size;
    if (header[0x14] <= 12) {
        const std::uint64_t capacity = 0x20000ull << header[0x14], used = le32(header.data() + 0x80);
        if (used >= HEADER && used <= rom.size && rom.size < capacity) {
            whole = capacity;
        }
    }
    KhdaysSha256 all, free_part;
    khdays_sha256_begin(&all);
    khdays_sha256_begin(&free_part);
    Bytes bytes(CHUNK);
    for (std::uint64_t at = 0; at < whole; at += bytes.size()) {
        bytes.assign(static_cast<std::size_t>(std::min<std::uint64_t>(CHUNK, whole - at)), 0xff);
        if (at < rom.size) {
            rom.read(at, bytes.data(), static_cast<std::size_t>(std::min<std::uint64_t>(bytes.size(), rom.size - at)));
        }
        khdays_sha256_add(&all, bytes.data(), bytes.size());
        if (at == 0) {
            std::memset(bytes.data() + HEADER, 0, HEADER_FREE_END - HEADER);
        }
        khdays_sha256_add(&free_part, bytes.data(), bytes.size());
        show(TXT_IMPORT_CHECKING, CHECK_SHARE * static_cast<float>(at) / static_cast<float>(whole));
    }
    const std::string hash = hex(all), header_free = hex(free_part);
    for (const Release &release : RELEASES) {
        if (hash == release.whole || header_free == release.header_free) {
            std::fprintf(stderr, "rom: %s is the game's release for %s\n", rom.path.string().c_str(), release.name);
            return hash;
        }
    }
    std::fprintf(stderr, "rom: %s is no release the port knows (sha256 %s)\n", rom.path.string().c_str(), hash.c_str());
    return {};
}

// The FNT's file names by id (its bytes are a known release's, checked by their hash).
void walk(const Bytes &fnt, unsigned dir, const std::string &prefix, std::vector<std::string> &names)
{
    const unsigned char *entry = &fnt.at(8 * (dir & 0xfff) + 7) - 7;
    std::size_t p = le32(entry);
    unsigned id = entry[4] | entry[5] << 8;
    while (const unsigned type = fnt.at(p++)) {
        const unsigned length = type & 0x7f;
        std::string name;
        for (unsigned i = 0; i < length; ++i) {
            name += static_cast<char>(fnt.at(p++));
        }
        if (type & 0x80) {
            const unsigned sub = fnt.at(p) | fnt.at(p + 1) << 8;
            p += 2;
            walk(fnt, sub, prefix + name + "/", names);
        } else {
            names.at(id++) = prefix + name;
        }
    }
}

void write_file(const fs::path &path, const unsigned char *data, std::size_t size)
{
    File f = open_file(path, "wb");
    if (std::fwrite(data, 1, size, f.get()) != size || std::fflush(f.get()) != 0) {
        refuse(path.string() + ": " + std::strerror(errno));
    }
}

void extract(Rom &rom, const std::string &hash)
{
    const fs::path place = fs::path(EXTRACTED) / hash.substr(0, 16), partial = place.string() + ".partial";
    std::set<fs::path> made;
    const auto folder = [&made](const fs::path &path) {
        if (made.insert(path).second) {
            fs::create_directories(path);
        }
    };
    folder(partial / "system");
    folder(partial / "nitrofs");

    const Bytes header = rom.read(0, HEADER);
    const auto field = [&header](std::size_t at) { return le32(header.data() + at); };
    const struct {
        const char *name;
        std::uint32_t at, size;
    } system[] = {
        {"header.bin", 0, HEADER},
        {"arm9.bin", field(0x20), field(0x2c)},
        {"arm7.bin", field(0x30), field(0x3c)},
        {"arm9_overlay_table.bin", field(0x50), field(0x54)},
        {"arm7_overlay_table.bin", field(0x58), field(0x5c)},
        {"fnt.bin", field(0x40), field(0x44)},
        {"fat.bin", field(0x48), field(0x4c)},
    };
    for (const auto &part : system) {
        if (part.size != 0) {
            const Bytes bytes = rom.read(part.at, part.size);
            write_file(partial / "system" / part.name, bytes.data(), bytes.size());
        }
    }

    const Bytes fnt = rom.read(field(0x40), field(0x44)), fat = rom.read(field(0x48), field(0x4c));
    std::vector<std::string> names(fat.size() / 8);
    walk(fnt, 0xf000, "", names);
    std::uint64_t total = 0, done = 0;
    for (std::size_t id = 0; id < names.size(); ++id) {
        total += le32(&fat[8 * id + 4]) - le32(&fat[8 * id]);
    }
    for (std::size_t id = 0; id < names.size(); ++id) {
        const std::uint32_t start = le32(&fat[8 * id]), end = le32(&fat[8 * id + 4]);
        if (names[id].empty()) {
            char unnamed[32];
            std::snprintf(unnamed, sizeof(unnamed), "_unnamed/file_%05u.bin", static_cast<unsigned>(id));
            names[id] = unnamed;
        }
        if (end < start) {
            refuse("the file table is damaged");
        }
        const fs::path path = partial / "nitrofs" / names[id];
        folder(path.parent_path());
        const Bytes bytes = rom.read(start, end - start);
        write_file(path, bytes.data(), bytes.size());
        done += bytes.size();
        show(TXT_IMPORT_EXTRACTING,
             CHECK_SHARE + (1.0f - CHECK_SHARE) * static_cast<float>(done) / static_cast<float>(std::max<std::uint64_t>(total, 1)));
    }
    fs::rename(partial, place);
    std::fprintf(stderr, "rom: %u files written to %s\n", static_cast<unsigned>(names.size()), place.string().c_str());
}

struct Found {
    fs::path path;
    std::uint64_t size;
    bool operator==(const Found &) const = default;
};

std::vector<Found> look_for_roms()
{
    std::vector<Found> found;
    std::error_code ec;
    for (fs::directory_iterator it(".", ec), end; !ec && it != end; it.increment(ec)) {
        std::string kind = it->path().extension().string();
        for (char &c : kind) {
            c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        }
        std::error_code one;
        const std::uint64_t size = kind == ".nds" ? fs::file_size(it->path(), one) : 0;
        if (kind == ".nds" && !one) {
            found.push_back({it->path().filename(), size});
        }
    }
    std::sort(found.begin(), found.end(), [](const Found &a, const Found &b) { return a.path < b.path; });
    return found;
}

// The first of `roms` the port knows, extracted. false: none is.
bool import_one_of(const std::vector<Found> &roms)
{
    for (const Found &found : roms) {
        Rom rom{found.path, found.size, open_file(found.path, "rb")};
        const std::string hash = known(rom);
        if (!hash.empty()) {
            extract(rom, hash);
            return true;
        }
    }
    return false;
}

// A line that stays on the screen until the player closes the program, or for a while where nothing shows it.
void stay(int line, const std::string &detail)
{
#if defined(__PROSPERO__)
    khdays_ps5_notify(detail.c_str());
#endif
    for (int i = 0; i < 300 && khdays_import_screen(TXT_IMPORT_EXTRACTING, line, detail.c_str(), -1.0f); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

int import()
{
    std::vector<Found> roms = look_for_roms();
#if defined(__PROSPERO__)
    // none, or none that is right: the player can put it there now. A file still arriving changes size: it is only
    // read once it has kept the same one for a while.
    std::vector<Found> refused;
    int steady = 100;
    // a title sees its folder as /app0, which says nothing to the player: its ID does
    const char *const title = khdays_ps5_title();
    const int waiting = title != nullptr ? TXT_IMPORT_WAITING_TITLE : TXT_IMPORT_WAITING;
    for (;;) {
        if (!roms.empty() && roms != refused && steady >= 30) {
            if (import_one_of(roms)) {
                return 1;
            }
            refused = roms;
        }
        std::error_code ec;
        const std::string detail = !refused.empty()   ? refused.front().path.string()
                                   : title != nullptr ? std::string(title)
                                                      : fs::current_path(ec).string();
        khdays_import_screen(TXT_IMPORT_EXTRACTING, refused.empty() ? waiting : TXT_IMPORT_UNKNOWN,
                             detail.c_str(), -1.0f);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::vector<Found> now = look_for_roms();
        steady = now == roms ? steady + 1 : 0;
        roms = std::move(now);
        if (roms.empty()) {
            refused.clear();
        }
    }
#else
    if (!roms.empty() && !import_one_of(roms)) {
        stay(TXT_IMPORT_UNKNOWN, roms.front().path.string());
        return 0;
    }
    return 1;
#endif
}

} // namespace

extern "C" int khdays_rom_import(void)
{
    int go_on = 0;
    if (khdays::vfs::autodetect_data_root()) {
        return 1;
    }
    std::fprintf(stderr, "rom: no extracted data: looking for the game's ROM (.nds) in the working folder\n");
    try {
        go_on = import();
    } catch (const Closed &) {
        std::fprintf(stderr, "rom: the window was closed\n");
    } catch (const std::exception &e) {
        std::fprintf(stderr, "rom: the data could not be made: %s\n", e.what());
        try {
            stay(TXT_IMPORT_FAILED, e.what());
        } catch (...) {
        }
    }
    khdays_import_screen_close();
    return go_on;
}
