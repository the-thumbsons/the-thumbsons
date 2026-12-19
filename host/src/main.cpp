// thumbsons-host: runs the Android build of the game natively on Apple Silicon.
//
// The game's arm64 engine (libscorpio.so) is loaded with mcpelauncher's Android ELF linker, bionic calls are
// mapped onto macOS by libc-shim, the Java side of the app is replaced by a fake JVM (libjnivm/Baron) whose
// classes we implement in C++, and rendering goes to OpenGL ES 2 provided by ANGLE on Metal.
//
// This file drives what the Android Activity + GLSurfaceView used to do: create the surface, init the
// engine, feed it frames, input and lifecycle events.

#include <mcpelauncher/linker.h>
#include <mcpelauncher/minecraft_utils.h>
#include <mcpelauncher/hybris_utils.h>
#include <mcpelauncher/crash_handler.h>
#include <minecraft/imported/glesv2_symbols.h>
#include <libc_shim.h>
#include <log.h>
#include <FileUtil.h>
#include <baron/baron.h>
#include <jnivm.h>
#include <SDL3/SDL.h>

#include "host_paths.h"
#include "bionic_extras.h"
#include "gles_bridge.h"
#include "java/android_info.h"
#include "java/jni_classes.h"
#include "java/game_java.h"
#include "java/nimble_java.h"
#include "mac_ui.h"
#include "backend.h"
#include "saves.h"
#include "test_script.h"
#include "setup/setup.h"
#include "settings.h"
#include "manage.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include <algorithm>
#include <csignal>
#include <mach-o/dyld.h>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

static const char* TAG = "Thumbsons";

// Baron::Jvm with the class-report generator made public (it is protected in jnivm::VM).
class ThumbsonsJvm : public Baron::Jvm {
public:
    using Baron::Jvm::Jvm;
    using jnivm::VM::GenerateClassDump;
};

namespace {

struct Args {
    bool probe = false;        // hidden window, run N frames, dump frames + JNI class report, exit
    int frames = 0;            // 0 = run until the window closes
    int dumpEvery = 0;         // dump a frame every N frames (0 = off)
    double seconds = 0;        // stop after this much time (0 = no limit)
    bool fullscreen = false;
    bool noServer = false;
    std::string script;        // test script: drive the game without a person (see test_script.h)
    bool scriptFollow = false; // keep reading steps appended to the script while the game runs
    std::string showPage;      // testing: show one of the game's own pages (res/raw/<name>, e.g. help), then exit
    std::string pageLocale = "en";
    std::string snapshot;      // with --show-page: write a PNG of the page instead of opening a window
    std::string testVideo;     // testing: check that one of the game's videos plays (muted, off screen), then exit
    std::string framesDir;     // testing: where frame dumps go (default logs/frames)
    bool playVideos = false;   // testing: play the game's videos for real (muted, unseen) instead of skipping them
    std::string dataDir;       // use this data folder instead of ~/Library/Application Support/The Thumbsons
    std::vector<std::string> setupFrom;  // set up from the player's copy of the game (APK, splits or bundle), then exit
    std::string contentDownloads;  // "on" or "off": let the built-in server download missing content, then exit
    std::string testSetupWindow;   // testing: PNG prefix; the setup window off screen with --setup-from's files
    std::string testManageWindow;  // testing: PNG prefix; the manage window off screen, with its file check
    std::string testLauncherWindow;  // testing: PNG prefix; the launcher off screen as it opens once set up
    std::string testLauncherDelete;  // testing, on a throwaway data folder: the launcher's Delete, then
                                     // --setup-from's file dropped on it
    bool listBackups = false;      // print the town's backups, then exit
    std::string restoreBackup;     // put this backup back as the town (only while the app isn't running), then exit
    std::string importTown;        // import this town file (or zip or folder with one), the same way; then exit
    bool checkFiles = false;       // check the installed game against the kept copy, then exit
    bool setUpAgain = false;       // set the game file aside (only while the app isn't running), then exit
    std::string saveLog;           // write the logs with keys taken out to this file, then exit
    bool portCheck = false;        // say who answers on the save server's port, then exit
};

Args parseArgs(int argc, char** argv) {
    Args a;
    for(int i = 1; i < argc; i++) {
        std::string s = argv[i];
        auto next = [&](int def) { return i + 1 < argc ? atoi(argv[++i]) : def; };
        if(s == "--probe") {
            a.probe = true;
            if(!a.frames)
                a.frames = 600;
            if(!a.dumpEvery)
                a.dumpEvery = 60;
        } else if(s == "--frames") {
            a.frames = next(600);
        } else if(s == "--dump-every") {
            a.dumpEvery = next(60);
        } else if(s == "--seconds") {
            a.seconds = i + 1 < argc ? atof(argv[++i]) : 30;
            if(a.probe && a.frames == 600)
                a.frames = 0;
        } else if(s == "--fullscreen") {
            a.fullscreen = true;
        } else if(s == "--script") {
            if(i + 1 < argc)
                a.script = argv[++i];
        } else if(s == "--script-follow") {
            a.scriptFollow = true;
        } else if(s == "--show-page" && i + 1 < argc) {
            a.showPage = argv[++i];
        } else if(s == "--page-locale" && i + 1 < argc) {
            a.pageLocale = argv[++i];
        } else if(s == "--snapshot" && i + 1 < argc) {
            a.snapshot = argv[++i];
        } else if(s == "--test-video" && i + 1 < argc) {
            a.testVideo = argv[++i];
        } else if(s == "--frames-dir" && i + 1 < argc) {
            a.framesDir = argv[++i];
        } else if(s == "--play-videos") {
            a.playVideos = true;
        } else if(s == "--port-check") {
            a.portCheck = true;
        } else if(s == "--no-server") {
            a.noServer = true;  // development: don't start the built-in server
        } else if(s == "--data-dir" && i + 1 < argc) {
            a.dataDir = argv[++i];
        } else if(s == "--test-setup-window" && i + 1 < argc) {
            a.testSetupWindow = argv[++i];
        } else if(s == "--test-manage-window" && i + 1 < argc) {
            a.testManageWindow = argv[++i];
        } else if(s == "--test-launcher-window" && i + 1 < argc) {
            a.testLauncherWindow = argv[++i];
        } else if(s == "--test-launcher-delete" && i + 1 < argc) {
            a.testLauncherDelete = argv[++i];
        } else if(s == "--backups") {
            a.listBackups = true;
        } else if(s == "--restore-backup" && i + 1 < argc) {
            a.restoreBackup = argv[++i];
        } else if(s == "--import-town" && i + 1 < argc) {
            a.importTown = argv[++i];
        } else if(s == "--check-files") {
            a.checkFiles = true;
        } else if(s == "--set-up-again") {
            a.setUpAgain = true;
        } else if(s == "--save-log" && i + 1 < argc) {
            a.saveLog = argv[++i];
        } else if(s == "--content-downloads" && i + 1 < argc) {
            a.contentDownloads = argv[++i];
        } else if(s == "--setup-from") {
            // one or more files (or a folder of split APKs), up to the next option
            while(i + 1 < argc && strncmp(argv[i + 1], "--", 2) != 0)
                a.setupFrom.push_back(argv[++i]);
        }
    }
    return a;
}

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// Android-only system files some native code probes. Point /proc and /sys at small fake trees.
void setupFakeSystemFiles(std::string& fakeproc, std::string& fakesys) {
    fakeproc = HostPaths::dataDir() + "proc/";
    fakesys = HostPaths::dataDir() + "sys/";
    FileUtil::mkdirRecursive(fakeproc);
    FileUtil::mkdirRecursive(fakesys + "devices/system/cpu/");
    std::ofstream(fakeproc + "cpuinfo", std::ios::trunc)
        << "processor\t: 0\nprocessor\t: 1\nprocessor\t: 2\nprocessor\t: 3\n"
           "Features\t: fp asimd evtstrm aes pmull sha1 sha2 crc32\nCPU architecture: 8\n";
    std::ofstream(fakesys + "devices/system/cpu/present", std::ios::trunc) << "0-3";
    std::ofstream(fakesys + "devices/system/cpu/possible", std::ios::trunc) << "0-3";
}

// The OpenAL functions the game's own (Android) OpenAL library would have exported. macOS's own OpenAL stands in
// for it, with the same API.
const char* openal_symbols[] = {
    "alBufferData", "alDeleteBuffers", "alDeleteSources", "alDistanceModel", "alGenBuffers", "alGenSources",
    "alGetError", "alGetListener3f", "alGetSourcef", "alGetSourcefv", "alGetSourcei", "alGetString",
    "alListener3f", "alListenerf", "alListenerfv", "alSource3f", "alSourcePause", "alSourcePlay",
    "alSourceQueueBuffers", "alSourceRewind", "alSourceStop", "alSourceUnqueueBuffers", "alSourcef", "alSourcei",
    "alcCloseDevice", "alcCreateContext", "alcDestroyContext", "alcGetCurrentContext", "alcMakeContextCurrent",
    "alcOpenDevice", "alcProcessContext", "alcSuspendContext", "alGetSource3f", "alSourcefv", "alGetBufferi",
    "alIsSource", "alIsBuffer", "alcGetError", "alcGetString", "alcGetIntegerv", "alcIsExtensionPresent",
    "alIsExtensionPresent", "alGetProcAddress", "alcGetProcAddress", "alGetEnumValue", "alcGetContextsDevice",
    nullptr};

// GLES extension entry points the engine links against directly but which aren't core GLES2.
const char* gles_extra_symbols[] = {
    "glMapBufferOES", "glUnmapBufferOES", "glGetBufferPointervOES", "glBindVertexArrayOES", "glGenVertexArraysOES",
    "glDeleteVertexArraysOES", "glIsVertexArrayOES", "glDiscardFramebufferEXT", nullptr};

}  // namespace

