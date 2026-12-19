#include "saves.h"
#include "host_paths.h"
#include <log.h>
#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>
#include <sys/stat.h>

namespace fs = std::filesystem;

namespace {

const char* TAG = "Saves";
const size_t kKeep = 20;
const char* kSignature = ".thumbsons-signature";
const char* kOlderSignature = ".springfield-signature";  // the same note, from before the app's new name

// What the save folder holds right now: path, size and modification time of every file (backups excluded).
std::string signatureOf(const fs::path& saves) {
    std::vector<std::string> lines;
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
        auto size = it->file_size(ec);
        long long mtime = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                              fs::last_write_time(it->path(), ec).time_since_epoch())
                              .count();
        std::ostringstream line;
        line << rel.string() << '\t' << size << '\t' << mtime;
        lines.push_back(line.str());
    }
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

}  // namespace

void Saves::backup(const char* reason) {
    fs::path saves = HostPaths::root() + "saves";
    fs::path backups = saves / "backups";
    std::error_code ec;
    if(!fs::is_directory(saves, ec))
        return;
    std::string sig = signatureOf(saves);
    if(sig.empty())
        return;  // nothing saved yet

    static const std::regex stamp(R"(\d{4}-\d{2}-\d{2}_\d{2}-\d{2}-\d{2}(-\d+)?)");
    std::vector<fs::path> existing;
    if(fs::is_directory(backups, ec))
        for(auto& e : fs::directory_iterator(backups, ec))
            if(e.is_directory() && std::regex_match(e.path().filename().string(), stamp))
                existing.push_back(e.path());
    std::sort(existing.begin(), existing.end());
    if(!existing.empty() &&
       (readAll(existing.back() / kSignature) == sig || readAll(existing.back() / kOlderSignature) == sig))
        return;  // unchanged since the last backup

    char name[64];
    time_t now = time(nullptr);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(name, sizeof(name), "%Y-%m-%d_%H-%M-%S", &tmv);
    fs::path dest = backups / name;
    for(int i = 2; fs::exists(dest, ec); i++)
        dest = backups / (std::string(name) + "-" + std::to_string(i));

    fs::create_directories(dest, ec);
    if(ec) {
        Log::warn(TAG, "Could not create %s: %s", dest.c_str(), ec.message().c_str());
        return;
    }
    size_t copied = 0;
    for(auto it = fs::recursive_directory_iterator(saves, ec); !ec && it != fs::recursive_directory_iterator();
        it.increment(ec)) {
        fs::path rel = fs::relative(it->path(), saves, ec);
        if(!rel.empty() && *rel.begin() == "backups") {
            if(it->is_directory())
                it.disable_recursion_pending();
            continue;
        }
        std::error_code e2;
        if(it->is_directory()) {
            fs::create_directories(dest / rel, e2);
        } else if(it->is_regular_file()) {
            fs::create_directories((dest / rel).parent_path(), e2);
            fs::copy_file(it->path(), dest / rel, fs::copy_options::overwrite_existing, e2);
            if(e2)
                Log::warn(TAG, "Could not back up %s: %s", rel.c_str(), e2.message().c_str());
            else
                copied++;
        }
    }
    std::ofstream(dest / kSignature, std::ios::binary) << sig;
    Log::info(TAG, "Backed up the town (%s): %zu files -> backups/%s", reason, copied, dest.filename().c_str());

    existing.push_back(dest);
    std::sort(existing.begin(), existing.end());
    while(existing.size() > kKeep) {
        // Only folders this code made (date-named, inside saves/backups) are ever removed.
        fs::remove_all(existing.front(), ec);
        Log::info(TAG, "Removed the oldest backup %s", existing.front().filename().c_str());
        existing.erase(existing.begin());
    }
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
