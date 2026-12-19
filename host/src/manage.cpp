#include "manage.h"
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
    case Pending::SET_UP_AGAIN:
        return setUpAgain(where, error) ? "Moved the game file and its setup aside, into " + where +
                                              ": the next launch asks for a copy of the game"
                                        : "Couldn't set up again: " + error;
    }
    return "";
}

}  // namespace Manage
