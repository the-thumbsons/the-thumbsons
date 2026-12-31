#include "manage.h"
#include "apk/zip.h"
#include "backend.h"
#include "host_paths.h"
#include "saves.h"
#include "settings.h"
#include <log.h>
#include <nlohmann/json.hpp>
#include <mach-o/dyld.h>
#include <spawn.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <chrono>
#include <set>
#include <thread>
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>

extern char** environ;

namespace fs = std::filesystem;

namespace Manage {

namespace {

const std::regex kStamp(R"(\d{4}-\d{2}-\d{2}_\d{2}-\d{2}-\d{2}(-\d+)?)");
// One made before an update (Saves::backupForUpdate): <date_time>_<from>-to-<to>, in update-backups.
const std::regex kUpdateStamp(R"(\d{4}-\d{2}-\d{2}_\d{2}-\d{2}-\d{2}_([0-9.]+)-to-([0-9.]+)(-\d+)?)");
const char* kSignature = ".thumbsons-signature";  // saves.cpp's note of what a backup holds
const char* kOlderSignature = ".springfield-signature";  // the same note, from before the app's new name

Pending g_pending;

const long long kMaxTown = 10LL * 1024 * 1024;  // the server's own limit for a town
const char* kIncoming = ".import-incoming.land";            // findTown's copy of the town, beside the saves folder
const char* kIncomingDonuts = ".import-incoming.currency";  // and of its donuts, when they came with it
const char* kUnpack = ".import-unpack";                     // what findTown takes out of an archive, while it looks
const char* kWaiting = ".imported-town.land";               // in saves/: the town of a player who hasn't played yet
const char* kWaitingDonuts = ".imported-town.currency";     // and its donuts
const char* kGameSave = "game-save";                        // in a backup: the game's own copies (saves.cpp)
const size_t kMaxCandidates = 400;                          // files findTown looks at, at most
const long long kMaxUnpacked = 200LL * 1024 * 1024;         // what it takes out of an archive, at most
const std::regex kPlayerId(R"([A-Za-z0-9_-]+)");

fs::path incomingTown() {
    return fs::path(HostPaths::root()) / kIncoming;
}
fs::path incomingDonuts() {
    return fs::path(HostPaths::root()) / kIncomingDonuts;
}
fs::path unpackDir() {
    return fs::path(HostPaths::root()) / kUnpack;
}
// The game's own copies of the town (<data>/data/files/save). At boot the game sends its copy to the server, so a town
// put in place without them would be undone at the next start.
fs::path gameSaveDir() {
    return fs::path(HostPaths::dataDir() + "files/save");
}
// Player `id`'s copies there: <id>, <id>B, <id>Extra (those that exist).
std::vector<fs::path> gameCopiesOf(const std::string& id) {
    std::vector<fs::path> out;
    std::error_code ec;
    for(const char* end : {"", "B", "Extra"}) {
        fs::path p = gameSaveDir() / (id + end);
        if(fs::is_regular_file(p, ec))
            out.push_back(p);
    }
    return out;
}

// Runs a program (no shell) and keeps up to `cap` bytes of what it prints; `tooMuch`: it printed more, and was
// stopped. False if it couldn't run, failed, or took longer than `seconds`.
bool capture(const std::vector<std::string>& argv, size_t cap, std::string& out, bool& tooMuch, int seconds) {
    out.clear();
    tooMuch = false;
    int fds[2];
    if(argv.empty() || pipe(fds) != 0)
        return false;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);
    std::vector<char*> argp;
    for(auto& a : argv)
        argp.push_back((char*)a.c_str());
    argp.push_back(nullptr);
    pid_t pid = -1;
    int rc = posix_spawn(&pid, argv[0].c_str(), &fa, &attr, argp.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&attr);
    close(fds[1]);
    if(rc != 0) {
        close(fds[0]);
        return false;
    }
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    int status = 0;
    bool exited = false;
    auto drain = [&] {
        char buf[65536];
        ssize_t n;
        while(!tooMuch && (n = read(fds[0], buf, sizeof(buf))) > 0) {
            out.append(buf, (size_t)n);
            tooMuch = out.size() > cap;
        }
    };
    while(!tooMuch && std::chrono::steady_clock::now() < end) {
        drain();
        if(!tooMuch && waitpid(pid, &status, WNOHANG) == pid) {
            exited = true;
            drain();
            break;
        }
        if(!tooMuch)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    close(fds[0]);
    if(!exited) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
    }
    if(tooMuch) {
        out.clear();
        return true;
    }
    return exited && WIFEXITED(status) && WEXITSTATUS(status) == 0;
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

// Asks the server's players script (thumbsons-players.js) about this data folder. Null when it couldn't answer.
nlohmann::json playersTool(const char* command, std::string& error) {
    if(!Backend::writeServerConfig()) {
        error = "Can't write the built-in server's settings.";
        return nullptr;
    }
    std::string out;
    if(!Backend::runTool({"src/thumbsons-players.js", command, Backend::configPath()}, out, error, 30))
        return nullptr;
    nlohmann::json j = nlohmann::json::parse(out, nullptr, false);
    if(!j.is_object()) {
        error = "The players script gave no answer.";
        return nullptr;
    }
    return j;
}

// Which of these towns the game opens ("": it isn't clear). With one there's nothing to ask.
std::string currentPlayer(const std::vector<std::string>& towns) {
    if(towns.size() < 2)
        return towns.empty() ? "" : towns[0];
    std::string error;
    nlohmann::json j = playersTool("current", error);
    return j.is_object() ? j.value("id", std::string()) : "";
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

// Whatever changes the town backs it up first; when that can't be done, it doesn't go on.
std::string notBackedUp(const std::string& problem) {
    return "Your town couldn't be backed up first (" + problem + "), so nothing was changed.";
}

// A backup's folder: one of the newest 20 (saves/backups), or one made before an update (update-backups).
fs::path backupFolder(const std::string& name) {
    if(std::regex_match(name, kUpdateStamp))
        return fs::path(HostPaths::root()) / "update-backups" / name;
    return fs::path(HostPaths::root()) / "saves" / "backups" / name;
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
    dir = HostPaths::root() + "update-backups";
    for(auto& e : fs::directory_iterator(dir, ec)) {
        std::string n = e.path().filename().string();
        if(e.is_directory() && std::regex_match(n, kUpdateStamp))
            out.push_back({n, sizeOf(e.path())});
    }
    std::sort(out.begin(), out.end(), [](const Backup& a, const Backup& b) { return a.name > b.name; });
    return out;
}

namespace {

// The players with a town in a saves folder (or a folder laid out like one): <id>/<id>.land.
std::set<std::string> playersIn(const fs::path& saves) {
    std::set<std::string> ids;
    std::error_code ec;
    for(auto& e : fs::directory_iterator(saves, ec)) {
        std::string n = e.path().filename().string();
        if(n != "backups" && std::regex_match(n, kPlayerId) && fs::is_regular_file(e.path() / (n + ".land"), ec))
            ids.insert(n);
    }
    return ids;
}

}  // namespace

namespace {
int formatIn(const fs::path& saves) {
    std::string text = readAll(saves / ".thumbsons-format");
    return text.empty() ? 1 : std::max(1, atoi(text.c_str()));
}
}  // namespace

int townFormat() {
    return formatIn(fs::path(HostPaths::root()) / "saves");
}

bool newestReadable(Backup& backup) {
    std::string gap;
    for(auto& b : backups())
        if(formatIn(backupFolder(b.name)) <= kTownFormat && Saves::complete(backupFolder(b.name).string(), gap)) {
            backup = b;
            return true;
        }
    return false;
}

bool restore(const std::string& name, std::string& error) {
    fs::path saves = HostPaths::root() + "saves";
    fs::path from = backupFolder(name);
    std::error_code ec;
    if(!(std::regex_match(name, kStamp) || std::regex_match(name, kUpdateStamp)) || !fs::is_directory(from, ec)) {
        error = "There's no backup called " + name;
        return false;
    }
    if(formatIn(from) > kTownFormat) {
        error = "A newer version of The Thumbsons made the backup " + name + ". Nothing was changed.";
        return false;
    }
    std::string gap;
    if(!Saves::complete(from.string(), gap)) {
        error = "The backup " + name + " isn't whole: " + gap + ". Nothing was changed. Choose another one.";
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
    std::string problem;
    if(!Saves::backup("before restoring a backup", problem)) {
        fs::remove_all(incoming, ec);
        error = notBackedUp(problem);
        return false;
    }
    fs::create_directories(outgoing / kGameSave, ec);
    fs::path game = gameSaveDir();
    std::vector<fs::path> moved, placed;
    std::vector<std::string> movedGame, placedGame;
    auto undo = [&] {
        std::error_code e2;
        for(auto& p : placed)
            fs::remove_all(saves / p, e2);
        for(auto& p : moved)
            fs::rename(outgoing / p, saves / p, e2);
        for(auto& n : placedGame)
            fs::remove(game / n, e2);
        for(auto& n : movedGame)
            fs::rename(outgoing / kGameSave / n, game / n, e2);
        fs::remove_all(incoming, e2);
        fs::remove_all(outgoing, e2);
    };
    std::set<std::string> ids = playersIn(saves);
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
        if(n == kGameSave)
            continue;
        fs::rename(e.path(), saves / n, ec);
        if(ec) {
            error = "Can't put " + n + " in place: " + ec.message();
            undo();
            return false;
        }
        placed.push_back(n);
    }
    // The game's own copies of the town, for the players before and after: the backup's go back; with none in the
    // backup (one made before 1.1), the game's go, so the game asks the server for the restored town.
    for(auto& id : playersIn(saves))
        ids.insert(id);
    for(auto& id : ids)
        for(auto& g : gameCopiesOf(id)) {
            std::string n = g.filename().string();
            fs::rename(g, outgoing / kGameSave / n, ec);
            if(ec) {
                error = "Can't move the game's copy " + n + " aside: " + ec.message();
                undo();
                return false;
            }
            movedGame.push_back(n);
        }
    if(fs::is_directory(incoming / kGameSave, ec)) {
        fs::create_directories(game, ec);
        for(auto& e : fs::directory_iterator(incoming / kGameSave, ec)) {
            std::string n = e.path().filename().string();
            if(fs::exists(game / n)) {
                fs::rename(game / n, outgoing / kGameSave / n, ec);
                if(!ec)
                    movedGame.push_back(n);
            }
            fs::rename(e.path(), game / n, ec);
            if(ec) {
                error = "Can't put the game's copy " + n + " in place: " + ec.message();
                undo();
                return false;
            }
            placedGame.push_back(n);
        }
    }
    fs::remove_all(incoming, ec);
    fs::remove_all(outgoing, ec);
    std::string e2;
    Settings::setLastMod("", e2);  // a mod's Undo was for the town that was there
    Log::info("Thumbsons", "Restore: backups/%s is the town now (game copies: %zu put back, %zu moved aside)", name.c_str(),
              placedGame.size(), movedGame.size());
    return true;
}

namespace {

// Files that are never towns or donuts, by name: findTown doesn't look in them.
bool notATown(const std::string& rel) {
    if(rel.empty() || rel.back() == '/' || hiddenPath(rel))
        return true;
    std::string base = rel.substr(rel.rfind('/') == std::string::npos ? 0 : rel.rfind('/') + 1);
    size_t dot = base.rfind('.');
    if(dot == std::string::npos || dot == 0)
        return false;
    std::string ext = base.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    static const std::set<std::string> kNot = {
        "xml", "json", "txt", "md", "rtf", "html", "htm", "css", "js", "mjs", "py", "sh", "bat", "pdf", "log", "csv",
        "ini", "cfg", "conf", "yml", "yaml", "plist", "png", "jpg", "jpeg", "gif", "bmp", "webp", "heic", "svg", "ico",
        "mp3", "mp4", "m4a", "mov", "wav", "caf", "ogg", "apk", "xapk", "apks", "ipa", "exe", "dll", "so", "dylib",
        "zip", "7z", "rar", "tar", "tgz", "bz2", "xz", "db", "sqlite", "sig", "pvr", "rgb", "bsv3", "ttf", "otf"};
    return kNot.count(ext) > 0;
}

std::string dirOf(const std::string& rel) {
    size_t slash = rel.rfind('/');
    return slash == std::string::npos ? "" : rel.substr(0, slash);
}
std::string baseOf(const std::string& rel) {
    size_t slash = rel.rfind('/');
    return slash == std::string::npos ? rel : rel.substr(slash + 1);
}
std::string stemOf(const std::string& rel) {
    std::string b = baseOf(rel);
    size_t dot = b.rfind('.');
    return dot == std::string::npos || dot == 0 ? b : b.substr(0, dot);
}

struct Candidate {
    std::string name;  // as the player sees it: its path inside what they chose
    fs::path file;     // where it can be read now
};

// The game keeps <id>B (the save before) and <id>Extra beside <id>: only <id> is the town to take. And a backup of
// ours holds the town twice, <id>/<id>.land and the game's game-save/<id>: only the first.
void dropGameExtras(std::vector<Candidate>& c) {
    std::set<std::string> names, landStems;
    for(auto& x : c) {
        names.insert(x.name);
        std::string b = baseOf(x.name);
        if(b.size() > 5 && b.compare(b.size() - 5, 5, ".land") == 0)
            landStems.insert(b.substr(0, b.size() - 5));
    }
    auto extra = [&](const std::string& n) {
        for(const char* end : {"B", "Extra"}) {
            size_t len = strlen(end);
            if(n.size() > len && n.compare(n.size() - len, len, end) == 0 && names.count(n.substr(0, n.size() - len)))
                return true;
        }
        std::string dir = dirOf(n);
        return baseOf(dir) == kGameSave && landStems.count(baseOf(n)) > 0;
    };
    c.erase(std::remove_if(c.begin(), c.end(), [&](const Candidate& x) { return extra(x.name); }), c.end());
}

enum class Holder { FILE, ZIP, ARCHIVE };
Holder holderOf(const std::string& path) {
    char head[262] = {};
    std::ifstream f(path, std::ios::binary);
    f.read(head, sizeof(head));
    size_t n = (size_t)f.gcount();
    auto starts = [&](const char* magic, size_t len) { return n >= len && memcmp(head, magic, len) == 0; };
    if(starts("PK\x03\x04", 4) || starts("PK\x05\x06", 4))
        return Holder::ZIP;
    if(starts("7z\xBC\xAF\x27\x1C", 6) || starts("Rar!\x1A\x07", 6) || starts("\xFD" "7zXZ", 5) || starts("BZh", 3) ||
       starts("\x1F\x8B", 2) || (n >= 262 && memcmp(head + 257, "ustar", 5) == 0))
        return Holder::ARCHIVE;
    return Holder::FILE;
}

// macOS's own tar reads 7-Zip, RAR, tar (gzip, bzip2, xz) and more.
std::string bsdtar() {
    for(const char* p : {"/usr/bin/bsdtar", "/usr/bin/tar"})
        if(access(p, X_OK) == 0)
            return p;
    return "";
}
// A name as tar matches it: its pattern characters taken literally.
std::string literal(const std::string& name) {
    std::string out;
    for(char ch : name) {
        if(strchr("*?[]\\", ch))
            out += '\\';
        out += ch;
    }
    return out;
}

// What findTown found to look at in `input`. `tooBig`: files left out for being over 10 MB.
struct Found {
    std::vector<Candidate> files;
    int tooBig = 0;
    bool many = false;  // a folder or an archive (not one file)
};

bool keep(Found& f, const std::string& name, const fs::path& file, std::string& error, const std::string& shown) {
    if(f.files.size() >= kMaxCandidates) {
        error = shown + " holds too many files to look through. Choose the town's own file, or a folder with fewer files.";
        return false;
    }
    f.files.push_back({name, file});
    return true;
}

bool findInFolder(const std::string& input, Found& f, std::string& error, const std::string& shown) {
    std::error_code ec;
    size_t seen = 0;
    for(auto it = fs::recursive_directory_iterator(input, fs::directory_options::skip_permission_denied, ec);
        !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::string rel = fs::relative(it->path(), input, ec).generic_string();
        if(++seen > 50000) {
            error = shown + " holds too many files to look through. Choose the town's own file, or a folder with fewer files.";
            return false;
        }
        if(it->is_directory(ec)) {
            if(hiddenPath(rel))
                it.disable_recursion_pending();
            continue;
        }
        if(!it->is_regular_file(ec) || notATown(rel))
            continue;
        if(fs::file_size(it->path(), ec) > (uintmax_t)kMaxTown) {
            f.tooBig++;
            continue;
        }
        if(!keep(f, rel, it->path(), error, shown))
            return false;
    }
    return true;
}

bool unpacked(Found& f, long long& total, const std::string& name, const std::string& bytes, std::string& error,
              const std::string& shown) {
    total += (long long)bytes.size();
    if(total > kMaxUnpacked) {
        error = shown + " holds too much to look through. Unzip it and choose the town's own file.";
        return false;
    }
    std::error_code ec;
    fs::create_directories(unpackDir(), ec);
    fs::path out = unpackDir() / std::to_string(f.files.size());
    std::ofstream(out, std::ios::binary | std::ios::trunc).write(bytes.data(), (std::streamsize)bytes.size());
    return keep(f, name, out, error, shown);
}

bool findInZip(const std::string& input, Found& f, std::string& error, const std::string& shown) {
    std::string zipError;
    auto zip = Apk::Zip::openFile(input, zipError);
    if(!zip) {
        error = shown + " can't be read as a zip file (" + zipError + ").";
        return false;
    }
    long long total = 0;
    for(auto& e : zip->entries()) {
        if(notATown(e.name))
            continue;
        if(e.size > (uint64_t)kMaxTown) {
            f.tooBig++;
            continue;
        }
        std::string bytes;
        if(!zip->read(e, bytes, zipError))
            continue;  // a damaged entry isn't a town
        if(!unpacked(f, total, e.name, bytes, error, shown))
            return false;
    }
    return true;
}

// False with `error` empty: it isn't an archive tar can read (a gzipped town, say).
bool findInArchive(const std::string& input, Found& f, std::string& error, const std::string& shown) {
    std::string tar = bsdtar(), list;
    bool more = false;
    if(tar.empty() || !capture({tar, "-tf", input}, 8u << 20, list, more, 120) || more)
        return false;
    std::vector<std::string> names;
    std::stringstream in(list);
    for(std::string line; std::getline(in, line);)
        if(!notATown(line))
            names.push_back(line);
    long long total = 0;
    for(auto& name : names) {
        std::string bytes;
        if(!capture({tar, "-xOf", input, "--", literal(name)}, (size_t)kMaxTown, bytes, more, 120))
            continue;  // a damaged or locked entry isn't a town
        if(more) {
            f.tooBig++;
            continue;
        }
        if(!unpacked(f, total, name, bytes, error, shown))
            return false;
    }
    return true;
}

std::string dayOf(long long seconds) {
    if(seconds <= 0)
        return "";
    char out[32];
    time_t t = (time_t)seconds;
    struct tm tmv;
    localtime_r(&t, &tmv);
    strftime(out, sizeof(out), "%-d %b %Y", &tmv);
    return out;
}

}  // namespace

bool findTown(const std::string& input, TownFile& town, std::string& error, const std::string& chosen) {
    const std::string choice = chosen;  // a copy: it may be one of `town`'s own choices, cleared next
    town = TownFile{};
    town.from = input;
    forgetTown();
    std::error_code ec;
    std::string shown = shortName(input);
    Found found;
    if(fs::is_directory(input, ec)) {
        found.many = true;
        if(!findInFolder(input, found, error, shown)) {
            forgetTown();
            return false;
        }
    } else if(fs::is_regular_file(input, ec)) {
        Holder h = holderOf(input);
        if(h == Holder::ZIP) {
            found.many = true;
            if(!findInZip(input, found, error, shown)) {
                forgetTown();
                return false;
            }
        } else if(h == Holder::ARCHIVE && findInArchive(input, found, error, shown)) {
            found.many = true;
        } else if(!error.empty()) {
            forgetTown();
            return false;
        } else {
            // One file, whatever its name: the server's script tells a town from the rest. Its donuts may sit beside it.
            found = Found{};
            if(fs::file_size(input, ec) > (uintmax_t)kMaxTown) {
                error = "The file is too big to be a town.";
                return false;
            }
            found.files.push_back({shown, fs::path(input)});
            fs::path beside = fs::path(input).parent_path() / (stemOf(shown) + ".currency");
            if(beside != fs::path(input) && fs::is_regular_file(beside, ec) && fs::file_size(beside, ec) < 4096)
                found.files.push_back({beside.filename().string(), beside});
        }
    } else {
        error = "There's nothing at " + shown + ".";
        return false;
    }
    dropGameExtras(found.files);

    // Ask the server's town script about every file, a hundred at a time.
    std::vector<nlohmann::json> scanned;
    for(size_t i = 0; i < found.files.size(); i += 100) {
        std::vector<std::string> args = {"src/thumbsons-town.js", "scan"};
        for(size_t k = i; k < std::min(found.files.size(), i + 100); k++)
            args.push_back(found.files[k].file.string());
        std::vector<std::string> lines;
        if(!Backend::runToolLines(args, lines, error, 120) || lines.size() != args.size() - 2) {
            if(error.empty() || error.find("missing") != std::string::npos)
                error = "The built-in server's town checker is missing.";
            forgetTown();
            return false;
        }
        for(auto& l : lines)
            scanned.push_back(nlohmann::json::parse(l, nullptr, false));
    }
    std::vector<size_t> towns, donuts;
    for(size_t i = 0; i < scanned.size(); i++) {
        std::string kind = scanned[i].is_object() && scanned[i]["kind"].is_string() ? scanned[i]["kind"].get<std::string>() : "";
        if(kind == "town")
            towns.push_back(i);
        else if(kind == "donuts")
            donuts.push_back(i);
    }
    if(towns.empty()) {
        if(!found.many && !donuts.empty() && donuts[0] == 0)
            error = shown + " holds donuts, not a town. Choose the town's own file (it's often beside it).";
        else if(!found.many && !scanned.empty() && scanned[0].is_object())
            error = shown + ": " + scanned[0].value("error", std::string("It isn't a Tapped Out town."));
        else if(found.tooBig)
            error = "The file is too big to be a town.";
        else
            error = "There's no town in " + shown + ".";
        forgetTown();
        return false;
    }
    size_t pick = towns[0];
    if(towns.size() > 1) {
        bool chosen = false;
        for(size_t i : towns)
            if(found.files[i].name == choice) {
                pick = i;
                chosen = true;
                break;
            }
        if(!chosen) {
            for(size_t i : towns) {
                auto& j = scanned[i];
                town.choices.push_back({found.files[i].name, j.value("level", 0), j.value("buildings", 0),
                                        j.value("savedAt", 0LL), j.value("name", std::string())});
            }
            error = choice.empty() ? shown + " holds " + std::to_string(towns.size()) + " towns. Choose one."
                                   : "There's no town called " + choice + " in " + shown + ".";
            forgetTown();
            return false;
        }
    }
    // The chosen town, as the server keeps towns, beside the saves folder (the player's own file stays where it is).
    std::string out;
    fs::create_directories(incomingTown().parent_path(), ec);  // a new install has no data folder yet
    if(!Backend::runTool({"src/thumbsons-town.js", "prepare", found.files[pick].file.string(), incomingTown().string()},
                         out, error, 60)) {
        forgetTown();
        return false;
    }
    nlohmann::json p = nlohmann::json::parse(out, nullptr, false);
    if(!p.is_object() || !p.value("ok", false)) {
        error = shown + ": " + (p.is_object() ? p.value("error", std::string("It isn't a Tapped Out town.")) : "It isn't a Tapped Out town.");
        forgetTown();
        return false;
    }
    town.name = found.files[pick].name;
    town.level = p.value("level", 0);
    town.buildings = p.value("buildings", 0);
    town.savedAt = p.value("savedAt", 0LL);
    town.savedOn = dayOf(town.savedAt);
    town.format = p.value("format", std::string());
    // Its donuts: the donuts file named like it; or, when it's the only town in its folder, the only donuts file there.
    long donutsFile = -1;
    int donutsBeside = 0, townsBeside = 0;
    for(size_t i : towns)
        townsBeside += dirOf(found.files[i].name) == dirOf(town.name);
    for(size_t i : donuts) {
        if(dirOf(found.files[i].name) != dirOf(town.name))
            continue;
        donutsBeside++;
        if(stemOf(found.files[i].name) == stemOf(town.name))
            donutsFile = (long)i;
    }
    if(donutsFile < 0 && donutsBeside == 1 && townsBeside == 1)
        for(size_t i : donuts)
            if(dirOf(found.files[i].name) == dirOf(town.name))
                donutsFile = (long)i;
    if(donutsFile >= 0) {
        std::string dout, derror;
        if(Backend::runTool({"src/thumbsons-town.js", "donuts", found.files[donutsFile].file.string(), incomingDonuts().string()},
                            dout, derror, 30)) {
            nlohmann::json d = nlohmann::json::parse(dout, nullptr, false);
            if(d.is_object() && d.value("ok", false))
                town.donuts = d.value("donuts", -1);
        }
    }
    fs::remove_all(unpackDir(), ec);
    return true;
}

void forgetTown() {
    std::error_code ec;
    fs::remove(incomingTown(), ec);
    fs::remove(incomingDonuts(), ec);
    fs::remove_all(unpackDir(), ec);
}

void forgetDonuts() {
    std::error_code ec;
    fs::remove(incomingDonuts(), ec);
}

bool importTown(bool& waiting, std::string& error) {
    waiting = false;
    fs::path staged = incomingTown(), stagedDonuts = incomingDonuts();
    fs::path saves = fs::path(HostPaths::root()) / "saves";
    std::error_code ec;
    if(!fs::is_regular_file(staged, ec)) {
        error = "There's no town to import.";
        return false;
    }
    std::vector<std::string> towns = playerTowns();
    std::string id = towns.empty() ? "" : currentPlayer(towns);
    if(!towns.empty() && id.empty()) {
        error = "There's more than one town here, and it isn't clear which one the game opens.";
        return false;
    }
    bool withDonuts = fs::is_regular_file(stagedDonuts, ec);
    std::string problem;
    if(!Saves::backup("before importing a town", problem)) {
        error = notBackedUp(problem);
        return false;
    }
    if(towns.empty()) {
        // Before the first session: the server makes them the new player's when the game first asks.
        waiting = true;
        fs::create_directories(saves, ec);
        fs::rename(staged, saves / kWaiting, ec);  // one step: the town is the old one or the new one, never half of each
        if(ec) {
            error = "Can't put the town in place: " + ec.message();
            return false;
        }
        if(withDonuts)
            fs::rename(stagedDonuts, saves / kWaitingDonuts, ec);
        else
            fs::remove(saves / kWaitingDonuts, ec);  // an earlier import's
    } else {
        fs::path dir = saves / id;
        fs::path donutsNext = dir / ".import-donuts.currency";
        if(withDonuts) {
            // Made the player's own (the donuts file names its player).
            std::string out, derror;
            nlohmann::json d;
            if(Backend::runTool({"src/thumbsons-town.js", "donuts", stagedDonuts.string(), donutsNext.string(), id}, out, derror, 30))
                d = nlohmann::json::parse(out, nullptr, false);
            if(!d.is_object() || !d.value("ok", false)) {
                fs::remove(donutsNext, ec);
                error = "Can't bring the town's donuts: " + (derror.empty() ? std::string("the donuts file can't be read") : derror);
                return false;
            }
        }
        fs::rename(staged, dir / (id + ".land"), ec);  // one step: the town is the old one or the new one
        if(ec) {
            fs::remove(donutsNext, ec);
            error = "Can't put the town in place: " + ec.message();
            return false;
        }
        if(withDonuts)
            fs::rename(donutsNext, dir / (id + ".currency"), ec);
        // The game would send its own copy of the old town at the next start, over this one: it goes (the backup just
        // made keeps it), and the game asks the server for the town.
        for(auto& g : gameCopiesOf(id))
            fs::remove(g, ec);
    }
    fs::remove(stagedDonuts, ec);
    std::string e2;
    Settings::setLastMod("", e2);  // a mod's Undo was for the town that was there
    return true;
}

namespace {
bool serverStopped(std::string& error);  // below, with the mods

OtherTown toOtherTown(const nlohmann::json& j) {
    OtherTown t;
    t.level = j.value("level", 0);
    t.buildings = j.value("buildings", 0);
    t.savedOn = dayOf(j.value("savedAt", 0LL));
    return t;
}
}  // namespace

bool hasTown() {
    return !playerTowns().empty();
}

bool otherTown(OtherTown& town) {
    if(playerTowns().size() < 2)
        return false;
    std::string error;
    nlohmann::json j = playersTool("other", error);
    if(!j.is_object() || j.value("id", std::string()).empty())
        return false;
    town = toOtherTown(j);
    return true;
}

bool switchTown(OtherTown& town, std::string& error) {
    if(!otherTown(town)) {
        error = "There's no other town here.";
        return false;
    }
    if(!serverStopped(error))
        return false;
    std::vector<std::string> towns = playerTowns();
    std::string problem;
    if(!Saves::backup("before switching to the other town", problem)) {
        error = notBackedUp(problem);
        return false;
    }
    nlohmann::json j = playersTool("switch", error);
    if(!j.is_object() || !j.value("ok", false)) {
        if(j.is_object())
            error = "The towns couldn't change places: " + j.value("error", std::string("the server didn't say why")) + ".";
        return false;
    }
    town = toOtherTown(j);
    // As with an import: the game would send its own copy of the town before over this one. (The backup keeps it.)
    std::error_code ec;
    for(auto& id : towns)
        for(auto& g : gameCopiesOf(id))
            fs::remove(g, ec);
    std::string e2;
    Settings::setLastMod("", e2);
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

namespace {

bool g_reopen = false;

// The server must not be serving the game while its files change.
bool serverStopped(std::string& error) {
    std::string who;
    switch(Backend::portState(who)) {
    case Backend::PortState::Free:
        return true;
    case Backend::PortState::Ours:
        error = "The game is running: quit The Thumbsons first (in the game, the Mods window does that for you).";
        return false;
    case Backend::PortState::Taken:
        error = "Another program is using the save server's port (4242" + (who.empty() ? "" : ": " + who) +
                "). Mods change the town only when nothing could be serving it: quit that program first.";
        return false;
    }
    return false;
}

// Runs the server's mods script with today's config; `j` gets its answer. False with `error` when it said no.
bool modsTool(const std::vector<std::string>& args, nlohmann::json& j, std::string& error) {
    if(!Backend::writeServerConfig()) {
        error = "Can't write the built-in server's settings.";
        return false;
    }
    std::vector<std::string> all = {"src/thumbsons-mods.js"};
    all.insert(all.end(), args.begin(), args.end());
    all.insert(all.begin() + 2, Backend::configPath());
    std::string out;
    if(!Backend::runTool(all, out, error, 60))
        return false;
    j = nlohmann::json::parse(out, nullptr, false);
    if(!j.is_object()) {
        error = "The mods script gave no answer.";
        return false;
    }
    if(!j.value("ok", false)) {
        error = j.value("error", std::string("The mods script said no."));
        if(!error.empty())
            error[0] = (char)toupper((unsigned char)error[0]);
        if(!error.empty() && error.back() != '.')
            error += ".";
        return false;
    }
    return true;
}

std::string number(long long n) {
    std::string s = std::to_string(n < 0 ? -n : n), out;
    for(size_t i = 0; i < s.size(); i++) {
        if(i && (s.size() - i) % 3 == 0)
            out += ',';
        out += s[i];
    }
    return (n < 0 ? "-" : "") + out;
}

std::string joined(const std::vector<std::string>& parts) {
    std::string s;
    for(size_t i = 0; i < parts.size(); i++)
        s += (i ? (i + 1 == parts.size() ? " and " : ", ") : "") + parts[i];
    return s;
}

std::string describeChanges(const nlohmann::json& c) {
    std::vector<std::string> parts;
    auto n = [&](const char* k) { return number(c[k].get<long long>()); };
    if(c.contains("donuts"))
        parts.push_back("donuts " + n("donuts"));
    if(c.contains("money"))
        parts.push_back("money " + n("money"));
    if(c.contains("level"))
        parts.push_back("level " + n("level"));
    if(c.contains("xp"))
        parts.push_back("XP " + n("xp"));
    if(c.contains("currency") && c["currency"].is_object() && !c["currency"].empty())
        parts.push_back(c["currency"].size() == 1 ? "an event currency" : "event currencies");
    return joined(parts);
}

std::string describeSkip(int hours) {
    if(hours == kFinishHours)
        return "finish everything (a week ahead)";
    return "skip ahead " + std::to_string(hours) + (hours == 1 ? " hour" : " hours");
}

// The last batch's Undo, as steps to undo last to first: {"what", "steps": [{"put": [values before]}, {"skip": hours,
// "id"}, {"cleared": the pieces, "id"}]}. One saved by 1.1's first builds ({"what", "players"} or {"what", "skip"})
// reads the same way.
nlohmann::json undoRecord() {
    nlohmann::json last = nlohmann::json::parse(Settings::lastMod(), nullptr, false);
    if(!last.is_object())
        return nlohmann::json();
    if(!last.contains("steps")) {
        nlohmann::json steps = nlohmann::json::array();
        if(last.contains("skip") && last["skip"].is_number_integer())
            steps.push_back({{"skip", last["skip"]}});
        else if(last.contains("players") && last["players"].is_array())
            steps.push_back({{"put", last["players"]}});
        last = {{"what", last.value("what", std::string("the last mod"))}, {"steps", steps}};
    }
    if(!last["steps"].is_array() || last["steps"].empty())
        return nlohmann::json();
    return last;
}

// The player's town file as the mod left it, to tell later if the game has played the town since.
std::string townStamp(const std::string& id) {
    std::string bytes = readAll(fs::path(HostPaths::root()) / "saves" / id / (id + ".land"));
    char out[48];
    snprintf(out, sizeof(out), "%zx-%zx", bytes.size(), std::hash<std::string>{}(bytes));
    return out;
}

// A batch that moved the town's times can't be undone once the game has played the town: moving them back would push
// everything done since into the future. Nor can one that cleared the junk: something may stand in its place by now.
// (Its values could go back; one Undo is all of it or none.)
bool hasStep(const nlohmann::json& record, const char* kind) {
    for(auto& st : record["steps"])
        if(st.contains(kind))
            return true;
    return false;
}
bool playedSince(const nlohmann::json& record) {
    return (hasStep(record, "skip") || hasStep(record, "cleared")) && record.contains("town") &&
           record["town"].is_string() && record.contains("id") &&
           record["id"].is_string() && townStamp(record["id"].get<std::string>()) != record["town"].get<std::string>();
}

void saveUndo(const nlohmann::json& record) {
    std::string e;
    Settings::setLastMod(record.is_object() && !record["steps"].empty() ? record.dump() : "", e);
}

// The one player a batch is for: the one named, or the one whose town the game opens.
bool playerFor(const std::string& wanted, const nlohmann::json& read, std::string& id, std::string& error) {
    std::vector<std::string> ids;
    for(auto& p : read["players"])
        ids.push_back(p.value("id", std::string()));
    if(ids.empty()) {
        error = "There's no town yet: play once first.";
        return false;
    }
    if(!wanted.empty()) {
        if(std::find(ids.begin(), ids.end(), wanted) == ids.end()) {
            error = "There's no town for player " + wanted + ".";
            return false;
        }
        id = wanted;
        return true;
    }
    id = read.value("current", std::string());
    if(id.empty())
        error = "There's more than one town here: choose the player.";
    return !id.empty();
}

}  // namespace

bool readMods(std::string& json, std::string& error) {
    nlohmann::json j;
    if(!modsTool({"read"}, j, error))
        return false;
    json = j.dump();
    return true;
}

bool applyMods(const ModBatch& batch, std::string& summary, std::string& error) {
    summary.clear();
    nlohmann::json changes = nlohmann::json::object();
    if(!batch.changes.empty()) {
        changes = nlohmann::json::parse(batch.changes, nullptr, false);
        if(!changes.is_object()) {
            error = "Mods take whole numbers for donuts, money, level, XP and event currencies.";
            return false;
        }
        for(auto& [k, v] : changes.items()) {
            bool ok = (k == "donuts" || k == "money" || k == "level" || k == "xp") ? v.is_number_integer()
                      : k == "currency" ? v.is_object() : false;
            if(k == "currency" && ok)
                for(auto& [t, n] : v.items())
                    ok = ok && n.is_number_integer() && !t.empty() && t.find_first_not_of("0123456789") == std::string::npos;
            if(!ok) {
                error = "Mods take whole numbers for donuts, money, level, XP and event currencies.";
                return false;
            }
        }
        if(changes.contains("currency") && changes["currency"].empty())
            changes.erase("currency");
    }
    if(batch.skipHours < 0 || batch.skipHours > 24 * 30) {
        error = "Skip ahead takes 1 to 720 hours.";
        return false;
    }
    if(changes.empty() && !batch.clearJunk && batch.skipHours == 0 && !batch.undoFirst) {
        error = "Nothing to change.";
        return false;
    }
    if(!serverStopped(error))
        return false;
    std::vector<std::string> said;
    if(batch.undoFirst) {
        std::string undid;
        if(!undoMod(undid, error))
            return false;
        said.push_back(undid);
        if(changes.empty() && !batch.clearJunk && batch.skipHours == 0) {
            summary = undid;
            return true;
        }
    }
    nlohmann::json read;
    std::string id;
    if(!modsTool({"read"}, read, error) || !playerFor(batch.player, read, id, error))
        return false;
    std::vector<std::string> what;
    if(!changes.empty())
        what.push_back(describeChanges(changes));
    if(batch.clearJunk)
        what.push_back("clear all junk");
    if(batch.skipHours)
        what.push_back(describeSkip(batch.skipHours));
    std::string problem;
    if(!Saves::backup(("before mod: " + joined(what)).c_str(), problem)) {
        summary = joined(said);
        error = notBackedUp(problem);
        return false;
    }
    // One Undo for all of it: each step is kept as soon as it's made, so a later step's failure leaves the ones made
    // undoable.
    nlohmann::json record = {{"what", joined(what)}, {"id", id}, {"steps", nlohmann::json::array()}};
    if(!changes.empty()) {
        nlohmann::json j, c = changes;
        c["id"] = id;
        if(!modsTool({"apply", c.dump()}, j, error))
            return false;
        record["steps"].push_back({{"put", j["before"]}});
        record["town"] = townStamp(id);
        saveUndo(record);
        said.push_back("Set " + describeChanges(changes) + ".");
    }
    if(batch.clearJunk) {
        nlohmann::json j;
        if(!modsTool({"clear", id}, j, error)) {
            summary = joined(said);
            return false;
        }
        record["steps"].push_back({{"cleared", j["removed"]}, {"id", id}});
        record["town"] = townStamp(id);
        saveUndo(record);
        long long n = j.value("cleared", 0LL);
        said.push_back("Cleared all the junk: " + number(n) + (n == 1 ? " piece." : " pieces."));
    }
    if(batch.skipHours) {
        nlohmann::json j;
        if(!modsTool({"skip", std::to_string(batch.skipHours), id}, j, error)) {
            summary = joined(said);
            return false;
        }
        record["steps"].push_back({{"skip", batch.skipHours}, {"id", id}});
        record["town"] = townStamp(id);
        saveUndo(record);
        said.push_back(batch.skipHours == kFinishHours
                           ? std::string("Finished everything: the town moved a week ahead.")
                           : "Skipped ahead " + std::to_string(batch.skipHours) +
                                 (batch.skipHours == 1 ? " hour" : " hours") + ": whatever was building or waiting is done.");
    }
    for(size_t i = 0; i < said.size(); i++)
        summary += (i ? " " : "") + said[i];
    return true;
}

std::string undoableMod() {
    nlohmann::json last = undoRecord();
    return last.is_object() && !playedSince(last) ? last.value("what", std::string()) : std::string();
}

bool undoMod(std::string& summary, std::string& error) {
    nlohmann::json last = undoRecord();
    if(!last.is_object()) {
        error = "There's no mod to undo.";
        return false;
    }
    if(!serverStopped(error))
        return false;
    std::string what = last.value("what", std::string("the last mod"));
    if(playedSince(last)) {
        error = "The town has been played since \"" + what + "\": " +
                (hasStep(last, "skip") ? "undoing it would push what happened since into the future."
                                       : "something may stand where the junk was.") +
                " Restore the backup made before it instead (Manage The Thumbsons: \"before mod: " + what + "\").";
        return false;
    }
    std::string problem;
    if(!Saves::backup(("before undoing: " + what).c_str(), problem)) {
        error = notBackedUp(problem);
        return false;
    }
    // Last step first. Each one undone leaves the record, so a failure part way leaves only what's still to undo.
    while(!last["steps"].empty()) {
        nlohmann::json step = last["steps"].back(), j;
        if(step.contains("skip")) {
            // Back: every time in the town goes later again by as much.
            std::vector<std::string> args = {"skip", "-" + std::to_string(step["skip"].get<int>())};
            if(step.contains("id") && step["id"].is_string())
                args.push_back(step["id"].get<std::string>());
            if(!modsTool(args, j, error))
                return false;
        } else if(step.contains("cleared")) {
            if(!modsTool({"unclear", step["cleared"].dump(), step.value("id", std::string())}, j, error))
                return false;
        } else if(step.contains("put") && step["put"].is_array() && !step["put"].empty()) {
            if(!modsTool({"put", step["put"].dump()}, j, error))
                return false;
        }
        last["steps"].erase(last["steps"].size() - 1);
        saveUndo(last);
    }
    saveUndo(nlohmann::json());
    summary = "Undid " + what + ".";
    return true;
}

bool eventsToday(std::string& json, std::string& error) {
    // The settings go along: asking doesn't rewrite the server's config (nothing is starting).
    if(!Backend::runTool({"src/thumbsons-events.js", "today", Backend::configPath(), Settings::eventsJson()}, json, error, 20))
        return false;
    if(!nlohmann::json::parse(json, nullptr, false).is_object()) {
        error = "The events script gave no answer.";
        return false;
    }
    return true;
}

bool eventsList(std::string& json, std::string& error) {
    if(!Backend::runTool({"src/thumbsons-events.js", "list"}, json, error, 20))
        return false;
    if(!nlohmann::json::parse(json, nullptr, false).is_object()) {
        error = "The events script gave no answer.";
        return false;
    }
    return true;
}

namespace {

// A date the game's clock may be set to: YYYY-MM-DD, a real day, from the first year with events to the game's last
// days online (thumbsons-events.js has the same).
bool validDate(const std::string& d) {
    if(!std::regex_match(d, std::regex(R"(\d{4}-\d{2}-\d{2})")) || d < "2014-01-01" || d > "2024-09-25")
        return false;
    // timegm normalizes the struct it's given (February 29, 2019 becomes March 1): compare with the numbers as written.
    int year = std::stoi(d.substr(0, 4)) - 1900, month = std::stoi(d.substr(5, 2)) - 1, mday = std::stoi(d.substr(8, 2));
    struct tm t = {};
    t.tm_year = year;
    t.tm_mon = month;
    t.tm_mday = mday;
    time_t at = timegm(&t);
    struct tm back;
    gmtime_r(&at, &back);
    return back.tm_year == year && back.tm_mon == month && back.tm_mday == mday;
}

std::string dayWords(const std::string& d) {
    struct tm t = {};
    if(d.size() != 10)
        return d;
    t.tm_year = std::stoi(d.substr(0, 4)) - 1900;
    t.tm_mon = std::stoi(d.substr(5, 2)) - 1;
    t.tm_mday = std::stoi(d.substr(8, 2));
    char out[32];
    strftime(out, sizeof(out), "%-d %b %Y", &t);
    return out;
}

// What the next start plays, as a line for the player.
std::string nextStart(const Settings::Events& ev) {
    std::string today, error;
    if(!eventsToday(today, error))
        return "Saved: it takes effect the next time the game starts.";
    nlohmann::json t = nlohmann::json::parse(today, nullptr, false);
    std::string name = t["event"].is_object() ? t["event"].value("name", std::string("an event")) : "";
    if(ev.mode == "off")
        return "Events are off: the game runs on today's date.";
    if(ev.mode == "date" && t.value("mode", std::string()) == "date")
        return "The game's date is " + dayWords(ev.date) + " from the next start, " +
               (name.empty() ? "with no event that day." : "with " + name + ".");
    if(!name.empty())
        return "The game plays " + name + " from the next start" +
               (t.value("repeat", false) ? ", again and again." : ".");
    return "No event is on today: the game plays without one.";
}

}  // namespace

bool setEvent(const std::string& choice, std::string& summary, std::string& error) {
    Settings::Events ev = Settings::events();  // Automatic's switches stay, whatever the mode
    long long now = (long long)time(nullptr) * 1000;
    if(choice == "auto" || choice == "off") {
        ev.mode = choice;
    } else if(choice.rfind("date:", 0) == 0) {
        std::string d = choice.substr(5);
        if(!validDate(d)) {
            error = "The date: a day from 2014-01-01 to 2024-09-25, as YYYY-MM-DD (from 26 September 2024 the game shows "
                    "EA's farewell).";
            return false;
        }
        ev.mode = "date";
        ev.date = d;
        ev.dateSetAt = now;
    } else if(choice == "repeat:on" || choice == "repeat:off") {
        ev.repeat = choice == "repeat:on";
    } else {
        std::string id = choice;
        bool repeat = false;
        if(id.rfind("pin:", 0) == 0) {
            id = id.substr(4);
            size_t colon = id.find(':');
            if(colon != std::string::npos) {
                if(id.substr(colon + 1) != "repeat") {
                    error = "pin:ID or pin:ID:repeat.";
                    return false;
                }
                repeat = true;
                id = id.substr(0, colon);
            }
        }
        std::string list;
        if(!eventsList(list, error))
            return false;
        nlohmann::json cal = nlohmann::json::parse(list, nullptr, false);
        const nlohmann::json* found = nullptr;
        for(auto& e : cal["events"])
            if(e.value("id", std::string()) == id)
                found = &e;
        if(!found) {
            error = "There's no event called " + id + ".";
            return false;
        }
        if(found->contains("packaged") && (*found)["packaged"] == false) {
            error = found->value("name", id) + " isn't in this version of the game: it has no content for it.";
            return false;
        }
        ev.mode = "pinned";
        ev.pinned = id;
        ev.pinnedAt = now;
        ev.repeat = repeat;
    }
    if(!Settings::setEvents(ev, error))
        return false;
    summary = nextStart(ev);
    if(choice == "repeat:on" || choice == "repeat:off")
        summary = std::string(ev.repeat ? "Repeat is on: a chosen event starts again when it ends. "
                                        : "Repeat is off: a chosen event ends, then Automatic. ") + summary;
    return true;
}

bool setEventSeason(const std::string& name, bool on, std::string& summary, std::string& error) {
    std::string list;
    if(!eventsList(list, error))
        return false;
    nlohmann::json cal = nlohmann::json::parse(list, nullptr, false);
    std::string label = name == "story" ? "story events" : "";
    for(auto& se : cal["seasons"])
        if(se.value("key", std::string()) == name)
            label = se.value("label", name);
    if(label.empty()) {
        std::string names;
        for(auto& se : cal["seasons"])
            names += se.value("key", std::string()) + ", ";
        error = "There's no season called " + name + " (" + names + "or story).";
        return false;
    }
    Settings::Events ev = Settings::events();
    if(name == "story")
        ev.story = on;
    else if(on)
        ev.seasonsOff.erase(name);
    else
        ev.seasonsOff.insert(name);
    if(!Settings::setEvents(ev, error))
        return false;
    summary = std::string("Automatic ") + (on ? "chooses " : "leaves out ") + label + ". " + nextStart(ev);
    return true;
}

std::string runRequested(std::string& failed, std::string& why) {
    Pending p = g_pending;
    g_pending = Pending{};
    g_reopen = p.reopen;
    failed.clear();
    why.clear();
    std::string error, where;
    auto couldnt = [&](const char* title, const std::string& log) {
        failed = title;
        why = error;
        return log + error;
    };
    switch(p.kind) {
    case Pending::NONE:
        return "";
    case Pending::RESTORE:
        return restore(p.backup, error) ? "Restored the town from the backup " + p.backup
                                        : couldnt("The town wasn't restored", "Couldn't restore the backup " + p.backup + ": ");
    case Pending::IMPORT_TOWN: {
        bool waiting = false;
        return importTown(waiting, error) ? std::string("Imported a town") +
                                                (waiting ? ": it becomes the town on the first session" : "") +
                                                "; the town as it was is in backups"
                                          : couldnt("The town wasn't imported", "Couldn't import the town: ");
    }
    case Pending::SWITCH_TOWN: {
        OtherTown t;
        return switchTown(t, error) ? "Switched to the other town (level " + std::to_string(t.level) + ")"
                                    : couldnt("The other town wasn't brought back", "Couldn't switch towns: ");
    }
    case Pending::SET_UP_AGAIN:
        return setUpAgain(where, error) ? "Moved the game file and its setup aside, into " + where +
                                              ": the next launch asks for a copy of the game"
                                        : couldnt("The game wasn't set up again", "Couldn't set up again: ");
    case Pending::MODS: {
        if(p.mods.empty() && !p.clearJunk && p.skipHours == 0 && !p.undo)
            return "Mods: event settings saved";
        std::string summary;
        ModBatch b;
        b.player = p.player;
        b.changes = p.mods;
        b.clearJunk = p.clearJunk;
        b.skipHours = p.skipHours;
        b.undoFirst = p.undo;
        if(applyMods(b, summary, error))
            return "Mods: " + summary;
        if(!summary.empty())
            error = summary + " Then couldn't go on: " + error;
        return couldnt(summary.empty() ? "The changes weren't made" : "Not all of the changes were made", "Mods: ");
    }
    }
    return "";
}

void reopenIfRequested() {
    if(!g_reopen)
        return;
    g_reopen = false;
    // The app opens again straight into the game. As an app, through Launch Services (a new copy: this one is
    // exiting); a development build, by itself. The data folder goes along for test runs.
    char exe[PATH_MAX];
    uint32_t size = sizeof(exe);
    if(_NSGetExecutablePath(exe, &size) != 0)
        return;
    std::string path = exe;
    std::vector<std::string> args;
    size_t app = path.find(".app/Contents/MacOS/");
    if(app != std::string::npos)
        args = {"/usr/bin/open", "-n", path.substr(0, app + 4), "--args", "--play"};
    else
        args = {path, "--play"};
    if(const char* data = getenv("THUMBSONS_DATA"); data && *data) {
        args.push_back("--data-dir");
        args.push_back(data);
    }
    // Testing: more options for the copy that opens (a development build only), e.g. "--probe --seconds 90".
    if(const char* more = getenv("THUMBSONS_TEST_REOPEN"); more && *more && app == std::string::npos) {
        std::istringstream words(more);
        for(std::string w; words >> w;)
            args.push_back(w);
    }
    std::string line;
    for(auto& a : args)
        line += (line.empty() ? "" : " ") + a;
    Log::info("Thumbsons", "Opening again: %s", line.c_str());
    std::vector<char*> argv;
    for(auto& a : args)
        argv.push_back((char*)a.c_str());
    argv.push_back(nullptr);
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
    pid_t pid;
    posix_spawn(&pid, argv[0], nullptr, &attr, argv.data(), environ);
    posix_spawnattr_destroy(&attr);
}

}  // namespace Manage
