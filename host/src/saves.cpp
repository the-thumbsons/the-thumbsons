#include "saves.h"
#include "host_paths.h"
#include <log.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

const char* TAG = "Saves";
const size_t kKeep = 20;
const char* kSignature = ".thumbsons-signature";
const char* kOlderSignature = ".springfield-signature";  // the same note, from before the app's new name

// The game's own copies of the town (<data>/files/save: <id>, <id>B, <id>Extra). At boot the game sends its copy to
// the server, so a backup without them couldn't be put back: they're kept in each backup's game-save/.
const char* kGameSave = "game-save";
fs::path gameSaves() {
    return HostPaths::dataDir() + "files/save";
}
std::vector<fs::path> gameCopies() {
    std::vector<fs::path> out;
    std::error_code ec;
    for(auto& e : fs::directory_iterator(gameSaves(), ec)) {
        std::string n = e.path().filename().string();
        if(!n.empty() && n[0] != '.' && n.find(".thumbsons-new") == std::string::npos && e.is_regular_file(ec))
            out.push_back(e.path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string fileLine(const std::string& rel, const fs::path& p) {
    std::error_code ec;
    auto size = fs::file_size(p, ec);
    long long mtime = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                          fs::last_write_time(p, ec).time_since_epoch())
                          .count();
    std::ostringstream line;
    line << rel << '\t' << size << '\t' << mtime;
    return line.str();
}

struct Item {
    fs::path from;
    std::string rel;  // where it goes in a backup
};

// Every file of the town: the saves folder (backups aside), and the game's copies. False if a folder can't be read.
bool townFiles(std::vector<Item>& out, std::string& problem) {
    fs::path saves = HostPaths::root() + "saves";
    std::error_code ec;
    if(!fs::is_directory(saves, ec))
        return true;
    auto it = fs::recursive_directory_iterator(saves, ec);
    for(; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::string rel = it->path().lexically_relative(saves).string();
        std::error_code e2;
        if(rel == "backups") {
            if(it->is_directory(e2))
                it.disable_recursion_pending();
            continue;
        }
        if(it->is_regular_file(e2))
            out.push_back({it->path(), rel});
    }
    if(ec) {
        problem = "the town's folder can't be read (" + ec.message() + ")";
        return false;
    }
    if(fs::exists(gameSaves(), ec)) {
        fs::directory_iterator readable(gameSaves(), ec);
        if(ec) {
            problem = "the game's own copy of the town can't be read (" + ec.message() + ")";
            return false;
        }
    }
    for(auto& g : gameCopies())
        out.push_back({g, std::string(kGameSave) + "/" + g.filename().string()});
    return true;
}

std::string signatureOf(const std::vector<Item>& files) {
    std::vector<std::string> lines;
    for(auto& f : files)
        lines.push_back(fileLine(f.rel, f.from));
    std::sort(lines.begin(), lines.end());
    std::string out;
    for(auto& l : lines)
        out += l + "\n";
    return out;
}

std::string readAll(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool sameBytes(const fs::path& a, const fs::path& b) {
    std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
    std::vector<char> ba(1 << 16), bb(1 << 16);
    while(fa && fb) {
        fa.read(ba.data(), (std::streamsize)ba.size());
        fb.read(bb.data(), (std::streamsize)bb.size());
        if(fa.gcount() != fb.gcount() || memcmp(ba.data(), bb.data(), (size_t)fa.gcount()) != 0)
            return false;
    }
    return fa.eof() && fb.eof() && !fa.bad() && !fb.bad();
}

// Has the disk keep what's in a file or folder, so a power cut right after can't lose it.
void keep(const fs::path& p) {
    int fd = open(p.c_str(), O_RDONLY | O_CLOEXEC);
    if(fd < 0)
        return;
    if(fcntl(fd, F_FULLFSYNC) != 0)
        fsync(fd);
    close(fd);
}

// Copies the town into `dest`, which gets its name only once every file in it is there and the same as the town's.
bool copyTown(const std::vector<Item>& files, const std::string& sig, const fs::path& dest, std::string& problem) {
    fs::path making = dest.parent_path() / (".making-" + dest.filename().string());
    std::error_code ec;
    fs::remove_all(making, ec);
    fs::create_directories(making, ec);
    auto fail = [&](const std::string& why) {
        problem = why;
        std::error_code e2;
        fs::remove_all(making, e2);
        Log::warn(TAG, "The town wasn't backed up: %s", why.c_str());
        return false;
    };
    if(ec)
        return fail("a folder for the backup can't be made (" + ec.message() + ")");
    for(auto& f : files) {
        fs::path to = making / f.rel;
        fs::create_directories(to.parent_path(), ec);
        if(!ec)
            fs::copy_file(f.from, to, fs::copy_options::overwrite_existing, ec);
        if(ec)
            return fail(f.rel + " can't be copied (" + ec.message() + ")");
        if(!sameBytes(f.from, to))
            return fail("the copy of " + f.rel + " doesn't match it");
        keep(to);
    }
    {
        std::ofstream note(making / kSignature, std::ios::binary | std::ios::trunc);
        note << sig;
        note.close();
        if(!note)
            return fail("the backup's list of files can't be written");
    }
    std::vector<Item> after;
    if(!townFiles(after, problem))
        return fail(problem);
    if(signatureOf(after) != sig)
        return fail("the town changed while it was being copied: is the game still running?");
    fs::rename(making, dest, ec);
    if(ec)
        return fail("the backup can't be put in place (" + ec.message() + ")");
    keep(dest);
    keep(dest.parent_path());
    return true;
}

std::string stampNow() {
    char name[64];
    time_t now = time(nullptr);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(name, sizeof(name), "%Y-%m-%d_%H-%M-%S", &tmv);
    return name;
}

}  // namespace

bool Saves::complete(const std::string& folder, std::string& problem) {
    fs::path dir = folder;
    std::string list = readAll(dir / kSignature);
    if(list.empty())
        list = readAll(dir / kOlderSignature);
    std::istringstream lines(list);
    for(std::string line; std::getline(lines, line);) {
        size_t a = line.find('\t'), b = line.find('\t', a == std::string::npos ? a : a + 1);
        if(a == std::string::npos || b == std::string::npos)
            continue;
        std::string rel = line.substr(0, a);
        std::error_code ec;
        auto size = fs::file_size(dir / rel, ec);
        if(ec || std::to_string(size) != line.substr(a + 1, b - a - 1)) {
            problem = ec ? rel + " is missing from it" : rel + " in it is cut short";
            return false;
        }
    }
    return true;
}

std::string Saves::signature() {
    std::vector<Item> files;
    std::string problem;
    return townFiles(files, problem) ? signatureOf(files) : std::string();
}

bool Saves::backup(const char* reason, std::string& problem) {
    problem.clear();
    std::vector<Item> files;
    if(!townFiles(files, problem)) {
        Log::warn(TAG, "The town wasn't backed up: %s", problem.c_str());
        return false;
    }
    if(files.empty())
        return true;  // nothing saved yet
    std::string sig = signatureOf(files);

    fs::path backups = HostPaths::root() + "saves/backups";
    std::error_code ec;
    static const std::regex stamp(R"(\d{4}-\d{2}-\d{2}_\d{2}-\d{2}-\d{2}(-\d+)?)");
    std::vector<fs::path> existing, unfinished;
    if(fs::is_directory(backups, ec))
        for(auto& e : fs::directory_iterator(backups, ec)) {
            std::string n = e.path().filename().string();
            if(e.is_directory() && std::regex_match(n, stamp))
                existing.push_back(e.path());
            else if(e.is_directory() && n.rfind(".making-", 0) == 0)
                unfinished.push_back(e.path());  // one a crash or a power cut stopped
        }
    for(auto& u : unfinished)
        fs::remove_all(u, ec);
    std::sort(existing.begin(), existing.end());
    std::string gap;
    if(!existing.empty() &&
       (readAll(existing.back() / kSignature) == sig || readAll(existing.back() / kOlderSignature) == sig)) {
        if(complete(existing.back().string(), gap))
            return true;  // unchanged since the last backup
        Log::warn(TAG, "The last backup (%s) isn't whole (%s): making another", existing.back().filename().c_str(), gap.c_str());
    }

    std::string name = stampNow();
    fs::path dest = backups / name;
    for(int i = 2; fs::exists(dest, ec); i++)
        dest = backups / (name + "-" + std::to_string(i));
    if(!copyTown(files, sig, dest, problem))
        return false;
    Log::info(TAG, "Backed up the town (%s): %zu files -> backups/%s", reason, files.size(), dest.filename().c_str());

    existing.push_back(dest);
    std::sort(existing.begin(), existing.end());
    while(existing.size() > kKeep) {
        // Only folders this code made (date-named, inside saves/backups) are ever removed.
        fs::remove_all(existing.front(), ec);
        Log::info(TAG, "Removed the oldest backup %s", existing.front().filename().c_str());
        existing.erase(existing.begin());
    }
    return true;
}

bool Saves::backupForUpdate(const std::string& from, const std::string& to, std::string& name, std::string& problem) {
    name.clear();
    problem.clear();
    std::vector<Item> files;
    if(!townFiles(files, problem))
        return false;
    if(files.empty())
        return true;
    fs::path dir = HostPaths::root() + "update-backups";
    std::string base = stampNow() + "_" + from + "-to-" + to;
    fs::path dest = dir / base;
    std::string sig = signatureOf(files), end = base.substr(19), gap;  // after the date and time
    std::error_code ec;
    // An update that didn't go through and is tried again: the backup it made is this town still.
    for(auto& e : fs::directory_iterator(dir, ec)) {
        std::string n = e.path().filename().string();
        if(n.size() > 19 && n.compare(19, end.size(), end) == 0 && readAll(e.path() / kSignature) == sig && complete(e.path().string(), gap)) {
            name = n;
            return true;
        }
    }
    for(int i = 2; fs::exists(dest, ec); i++)
        dest = dir / (base + "-" + std::to_string(i));
    if(!copyTown(files, sig, dest, problem))
        return false;
    name = dest.filename().string();
    Log::info(TAG, "Backed up the town before going from %s to %s: %zu files -> update-backups/%s", from.c_str(), to.c_str(),
              files.size(), name.c_str());
    return true;
}

bool Saves::changedSince(long long since) {
    fs::path saves = HostPaths::root() + "saves";
    std::error_code ec;
    for(auto it = fs::recursive_directory_iterator(saves, ec); !ec && it != fs::recursive_directory_iterator();
        it.increment(ec)) {
        fs::path rel = fs::relative(it->path(), saves, ec);
        if(!rel.empty() && *rel.begin() == "backups") {
            if(it->is_directory())
                it.disable_recursion_pending();
            continue;
        }
        if(!it->is_regular_file())
            continue;
        struct stat st;
        if(stat(it->path().c_str(), &st) == 0 && (long long)st.st_mtimespec.tv_sec >= since)
            return true;
    }
    return false;
}
