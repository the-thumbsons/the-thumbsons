#include "backend.h"
#include "host_paths.h"
#include "settings.h"
#include "setup/setup.h"
#include <FileUtil.h>
#include <log.h>
#include <nlohmann/json.hpp>
#include <arpa/inet.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <netinet/in.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

extern char** environ;

namespace {

const char* TAG = "Backend";
const int kPort = 4242;

pid_t g_pid = -1;
bool g_stopping = false;
bool g_launched = false;       // start() has launched a server this session
bool g_contentFailed = false;  // a download failed, by the log of a server that has died since
int g_lifeline = -1;  // write end of the server's stdin; closing it (or dying) tells the server to exit

bool isFile(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(p.c_str(), X_OK) == 0;
}

std::string exeDir() {
    char buf[4096];
    uint32_t size = sizeof(buf);
    if(_NSGetExecutablePath(buf, &size) != 0)
        return "";
    char real[PATH_MAX];
    std::string p = realpath(buf, real) ? real : buf;
    return p.substr(0, p.rfind('/') + 1);
}

// The app carries its own node (Contents/Helpers/node); development builds fall back to an installed one.
std::string findNode() {
    std::vector<std::string> candidates;
    if(const char* env = getenv("THUMBSONS_NODE"))
        candidates.push_back(env);
    std::string dir = exeDir();
    candidates.push_back(dir + "../Helpers/node");
    candidates.push_back(dir + "node");
    if(const char* home = getenv("HOME"))
        candidates.push_back(std::string(home) + "/.local/node/bin/node");
    candidates.push_back("/opt/homebrew/bin/node");
    candidates.push_back("/usr/local/bin/node");
    for(auto& c : candidates)
        if(isFile(c))
            return c;
    return "";
}

bool readable(const std::string& p) {
    return access(p.c_str(), R_OK) == 0;
}

std::string withSlash(std::string s) {
    if(!s.empty() && s.back() != '/')
        s += '/';
    return s;
}

std::string noSlash(std::string s) {
    while(s.size() > 1 && s.back() == '/')
        s.pop_back();
    return s;
}

// The server's code. The app carries it in Contents/Resources/server; a development build uses the copy that
// tools/get_deps.sh makes in the repository, third_party/gameserver-reborn. THUMBSONS_SERVER_DIR overrides both.
// Either way it is our version (deps/patches/gameserver-reborn.patch), which keeps its config, log and
// content in the data folder, so its own folder can stay read-only.
std::string findServer() {
    std::vector<std::string> candidates;
    if(const char* env = getenv("THUMBSONS_SERVER_DIR"))
        if(*env)
            candidates.push_back(withSlash(env));
    std::string dir = exeDir();
    const std::string inApp = "/Contents/MacOS/";
    if(dir.size() > inApp.size() && dir.compare(dir.size() - inApp.size(), inApp.size(), inApp) == 0)
        candidates.push_back(dir + "../Resources/server/");
    else
        candidates.push_back(dir + "../../../third_party/gameserver-reborn/");  // mcpelauncher/build/thumbsons-host/
    for(auto& c : candidates)
        if(readable(c + "src/index.js") && readable(c + "src/thumbsons-config.js")) {
            char real[PATH_MAX];
            return realpath(c.c_str(), real) ? withSlash(real) : c;
        }
    return "";
}

nlohmann::json readJson(const std::string& path) {
    std::ifstream f(path);
    if(!f)
        return nullptr;
    nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
    return j.is_object() ? j : nlohmann::json(nullptr);
}

// Where missing content may be downloaded from: the game's own content server, from the player's APK.
// THUMBSONS_CONTENT_ORIGIN replaces it, for tests with a stand-in content server.
bool contentOrigin(std::string& origin) {
    if(const char* o = getenv("THUMBSONS_CONTENT_ORIGIN"); o && *o) {
        origin = withSlash(o);
        if(origin.rfind("http://", 0) == 0 || origin.rfind("https://", 0) == 0)
            return true;
        Log::warn(TAG, "THUMBSONS_CONTENT_ORIGIN isn't a web address; content downloads stay off");
        return false;
    }
    std::string error;
    if(Setup::contentOrigin(HostPaths::apkPath(), origin, error))
        return true;
    Log::warn(TAG, "Content downloads are on, but %s; they stay off", error.c_str());
    return false;
}

// Writes the server's config in the data folder:
//   - it listens on 127.0.0.1:4242 only
//   - the town is kept in <data>/saves
//   - content is served from the content folder, and downloaded only while the player has downloads on
//   - nothing else is sent anywhere: the TSTO API and email stay off
// Everything else the config already had is kept, including the dashboard's admin key; a config from an older
// setup (in the server's old folder) is the starting point when there's none yet. A missing admin key, or the
// sample one upstream ships, is replaced by a random one. Nothing in it is logged.
bool writeConfig(const std::string& server, const std::string& path) {
    nlohmann::json sample = readJson(server + "config.json");
    nlohmann::json c = readJson(path);
    if(c.is_null())
        c = readJson(HostPaths::root() + "backend/server/config.json");
    if(c.is_null())
        c = sample;
    if(c.is_null()) {
        Log::error(TAG, "The server's sample config (%sconfig.json) is missing", server.c_str());
        return false;
    }
    c["ip"] = "127.0.0.1";
    c["listenPort"] = kPort;
    c["dataDirectory"] = noSlash(HostPaths::root() + "saves");
    c["serveDlcsLocally"] = true;
    c["localDlcFolder"] = noSlash(HostPaths::contentDir());
    c["useTSTO_API"] = false;
    c["useSMTP"] = false;
    auto key = c.find("adminKey");
    bool weak = key == c.end() || !key->is_string() || key->get<std::string>().size() < 32 ||
                (sample.is_object() && sample.contains("adminKey") && sample["adminKey"] == *key);
    if(weak) {
        unsigned char bytes[24];
        arc4random_buf(bytes, sizeof(bytes));
        char hex[2 * sizeof(bytes) + 1];
        for(size_t i = 0; i < sizeof(bytes); i++)
            snprintf(hex + 2 * i, 3, "%02x", bytes[i]);
        c["adminKey"] = hex;
    }
    std::string origin;
    bool downloads = Settings::contentDownloads() && contentOrigin(origin);
    c["thumbsonsContentDownloads"] = downloads;
    if(downloads)
        c["thumbsonsContentOrigin"] = origin;
    else
        c.erase("thumbsonsContentOrigin");
    c["thumbsonsContentMisses"] = HostPaths::backendDir() + "content-misses.json";
    // The game's own copies of the town: they change with the server's when the clock goes back or a mod is applied.
    c["thumbsonsGameSaves"] = noSlash(HostPaths::dataDir() + "files/save");
    // Which event the game plays (thumbsons-events.js in the server).
    c["thumbsonsEvents"] = nlohmann::json::parse(Settings::eventsJson());
    for(const char* older : {"springfieldContentDownloads", "springfieldContentOrigin", "springfieldContentMisses"})
        c.erase(older);  // the same settings, under the app's older name
    Log::info(TAG, downloads ? "Content: %s; missing packages are downloaded from the game's content server"
                             : "Content: %s (downloads off)",
              HostPaths::contentDir().c_str());

    std::string text = c.dump(2) + "\n", tmp = path + ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool ok = fd >= 0 && write(fd, text.data(), text.size()) == (ssize_t)text.size() && fsync(fd) == 0;
    if(fd >= 0)
        ok = close(fd) == 0 && ok;
    if(!ok || rename(tmp.c_str(), path.c_str()) != 0) {
        Log::error(TAG, "Couldn't write the server's config (%s)", path.c_str());
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

bool portOpen() {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if(s < 0)
        return false;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(kPort);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool ok = connect(s, (sockaddr*)&a, sizeof(a)) == 0;
    close(s);
    return ok;
}

bool childAlive() {
    if(g_pid <= 0)
        return false;
    int status;
    pid_t r = waitpid(g_pid, &status, WNOHANG);
    if(r == g_pid) {
        if(!g_stopping)
            Log::warn(TAG, "The server exited on its own (status %d)", status);
        g_pid = -1;
        return false;
    }
    return true;
}

// Preloaded into node: exit when the game goes away. The game holds the only write end of our stdin.
const char* kWatchdog =
    "// Written by The Thumbsons. The game holds the other end of stdin; when it closes (quit or crash), stop.\n"
    "process.stdin.on('end', () => process.exit(0));\n"
    "process.stdin.on('error', () => process.exit(0));\n"
    "process.stdin.resume();\n";

}  // namespace

bool Backend::owned() {
    return g_pid > 0;
}

bool Backend::launched() {
    return g_launched;
}

namespace {

std::string g_problem;

// The server couldn't start, for `reason`: says so to the player (problem()), and that the town is safe. Always false.
bool cantStart(const std::string& reason) {
    g_problem = "The save server, which keeps your town, couldn't start: " + reason +
                "\n\nYour town is safe: nothing was changed. If it keeps happening, open The Thumbsons again and use "
                "Settings > Save a Log for a Bug Report.";
    return false;
}

// Why the server stopped before it was ready, from its log: the line it ends with ("Can't start: ...").
std::string whyItStopped() {
    static const std::string mark = "Can't start: ";
    std::ifstream f(HostPaths::logsDir() + "backend.log");
    for(std::string line; std::getline(f, line);)
        if(line.compare(0, mark.size(), mark) == 0)
            return line.substr(mark.size()) + ".";
    return "it stopped on its own.";
}

// GET `path` from 127.0.0.1:4242, within `timeoutMs`. True with the body when the answer is 200.
bool localGet(const std::string& path, std::string& body, int timeoutMs) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if(s < 0)
        return false;
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(kPort);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    std::string answer;
    if(connect(s, (sockaddr*)&a, sizeof(a)) == 0) {
        std::string req = "GET " + path + " HTTP/1.0\r\nHost: 127.0.0.1:" + std::to_string(kPort) +
                          "\r\nConnection: close\r\n\r\n";
        if(send(s, req.data(), req.size(), 0) == (ssize_t)req.size()) {
            char buf[4096];
            ssize_t n;
            while(answer.size() < 65536 && (n = recv(s, buf, sizeof(buf), 0)) > 0)
                answer.append(buf, (size_t)n);
        }
    }
    close(s);
    size_t end = answer.find("\r\n\r\n");
    if(end == std::string::npos || (answer.compare(0, 9, "HTTP/1.1 ") != 0 && answer.compare(0, 9, "HTTP/1.0 ") != 0) ||
       answer.compare(9, 3, "200") != 0)
        return false;
    body = answer.substr(end + 4);
    return true;
}

// The program listening on the port, for the message: "node, process 812". Empty if lsof can't tell.
std::string listener() {
    FILE* p = popen("/usr/sbin/lsof -nP -iTCP:4242 -sTCP:LISTEN -Fpc 2>/dev/null", "r");
    if(!p)
        return "";
    std::string pid, cmd;
    char line[512];
    while(fgets(line, sizeof(line), p)) {
        std::string l(line);
        while(!l.empty() && (l.back() == '\n' || l.back() == '\r'))
            l.pop_back();
        if(l.size() > 1 && l[0] == 'p' && pid.empty())
            pid = l.substr(1);
        else if(l.size() > 1 && l[0] == 'c' && cmd.empty())
            cmd = l.substr(1);
    }
    pclose(p);
    if(cmd.empty())
        return pid.empty() ? "" : "process " + pid;
    return pid.empty() ? cmd : cmd + ", process " + pid;
}

}  // namespace

Backend::PortState Backend::portState(std::string& who) {
    who.clear();
    if(!portOpen())
        return PortState::Free;
    std::string body;
    if(localGet("/thumbsons/data-folder", body, 3000)) {
        nlohmann::json j = nlohmann::json::parse(body, nullptr, false);
        // The same folder however it's spelled (/var and /private/var, a folder reached through a link).
        auto real = [](const std::string& path) {
            char buf[PATH_MAX];
            return realpath(path.c_str(), buf) ? std::string(buf) : noSlash(path);
        };
        if(j.is_object() && j.value("app", "") == "The Thumbsons" && j["dataDirectory"].is_string() &&
           real(j["dataDirectory"].get<std::string>()) == real(HostPaths::root() + "saves"))
            return PortState::Ours;
    }
    who = listener();
    return PortState::Taken;
}

std::string Backend::problem() {
    return g_problem;
}

bool Backend::start() {
    g_problem.clear();
    std::string who;
    switch(portState(who)) {
    case PortState::Ours:
        Log::info(TAG, "This data folder's server is already running on 127.0.0.1:%d; using it", kPort);
        return true;
    case PortState::Taken:
        // Never the game's server: its town and saves would go to that program, not to this data folder.
        Log::error(TAG, "Another program is listening on 127.0.0.1:%d (%s); not using it", kPort,
                   who.empty() ? "unknown" : who.c_str());
        g_problem = "Another program is using the save server's place on this Mac (port " + std::to_string(kPort) +
                    (who.empty() ? "" : ": " + who) +
                    "). It's probably another Tapped Out server, like GameServer-Reborn. Quit it, then press Play "
                    "again.\n\nYour town is safe: nothing was changed.";
        return false;
    case PortState::Free:
        break;
    }
    std::string node = findNode();
    if(node.empty()) {
        Log::error(TAG, "node was not found: the built-in server can't start");
        return cantStart("a part of the app is missing (node). Download The Thumbsons again and replace this copy.");
    }
    std::string server = findServer();
    if(server.empty()) {
        Log::error(TAG, "The built-in server is missing. The app carries it in Contents/Resources/server; a "
                        "development build uses third_party/gameserver-reborn (tools/get_deps.sh makes it).");
        return cantStart("a part of the app is missing (the server). Download The Thumbsons again and replace this copy.");
    }
    std::string base = HostPaths::backendDir();
    HostPaths::makeDir(base);
    // A new player has no saves folder, and the server's players' database (saves/users.db) needs one. The server
    // makes it too; here it's made before anything else reads the data folder.
    HostPaths::makeDir(HostPaths::root() + "saves");
    std::string config = base + "config.json";
    if(!writeConfig(server, config))
        return cantStart("its settings can't be written in the data folder (" + noSlash(HostPaths::root()) + ").");
    std::string watchdog = base + "thumbsons-watchdog.cjs";
    {
        std::ofstream f(watchdog, std::ios::trunc);
        f << kWatchdog;
    }
    std::remove((base + "springfield-watchdog.cjs").c_str());  // the same file, before the app's new name

    std::string logPath = HostPaths::logsDir() + "backend.log";
    rename(logPath.c_str(), (HostPaths::logsDir() + "backend.prev.log").c_str());
    int logFd = open(logPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);

    int fds[2];
    if(pipe(fds) != 0) {
        int e = errno;
        Log::error(TAG, "pipe failed: %s", strerror(e));
        if(logFd >= 0)
            close(logFd);
        return cantStart(std::string(strerror(e)) + ".");
    }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[0], 0);
    if(logFd >= 0) {
        posix_spawn_file_actions_adddup2(&fa, logFd, 1);
        posix_spawn_file_actions_adddup2(&fa, logFd, 2);
    }
    posix_spawn_file_actions_addchdir_np(&fa, server.c_str());

    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    // Its own process group, so terminal signals meant for the game don't hit it mid-write.
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_CLOEXEC_DEFAULT);
    posix_spawnattr_setpgroup(&attr, 0);

    // Node settings from outside (NODE_OPTIONS, NODE_TLS_REJECT_UNAUTHORIZED and the like) don't reach the server.
    std::vector<std::string> env;
    for(char** e = environ; *e; e++)
        if(strncmp(*e, "IP=", 3) != 0 && strncmp(*e, "LISTEN_PORT=", 12) != 0 && strncmp(*e, "NODE_", 5) != 0 &&
           strncmp(*e, "THUMBSONS_SERVER_CONFIG=", 26) != 0)
            env.push_back(*e);
    env.push_back("IP=127.0.0.1");  // never listen on the network
    env.push_back("LISTEN_PORT=" + std::to_string(kPort));
    env.push_back("THUMBSONS_SERVER_CONFIG=" + config);
    std::vector<char*> envp;
    for(auto& e : env)
        envp.push_back((char*)e.c_str());
    envp.push_back(nullptr);

    std::vector<std::string> argv = {node, "--require", watchdog, "src/index.js"};
    std::vector<char*> argp;
    for(auto& a : argv)
        argp.push_back((char*)a.c_str());
    argp.push_back(nullptr);

    pid_t pid = -1;
    int rc = posix_spawn(&pid, node.c_str(), &fa, &attr, argp.data(), envp.data());
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&attr);
    close(fds[0]);
    if(logFd >= 0)
        close(logFd);
    if(rc != 0) {
        Log::error(TAG, "Could not start the server: %s", strerror(rc));
        close(fds[1]);
        return cantStart(std::string(strerror(rc)) + ".");
    }
    g_pid = pid;
    g_lifeline = fds[1];
    g_launched = true;
    Log::info(TAG, "Started the built-in server (pid %d) from %s", (int)pid, server.c_str());
    return true;
}

