#include "manage.h"
#include "apk/zip.h"
#include "backend.h"
#include "host_paths.h"
#include "saves.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>

namespace fs = std::filesystem;

namespace Manage {

namespace {

const std::regex kStamp(R"(\d{4}-\d{2}-\d{2}_\d{2}-\d{2}-\d{2}(-\d+)?)");
const char* kSignature = ".thumbsons-signature";  // saves.cpp's note of what a backup holds
const char* kOlderSignature = ".springfield-signature";  // the same note, from before the app's new name

Pending g_pending;

const long long kMaxTown = 10LL * 1024 * 1024;  // the server's own limit for a town
const char* kIncoming = ".import-incoming.land";  // findTown's copy, beside the saves folder
const char* kWaiting = ".imported-town.land";     // in saves/: the town of a player who hasn't played yet
const std::regex kPlayerId(R"([A-Za-z0-9_-]+)");

fs::path incomingTown() {
    return fs::path(HostPaths::root()) / kIncoming;
}

bool endsWithLand(const std::string& name) {
    if(name.size() < 6)
        return false;
    std::string end = name.substr(name.size() - 5);
    std::transform(end.begin(), end.end(), end.begin(), ::tolower);
    return end == ".land";
}

// Hidden files, and the copies macOS adds to zips (__MACOSX/, ._name), are never towns.
bool hiddenPath(const std::string& path) {
    std::stringstream parts(path);
    std::string part;
    while(std::getline(parts, part, '/'))
        if(!part.empty() && (part[0] == '.' || part == "__MACOSX"))
            return true;
    return false;
}

// The towns in saves/: <id>/<id>.land.
std::vector<std::string> playerTowns() {
    std::vector<std::string> ids;
    fs::path saves = fs::path(HostPaths::root()) / "saves";
    std::error_code ec;
    for(auto& e : fs::directory_iterator(saves, ec)) {
        std::string n = e.path().filename().string();
        if(n != "backups" && std::regex_match(n, kPlayerId) && e.is_directory(ec) &&
           fs::is_regular_file(e.path() / (n + ".land"), ec))
            ids.push_back(n);
    }
    return ids;
}

std::string shortName(const std::string& p) {
    std::string s = p;
    while(s.size() > 1 && s.back() == '/')
        s.pop_back();
    return fs::path(s).filename().string();
}

long long sizeOf(const fs::path& p) {
    long long n = 0;
    std::error_code ec;
    if(fs::is_regular_file(fs::symlink_status(p, ec))) {
        auto size = fs::file_size(p, ec);
        return ec ? 0 : (long long)size;
    }
    for(auto it = fs::recursive_directory_iterator(p, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if(it->is_regular_file(ec))
            n += (long long)it->file_size(ec);
    return n;
}

std::string stampNow() {
    char name[64];
    time_t now = time(nullptr);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(name, sizeof(name), "%Y-%m-%d_%H-%M-%S", &tmv);
    return name;
}

std::string readAll(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

}  // namespace

std::vector<Backup> backups() {
    std::vector<Backup> out;
    fs::path dir = HostPaths::root() + "saves/backups";
    std::error_code ec;
    for(auto& e : fs::directory_iterator(dir, ec))
        if(e.is_directory() && std::regex_match(e.path().filename().string(), kStamp))
            out.push_back({e.path().filename().string(), sizeOf(e.path())});
    std::sort(out.begin(), out.end(), [](const Backup& a, const Backup& b) { return a.name > b.name; });
    return out;
}

bool restore(const std::string& name, std::string& error) {
    fs::path saves = HostPaths::root() + "saves";
    fs::path from = saves / "backups" / name;
    std::error_code ec;
    if(!std::regex_match(name, kStamp) || !fs::is_directory(from, ec)) {
        error = "There's no backup called " + name;
        return false;
    }
    // Copy the backup out first (backing up the town can push the oldest backup out), beside the saves folder so it
    // isn't part of that backup. Then swap: the town is never half restored.
    fs::path incoming = fs::path(HostPaths::root()) / ".restore-incoming";
    fs::path outgoing = fs::path(HostPaths::root()) / ".restore-outgoing";
    fs::remove_all(incoming, ec);
    fs::remove_all(outgoing, ec);
    std::error_code copyError;
    fs::copy(from, incoming, fs::copy_options::recursive, copyError);
    fs::remove(incoming / kSignature, ec);
    fs::remove(incoming / kOlderSignature, ec);
    if(copyError || !fs::exists(incoming / "users.db")) {
        fs::remove_all(incoming, ec);
        error = "The backup " + name + " can't be copied" +
                (copyError ? " (" + copyError.message() + ")" : std::string(" (it has no users.db)"));
        return false;
    }
    Saves::backup("before restoring a backup");
    fs::create_directories(outgoing, ec);
    std::vector<fs::path> moved, placed;
    auto undo = [&] {
        std::error_code e2;
        for(auto& p : placed)
            fs::remove_all(saves / p, e2);
        for(auto& p : moved)
            fs::rename(outgoing / p, saves / p, e2);
        fs::remove_all(incoming, e2);
        fs::remove_all(outgoing, e2);
    };
    for(auto& e : fs::directory_iterator(saves, ec)) {
        std::string n = e.path().filename().string();
        if(n == "backups")
            continue;
        fs::rename(e.path(), outgoing / n, ec);
        if(ec) {
            error = "Can't move " + n + " aside: " + ec.message();
            undo();
            return false;
        }
        moved.push_back(n);
    }
    for(auto& e : fs::directory_iterator(incoming, ec)) {
        std::string n = e.path().filename().string();
        fs::rename(e.path(), saves / n, ec);
        if(ec) {
            error = "Can't put " + n + " in place: " + ec.message();
            undo();
            return false;
        }
        placed.push_back(n);
    }
    fs::remove_all(incoming, ec);
    fs::remove_all(outgoing, ec);
    return true;
}

bool findTown(const std::string& input, TownFile& town, std::string& error) {
    town = TownFile{};
    town.from = input;
    fs::path staged = incomingTown();
    std::error_code ec;
    fs::remove(staged, ec);
    std::string name = shortName(input);
    std::string bytes;
    if(fs::is_directory(input, ec)) {
        std::vector<fs::path> found;
        for(auto it = fs::recursive_directory_iterator(input, fs::directory_options::skip_permission_denied, ec);
            !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            std::string rel = fs::relative(it->path(), input, ec).string();
            if(it->is_regular_file(ec) && endsWithLand(rel) && !hiddenPath(rel))
                found.push_back(it->path());
        }
        if(found.empty()) {
            error = "There's no town (a .land file) in " + name + ".";
            return false;
        }
        if(found.size() > 1) {
            error = name + " holds " + std::to_string(found.size()) + " towns. Choose one of its .land files.";
            return false;
        }
        if(fs::file_size(found[0], ec) > (uintmax_t)kMaxTown) {
            error = "The file is too big to be a town.";
            return false;
        }
        std::ifstream f(found[0], std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(f), {});
    } else if(fs::is_regular_file(input, ec)) {
        char head[4] = {};
        {
            std::ifstream f(input, std::ios::binary);
            f.read(head, 4);
        }
        if(memcmp(head, "PK\x03\x04", 4) == 0) {
            std::string zipError;
            auto zip = Apk::Zip::openFile(input, zipError);
            if(!zip) {
                error = name + " can't be read as a zip file (" + zipError + ").";
                return false;
            }
            std::vector<const Apk::ZipEntry*> found;
            for(auto& e : zip->entries())
                if(endsWithLand(e.name) && !hiddenPath(e.name))
                    found.push_back(&e);
            if(found.empty()) {
                error = "There's no town (a .land file) in " + name + ".";
                return false;
            }
            if(found.size() > 1) {
                error = name + " holds " + std::to_string(found.size()) + " towns. Unzip it and choose one of its .land files.";
                return false;
            }
            if(found[0]->size > (uint64_t)kMaxTown) {
                error = "The file is too big to be a town.";
                return false;
            }
            if(!zip->read(*found[0], bytes, zipError)) {
                error = "The town in " + name + " can't be read (" + zipError + ").";
                return false;
            }
        } else {
            if(fs::file_size(input, ec) > (uintmax_t)kMaxTown) {
                error = "The file is too big to be a town.";
                return false;
            }
            std::ifstream f(input, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(f), {});
        }
    } else {
        error = "There's nothing at " + name + ".";
        return false;
    }
    fs::create_directories(staged.parent_path(), ec);  // a new install has no data folder yet
    {
        std::ofstream out(staged, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), (std::streamsize)bytes.size());
        if(!out) {
            fs::remove(staged, ec);
            error = "Can't copy the town into the data folder.";
            return false;
        }
    }
    Backend::TownCheck check;
    if(!Backend::checkTown(staged.string(), check, error) || !check.ok) {
        if(error.empty())
            error = name + ": " + check.problem;
        fs::remove(staged, ec);
        return false;
    }
    town.level = check.level;
    town.buildings = check.buildings;
    return true;
}

void forgetTown() {
    std::error_code ec;
    fs::remove(incomingTown(), ec);
}

bool importTown(bool& waiting, std::string& error) {
    waiting = false;
    fs::path staged = incomingTown();
    fs::path saves = fs::path(HostPaths::root()) / "saves";
    std::error_code ec;
    if(!fs::is_regular_file(staged, ec)) {
        error = "There's no town to import.";
        return false;
    }
    std::vector<std::string> towns = playerTowns();
    if(towns.size() > 1) {
        error = "There's more than one town here, so it isn't clear which one to replace.";
        return false;
    }
    Saves::backup("before importing a town");
    fs::path dest;
    if(towns.empty()) {
        waiting = true;
        fs::create_directories(saves, ec);
        dest = saves / kWaiting;
    } else {
        dest = saves / towns[0] / (towns[0] + ".land");
    }
    fs::rename(staged, dest, ec);  // one step: the town is the old one or the new one, never half of each
    if(ec) {
        error = "Can't put the town in place: " + ec.message();
        return false;
    }
    return true;
}

bool setUpAgain(std::string& movedTo, std::string& error) {
    std::string root = HostPaths::root();
    fs::path dest = fs::path(root) / "previous-setup" / stampNow();
    std::error_code ec;
    fs::create_directories(dest, ec);
    if(ec) {
        error = "Can't make " + dest.string() + ": " + ec.message();
        return false;
    }
    for(const char* part : {"apk", "game"}) {
        fs::path p = fs::path(root) / part;
        if(!fs::exists(p, ec))
            continue;
        fs::rename(p, dest / part, ec);
        if(ec) {
            error = std::string("Can't move ") + part + "/ aside: " + ec.message();
            return false;
        }
    }
    movedTo = dest.string();
    return true;
}

GameFile gameFile() {
    GameFile g;
    std::error_code ec;
    auto add = [&](const fs::path& p, const std::string& as) {
        if(!fs::exists(fs::symlink_status(p, ec)))
            return;
        g.parts.push_back({p.string(), as});
        g.bytes += sizeOf(p);
    };
    fs::path root = HostPaths::root();
    // The game file (its split parts too) at the top, so the folder in the Trash, dropped on the launcher, sets the
    // game up again.
    for(const auto& e : fs::directory_iterator(root / "apk", ec))
        add(e.path(), e.path().filename().string());
    add(root / "game", "game");
    add(root / "previous-setup", "previous-setup");
    std::string content = HostPaths::contentDir();
    while(content.size() > 1 && content.back() == '/')
        content.pop_back();
    add(content, "content");
    // The game's own: its downloaded packages, the core and audio packages the host unpacks from the game file (their
    // markers too, so they're unpacked again), and its notes of which content it has.
    fs::path files = fs::path(HostPaths::dataDir()) / "files";
    for(const char* n : {"dlc", "DOWNLOADCACHE", "dlcindexcodesave", "core", "audio"})
        add(files / n, std::string("game's content/") + n);
    for(const auto& e : fs::directory_iterator(files, ec)) {
        std::string n = e.path().filename().string();
        for(const char* marker : {".thumbsons-core-", ".springfield-core-", ".thumbsons-audio-", ".springfield-audio-"})
            if(n.rfind(marker, 0) == 0)
                add(e.path(), "game's content/" + n);
    }
    return g;
}

Content content() {
    Content c;
    c.folder = HostPaths::contentDir();
    std::error_code ec;
    for(auto it = fs::recursive_directory_iterator(c.folder, ec); !ec && it != fs::recursive_directory_iterator();
        it.increment(ec))
        if(it->is_regular_file(ec) && it->path().extension() == ".zip") {
            c.packages++;
            c.bytes += (long long)it->file_size(ec);
        }
    return c;
}

std::string maskSecrets(const std::string& text) {
    // name=value (in addresses and query strings), whatever the value
    static const std::regex query(
        R"(((?:client_secret|access_token|refresh_token|code|sig|token|key|apikey|adminkey|tptk|device_?id|synergy_?id|session_?key|session_?id|password|secret)=)[^&\s"'<>]+)",
        std::regex::icase);
    // name: value, "name": "value", name: 'value' (in printed objects), when the value is long enough to be a key
    static const std::regex field(
        R"(((?:client_?secret|access_?token|refresh_?token|token|adminkey|apikey|session_?key|tptk|device_?id|synergy_?id|password|secret|authorization)["']?\s*[:=]\s*["']?)[A-Za-z0-9._~+/=-]{12,})",
        std::regex::icase);
    static const std::regex bearer(R"((Bearer\s+)[A-Za-z0-9._~+/=-]+)", std::regex::icase);
    // Line by line: std::regex works through each line on its own, so long logs stay quick.
    std::string out;
    out.reserve(text.size());
    std::istringstream in(text);
    for(std::string line; std::getline(in, line);) {
        line = std::regex_replace(line, query, "$1…");
        line = std::regex_replace(line, field, "$1…");
        line = std::regex_replace(line, bearer, "$1…");
        out += line + "\n";
    }
    if(const char* home = getenv("HOME"); home && *home && strlen(home) > 1) {
        std::string h = home;
        for(size_t at = out.find(h); at != std::string::npos; at = out.find(h, at + 1))
            out.replace(at, h.size(), "~");
    }
    return out;
}

