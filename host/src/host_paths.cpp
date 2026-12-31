#include "host_paths.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <climits>
#include <unistd.h>
#include <mach-o/dyld.h>
#include <FileUtil.h>


namespace HostPaths {

namespace {
const char* const kFolder = "The Thumbsons";
const char* const kOlderFolder = "Springfield";  // the app's name until December 14, 2026

// THUMBSONS_DATA (also what tools/ read; --data-dir sets it) or its older name, THUMBSONS_HOME.
const char* overridden() {
    for(const char* name : {"THUMBSONS_DATA", "THUMBSONS_HOME"})
        if(const char* o = getenv(name); o && *o)
            return o;
    return nullptr;
}

std::string supportDir() {
    const char* home = getenv("HOME");
    if(!home)
        throw std::runtime_error("HOME is not set");
    return std::string(home) + "/Library/Application Support/";
}

bool isDir(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
}  // namespace

std::string root() {
    if(const char* o = overridden())
        return std::string(o) + (o[strlen(o) - 1] == '/' ? "" : "/");
    std::string base = supportDir();
    // A Mac set up under the older name keeps that folder until moveOlderDataFolder() can move it.
    if(!isDir(base + kFolder) && isDir(base + kOlderFolder))
        return base + kOlderFolder + "/";
    return base + kFolder + "/";
}

std::string moveOlderDataFolder() {
    if(overridden())
        return "";
    std::string base = supportDir(), from = base + kOlderFolder, to = base + kFolder;
    if(isDir(to) || !isDir(from))
        return "";
    // One rename on the same disk: every file keeps its contents and dates. The save server points its records of
    // the town at the new place when it starts (keepSavesInDataDirectory, in our changes to it).
    if(rename(from.c_str(), to.c_str()) != 0)
        return "Couldn't move the data folder from " + from + " to " + to + " (" + strerror(errno) + "): using it where it is";
    return "Moved the data folder from " + from + " to " + to + ", for the app's new name";
}

std::string apkPath() { return root() + "apk/tsto-4.69.5.apk"; }
std::string engineApkPath() { return root() + "apk/tsto-4.69.5-arm64.apk"; }
std::string gameLibDir() { return root() + "game/lib/arm64-v8a/"; }
std::string dataDir() { return root() + "data/"; }
std::string logsDir() { return root() + "logs/"; }
std::string backendDir() { return root() + "backend/"; }
std::string settingsPath() { return root() + "settings.json"; }

// Setups from before the app carried its server keep their content in the server's old folder; it stays there.
std::string contentDir() {
    struct stat st;
    std::string older = root() + "backend/server/dlc/";
    if(stat(older.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
        return older;
    return root() + "backend/dlc/";
}

static bool exists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}

// The engine has EA's content server compiled in (a DLC base it uses beside the plist's DLCLocation). Point it at
// the built-in server in our extracted copy of the library (the APK itself stays untouched; the original is kept
// as libscorpio.so.orig). The replacement has exactly the same length and no padding, so it works however the
// engine stores the string; curl drops the port's leading zero and the "/." segments, so requests arrive as
// http://127.0.0.1:4242/dlc/<path>, the same tree as DLCLocation.
// "head" + "/." * n + "tail", exactly `total` characters (the path segments "/." are no-ops in a URL).
static std::string paddedUrl(std::string head, const std::string& tail, size_t total) {
    while(head.size() + 2 + tail.size() <= total)
        head += "/.";
    return head + tail;
}

// The engine's content (DLC) address is hard-coded. Point it at the built-in server in place, keeping its length.
// An earlier version wrote the port as "04242" to fit, which a URL parser can read as octal; that is replaced too.
static void patchContentBase() {
    static const std::string ea =
        "http://oct2018-4-35-0-uam5h44a.tstodlc.eamobile.com/netstorage/gameasset/direct/simpsons/";
    const std::string to = paddedUrl("http://127.0.0.1:4242/dlc", "//", ea.size());
    const std::string previous = paddedUrl("http://127.0.0.1:04242/dlc", "/", ea.size());
    if(to.size() != ea.size() || previous.size() != ea.size())
        throw std::runtime_error("content URL replacement has the wrong length");
    std::string lib = gameLibDir() + "libscorpio.so";
    std::string bytes;
    {
        std::ifstream f(lib, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        bytes = ss.str();
    }
    size_t count = 0;
    for(const std::string* from : {&ea, &previous})
        for(size_t at = bytes.find(*from); at != std::string::npos; at = bytes.find(*from, at + 1)) {
            if(!exists(lib + ".orig") && from == &ea) {
                std::ofstream o(lib + ".orig", std::ios::binary | std::ios::trunc);
                o << bytes;
                if(!o)
                    throw std::runtime_error("Could not keep a copy of the original engine library");
            }
            bytes.replace(at, from->size(), to);
            count++;
        }
    if(count == 0)
        return;  // already pointing at the built-in server
    std::string tmp = lib + ".tmp";
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        o << bytes;
        if(!o)
            throw std::runtime_error("Could not write the engine library");
    }
    if(std::rename(tmp.c_str(), lib.c_str()) != 0)
        throw std::runtime_error("Could not replace the engine library");
}

bool makeDir(const std::string& path) {
    try {
        FileUtil::mkdirRecursive(path);
        return true;
    } catch(const std::exception& e) {
        fprintf(stderr, "The Thumbsons: can't make a folder: %s\n", e.what());
        return false;
    }
}

static int g_lock = -1;
bool lockData(double seconds) {
    if(g_lock >= 0)
        return true;
    makeDir(root());
    int fd = open((root() + ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if(fd < 0)
        return true;  // a folder that can't be written to has its own message later
    for(int tries = (int)(seconds * 10); flock(fd, LOCK_EX | LOCK_NB) != 0; tries--) {
        if(errno != EWOULDBLOCK && errno != EINTR) {  // a disk without locks
            close(fd);
            return true;
        }
        if(tries <= 0) {
            close(fd);
            return false;
        }
        usleep(100000);
    }
    g_lock = fd;
    return true;
}
void unlockData() {
    if(g_lock >= 0)
        close(g_lock);
    g_lock = -1;
}

void ensure() {
    makeDir(dataDir());
    makeDir(logsDir());
    // The game file, engine libraries and settings come from setup (setup/setup.h); once they're there, point
    // the engine at the built-in server.
    if(exists(gameLibDir() + "libscorpio.so"))
        patchContentBase();
}

std::string exeDir() {
    char buf[4096], real[PATH_MAX];
    uint32_t size = sizeof(buf);
    if(_NSGetExecutablePath(buf, &size) != 0)
        return "";
    std::string p = realpath(buf, real) ? real : buf;
    return p.substr(0, p.rfind('/') + 1);
}

// The app carries them in Contents/Resources/android; a development build uses mcpelauncher-mac-bin's copy.
std::string androidLibDir() {
    std::string exe = exeDir();
    std::string bundled = exe + "../Resources/android/";
    if(access((bundled + "libc.so").c_str(), R_OK) == 0)
        return bundled;
    std::string dev = exe + THUMBSONS_DEV_ANDROID_LIBS "/";
    if(access((dev + "libc.so").c_str(), R_OK) == 0)
        return dev;
    return bundled;  // missing: the loader's error then names the folder the app expected
}

// The app carries ANGLE in Contents/Frameworks; a development build uses third_party/angle.
std::string angleDir() {
    if(const char* o = getenv("THUMBSONS_ANGLE_DIR"))
        return o;
    std::string exe = exeDir();
    std::string bundled = exe + "../Frameworks";
    if(access((bundled + "/libGLESv2.dylib").c_str(), R_OK) == 0)
        return bundled;
    return exe + THUMBSONS_DEV_ANGLE_DIR;
}

}  // namespace HostPaths
