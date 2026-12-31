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
#include <jnivm/trace.h>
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
#include "updater.h"
#include "language.h"
#include "manage.h"
#include <nlohmann/json.hpp>
#include <CoreFoundation/CoreFoundation.h>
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
#include <numeric>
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
    std::string gameLanguage;      // "auto" or a language's code: the game's language from the next start, then exit
    std::string contentDownloads;  // "on" or "off": let the built-in server download missing content, then exit
    std::string testSetupWindow;   // testing: PNG prefix; the setup window off screen with --setup-from's files
    std::string testManageWindow;  // testing: PNG prefix; the manage window off screen, with its file check
    std::string testModsWindow;    // testing: PNG prefix; the Mods window off screen, making real changes (a copy!)
    std::string testLauncherWindow;  // testing: PNG prefix; the launcher off screen as it opens once set up
    std::string testLauncherDelete;  // testing, on a throwaway data folder: the launcher's Delete, then
                                     // --setup-from's file dropped on it
    bool listBackups = false;      // print the town's backups, then exit
    std::string restoreBackup;     // put this backup back as the town (only while the app isn't running), then exit
    bool switchTown = false;       // bring back the other town (Manage::otherTown), the same way; then exit
    std::string importTown;        // import this town (a town file, or a folder, zip, 7z... with it), the same way; then exit
    std::string townChoice;        // with --import-town: which town, when it holds several
    bool noDonuts = false;         // with --import-town: leave out the donuts that came with the town
    bool checkFiles = false;       // check the installed game against the kept copy, then exit
    bool setUpAgain = false;       // set the game file aside (only while the app isn't running), then exit
    std::string saveLog;           // write the logs with keys taken out to this file, then exit
    bool portCheck = false;        // say who answers on the save server's port, then exit
    bool play = false;             // skip the launcher, straight into the game (Apply and Restart opens the app so)
    bool events = false;           // print the event the next start plays, then exit
    std::string setEvent;          // auto, off, an event's id, pin:ID[:repeat], date:YYYY-MM-DD, repeat:on|off; then exit
    std::vector<std::string> eventSeason;  // NAME=on|off: Automatic's switches (a season, or story); then exit
    bool mods = false;             // print the town's level, XP, money, donuts and event currencies, then exit
    std::vector<std::string> mod;  // donuts=N, money=N, level=N, xp=N, currency:TYPE=N (only while the app isn't
                                   // running); then exit
    bool clearJunk = false;        // take all the junk out of the town (the same way); then exit
    std::string skipAhead;         // move the town's times this many hours along (the same way); then exit
    bool finishAll = false;        // the same, a week: everything building or waiting is done
    bool undoMod = false;          // undo the last mod (the same way); then exit
    bool backUp = false;           // back the town up now (the same way); then exit
    bool canOpen = false;          // say whether this version opens the towns here, as JSON (updater.h); then exit
    bool checkUpdate = false;      // ask the release page for a new version, then exit
    bool tryUpdate = false;        // download it and check everything, replacing nothing; then exit
    bool updateNow = false;        // update as the launcher's button does, without a window
    bool goBack = false;           // the version before, the same way
    std::string testUpdateWindow;  // testing: PNG prefix; the launcher unseen, its Update button pressed for real
    bool quitWhenOpen = false;     // testing: the launcher opens unseen, then closes
    std::string player;            // which player's town the mods are for (when there's more than one)
    std::string unknown;           // an option this doesn't know, or one missing its value: said, then exit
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
        } else if(s == "--test-mods-window" && i + 1 < argc) {
            a.testModsWindow = argv[++i];
        } else if(s == "--test-launcher-window" && i + 1 < argc) {
            a.testLauncherWindow = argv[++i];
        } else if(s == "--test-launcher-delete" && i + 1 < argc) {
            a.testLauncherDelete = argv[++i];
        } else if(s == "--play") {
            a.play = true;
        } else if(s == "--events") {
            a.events = true;
        } else if(s == "--set-event" && i + 1 < argc) {
            a.setEvent = argv[++i];
        } else if(s == "--event-season" && i + 1 < argc) {
            a.eventSeason.push_back(argv[++i]);
        } else if(s == "--mods") {
            a.mods = true;
        } else if(s == "--mod" && i + 1 < argc) {
            a.mod.push_back(argv[++i]);
        } else if(s == "--clear-junk") {
            a.clearJunk = true;
        } else if(s == "--skip-ahead" && i + 1 < argc) {
            a.skipAhead = argv[++i];  // checked below
        } else if(s == "--finish-all") {
            a.finishAll = true;
        } else if(s == "--back-up") {
            a.backUp = true;
        } else if(s == "--can-open") {
            a.canOpen = true;
        } else if(s == "--check-update") {
            a.checkUpdate = true;
        } else if(s == "--try-update") {
            a.tryUpdate = true;
        } else if(s == "--update-now") {
            a.updateNow = true;
        } else if(s == "--go-back") {
            a.goBack = true;
        } else if(s == "--test-update-window" && i + 1 < argc) {
            a.testUpdateWindow = argv[++i];
        } else if(s == "--quit-when-open") {
            a.quitWhenOpen = true;
        } else if(s == "--undo-mod") {
            a.undoMod = true;
        } else if(s == "--player" && i + 1 < argc) {
            a.player = argv[++i];
        } else if(s == "--backups") {
            a.listBackups = true;
        } else if(s == "--restore-backup" && i + 1 < argc) {
            a.restoreBackup = argv[++i];
        } else if(s == "--switch-town") {
            a.switchTown = true;
        } else if(s == "--import-town" && i + 1 < argc) {
            a.importTown = argv[++i];
        } else if(s == "--town-choice" && i + 1 < argc) {
            a.townChoice = argv[++i];
        } else if(s == "--no-donuts") {
            a.noDonuts = true;
        } else if(s == "--check-files") {
            a.checkFiles = true;
        } else if(s == "--set-up-again") {
            a.setUpAgain = true;
        } else if(s == "--save-log" && i + 1 < argc) {
            a.saveLog = argv[++i];
        } else if(s == "--game-language" && i + 1 < argc) {
            a.gameLanguage = argv[++i];
        } else if(s == "--content-downloads" && i + 1 < argc) {
            a.contentDownloads = argv[++i];
        } else if(s == "--setup-from") {
            // one or more files (or a folder of split APKs), up to the next option
            while(i + 1 < argc && strncmp(argv[i + 1], "--", 2) != 0)
                a.setupFrom.push_back(argv[++i]);
        } else if(s.compare(0, 2, "--") == 0 && a.unknown.empty()) {
            a.unknown = s;  // (macOS's own, like -AppleLanguages, have one dash)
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
    if(!args.unknown.empty()) {
        fprintf(stderr, "%s: not an option of The Thumbsons, or its value is missing. Nothing was started or changed.\n",
                args.unknown.c_str());
        return 64;
    }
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
    if(!args.gameLanguage.empty()) {
        std::string error;
        if(!Language::choose(args.gameLanguage, error)) {
            std::string codes = "auto";
            for(auto& e : Language::all())
                codes += std::string(", ") + e.code;
            fprintf(stderr, "%s --game-language takes %s.\n", error.c_str(), codes.c_str());
            return 1;
        }
        printf("The game's language from the next start: %s.%s\n", Language::wanted().c_str(),
               Settings::contentDownloadsForFirstSession() ? " Content downloads are on until its files are here." : "");
        return 0;
    }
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
    if(args.canOpen) {
        bool ok = false;
        printf("%s\n", Updater::canOpen(ok).c_str());
        return ok ? 0 : 1;
    }
    if(args.checkUpdate || args.tryUpdate) {
        if(!Updater::available()) {
            printf("This copy of The Thumbsons doesn't check for new versions: it wasn't made for a release.\n");
            return 2;
        }
        if(args.tryUpdate) {
            std::string said;
            bool ok = Updater::tryUpdate(said);
            printf("%s\n", said.c_str());
            return ok ? 0 : 1;
        }
        int rc = -1;
        Updater::check(true, [&](const Updater::Check& c) {
            if(!c.ok)
                printf("Couldn't check: %s.\n", c.why.c_str());
            else if(!c.newer)
                printf("This is %s, the latest version.\n", Updater::version().c_str());
            else
                printf("%s is out (this is %s)%s.\n", c.release.version.c_str(), Updater::version().c_str(),
                       c.fits ? "" : (", for macOS " + c.release.minMacOS + " and later").c_str());
            rc = c.ok ? 0 : 1;
        });
        while(rc < 0)
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
        return rc;
    }
    // Restoring a town or setting up again needs the app quit: its server holds the town, and the game has the
    // engine open.
    auto thumbsonsRunning = [] {
        std::string who;
        switch(Backend::portState(who)) {
        case Backend::PortState::Free:
            return false;
        case Backend::PortState::Ours:
            fprintf(stderr, "Quit The Thumbsons first: it's running (its server answers on port 4242).\n");
            return true;
        case Backend::PortState::Taken:
            fprintf(stderr, "Another program is using the save server's port (4242%s%s): quit it first, so nothing "
                            "else could be serving the town.\n", who.empty() ? "" : ": ", who.c_str());
            return true;
        }
        return true;
    };
    // A town a newer version changed the files of: this one leaves it alone.
    const bool newerTown = Manage::townFormat() > Manage::kTownFormat;
    const char* kNewerTown = "This town was last saved by a newer version of The Thumbsons, in a way this one can't read";
    if(newerTown && (args.switchTown || !args.importTown.empty() || !args.testModsWindow.empty() || !args.mod.empty() ||
                     args.clearJunk || !args.skipAhead.empty() || args.finishAll || args.undoMod)) {
        fprintf(stderr, "%s. Nothing was changed.\n", kNewerTown);
        return 1;
    }
    if(args.backUp) {
        if(thumbsonsRunning())
            return 1;
        std::string problem;
        if(!Saves::backup("from the command line", problem)) {
            fprintf(stderr, "Couldn't back up the town: %s.\n", problem.c_str());
            return 1;
        }
        printf("The town is backed up.\n");
        return 0;
    }
    if(args.updateNow || args.goBack) {
        if(!Updater::available()) {
            printf("This copy of The Thumbsons doesn't update itself: it wasn't made for a release.\n");
            return 2;
        }
        if(!HostPaths::lockData(10)) {
            fprintf(stderr, "Quit The Thumbsons first: it's open.\n");
            return 1;
        }
        std::string said;
        bool ok = Updater::runNow(args.goBack, said);
        printf("%s\n", said.c_str());
        fflush(stdout);
        if(ok)
            Updater::reopenAndWatch(args.quitWhenOpen ? std::vector<std::string>{"--quit-when-open"} : std::vector<std::string>{});
        return ok ? 0 : 1;
    }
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
        printf("Restored the town from the backup %s. The town as it was is kept as another backup.\n", args.restoreBackup.c_str());
        return 0;
    }
    if(args.switchTown) {
        if(thumbsonsRunning())
            return 1;
        Manage::OtherTown town;
        std::string error;
        if(!Manage::switchTown(town, error)) {
            fprintf(stderr, "Couldn't switch towns: %s\n", error.c_str());
            return 1;
        }
        printf("The game now opens the other town (level %d, %d buildings%s%s). The one before is kept in its place.\n",
               town.level, town.buildings, town.savedOn.empty() ? "" : ", saved ", town.savedOn.c_str());
        return 0;
    }
    if(!args.importTown.empty()) {
        if(thumbsonsRunning())
            return 1;
        Manage::TownFile town;
        std::string error;
        bool waiting = false;
        if(!Manage::findTown(args.importTown, town, error, args.townChoice)) {
            fprintf(stderr, "Couldn't import the town: %s\n", error.c_str());
            for(auto& c : town.choices)
                fprintf(stderr, "  --town-choice '%s'  (level %d, %d buildings)\n", c.name.c_str(), c.level, c.buildings);
            return 1;
        }
        if(args.noDonuts)
            Manage::forgetDonuts();
        if(!Manage::importTown(waiting, error)) {
            fprintf(stderr, "Couldn't import the town: %s\n", error.c_str());
            return 1;
        }
        printf("Imported %s (level %d, %d buildings%s%s)%s%s.\n",
               town.name.c_str(), town.level, town.buildings, town.savedOn.empty() ? "" : ", saved ",
               town.savedOn.c_str(), town.donuts >= 0 && !args.noDonuts ? ", with its donuts" : "",
               waiting ? ": it becomes your town on the first session" : ". The town as it was is kept as a backup");
        return 0;
    }
    if(!args.testModsWindow.empty()) {
        if(thumbsonsRunning())
            return 1;
        printf("%s\n", MacUI::testModsWindow(args.testModsWindow).c_str());
        return 0;
    }
    if(args.events) {
        std::string json, error;
        if(!Manage::eventsToday(json, error)) {
            fprintf(stderr, "Couldn't ask the built-in server: %s\n", error.c_str());
            return 1;
        }
        nlohmann::json t = nlohmann::json::parse(json, nullptr, false);
        std::string mode = t.value("mode", std::string("auto"));
        Settings::Events ev = Settings::events();
        std::string how = mode == "off"      ? "off"
                          : mode == "pinned" ? std::string("one chosen event") + (t.value("repeat", false) ? ", repeating" : "")
                          : mode == "date"   ? "from a date of your choosing (" + ev.date + ")"
                                             : "automatic, by today's date";
        if(mode == "auto" && (!ev.seasonsOff.empty() || !ev.story)) {
            std::string off;
            for(auto& k : ev.seasonsOff)
                off += (off.empty() ? "" : ", ") + k;
            if(!ev.story)
                off += (off.empty() ? "" : ", ") + std::string("story");
            how += " (leaving out " + off + ")";
        }
        printf("Events: %s\n", how.c_str());
        if(t["event"].is_object()) {
            time_t ends = (time_t)((t["pinnedEnds"].is_number() ? t["pinnedEnds"].get<double>() : t["event"]["endsAt"].get<double>()) / 1000);
            char until[32];
            strftime(until, sizeof(until), "%Y-%m-%d", localtime(&ends));
            printf("Next start: %s (%s), until %s\n", t["event"].value("name", std::string()).c_str(),
                   t["event"].value("id", std::string()).c_str(), until);
        } else {
            printf("Next start: no event\n");
        }
        time_t game = (time_t)(t.value("gameNow", 0.0) / 1000);
        char date[32];
        strftime(date, sizeof(date), "%Y-%m-%d", gmtime(&game));
        printf("The game's date: %s\n", date);
        if(t["note"].is_string())
            printf("%s\n", t["note"].get<std::string>().c_str());
        // What's coming up: each change after the next start, in the next 120 days.
        std::string coming;
        auto& up = t["upcoming"];
        for(size_t i = 1; up.is_array() && i < up.size(); i++) {
            time_t at = (time_t)(up[i].value("at", 0.0) / 1000);
            char day[32];
            strftime(day, sizeof(day), "%Y-%m-%d", localtime(&at));
            coming += std::string(coming.empty() ? "" : "; ") +
                      (up[i]["event"].is_object() ? up[i]["event"].value("name", std::string()) : std::string("no event")) +
                      " from " + day;
        }
        printf("Coming up: %s\n", coming.empty() ? "no change in the next 120 days" : coming.c_str());
        return 0;
    }
    if(!args.eventSeason.empty()) {
        std::string summary, error;
        for(auto& es : args.eventSeason) {
            size_t eq = es.find('=');
            std::string name = es.substr(0, eq), value = eq == std::string::npos ? "" : es.substr(eq + 1);
            if(value != "on" && value != "off") {
                fprintf(stderr, "--event-season takes NAME=on or NAME=off (a season, such as christmas, or story)\n");
                return 2;
            }
            if(!Manage::setEventSeason(name, value == "on", summary, error)) {
                fprintf(stderr, "Couldn't change Automatic: %s\n", error.c_str());
                return 1;
            }
        }
        printf("%s\n", summary.c_str());
        return 0;
    }
    if(!args.setEvent.empty()) {
        std::string summary, error;
        if(!Manage::setEvent(args.setEvent, summary, error)) {
            fprintf(stderr, "Couldn't set the event: %s\n", error.c_str());
            return 1;
        }
        printf("%s\n", summary.c_str());
        return 0;
    }
    if(args.mods) {
        std::string json, error;
        if(!Manage::readMods(json, error)) {
            fprintf(stderr, "Couldn't read the town: %s\n", error.c_str());
            return 1;
        }
        nlohmann::json r = nlohmann::json::parse(json, nullptr, false);
        // The event on at the next start, and its currencies' labels.
        nlohmann::json currencies = nlohmann::json::array();
        std::string today, list, e2;
        if(Manage::eventsToday(today, e2) && Manage::eventsList(list, e2)) {
            nlohmann::json t = nlohmann::json::parse(today, nullptr, false), cal = nlohmann::json::parse(list, nullptr, false);
            std::string on = t["event"].is_object() ? t["event"].value("id", std::string()) : "";
            for(auto& e : cal["events"])
                if(!on.empty() && e.value("id", std::string()) == on && e["currencies"].is_array())
                    currencies = e["currencies"];
        }
        for(auto& p : r["players"]) {
            printf("Player %s: level %lld, XP %lld, money %lld, donuts %s\n", p.value("id", std::string()).c_str(),
                   p.value("level", 0LL), p.value("xp", 0LL), p.value("money", 0LL),
                   p["donuts"].is_number() ? std::to_string(p["donuts"].get<long long>()).c_str() : "none yet");
            printf("  Junk: %lld\n", p.value("junk", 0LL));
            for(auto& c : currencies) {
                std::string type = std::to_string(c.value("type", 0LL));
                auto& have = p["currency"];
                printf("  %s (currency:%s): %s\n", c.value("label", std::string()).c_str(), type.c_str(),
                       have.is_object() && have.contains(type) ? std::to_string(have[type].get<long long>()).c_str() : "none yet");
            }
        }
        if(r["players"].empty())
            printf("No town yet.\n");
        if(std::string u = Manage::undoableMod(); !u.empty())
            printf("Undo would undo: %s\n", u.c_str());
        return 0;
    }
    if(!args.mod.empty() || args.clearJunk || !args.skipAhead.empty() || args.finishAll || args.undoMod) {
        // Checked before anything runs: a number that isn't one, or is too big to be one, is refused (exit 2).
        auto whole = [](const std::string& text, long long& n) {
            if(text.empty() || text.size() > 12 || text.find_first_not_of("0123456789") != std::string::npos)
                return false;
            n = std::stoll(text);
            return true;
        };
        Manage::ModBatch batch;
        batch.player = args.player;
        batch.undoFirst = args.undoMod;
        batch.clearJunk = args.clearJunk;
        if(!args.mod.empty()) {
            nlohmann::json changes = nlohmann::json::object();
            for(auto& m : args.mod) {
                size_t eq = m.find('=');
                std::string k = m.substr(0, eq);
                long long n = 0;
                bool currency = k.rfind("currency:", 0) == 0 && k.size() > 9 &&
                                k.find_first_not_of("0123456789", 9) == std::string::npos;
                if(eq == std::string::npos || !(k == "donuts" || k == "money" || k == "level" || k == "xp" || currency) ||
                   !whole(m.substr(eq + 1), n)) {
                    fprintf(stderr, "--mod takes donuts=N, money=N, level=N, xp=N or currency:TYPE=N (N: a whole number)\n");
                    return 2;
                }
                if(currency)
                    changes["currency"][k.substr(9)] = n;
                else
                    changes[k] = n;
            }
            batch.changes = changes.dump();
        }
        long long hours = 0;
        if(!args.skipAhead.empty() && (!whole(args.skipAhead, hours) || hours < 1 || hours > 24 * 30)) {
            fprintf(stderr, "--skip-ahead takes a number of hours, 1 to 720\n");
            return 2;
        }
        if(args.finishAll && !args.skipAhead.empty()) {
            fprintf(stderr, "--finish-all and --skip-ahead: one or the other\n");
            return 2;
        }
        batch.skipHours = args.finishAll ? Manage::kFinishHours : (int)hours;
        if(thumbsonsRunning())
            return 1;
        std::string summary, error;
        if(!Manage::applyMods(batch, summary, error)) {
            if(!summary.empty())
                printf("%s\n", summary.c_str());
            fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        printf("%s\n", summary.c_str());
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
    const bool unseen = args.quitWhenOpen || !args.testUpdateWindow.empty();  // a test: no window waits for anyone
    const std::vector<std::string> again = unseen ? std::vector<std::string>{"--quit-when-open"} : std::vector<std::string>{};
    if(interactive) {
        // One copy at a time: two could each think the town is at rest.
        if(!HostPaths::lockData(10)) {
            Log::warn(TAG, "Another copy is open on this data folder: not opening");
            if(unseen)
                return 3;
            try {
                GlesBridge::initVideo();
            } catch(std::exception&) {
                return 1;
            }
            MacUI::alert("The Thumbsons is already open", "Another copy of it is using your town. Quit that one first.", {"OK"});
            return 0;
        }
        MacUI::testLauncherUnseen(args.quitWhenOpen, args.testUpdateWindow);
        Updater::starting();
    }
    if(newerTown) {
        Log::warn(TAG, "%s", kNewerTown);
        if(!interactive) {
            fprintf(stderr, "%s.\n", kNewerTown);
            return 4;
        }
        try {
            GlesBridge::initVideo();
        } catch(std::exception& e) {
            Log::error(TAG, "%s", e.what());
            return 1;
        }
        if(!MacUI::newerTown())
            return 0;
    }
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
                Updater::reopenAndWatch(again);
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
    if(interactive && !launched && !args.play && args.testVideo.empty() && args.showPage.empty()) {
        // Every other start a player makes: the launcher welcomes them back, and Play starts the game.
        try {
            GlesBridge::initVideo();
        } catch(std::exception& e) {
            Log::error(TAG, "%s", e.what());
            return 1;
        }
        if(!MacUI::runLauncher(true)) {
            Updater::reopenAndWatch(again);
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
    if(std::string problem; !Saves::backup("before playing", problem) && interactive) {
        // They choose: this session would have nothing to go back to.
        if(MacUI::alert("Your town couldn't be backed up",
                        "The Thumbsons backs up your town before every session, and this time it couldn't: " + problem +
                            ".\n\nYour town hasn't been changed. Free some space on this Mac and open The Thumbsons again, "
                            "or play without a new backup.",
                        {"Quit", "Play Anyway"}) != 1) {
            Log::info(TAG, "Not playing without a backup");
            return 0;
        }
        Log::warn(TAG, "Playing without a new backup, as the player chose");
    }
    const long long sessionStart = (long long)time(nullptr);
    // While a new setup's downloads are on, the content folder is counted now and at quit (see the end of main).
    const long long contentAtStart = Settings::contentDownloadsForFirstSession() ? Manage::content().packages : -1;
    if(!args.noServer && !Backend::start()) {
        // Another program on the server's port (the game would send the town to it), or no server at all: say why, and
        // stop before anything of the game is loaded.
        Log::error(TAG, "Not starting the game: %s", Backend::problem().c_str());
        if(!args.probe)
            MacUI::alert("The Thumbsons can't start", Backend::problem(), {"OK"});
        return 3;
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

    // Every call between the game and Java, in the log: for test runs. The game makes some every frame, which filled
    // the log with 8 MB every quarter of an hour. (THUMBSONS_TRACE_JAVA=1 or 0 says otherwise.)
    const char* trace = getenv("THUMBSONS_TRACE_JAVA");
    jnivm::traceCalls = trace ? *trace != '0' : args.probe;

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
    // Without it, or without the content's index, the game would only show EA's old "Cannot Connect to Server ... After
    // January 24th 2025": say what's really wrong, and stop.
    if(!args.noServer && !(Backend::waitReady(60000) && Backend::contentReady())) {
        Log::error(TAG, "Not starting the game: %s", Backend::problem().c_str());
        if(!args.probe)
            MacUI::alert("The Thumbsons can't start", Backend::problem(), {"OK"});
        Backend::stop();
        _exit(3);  // the engine is loaded: its threads can't be joined (see the end of main)
    }
    // The game's language: the player's, unless its files aren't here and can't be had. Then English, this time.
    Language::settle();
    std::string language = Language::wanted();
    if(language != "en" && !args.noServer && !Backend::languageReady(language)) {
        Log::warn(TAG, "The game's files for the language %s aren't here and can't be downloaded: English this time", language.c_str());
        language = "en";
    }
    Language::use(language);
    Log::info(TAG, "Language: %s (chosen: %s)", language.c_str(), Language::choice().c_str());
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
    // Something the player has to know. A test run writes it down instead of waiting for an answer.
    auto tell = [&](const std::string& title, const std::string& text, const std::vector<std::string>& buttons) {
        Log::info(TAG, "Told the player: %s: %s", title.c_str(), text.c_str());
        return args.probe ? 0 : MacUI::alert(title, text, buttons);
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
    std::vector<float> drawTimes, swapTimes;  // milliseconds a frame, since the script's last 'stats'
    auto statsStart = Clock::now();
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
            } else if(what == "mods" || what.rfind("mods ", 0) == 0) {
                Log::info(TAG, "Mods window: %s", MacUI::chooseModsFromMenu(what.size() > 5 ? what.substr(5) : "").c_str());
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
        hooks.stats = [&](const std::string& name) {
            // How long the game took to draw each frame (its own work, then the swap), and how many it showed a second.
            double secs = std::chrono::duration<double>(Clock::now() - statsStart).count();
            auto say = [](std::vector<float>& v) {
                std::sort(v.begin(), v.end());
                char out[96];
                snprintf(out, sizeof(out), "average %.2f ms, middle %.2f, slowest 5%% over %.2f, worst %.2f",
                         std::accumulate(v.begin(), v.end(), 0.0) / v.size(), v[v.size() / 2], v[v.size() * 95 / 100], v.back());
                return std::string(out);
            };
            if(!drawTimes.empty())
                Log::info(TAG, "Frames, %s: %zu in %.1f s, %.1f a second; draw %s; swap %s", name.c_str(), drawTimes.size(), secs,
                          drawTimes.size() / secs, say(drawTimes).c_str(), say(swapTimes).c_str());
            drawTimes.clear();
            swapTimes.clear();
            statsStart = Clock::now();
        };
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
                if(ev.key.key == SDLK_M && (ev.key.mod & SDL_KMOD_GUI) && (ev.key.mod & SDL_KMOD_SHIFT) && !ev.key.repeat) {
                    MacUI::requestMods();  // the app menu's Mods… (when the menu doesn't take the key itself)
                } else if(ev.key.key == SDLK_F && (ev.key.mod & SDL_KMOD_GUI) && !ev.key.repeat) {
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
        if(script.active())
            drawTimes.push_back(std::chrono::duration<float, std::milli>(Clock::now() - lastDrawStart).count());

        if(!started) {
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

        if(static Clock::time_point serverCheck; !args.noServer && Clock::now() >= serverCheck) {
            serverCheck = Clock::now() + std::chrono::seconds(1);
            if(!Backend::keepRunning()) {
                endTouches();
                if(tell("Your town isn't being saved",
                        "The Thumbsons' save server stopped, and starting it again didn't help. What you do from now on "
                        "may be lost.\n\nQuit The Thumbsons and open it again.",
                        {"Quit", "Keep Playing"}) == 0 && !args.probe)
                    running = false;
            }
        }
        if(MacUI::takeModsRequest()) {
            endTouches();
            if(std::string shown = MacUI::showMods(true); !shown.empty())
                Log::info(TAG, "Mods window showed: %s", shown.c_str());
            if(Manage::requested().kind == Manage::Pending::MODS) {
                Log::info(TAG, "Quitting to apply mods, then opening again");
                running = false;
            }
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
        auto swapStart = Clock::now();
        GlesBridge::swap();
        if(script.active())
            swapTimes.push_back(std::chrono::duration<float, std::milli>(Clock::now() - swapStart).count());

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
    // (With a server that died for good there's still a town to back up, as it was last saved.)
    bool ownServer = Backend::owned(), hadServer = Backend::launched();
    Backend::stop();
    std::string notBackedUp;
    if(hadServer)
        Saves::backup("after playing", notBackedUp);
    // A new setup's downloads switch off after a session in which the town was saved and nothing new had to be
    // downloaded: then the game has its content. (The game can save the town before its content download is done,
    // so a saved town alone doesn't say that; nor does a session offline, when what was missing couldn't come.)
    if(hadServer && Backend::contentFailed())
        Log::warn(TAG, "Some of the content the game asked for couldn't be downloaded: it's asked for again next time");
    if(ownServer && contentAtStart >= 0 &&
       Settings::finishedSession(Saves::changedSince(sessionStart) && Manage::content().packages == contentAtStart &&
                                 !Backend::contentFailed()))
        Log::info(TAG, "The game has its content, and the town was saved: content downloads are off again");
    std::string failed, why;
    if(std::string done = Manage::runRequested(failed, why); !done.empty())
        Log::info(TAG, "%s", done.c_str());
    if(!notBackedUp.empty())
        tell("Your town couldn't be backed up", "Your town is saved, but there's no new backup of it: " + notBackedUp + ".", {"OK"});
    if(!failed.empty())
        tell(failed, why, {"OK"});
    Manage::reopenIfRequested();
    GlesBridge::close();
    _exit(0);  // the engine owns threads we can't join cleanly yet
}