// Native entry points exported by libscorpio.so (static Java natives: env, class, args...).
typedef void (*FnInitInfo)(JNIEnv*, jclass, jobject);
typedef void (*FnVoid)(JNIEnv*, jclass);
typedef void (*FnInt1)(JNIEnv*, jclass, jint);
typedef void (*FnInt2)(JNIEnv*, jclass, jint, jint);
typedef void (*FnInt3)(JNIEnv*, jclass, jint, jint, jint);
typedef void (*FnInt5)(JNIEnv*, jclass, jint, jint, jint, jint, jint);
typedef void (*FnBool)(JNIEnv*, jclass, jboolean);
typedef jboolean (*FnGetBool)(JNIEnv*, jclass);
typedef void (*FnString)(JNIEnv*, jclass, jstring);

namespace {
// SIGTERM / SIGINT / SIGHUP quit the way Cmd+Q does: the town is saved and the server stopped first.
volatile sig_atomic_t g_quitSignal = 0;
void onQuitSignal(int) {
    g_quitSignal = 1;
}
}  // namespace

int main(int argc, char** argv) {
    Args args = parseArgs(argc, argv);
    if(!args.dataDir.empty()) {
        // Everything (HostPaths, the server, tools started from here) follows THUMBSONS_DATA.
        std::error_code ec;
        std::string abs = std::filesystem::absolute(args.dataDir, ec).lexically_normal().string();
        setenv("THUMBSONS_DATA", abs.c_str(), 1);
    }
    // Is the app already running? Its server answers on port 4242 while it is (the game starts the server, and it
    // stops with the game).
    auto appRunning = [] {
        int s = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(4242);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bool running = s >= 0 && connect(s, (sockaddr*)&a, sizeof(a)) == 0;
        if(s >= 0)
            close(s);
        return running;
    };
    // The app was called Springfield until December 14, 2026: its data folder moves to the new name once, before
    // anything uses it, and never under a copy that's still running.
    std::string movedData;
    try {
        if(!appRunning())
            movedData = HostPaths::moveOlderDataFolder();
    } catch(std::exception& e) {
        fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    if(!movedData.empty())
        fprintf(stderr, "%s\n", movedData.c_str());
    if(!args.contentDownloads.empty()) {
        bool on = args.contentDownloads == "on";
        if(!on && args.contentDownloads != "off") {
            fprintf(stderr, "--content-downloads takes on or off\n");
            return 1;
        }
        std::string error;
        if(!Settings::setContentDownloads(on, error)) {
            fprintf(stderr, "Couldn't save the setting: %s\n", error.c_str());
            return 1;
        }
        if(!on) {
            printf("Content downloads are off: nothing is downloaded.\n");
            return 0;
        }
        std::string origin;
        if(!Setup::contentOrigin(HostPaths::apkPath(), origin, error)) {
            printf("Content downloads are on, but nothing can be downloaded yet: %s.\n", error.c_str());
            return 0;
        }
        std::string host = origin.substr(origin.find("//") + 2);
        host = host.substr(0, host.find('/'));
        printf("Content downloads are on: the built-in server downloads each package it doesn't have from the "
               "game's content server (%s) the first time the game asks for it.\n", host.c_str());
        return 0;
    }
    if(!args.testSetupWindow.empty()) {
        HostPaths::ensure();
        std::string text;
        bool ok = MacUI::testSetupWindow(args.setupFrom, args.testSetupWindow, text);
        printf("%s\n", text.c_str());
        printf("settings: downloads %s%s\n", Settings::contentDownloads() ? "on" : "off",
               Settings::contentDownloadsForFirstSession() ? " (first session)" : "");
        return ok ? 0 : 1;
    }
    if(!args.testManageWindow.empty()) {
        printf("%s\n", MacUI::testManageWindow(args.testManageWindow).c_str());
        return 0;
    }
    if(!args.testLauncherWindow.empty()) {
        if(std::string need = Setup::missing(); !need.empty()) {
            fprintf(stderr, "Not set up (%s is missing): the launcher would ask for a copy of the game.\n", need.c_str());
            return 1;
        }
        printf("%s\n", MacUI::testLauncherWindow(args.testLauncherWindow).c_str());
        return 0;
    }
    if(!args.testLauncherDelete.empty()) {
        // It deletes the game file: only ever in a data folder given for the test, never the player's own.
        const char* given = getenv("THUMBSONS_DATA");
        if(args.dataDir.empty() && !(given && *given)) {
            fprintf(stderr, "--test-launcher-delete deletes the game: give it a throwaway folder with --data-dir.\n");
            return 2;
        }
        if(std::string need = Setup::missing(); !need.empty()) {
            fprintf(stderr, "Not set up (%s is missing): there's no game to delete.\n", need.c_str());
            return 1;
        }
        bool ok = false;
        printf("%s", MacUI::testLauncherDelete(args.testLauncherDelete, args.setupFrom, ok).c_str());
        return ok ? 0 : 1;
    }
    if(args.listBackups) {
        for(auto& b : Manage::backups())
            printf("%s  %lld KB\n", b.name.c_str(), (b.bytes + 1023) / 1024);
        return 0;
    }
    if(args.checkFiles) {
        std::vector<std::string> report;
        bool ok = Setup::verify(report);
        for(auto& line : report)
            printf("%s\n", line.c_str());
        return ok ? 0 : 1;
    }
    if(args.portCheck) {
        std::string who;
        switch(Backend::portState(who)) {
        case Backend::PortState::Free: printf("free\n"); return 0;
        case Backend::PortState::Ours: printf("ours\n"); return 0;
        case Backend::PortState::Taken: printf("taken%s%s\n", who.empty() ? "" : ": ", who.c_str()); return 2;
        }
    }
    if(!args.saveLog.empty()) {
        std::ofstream out(args.saveLog, std::ios::binary | std::ios::trunc);
        out << Manage::cleanLog();
        out.close();
        if(!out) {
            fprintf(stderr, "Couldn't write %s\n", args.saveLog.c_str());
            return 1;
        }
        printf("Wrote %s, with keys, tokens and device IDs taken out.\n", args.saveLog.c_str());
        return 0;
    }
    // Restoring a town or setting up again needs the app quit: its server holds the town, and the game has the
    // engine open.
    auto thumbsonsRunning = [&appRunning] {
        bool running = appRunning();
        if(running)
            fprintf(stderr, "Quit The Thumbsons first: it's running (its server answers on port 4242).\n");
        return running;
    };
    if(args.setUpAgain) {
        if(thumbsonsRunning())
            return 1;
        std::string movedTo, error;
        if(!Manage::setUpAgain(movedTo, error)) {
            fprintf(stderr, "Couldn't set up again: %s\n", error.c_str());
            return 1;
        }
        printf("Moved the game file, and what was made from it, to %s. The next start asks for a copy of the game.\n",
               movedTo.c_str());
        return 0;
    }
    if(!args.restoreBackup.empty()) {
        if(thumbsonsRunning())
            return 1;
        std::string error;
        if(!Manage::restore(args.restoreBackup, error)) {
            fprintf(stderr, "Couldn't restore: %s\n", error.c_str());
            return 1;
        }
        printf("Restored the town from backups/%s. The town as it was is kept as another backup.\n", args.restoreBackup.c_str());
        return 0;
    }
    if(!args.importTown.empty()) {
        if(thumbsonsRunning())
            return 1;
        Manage::TownFile town;
        std::string error;
        bool waiting = false;
        if(!Manage::findTown(args.importTown, town, error) || !Manage::importTown(waiting, error)) {
            fprintf(stderr, "Couldn't import the town: %s\n", error.c_str());
            return 1;
        }
        printf("Imported the town (level %d, %d buildings)%s. The town as it was is kept as a backup.\n", town.level,
               town.buildings, waiting ? ": it becomes your town on the first session" : "");
        return 0;
    }
    if(!args.setupFrom.empty()) {
        // Set up from the player's own copy of the game, without a window, then stop.
        HostPaths::ensure();
        std::string error;
        bool ok = Setup::run(args.setupFrom, [](const std::string& line) { printf("  %s\n", line.c_str()); fflush(stdout); }, error);
        if(!ok) {
            fprintf(stderr, "Setup failed: %s\n", error.c_str());
            return 1;
        }
        printf("Setup finished. The game is ready to play.\n");
        return 0;
    }
    CrashHandler::registerCrashHandler();  // readable backtraces for crashes inside the ELF engine
    try {
        HostPaths::ensure();
    } catch(std::exception& e) {
        Log::error(TAG, "%s", e.what());
        return 1;
    }
    {
        // Started from Finder (inside the app): keep the log in the data folder's logs/ instead of nowhere.
        char exe[4096];
        uint32_t size = sizeof(exe);
        if(_NSGetExecutablePath(exe, &size) == 0 && strstr(exe, ".app/Contents/MacOS/")) {
            std::string log = HostPaths::logsDir() + "thumbsons.log";
            rename(log.c_str(), (HostPaths::logsDir() + "thumbsons.prev.log").c_str());
            if(freopen(log.c_str(), "w", stderr))
                dup2(fileno(stderr), STDOUT_FILENO);
            setvbuf(stderr, nullptr, _IOLBF, 0);
        }
    }
    if(!movedData.empty())
        Log::info(TAG, "%s", movedData.c_str());
    // Test runs (--probe, --script) never open the launcher: without a setup they stop with an error instead.
    // (THUMBSONS_TEST_SETUP_DROP and THUMBSONS_TEST_LAUNCHER drive it by themselves: see MacUI::runLauncher.)
    bool interactive = (!args.probe && args.script.empty() && args.showPage.empty() && args.testVideo.empty()) ||
                       getenv("THUMBSONS_TEST_SETUP_DROP") || getenv("THUMBSONS_TEST_LAUNCHER");
    bool launched = false;  // the launcher was shown, and Play pressed
    if(std::string need = Setup::missing(); !need.empty()) {
        std::error_code ec;
        bool rebuilt = false;
        if(std::filesystem::exists(HostPaths::apkPath(), ec)) {
            // A folder set up before setup existed (or partly removed): rebuild the rest from its game file.
            Log::info(TAG, "Missing %s: setting up again from the game file already here", need.c_str());
            std::string error;
            rebuilt = Setup::run(Setup::storedInputs(), [](const std::string& line) { Log::info(TAG, "Setup: %s", line.c_str()); }, error);
            if(!rebuilt)
                Log::error(TAG, "Setup failed: %s", error.c_str());
        }
        if(!rebuilt && interactive) {
            Log::info(TAG, "Not set up yet (%s is missing): opening the launcher to set up", need.c_str());
            try {
                GlesBridge::initVideo();
            } catch(std::exception& e) {
                Log::error(TAG, "%s", e.what());
                return 1;
            }
            if(!MacUI::runLauncher(false)) {
                Log::info(TAG, "Launcher closed without setting up");
                return 0;
            }
            launched = true;
            Log::info(TAG, "Set up from the launcher");
        } else if(!rebuilt) {
            Log::error(TAG, "Not set up yet (%s is missing). Start it with --setup-from and your copy "
                            "of the game: the APK, the split APKs or an .apks/.xapk bundle.", need.c_str());
            return 2;
        }
        HostPaths::ensure();
    }
    if(interactive && !launched && args.testVideo.empty() && args.showPage.empty()) {
        // Every other start a player makes: the launcher welcomes them back, and Play starts the game.
        try {
            GlesBridge::initVideo();
        } catch(std::exception& e) {
            Log::error(TAG, "%s", e.what());
            return 1;
        }
        if(!MacUI::runLauncher(true)) {
            Log::info(TAG, "Launcher closed without playing");
            return 0;
        }
        Log::info(TAG, "Play pressed in the launcher");
    }
    if(!args.testVideo.empty()) {
        // Testing: the player the game's videos use, on one of them (muted, off screen).
        std::string png = args.snapshot.empty() ? HostPaths::logsDir() + "video-test.png" : args.snapshot;
        bool ok = MacUI::testVideo(args.testVideo, png);
        Log::info(TAG, ok ? "Video test passed: %s" : "Video test failed: %s", args.testVideo.c_str());
        return ok ? 0 : 1;
    }
    if(!args.showPage.empty()) {
        // Testing: one of the game's own pages, found and shown the way the game's displayWebviewSrc does it.
        std::string html;
        if(!GameJava::readRawResource(args.showPage, args.pageLocale, html))
            return 1;
        Log::info(TAG, "Page %s (%s): %zu bytes", args.showPage.c_str(), args.pageLocale.c_str(), html.size());
        if(!args.snapshot.empty()) {
            bool ok = MacUI::snapshotPage(html, args.snapshot);
            Log::info(TAG, ok ? "Wrote %s" : "Could not render the page to %s", args.snapshot.c_str());
            return ok ? 0 : 1;
        }
        std::string link = MacUI::showPage(html, "Back");
        if(!link.empty())
            MacUI::offerLink(link);
        return 0;
    }
    signal(SIGTERM, onQuitSignal);
    signal(SIGINT, onQuitSignal);
    signal(SIGHUP, onQuitSignal);
    Log::info(TAG, "Host starting (data: %s)", HostPaths::root().c_str());

    // The town at rest (server not running yet): back it up, then start the built-in server. It loads in
    // parallel with the engine; the game's first request waits for it below.
    Saves::backup("before playing");
    const long long sessionStart = (long long)time(nullptr);
    // While a new setup's downloads are on, the content folder is counted now and at quit (see the end of main).
    const long long contentAtStart = Settings::contentDownloadsForFirstSession() ? Manage::content().packages : -1;
    if(!args.noServer && !Backend::start()) {
        // Another program on the server's port: the game would send the town to it. Say what to quit, and stop
        // before anything of the game is loaded.
        if(!Backend::problem().empty()) {
            Log::error(TAG, "Not starting the game: %s", Backend::problem().c_str());
            if(!args.probe)
                MacUI::alert("The Thumbsons can't start", Backend::problem(), {"OK"});
            return 3;
        }
        Log::error(TAG, "The built-in server could not start; the game will not be able to load the town");
    }

    linker::init();

    // --- Filesystem: the game's Android paths map into the data folder ---
    std::string fakeproc, fakesys;
    setupFakeSystemFiles(fakeproc, fakesys);
    std::string data = HostPaths::dataDir();
    FileUtil::mkdirRecursive(data + "files");
    FileUtil::mkdirRecursive(data + "cache");
    FileUtil::mkdirRecursive(data + "sdcard");
    shim::rewrite_filesystem_access = {
        {"/data/data/com.ea.game.simpsons4_row", data},
        {"/data/user/0/com.ea.game.simpsons4_row", data},
        {"/storage/emulated/0", data + "sdcard"},
        {"/sdcard", data + "sdcard"},
        // only the few system files the engine reads; a bare "/sys" prefix would also catch "/system/..."
        {"/proc/cpuinfo", fakeproc + "cpuinfo"},
        {"/sys/devices/system/cpu/", fakesys + "devices/system/cpu/"},
    };

    // --- First run: copy the APK's bundled core assets into the writable folder (Android splash screen) ---
    GameJava::prepareCoreAssets();

    // --- bionic libc/libm/liblog via libc-shim (+ arm64 varargs-compat ELF shims) ---
    // Origin: the loading steps from here to the engine libraries (libc symbol table, hook list, libc.so and
    // liblog.so through dlopen_ext, libm, the hybris setup, then the JNI varargs patch-up further down) follow
    // mcpelauncher-client's src/main.cpp and src/jni/jni_support.cpp (minecraft-linux, commit 78904982c13d,
    // pinned through deps/versions.env). That repository has no license file of its own: see CREDITS.md.
    auto libC = MinecraftUtils::getLibCSymbols();
    BionicExtras::addTo(libC);
    if(argc > 1 && std::string(argv[1]) == "--list-libc") {
        for(auto&& e : libC)
            printf("%s\n", e.first.c_str());
        return 0;
    }
    MinecraftUtils::loadLibM();
    std::string natives = HostPaths::androidLibDir();  // libc.so, liblog.so and libjnivmsupport.so
    {
        android_dlextinfo extinfo{};
        std::vector<mcpelauncher_hook_t> hooks;
        for(auto&& e : libC)
            hooks.emplace_back(mcpelauncher_hook_t{e.first.data(), e.second});
        hooks.emplace_back(mcpelauncher_hook_t{nullptr, nullptr});
        extinfo.flags = ANDROID_DLEXT_MCPELAUNCHER_HOOKS;
        extinfo.mcpelauncher_hooks = hooks.data();
        if(!linker::dlopen_ext((natives + "libc.so").c_str(), 0, &extinfo)) {
            Log::error(TAG, "Failed to load libc shim: %s", linker::dlerror());
            return 1;
        }
        if(!linker::dlopen((natives + "liblog.so").c_str(), 0)) {
            Log::error(TAG, "Failed to load liblog shim: %s", linker::dlerror());
            return 1;
        }
    }
    MinecraftUtils::setupHybris();  // libz, android log, empty libOpenSLES/libGLESv1_CM

    // --- Window + OpenGL ES 2 (ANGLE on Metal) ---
    GlesBridge::Options wopts;
    wopts.hidden = args.probe;
    wopts.fullscreen = args.fullscreen;
    try {
        GlesBridge::open(wopts);
        MacUI::installManageMenuItem();
    } catch(std::exception& e) {
        Log::error(TAG, "%s", e.what());
        return 1;
    }
    if(SDL_Window* win = SDL_GL_GetCurrentWindow()) {
        // The game's screens are made for landscape phones and tablets (Android keeps it in landscape): from 4:3
        // to 2.4:1 (so "21:9" monitors, 2.37 to 2.39:1, still fit), and not smaller than a small phone's screen.
        // Portrait or square windows cut off the game's panels. SDL applies this to drags and to resizes alike.
        SDL_SetWindowMinimumSize(win, 960, 540);
        SDL_SetWindowAspectRatio(win, 4.0f / 3.0f, 2.4f);
    }
    {
        std::unordered_map<std::string, void*> gl;
        for(int i = 0; glesv2_symbols[i]; i++)
            gl[glesv2_symbols[i]] = GlesBridge::getProcAddress(glesv2_symbols[i]);
        for(int i = 0; gles_extra_symbols[i]; i++) {
            void* p = GlesBridge::getProcAddress(gles_extra_symbols[i]);
            if(!p)
                Log::warn(TAG, "GL extension function unavailable: %s", gles_extra_symbols[i]);
            gl[gles_extra_symbols[i]] = p;
        }
        linker::load_library("libGLESv2.so", gl);
    }
    linker::load_library("libEGL.so", {});
    linker::load_library("libandroid.so", {});
    linker::load_library("libjnigraphics.so", GameJava::jnigraphicsSymbols());
    // Sound: the engine only uses core OpenAL 1.1, so it gets macOS's own OpenAL framework in place of the APK's
    // Android build of it, the same on every Mac. THUMBSONS_OPENAL names another build with the same API for tests,
    // such as OpenAL Soft's, whose "wave" output host/tests/audio_check.script records.
    const char* openalEnv = getenv("THUMBSONS_OPENAL");
    std::string openal = openalEnv && *openalEnv ? openalEnv : "/System/Library/Frameworks/OpenAL.framework/OpenAL";
    if(!HybrisUtils::loadLibraryOS("libopenal.so", openal, openal_symbols))
        Log::warn(TAG, "No OpenAL at %s: the game will have no sound", openal.c_str());

    linker::update_LD_LIBRARY_PATH(HostPaths::gameLibDir().c_str());

    // --- Fake Java VM. On Apple arm64, Android code passes JNI varargs in registers; patch the JNI table
    //     with the ELF-side compat shim so Call*Method(...) reads them correctly. ---
    // Origin: this patch-up follows mcpelauncher-client's src/jni/jni_support.cpp (see the note above).
    ThumbsonsJvm vm([&natives](Baron::Jvm* jvm) {
        auto lib = linker::dlopen((natives + "libjnivmsupport.so").c_str(), 0);
        if(!lib) {
            Log::error(TAG, "Failed to load JNI varargs shim: %s", linker::dlerror());
            return;
        }
        void** GetJMethodIDSignature = (void**)linker::dlsym(lib, "GetJMethodIDSignature");
        auto PatchJNINativeInterface = (void (*)(JNINativeInterface&))linker::dlsym(lib, "PatchJNINativeInterface");
        if(!GetJMethodIDSignature || !PatchJNINativeInterface) {
            Log::error(TAG, "JNI varargs shim is missing symbols");
            return;
        }
        *GetJMethodIDSignature = (void*)jnivm::GetJMethodIDSignature;
        jvm->AddHook([PatchJNINativeInterface](JNINativeInterface& in) { PatchJNINativeInterface(in); });
    });
    JniClasses::registerAll(vm);

    FakeJni::LocalFrame frame(vm);
    Log::info(TAG, "Loading engine libraries");
    FakeJni::LibraryOptions lopts(linker::dlopen, linker::dlsym, linker::dlclose_unlocked);
    vm.attachLibrary("libc++_shared.so", "", lopts);
    vm.attachLibrary("libNimble.so", "", lopts);
    vm.attachLibrary("libscorpio.so", "", lopts);
    void* game = linker::dlopen("libscorpio.so", 0);
    if(!game) {
        Log::error(TAG, "Failed to load libscorpio.so: %s", linker::dlerror());
        return 1;
    }
    Log::info(TAG, "Engine loaded at 0x%zx", linker::get_library_base(game));

    // SimpsonsActivity.onCreate -> ApplicationLifecycle.onActivityCreate: EA Nimble's components (Java ones and
    // the ones the engine registered from JNI_OnLoad) are set up and restored before the GL surface exists.
    NimbleJava::setSymbolResolver([game](const char* name) { return linker::dlsym(game, name); });
    // Nimble's startup sends the first requests (director, device ID): the built-in server has to be up by then.
    bool serverReady = args.noServer || Backend::waitReady(30000);
    NimbleJava::applicationLaunch();

    auto sym = [&](const char* name) -> void* {
        void* p = linker::dlsym(game, name);
        if(!p)
            Log::error(TAG, "Missing engine entry point %s", name);
        return p;
    };
    auto bridgeInit = (FnInitInfo)sym("Java_com_bight_android_jni_BGCoreJNIBridge_init");
    auto oglesInit = (FnInt2)sym("Java_com_bight_android_jni_BGCoreJNIBridge_OGLESInit");
    auto oglesResize = (FnInt2)sym("Java_com_bight_android_jni_BGCoreJNIBridge_OGLESResize");
    auto oglesRender = (FnVoid)sym("Java_com_bight_android_jni_BGCoreJNIBridge_OGLESRender");
    auto ptrPressed = (FnInt3)sym("Java_com_bight_android_jni_BGCoreJNIBridge_pointerPressed");
    auto ptrMoved = (FnInt5)sym("Java_com_bight_android_jni_BGCoreJNIBridge_pointerMoved");
    auto ptrReleased = (FnInt3)sym("Java_com_bight_android_jni_BGCoreJNIBridge_pointerReleased");
    auto scorpioInit = (FnString)sym("Java_com_ea_simpsons_ScorpioJNI_init");
    auto keyPressed = (FnInt1)sym("Java_com_bight_android_jni_BGCoreJNIBridge_keyPressed");
    auto alertPressed = (FnInt1)sym("Java_com_ea_simpsons_ScorpioJNI_alertButtonPressed");
    auto setTextFn = (FnString)sym("Java_com_ea_simpsons_ScorpioJNI_setText");
    auto pickerSelection = (FnInt1)sym("Java_com_ea_simpsons_ScorpioJNI_updatePickerSelection");
    auto videoComplete = (FnBool)sym("Java_com_ea_simpsons_ScorpioJNI_videoCompleteCallback");
    auto isDownloadingDLC = (FnGetBool)sym("Java_com_ea_simpsons_ScorpioJNI_IsDownloadingDLC");
    auto lcOnCreate = (FnVoid)sym("Java_com_ea_simpsons_ScorpioJNI_LifecycleOnCreate");
    auto lcStart = (FnBool)sym("Java_com_ea_simpsons_ScorpioJNI_LifecycleStart");
    auto lcResume = (FnBool)sym("Java_com_ea_simpsons_ScorpioJNI_LifecycleResume");
    auto lcFocus = (FnVoid)sym("Java_com_ea_simpsons_ScorpioJNI_LifecycleOnWindowFocusGained");
    auto lcPause = (FnVoid)sym("Java_com_ea_simpsons_ScorpioJNI_LifecyclePause");
    auto lcStop = (FnVoid)sym("Java_com_ea_simpsons_ScorpioJNI_LifecycleStop");
    auto lcDestroy = (FnVoid)sym("Java_com_ea_simpsons_ScorpioJNI_LifecycleDestroy");
    auto lcFocusLost = (FnVoid)sym("Java_com_ea_simpsons_ScorpioJNI_LifecycleOnWindowFocusLost");
    auto lcAppPause = (FnVoid)sym("Java_com_ea_simpsons_ScorpioJNI_LifecycleApplicationPause");
    auto bridgePause = (FnVoid)sym("Java_com_bight_android_jni_BGCoreJNIBridge_pause");
    auto bridgeResume = (FnVoid)sym("Java_com_bight_android_jni_BGCoreJNIBridge_resume");
    if(!bridgeInit || !oglesInit || !oglesRender || !scorpioInit)
        return 1;

    JNIEnv* env = (JNIEnv*)&frame.getJniEnv();
    jclass bridgeCls = env->FindClass("com/bight/android/jni/BGCoreJNIBridge");
    jclass scorpioCls = env->FindClass("com/ea/simpsons/ScorpioJNI");

    int w = 0, h = 0;
    GlesBridge::drawableSize(w, h);
    int lw = 0, lh = 0;
    SDL_GetWindowSize(SDL_GL_GetCurrentWindow(), &lw, &lh);
    float density = lw > 0 ? (float)w / (float)lw : 1.0f;
    Log::info(TAG, "Surface %dx%d px (density %.1f)", w, h, density);

    // onSurfaceCreated -> BGCoreJNIBridge.init(info) + OGLESInit(0,0); onSurfaceChanged -> OGLESResize(w,h)
    auto info = BGAndroidInfo::create(w, h, density);
    jobject infoRef = frame.getJniEnv().createLocalReference(info);
    Log::info(TAG, "BGCoreJNIBridge.init");
    bridgeInit(env, bridgeCls, infoRef);
    Log::info(TAG, "OGLESInit");
    oglesInit(env, bridgeCls, 0, 0);
    oglesResize(env, bridgeCls, w, h);

    std::string plist = readFile(HostPaths::root() + "game/plist.txt");
    bool started = false;
    bool running = true;
    bool mouseDown = false;
    int lastX = 0, lastY = 0;
    std::string dumps = args.framesDir.empty() ? HostPaths::logsDir() + "frames/" : args.framesDir + "/";
    if(args.dumpEvery || !args.script.empty())
        FileUtil::mkdirRecursive(dumps);

    // Frame pacing. A phone's GLSurfaceView renders on vsync (60 Hz); ScorpioOGLESRenderer.onDrawFrame adds a
    // 33 ms sleep when the engine enables the display throttle. The window here may be hidden (no vsync), so
    // pace in software.
    using Clock = std::chrono::steady_clock;
    const auto frameInterval = std::chrono::microseconds(16667);
    const auto runStart = Clock::now();
    auto nextFrame = runStart;
    auto lastDrawStart = runStart;
    if(args.seconds > 0 && args.probe && args.frames == 600)
        args.frames = 0;

    // Scroll wheel / two-finger scroll -> a two-finger pinch around the cursor (the game zooms with pinches).
    // Fingers go down on one frame and move on later ones, so the engine's gesture code sees a real pinch;
    // they lift after a short pause in scrolling.
    struct Pinch {
        bool active = false;
        int cx = 0, cy = 0;
        float half = 0, target = 0;
        Clock::time_point last;
    } pinch;
    auto pinchFingers = [&](float half, int& ax, int& bx) {
        ax = (int)std::lround(pinch.cx - half);
        bx = (int)std::lround(pinch.cx + half);
    };
    auto pinchEnd = [&] {
        if(!pinch.active)
            return;
        int ax, bx;
        pinchFingers(pinch.half, ax, bx);
        ptrReleased(env, bridgeCls, ax, pinch.cy, 0);
        ptrReleased(env, bridgeCls, bx, pinch.cy, 1);
        pinch.active = false;
    };
    auto endTouches = [&] {
        // A modal dialog may have swallowed the mouse-up: lift whatever is down.
        if(mouseDown && ptrReleased) {
            ptrReleased(env, bridgeCls, lastX, lastY, 0);
            mouseDown = false;
        }
        pinchEnd();
    };

    MacUI::installMagnifyMonitor();

    bool videoUp = false;  // one of the game's videos is playing over it (MacUI::startVideo)
    TestScript script;
    std::deque<GameJava::Dialog> scriptDialogs;  // dialogs waiting for the script's answer
    if(!args.script.empty()) {
        TestScript::Hooks hooks;
        // While a video is up, a touch lands on the video, as a real click does: it skips a skippable one and
        // never reaches the game.
        hooks.press = [&](int x, int y, int id) {
            if(videoUp)
                MacUI::skipVideo();
            else if(ptrPressed)
                ptrPressed(env, bridgeCls, x, y, id);
        };
        hooks.move = [&](int x, int y, int px, int py, int id) {
            if(!videoUp && ptrMoved)
                ptrMoved(env, bridgeCls, x, y, px, py, id);
        };
        hooks.release = [&](int x, int y, int id) {
            if(!videoUp && ptrReleased)
                ptrReleased(env, bridgeCls, x, y, id);
        };
        hooks.back = [&] {
            // Esc, through the same handler as the keyboard (a video gets it first).
            SDL_Event e{};
            e.type = SDL_EVENT_KEY_DOWN;
            e.key.windowID = SDL_GetWindowID(SDL_GL_GetCurrentWindow());
            e.key.key = SDLK_ESCAPE;
            e.key.scancode = SDL_SCANCODE_ESCAPE;
            e.key.down = true;
            SDL_PushEvent(&e);
        };
        hooks.quit = [&] { running = false; };
        // Real events through the same handlers as the mouse and window, not shortcuts into the game.
        hooks.wheel = [&](int x, int y, float dy) {
            SDL_Event e{};
            e.type = SDL_EVENT_MOUSE_WHEEL;
            e.wheel.windowID = SDL_GetWindowID(SDL_GL_GetCurrentWindow());
            e.wheel.y = dy;
            e.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
            e.wheel.mouse_x = x / density;
            e.wheel.mouse_y = y / density;
            SDL_PushEvent(&e);
        };
        hooks.magnify = [](float m) { MacUI::addMagnify(m); };  // as the trackpad monitor would report it
        hooks.video = [](const std::string& f, int flags) {
            GameJava::queueVideo(f.empty() || f[0] == '/' ? f : HostPaths::dataDir() + "files/dlc/" + f, flags);
        };
        hooks.window = [&](const std::string& what) {
            SDL_Window* win = SDL_GL_GetCurrentWindow();
            bool hidden = (SDL_GetWindowFlags(win) & SDL_WINDOW_HIDDEN) != 0;
            if((what == "minimize" || what == "restore") && hidden) {
                // A hidden test window can't be minimized: send the event macOS would send, to the same handler.
                SDL_Event e{};
                e.type = what == "minimize" ? SDL_EVENT_WINDOW_MINIMIZED : SDL_EVENT_WINDOW_RESTORED;
                e.window.windowID = SDL_GetWindowID(win);
                SDL_PushEvent(&e);
            } else if(what == "minimize") {
                SDL_MinimizeWindow(win);
            } else if(what == "restore") {
                SDL_RestoreWindow(win);
            } else if(what == "about") {
                Log::info(TAG, "About window: %s", MacUI::checkAboutWindow().c_str());
            } else if(what == "manage") {
                Log::info(TAG, "Manage window: %s", MacUI::chooseManageFromMenu().c_str());
            } else if(what.rfind("size ", 0) == 0) {
                int sw = 0, sh = 0;
                if(sscanf(what.c_str() + 5, "%d %d", &sw, &sh) == 2 && sw > 0 && sh > 0)
                    SDL_SetWindowSize(win, sw, sh);
                else
                    Log::warn(TAG, "window size: expected W H");
            } else if(what == "blur" || what == "focus") {
                SDL_Event e{};
                e.type = what == "blur" ? SDL_EVENT_WINDOW_FOCUS_LOST : SDL_EVENT_WINDOW_FOCUS_GAINED;
                e.window.windowID = SDL_GetWindowID(win);
                SDL_PushEvent(&e);
            } else {
                Log::warn(TAG, "window: unknown action %s", what.c_str());
            }
        };
        hooks.readPixel = [](int x, int y, unsigned char* rgba) { return GlesBridge::readPixel(x, y, rgba); };
        hooks.dump = [&](const std::string& name) { GlesBridge::dumpFramePNG(dumps + name + ".bmp", w, h); };
        if(!script.load(args.script, hooks, args.scriptFollow))
            return 1;
    }

    // Minimizing the window is Android's "app went to the background": BGActivity.processPaused, which is also
    // when the game uploads the town. Restoring it is BGOGLESRenderer's resume (the GL context survives, so no
    // texture rebuild).
    bool paused = false;
    auto pauseGame = [&] {
        if(!started || paused)
            return;
        endTouches();
        Log::info(TAG, "Pausing the game");
        if(videoUp)
            MacUI::pauseVideo(true);  // Android's suspendVideo: held where it is
        if(lcPause)
            lcPause(env, scorpioCls);
        if(lcStop)
            lcStop(env, scorpioCls);
        if(bridgePause)
            bridgePause(env, bridgeCls);
        if(lcAppPause)
            lcAppPause(env, scorpioCls);
        NimbleJava::applicationSuspend();
        paused = true;
    };
    auto resumeGame = [&] {
        if(!paused)
            return;
        Log::info(TAG, "Resuming the game");
        NimbleJava::applicationResume();
        if(bridgeResume)
            bridgeResume(env, bridgeCls);
        if(lcStart)
            lcStart(env, scorpioCls, JNI_FALSE);
        if(lcResume)
            lcResume(env, scorpioCls, JNI_FALSE);
        if(videoUp)
            MacUI::pauseVideo(false);
        paused = false;
        nextFrame = Clock::now();
    };

    for(int n = 0; running && (args.frames == 0 || n < args.frames); n++) {
        if(args.seconds > 0 && std::chrono::duration<double>(Clock::now() - runStart).count() >= args.seconds)
            break;
        if(g_quitSignal) {
            Log::info(TAG, "Asked to quit");
            break;
        }
        SDL_Event ev;
        while(SDL_PollEvent(&ev)) {
            switch(ev.type) {
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                Log::info(TAG, "The window's close button was pressed");
                break;
            case SDL_EVENT_QUIT:
                // Cmd+Q, the window closing, or a quit from macOS (also SIGINT or SIGTERM, which SDL turns into this).
                if(running)
                    Log::info(TAG, "Asked to quit by the Mac (Cmd+Q, the window closing, or macOS)");
                running = false;
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: {
                w = ev.window.data1;
                h = ev.window.data2;
                // Points to pixels for the pointer: changes when the window moves to a screen of another density.
                int pw = 0, ph = 0;
                SDL_GetWindowSize(SDL_GL_GetCurrentWindow(), &pw, &ph);
                if(pw > 0)
                    density = (float)w / (float)pw;
                Log::info(TAG, "Surface %dx%d px (density %.1f)", w, h, density);
                if(oglesResize)
                    oglesResize(env, bridgeCls, w, h);
                break;
            }
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
                if(started && !paused && lcFocus)
                    lcFocus(env, scorpioCls);
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                endTouches();
                if(started && !paused && lcFocusLost)
                    lcFocusLost(env, scorpioCls);
                break;
            case SDL_EVENT_WINDOW_MINIMIZED:
                pauseGame();
                break;
            case SDL_EVENT_WINDOW_RESTORED:
                resumeGame();
                break;
            case SDL_EVENT_KEY_DOWN:
                if(paused)
                    break;
                if(ev.key.key == SDLK_F && (ev.key.mod & SDL_KMOD_GUI) && !ev.key.repeat) {
                    SDL_Window* win = SDL_GL_GetCurrentWindow();
                    bool fs = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
                    SDL_SetWindowFullscreen(win, !fs);
                } else if(videoUp) {
                    // The video has the screen (Android: touches don't reach the game). Back / Space / Return skip
                    // it when the game allows that.
                    if(!ev.key.repeat && (ev.key.key == SDLK_ESCAPE || ev.key.key == SDLK_SPACE || ev.key.key == SDLK_RETURN))
                        MacUI::skipVideo();
                } else if(ev.key.key == SDLK_ESCAPE && !ev.key.repeat && keyPressed) {
                    keyPressed(env, bridgeCls, 4);  // Android KEYCODE_BACK (BGActivity.processBackPressed)
                }
                break;
            case SDL_EVENT_MOUSE_WHEEL: {
                if(videoUp || mouseDown || !ptrPressed || !ptrMoved || !ptrReleased)
                    break;
                float dy = ev.wheel.y;
                if(ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED)
                    dy = -dy;
                if(dy == 0)
                    break;
                const float minHalf = 0.03f * (float)w, maxHalf = 0.30f * (float)w;
                if(!pinch.active) {
                    pinch.cx = std::clamp((int)(ev.wheel.mouse_x * density), (int)(0.32f * w), (int)(0.68f * w));
                    pinch.cy = std::clamp((int)(ev.wheel.mouse_y * density), (int)(0.1f * h), (int)(0.9f * h));
                    pinch.half = pinch.target = dy > 0 ? 0.08f * w : 0.25f * w;
                    int ax, bx;
                    pinchFingers(pinch.half, ax, bx);
                    ptrPressed(env, bridgeCls, ax, pinch.cy, 0);
                    ptrPressed(env, bridgeCls, bx, pinch.cy, 1);
                    pinch.active = true;
                }
                // Wheel up / scroll away: fingers apart (zoom in).
                pinch.target = std::clamp(pinch.target * std::pow(1.12f, std::clamp(dy, -6.0f, 6.0f)), minHalf, maxHalf);
                pinch.last = Clock::now();
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                pinchEnd();
                if(ev.button.button == SDL_BUTTON_LEFT && ptrPressed && !videoUp) {
                    mouseDown = true;
                    lastX = (int)(ev.button.x * density);
                    lastY = (int)(ev.button.y * density);
                    ptrPressed(env, bridgeCls, lastX, lastY, 0);
                }
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if(mouseDown && ptrMoved) {
                    int x = (int)(ev.motion.x * density), y = (int)(ev.motion.y * density);
                    ptrMoved(env, bridgeCls, x, y, lastX, lastY, 0);
                    lastX = x;
                    lastY = y;
                }
                break;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if(ev.button.button == SDL_BUTTON_LEFT && mouseDown && ptrReleased) {
                    mouseDown = false;
                    ptrReleased(env, bridgeCls, (int)(ev.button.x * density), (int)(ev.button.y * density), 0);
                }
                break;
            default:
                break;
            }
        }

        if(float mag = MacUI::takeMagnify(); mag != 0 && !paused && !videoUp && !mouseDown && ptrPressed && ptrMoved && ptrReleased) {
            // Trackpad pinch: the same two-finger pinch as the scroll wheel, sized by the gesture itself.
            const float minHalf = 0.03f * (float)w, maxHalf = 0.30f * (float)w;
            if(!pinch.active) {
                float mx = 0, my = 0;
                SDL_GetMouseState(&mx, &my);
                pinch.cx = std::clamp((int)(mx * density), (int)(0.32f * w), (int)(0.68f * w));
                pinch.cy = std::clamp((int)(my * density), (int)(0.1f * h), (int)(0.9f * h));
                pinch.half = pinch.target = 0.15f * w;
                int ax, bx;
                pinchFingers(pinch.half, ax, bx);
                ptrPressed(env, bridgeCls, ax, pinch.cy, 0);
                ptrPressed(env, bridgeCls, bx, pinch.cy, 1);
                pinch.active = true;
            }
            pinch.target = std::clamp(pinch.target * (1.0f + std::clamp(mag, -0.5f, 0.5f)), minHalf, maxHalf);
            pinch.last = Clock::now();
        }
        if(paused) {
            // Nothing to draw while minimized: wait for the window to come back. A test script keeps running, so it
            // can restore the window itself.
            if(started)
                script.beforeFrame(w, h);
            SDL_WaitEventTimeout(nullptr, script.active() ? 50 : 250);
            continue;
        }
        if(started)
            script.beforeFrame(w, h);
        if(pinch.active) {
            // Move the fingers toward the scrolled-to spread (one step per frame), or lift them when idle.
            if(std::fabs(pinch.target - pinch.half) >= 1.0f) {
                int ax, bx, nax, nbx;
                pinchFingers(pinch.half, ax, bx);
                pinchFingers(pinch.target, nax, nbx);
                ptrMoved(env, bridgeCls, nax, pinch.cy, ax, pinch.cy, 0);
                ptrMoved(env, bridgeCls, nbx, pinch.cy, bx, pinch.cy, 1);
                pinch.half = pinch.target;
                // At the end of the travel, start a fresh pinch so scrolling can keep zooming.
                if(pinch.half <= 0.03f * w + 0.5f || pinch.half >= 0.30f * w - 0.5f)
                    pinchEnd();
            } else if(Clock::now() - pinch.last > std::chrono::milliseconds(180)) {
                pinchEnd();
            }
        }
        {
            auto now = Clock::now();
            if(GameJava::displayThrottle() && now - lastDrawStart < std::chrono::milliseconds(33))
                std::this_thread::sleep_for(std::chrono::milliseconds(33));
            lastDrawStart = Clock::now();
        }
        oglesRender(env, bridgeCls);

        if(!started) {
            if(!serverReady && !args.probe)
                MacUI::alert("The Thumbsons", "The built-in save server didn't start, so the game can't load your "
                             "town. Details are in logs/backend.log, in the data folder.", {"OK"});
            // ScorpioOGLESRenderer.onDrawFrame: first frame -> ScorpioJNI.start() -> init(plist) + LifecycleOnCreate.
            Log::info(TAG, "ScorpioJNI.init");
            jstring jplist = env->NewStringUTF(plist.c_str());
            scorpioInit(env, scorpioCls, jplist);
            if(lcOnCreate)
                lcOnCreate(env, scorpioCls);
            // Activity.onResume -> ScorpioJNI_Instance.onResume(true): LifecycleStart + LifecycleResume.
            if(lcStart)
                lcStart(env, scorpioCls, JNI_TRUE);
            if(lcResume)
                lcResume(env, scorpioCls, JNI_TRUE);
            if(lcFocus)
                lcFocus(env, scorpioCls);
            started = true;
            Log::info(TAG, "Engine started");
        }

        if(MacUI::takeManageRequest()) {
            endTouches();
            if(std::string shown = MacUI::showManage(); !shown.empty())
                Log::info(TAG, "Manage window showed: %s", shown.c_str());
            if(Manage::requested().kind != Manage::Pending::NONE) {
                Log::info(TAG, "Quitting to %s", Manage::requested().kind == Manage::Pending::RESTORE ? "restore a backup" : "set up again");
                running = false;
            }
        }

        for(auto& d : GameJava::takeDialogs()) {
            if(d.kind == GameJava::Dialog::VIDEO) {
                if(videoUp) {
                    // Android: "already playing a video, will not start a new one" (and reports nothing for it).
                    Log::info(TAG, "Video %s ignored: one is already playing", d.message.c_str());
                    continue;
                }
                bool shown = false;
                bool testRun = args.probe || script.active();
                if(!testRun || args.playVideos) {
                    SDL_Window* win = SDL_GL_GetCurrentWindow();
                    void* nsWindow = SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
                    endTouches();
                    // A test run plays it muted and unseen: the same player and timing, nothing on the screen.
                    shown = MacUI::startVideo(nsWindow, d.message, (d.flags & 1) != 0, testRun);
                }
                if(shown) {
                    videoUp = true;
                    Log::info(TAG, "Playing %s%s", d.message.c_str(), (d.flags & 1) ? " (skippable)" : "");
                } else {
                    // A test run, or a video that can't be opened: reported finished, as Android does on errors.
                    Log::info(TAG, "Video %s not played: reported finished", d.message.c_str());
                    if(videoComplete)
                        videoComplete(env, scorpioCls, JNI_TRUE);
                }
                continue;
            }
            if((d.kind == GameJava::Dialog::LINK || d.kind == GameJava::Dialog::PAGE) && (script.active() || args.probe)) {
                // Nothing to answer in a test run (and nothing may go to the web): note it and move on.
                Log::info(TAG, "Test run: not showing %s", d.kind == GameJava::Dialog::LINK ? "a web page" : "a page of the game's");
                continue;
            }
            if(script.active()) {
                std::string extra;
                for(auto& b : d.buttons)
                    extra += " [" + b + "]";
                if(d.kind == GameJava::Dialog::PICKER)
                    extra = " (" + std::to_string(d.choices.size()) + " choices, first \"" +
                            (d.choices.empty() ? "" : d.choices.front()) + "\", last \"" +
                            (d.choices.empty() ? "" : d.choices.back()) + "\")";
                Log::info(TAG, "Dialog for the script: kind %d, \"%s\" %s%s", (int)d.kind, d.title.c_str(),
                          d.message.c_str(), extra.c_str());
                scriptDialogs.push_back(std::move(d));
                continue;
            }
            if(args.probe)
                continue;  // headless runs leave the engine's questions unanswered
            endTouches();
            switch(d.kind) {
            case GameJava::Dialog::ALERT:
                // Button-less dialogs are status messages the engine dismisses itself.
                if(!d.buttons.empty()) {
                    int idx = MacUI::alert(d.title, d.message, d.buttons);
                    if(alertPressed)
                        alertPressed(env, scorpioCls, idx);
                }
                break;
            case GameJava::Dialog::KEYBOARD: {
                std::string text;
                if(MacUI::askText(d.title, d.text, d.hint, d.maxChars, false, text) && setTextFn)
                    setTextFn(env, scorpioCls, env->NewStringUTF(text.c_str()));
                break;
            }
            case GameJava::Dialog::PICKER: {
                int idx = MacUI::pick(d.title, d.choices, d.selected);
                if(pickerSelection)
                    pickerSelection(env, scorpioCls, idx);
                break;
            }
            case GameJava::Dialog::LINK:
                MacUI::offerLink(d.message);
                break;
            case GameJava::Dialog::PAGE: {
                // As on Android, following a link closes the page; the link then gets the same question.
                std::string link = MacUI::showPage(d.message, d.buttons.empty() ? "" : d.buttons[0]);
                if(!link.empty())
                    MacUI::offerLink(link);
                break;
            }
            case GameJava::Dialog::VIDEO:
                break;  // handled above
            }
        }
        while(!scriptDialogs.empty()) {
            auto& d = scriptDialogs.front();
            int idx = 0;
            std::string text;
            if(!script.answer(d, idx, text))
                break;  // the script hasn't queued an answer for this one yet
            if(d.kind == GameJava::Dialog::ALERT && alertPressed)
                alertPressed(env, scorpioCls, idx);
            else if(d.kind == GameJava::Dialog::KEYBOARD && setTextFn)
                setTextFn(env, scorpioCls, env->NewStringUTF(text.c_str()));
            else if(d.kind == GameJava::Dialog::PICKER && pickerSelection)
                pickerSelection(env, scorpioCls, idx);
            scriptDialogs.pop_front();
        }
        script.afterRender(w, h);
        if(GameJava::quitRequested())
            running = false;

        // The game's video: its own stop and pause requests, then whether it is still playing.
        if(int report = GameJava::takeVideoStopRequest(); report >= 0) {
            // stopVideoIfPlaying: Android removes the video if one is up and reports it finished either way.
            if(videoUp)
                MacUI::stopVideo();
            videoUp = false;
            if(videoComplete)
                videoComplete(env, scorpioCls, report ? JNI_TRUE : JNI_FALSE);
        }
        if(int pause = GameJava::takeVideoPauseRequest(); pause >= 0 && videoUp)
            MacUI::pauseVideo(pause == 1);
        if(videoUp && !MacUI::videoPlaying()) {
            videoUp = false;
            Log::info(TAG, "Video %s", MacUI::lastVideoEnd().c_str());
            if(videoComplete)
                videoComplete(env, scorpioCls, JNI_TRUE);
        }
        if(GameJava::takeLeaveRequest()) {
            // The game's own "Quit Game?" answered Yes (SimpsonsActivity.pressBackButton). This Android build closes
            // the game then, except while it is downloading content: then it only goes to the background, so the
            // download carries on. Same here: quit (saving first), or minimize during a download.
            if(isDownloadingDLC && isDownloadingDLC(env, scorpioCls)) {
                Log::info(TAG, "Asked to leave while content downloads: minimizing instead of quitting");
                SDL_MinimizeWindow(SDL_GL_GetCurrentWindow());
            } else {
                Log::info(TAG, "The game asked to close");
                running = false;
            }
        }

        if(args.dumpEvery && n % args.dumpEvery == 0) {
            std::string bmp = dumps + "frame-" + std::to_string(n) + ".bmp";
            GlesBridge::dumpFramePNG(bmp, w, h);
        }
        GlesBridge::swap();

        // vsync stand-in: at most 60 frames a second; if a frame ran long, don't try to catch up.
        nextFrame += frameInterval;
        auto now = Clock::now();
        if(nextFrame > now)
            std::this_thread::sleep_until(nextFrame);
        else if(now - nextFrame > frameInterval)
            nextFrame = now;
    }

    Log::info(TAG, "Shutting down");
    MacUI::stopVideo();
    if(SDL_Window* win = SDL_GL_GetCurrentWindow())
        SDL_HideWindow(win);  // quitting looks instant while the last save finishes
    pauseGame();
    // The pause makes the game upload the town to the built-in server: let that finish before exiting.
    if(NimbleJava::waitForNetworkIdle(1500, 20000))
        Log::info(TAG, "Saved: no requests left in flight");
    else
        Log::warn(TAG, "Quit while requests were still in flight");
    if(args.probe) {
        std::string report = HostPaths::logsDir() + "jni-classes.txt";
        vm.GenerateClassDump(report.c_str());
        Log::info(TAG, "JNI class report written to %s", report.c_str());
    }
    if(lcDestroy)
        lcDestroy(env, scorpioCls);
    NimbleJava::applicationQuit();
    // Stop the server only after the game's last requests are answered, then back up the town at rest.
    bool ownServer = Backend::owned();
    Backend::stop();
    if(ownServer)
        Saves::backup("after playing");
    // A new setup's downloads switch off after a session in which the town was saved and nothing new had to be
    // downloaded: then the game has its content. (The game can save the town before its content download is done,
    // so a saved town alone doesn't say that.)
    if(ownServer && contentAtStart >= 0 &&
       Settings::finishedSession(Saves::changedSince(sessionStart) && Manage::content().packages == contentAtStart))
        Log::info(TAG, "The game has its content, and the town was saved: content downloads are off again");
    if(std::string done = Manage::runRequested(); !done.empty())
        Log::info(TAG, "%s", done.c_str());
    GlesBridge::close();
    _exit(0);  // the engine owns threads we can't join cleanly yet
}
