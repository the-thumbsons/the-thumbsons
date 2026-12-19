#pragma once
// Setting the app up from the player's own copy of the game. It accepts one APK, the split APKs copied off
// a phone (the main one plus the arm64 part), a folder holding them, or an .apks/.xapk bundle.
//
// The copy is checked first:
//   - it is the right game and version
//   - EA signed it
//   - the engine is exactly the one the app was made for
// Then three things go into the data folder: the game file, the engine libraries and the startup settings.
// Nothing is downloaded, and the player's file itself is never changed.
#include <functional>
#include <string>
#include <vector>

namespace Setup {

// What the data folder still needs before the game can start, in words; "" when it's ready.
std::string missing();

// What the inputs turned out to be.
struct Found {
    std::string kind;    // "APK", "split APKs" or "bundle"
    std::string base;    // where the main APK is: "file" or "bundle > entry"
    std::string engine;  // where the arm64 engine is
};

// Finds the main APK and the one with the arm64 engine among the inputs, without checking them.
bool inspect(const std::vector<std::string>& inputs, Found& found, std::string& error);

// Checks the copy, then installs it. progress gets one line per step; on failure, error says what's wrong in
// words a player can act on, and the data folder is left as it was.
bool run(const std::vector<std::string>& inputs, const std::function<void(const std::string&)>& progress,
         std::string& error);

// The startup settings the game reads (the text Android would build from the manifest's <meta-data>), from an
// APK's manifest and resources, pointed at the built-in server.
bool makePlist(const std::string& apkPath, std::string& out, std::string& error);

// Where the game downloads its content from (the manifest's DLCLocation), read from the player's APK. The built-in
// server fetches missing packages from there, only while the player has content downloads switched on.
bool contentOrigin(const std::string& apkPath, std::string& out, std::string& error);

// The copy kept in the data folder, as inputs for run(): the main APK, plus the engine part of a setup from split
// APKs or a bundle.
std::vector<std::string> storedInputs();

// Checks the installed game against the copy kept in the data folder: that copy is still EA's, with the right
// engine, and the engine libraries and startup settings are the ones made from it. One line per check, starting
// "ok: " or "problem: ". True if nothing is wrong.
bool verify(std::vector<std::string>& report);

}  // namespace Setup
