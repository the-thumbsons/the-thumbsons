#pragma once
// New versions of The Thumbsons: the launcher says when one is out, and its Update button installs it.
//
// The town is never part of it. It's in the data folder, outside the app, and nothing here writes to <data>/saves or
// to the game's own copies of the town: it only reads them, for the backup and the trial below. What happens, in order;
// anything that isn't right stops it there, with the app and the town as they were:
//
//   1. Nothing else may be using the town: the game, its save server, or another copy of The Thumbsons.
//   2. The town is backed up into <data>/update-backups, every file compared with the town's, and each town in the
//      backup opened (Saves::backupForUpdate).
//   3. The disk image is downloaded. Which one, its size and its checksum come from update.json, on the release page,
//      signed with a key whose other half is in this app's Info.plist. So the page alone can't put a different app here.
//   4. The app in it is copied beside this one, hidden, and checked: its signature, that it's The Thumbsons, the version
//      it should be, and newer than this one.
//   5. It opens a copy of the town (--can-open), and must see what this version sees in it.
//   6. The two apps change places in one step (renamex_np, RENAME_SWAP): there's a whole app at every moment.
//   7. The new one opens. This one, from its new place, watches until the new one's launcher is up. If it stops before
//      that, or never starts, the two change places again and this version opens.
//
// The version before stays in <data>/updates/previous until the next update, for Go Back (the same steps, without 3).
// Only a release build updates: make_app.sh gives those the key and the address. Copies people build themselves have
// neither, and never ask.
#include <functional>
#include <string>
#include <vector>

namespace Updater {

struct Release {
    std::string version;
    long long build = 0;
    std::string minMacOS;
    std::string url;     // the disk image
    long long size = 0;  // its exact size
    std::string sha256;
    std::vector<std::string> notes;  // what's new, in a few plain lines
};

std::string version();  // this app's ("" for a development build)
bool available();       // whether this copy can update itself
std::string page();     // the release page, for doing it by hand ("" for a copy that doesn't update)

// Asks the release page for update.json, in the background; `done` comes on the main thread. It sends nothing about
// the player, the town or this Mac. `byHand`: the player asked (Check Now), so a version that didn't start here before
// counts again.
struct Check {
    bool ok = false;     // it answered, and what it said is signed by us
    bool newer = false;  // and there's a newer version than this one...
    bool fits = true;    // ...that runs on this macOS
    Release release;
    std::string why;     // !ok: what went wrong
};
void check(bool byHand, std::function<void(const Check&)> done);

// The update itself, in the background; both callbacks come on the main thread. `fraction` is 0 to 1, or -1 when it
// can't be known. `canCancel` turns false for the last moment, when the apps change places.
using Progress = std::function<void(const std::string& step, double fraction, bool canCancel)>;
struct Outcome {
    bool ok = false;         // the apps changed places: close the window, then call reopenAndWatch()
    bool cancelled = false;
    bool opened = false;     // macOS didn't let the app be replaced: the new version's disk image is open in Finder
    std::string why;         // !ok: what went wrong, for the player
};
void install(const Release& release, Progress progress, std::function<void(const Outcome&)> done);

// The version before this one, if it's still here ("": it isn't).
std::string previousVersion();
void goBack(Progress progress, std::function<void(const Outcome&)> done);

void cancel();
bool swapped();  // an update went in: this process is the version before now
// Opens the app that took this one's place, and stays until its launcher is up; if it can't get there, puts this one
// back and opens it. Call it last: then exit. (`more`: options for the app it opens, for tests.)
void reopenAndWatch(const std::vector<std::string>& more = {});

// At the start of every launcher: notes that this version started, and clears up after an update.
void starting();
// Once the launcher is up. Says what to tell the player about an update that just went in, or didn't (JSON; "" when
// there's nothing): {"kind": "updated"|"back"|"failed", "version", "from", "same": the town is as it was left}.
std::string launcherUp();

bool tidying();  // checking for a new version, or clearing up after an update, is still going on; for tests

// --can-open: whether this version can open the towns in its data folder, and what it sees in them, as a line of JSON.
// Other versions run it before they put this one in place: keep what it prints, and only add to it.
std::string canOpen(bool& ok);
// --try-update (for tests, and after a release): everything up to step 6, on whatever the release page offers, even this same
// version; nothing is replaced.
bool tryUpdate(std::string& said);
// --update-now and --go-back: without a window. True if the apps changed places; then call reopenAndWatch().
bool runNow(bool back, std::string& said);

}  // namespace Updater