std::string cleanLog() {
    std::string out = "The Thumbsons log, cleaned for sharing: keys, tokens and device IDs are replaced by …\n";
    for(const char* name : {"thumbsons.log", "backend.log", "thumbsons.prev.log", "backend.prev.log"}) {
        fs::path p = HostPaths::logsDir() + name;
        std::error_code ec;
        if(!fs::exists(p, ec))
            continue;
        out += "\n===== " + std::string(name) + "\n";
        out += maskSecrets(readAll(p));
    }
    return out;
}

void request(const Pending& p) {
    g_pending = p;
}

Pending requested() {
    return g_pending;
}

std::string runRequested() {
    Pending p = g_pending;
    g_pending = Pending{};
    std::string error, where;
    switch(p.kind) {
    case Pending::NONE:
        return "";
    case Pending::RESTORE:
        return restore(p.backup, error) ? "Restored the town from backups/" + p.backup
                                        : "Couldn't restore backups/" + p.backup + ": " + error;
    case Pending::IMPORT_TOWN: {
        bool waiting = false;
        return importTown(waiting, error) ? std::string("Imported a town") +
                                                (waiting ? ": it becomes the town on the first session" : "") +
                                                "; the town as it was is in backups"
                                          : "Couldn't import the town: " + error;
    }
    case Pending::SET_UP_AGAIN:
        return setUpAgain(where, error) ? "Moved the game file and its setup aside, into " + where +
                                              ": the next launch asks for a copy of the game"
                                        : "Couldn't set up again: " + error;
    }
    return "";
}

}  // namespace Manage
