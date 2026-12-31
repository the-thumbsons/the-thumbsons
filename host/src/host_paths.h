#pragma once
#include <string>

// Where The Thumbsons keeps its files. Everything lives under ~/Library/Application Support/The Thumbsons (or the
// folder THUMBSONS_DATA names), so rebuilding the app never touches saves.
namespace HostPaths {
    std::string root();          // .../The Thumbsons/ (or .../Springfield/, the older name, until it's moved)
    // Once, on a Mac set up while the app was called Springfield: renames ~/Library/Application Support/Springfield
    // to the new name. Not when THUMBSONS_DATA names a folder, or the new folder is already there. Call it only
    // while the app isn't running. Returns what it did, for the log ("" if nothing).
    std::string moveOlderDataFolder();
    std::string gameLibDir();    // the engine libraries (lib/arm64-v8a) from the player's checked copy
    std::string apkPath();       // the main APK of that copy (assets are read straight from it)
    std::string engineApkPath(); // its arm64 engine part, kept when the copy came as split APKs or a bundle
    std::string dataDir();       // the game's private "/data/data/<pkg>" storage
    std::string logsDir();
    std::string backendDir();    // the built-in server's config, log and notes (backend.cpp)
    std::string contentDir();    // the game's content packages, which the built-in server serves
    std::string settingsPath();  // the player's choices (settings.h)
    // The app's own files: in its bundle, or, for a development build run from the build folder, in the source tree
    // (found through paths relative to the executable, so no folder of the building Mac is compiled in).
    std::string exeDir();        // the running executable's folder, ending in '/'
    std::string androidLibDir(); // the Android-side libc.so, liblog.so and libjnivmsupport.so, ending in '/'
    std::string angleDir();      // ANGLE's libEGL.dylib and libGLESv2.dylib (THUMBSONS_ANGLE_DIR overrides)
    // Makes a folder and those above it. False if it can't (never throws, unlike FileUtil::mkdirRecursive): what needs
    // the folder then fails with its own message.
    bool makeDir(const std::string& path);
    // One copy of the app at a time on a data folder: whoever opens a window takes this lock (<data>/.lock) and keeps it
    // until it quits. lockData waits up to `seconds` for a copy that's on its way out; false if it's still there.
    bool lockData(double seconds);
    void unlockData();
    void ensure();               // create folders; point an installed engine at the built-in server
}