bool Backend::waitReady(int timeoutMs) {
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while(std::chrono::steady_clock::now() < end) {
        if(portOpen())
            return true;
        if(g_lifeline >= 0 && !childAlive())
            return cantStart(whyItStopped());
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    Log::warn(TAG, "The server did not answer within %d ms", timeoutMs);
    return cantStart("it took too long. Press Play to try again.");
}

bool Backend::contentReady() {
    struct stat st;
    if(stat((HostPaths::contentDir() + "dlc/DLCIndex.zip").c_str(), &st) == 0 && st.st_size > 0)
        return true;
    std::string body;
    if(localGet("/dlc/dlc/DLCIndex.zip", body, 30000))
        return true;
    if(!Settings::contentDownloads())
        g_problem = "The game's content isn't on this Mac yet, and downloading it is off.\n\nOpen The Thumbsons again, "
                    "tick \"Download the game's content\" (or turn it on in Settings), then press Play.";
    else
        g_problem = "The game's content couldn't be downloaded.\n\nCheck that this Mac is online, then open The "
                    "Thumbsons and press Play again. If it is online, EA's content server may be down: try again later.";
    return false;
}

bool Backend::languageReady(const std::string& code) {
    std::string body;
    if(!localGet("/thumbsons/language/" + code, body, 60000))
        return false;
    nlohmann::json j = nlohmann::json::parse(body, nullptr, false);
    return j.is_object() && j.value("ready", false);
}

bool Backend::keepRunning() {
    using Clock = std::chrono::steady_clock;
    static bool lost = false, gaveUp = false;  // lost: ours died, and isn't back yet
    static std::deque<Clock::time_point> tries;
    if(g_stopping || gaveUp || (!lost && (g_lifeline < 0 || childAlive())))
        return true;
    // Its log is about to be put aside by the next one's: a download that failed is remembered for the session.
    g_contentFailed = contentFailed();
    if(g_lifeline >= 0)
        close(g_lifeline);
    g_lifeline = -1;
    while(!tries.empty() && Clock::now() - tries.front() > std::chrono::minutes(10))
        tries.pop_front();
    if(tries.size() >= 5) {
        gaveUp = true;
        Log::error(TAG, "The save server stopped again: not starting it any more");
        return false;
    }
    tries.push_back(Clock::now());
    Log::warn(TAG, "The save server stopped while the game was running: starting it again (its log is backend.prev.log)");
    lost = !start();
    if(lost)
        Log::error(TAG, "It didn't start again: %s", problem().c_str());
    return true;
}

bool Backend::contentFailed() {
    if(g_contentFailed)
        return true;
    std::ifstream f(HostPaths::logsDir() + "backend.log");
    for(std::string line; std::getline(f, line);)
        if(line.find("Content: couldn't download ") != std::string::npos)
            return true;
    return false;
}

void Backend::stop() {
    g_stopping = true;
    if(g_lifeline >= 0) {
        close(g_lifeline);  // the watchdog exits node cleanly
        g_lifeline = -1;
    }
    if(g_pid <= 0)
        return;
    auto waitExit = [](int ms) {
        auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while(std::chrono::steady_clock::now() < end) {
            if(!childAlive())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return false;
    };
    if(waitExit(3000)) {
        Log::info(TAG, "The built-in server stopped");
        return;
    }
    kill(g_pid, SIGTERM);
    if(waitExit(2000))
        return;
    Log::warn(TAG, "The server did not stop; killing it");
    kill(g_pid, SIGKILL);
    waitExit(1000);
}

// Runs one of the server's scripts with the app's node; `text` gets all it printed.
static bool runToolText(const std::vector<std::string>& args, std::string& text, std::string& error, int seconds) {
    text.clear();
    std::string node = findNode(), server = findServer();
    if(node.empty() || server.empty() || args.empty() || !readable(server + args[0])) {
        error = "The built-in server's " + (args.empty() ? std::string("script") : args[0]) + " is missing.";
        return false;
    }
    int fds[2];
    if(pipe(fds) != 0) {
        error = std::string("Can't run the built-in server's script: ") + strerror(errno);
        return false;
    }
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addchdir_np(&fa, server.c_str());
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);
    std::vector<std::string> env;
    for(char** e = environ; *e; e++)
        if(strncmp(*e, "NODE_", 5) != 0)
            env.push_back(*e);
    std::vector<char*> envp;
    for(auto& e : env)
        envp.push_back((char*)e.c_str());
    envp.push_back(nullptr);
    std::vector<std::string> argv = {node};
    argv.insert(argv.end(), args.begin(), args.end());
    std::vector<char*> argp;
    for(auto& a : argv)
        argp.push_back((char*)a.c_str());
    argp.push_back(nullptr);
    pid_t pid = -1;
    int rc = posix_spawn(&pid, node.c_str(), &fa, &attr, argp.data(), envp.data());
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&attr);
    close(fds[1]);
    if(rc != 0) {
        close(fds[0]);
        error = std::string("Can't run the built-in server's script: ") + strerror(rc);
        return false;
    }
    // Read its answer, for `seconds` at most.
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    int status = 0;
    bool exited = false;
    while(std::chrono::steady_clock::now() < end) {
        char buf[4096];
        ssize_t n;
        while((n = read(fds[0], buf, sizeof(buf))) > 0)
            text.append(buf, n);
        if(waitpid(pid, &status, WNOHANG) == pid) {
            exited = true;
            while((n = read(fds[0], buf, sizeof(buf))) > 0)
                text.append(buf, n);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    close(fds[0]);
    if(!exited) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        error = "The built-in server's script took too long.";
        return false;
    }
    while(!text.empty() && (text.back() == '\n' || text.back() == '\r'))
        text.pop_back();
    if(text.empty()) {
        error = "The built-in server's script gave no answer.";
        return false;
    }
    return true;
}

bool Backend::runTool(const std::vector<std::string>& args, std::string& out, std::string& error, int seconds) {
    std::string text;
    out.clear();
    if(!runToolText(args, text, error, seconds))
        return false;
    size_t nl = text.rfind('\n');
    out = nl == std::string::npos ? text : text.substr(nl + 1);
    return true;
}

bool Backend::runToolLines(const std::vector<std::string>& args, std::vector<std::string>& lines, std::string& error,
                           int seconds) {
    std::string text;
    lines.clear();
    if(!runToolText(args, text, error, seconds))
        return false;
    std::stringstream in(text);
    for(std::string line; std::getline(in, line);)
        if(!line.empty())
            lines.push_back(line);
    return true;
}

bool Backend::checkTown(const std::string& file, TownCheck& out, std::string& error) {
    out = TownCheck{};
    std::string text;
    if(!runTool({"src/thumbsons-town.js", "check", file}, text, error, 15)) {
        if(error.find("missing") != std::string::npos)
            error = "The built-in server's town checker is missing.";
        return false;
    }
    nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if(!j.is_object() || !j.contains("ok")) {
        error = "The town checker gave no answer.";
        return false;
    }
    out.ok = j.value("ok", false);
    out.level = j.value("level", 0);
    out.buildings = j.value("buildings", 0);
    out.problem = j.value("error", std::string());
    return true;
}

std::string Backend::configPath() {
    return HostPaths::backendDir() + "config.json";
}

bool Backend::writeServerConfig() {
    std::string server = findServer();
    if(server.empty())
        return false;
    HostPaths::makeDir(HostPaths::backendDir());
    return writeConfig(server, configPath());
}
