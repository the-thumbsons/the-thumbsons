#pragma once
// What the Manage The Thumbsons window does (mac_ui.mm shows it; the same functions back the command-line options).
// Restoring a town and setting up again change files the running game uses, so they wait until it has quit:
// request one, quit, and the host runs it after the server has stopped and the town has been backed up.
#include <string>
#include <vector>

namespace Manage {

struct Backup {
    std::string name;  // the folder in saves/backups, e.g. 2026-12-11_14-05-20; or in update-backups, with the versions
    long long bytes = 0;
};
std::vector<Backup> backups();  // newest first

// Puts a backup back as the town. Only while the game and the server aren't running. The town as it was is backed
// up first, so this can be undone the same way.
bool restore(const std::string& name, std::string& error);

// How the town's files are kept, as a number that goes up only when a version changes it in a way older ones can't read.
// The version that does so writes the new number to <data>/saves/.thumbsons-format when it converts the town. That file
// goes with the town into every backup and back out of it; without one it's 1, and it has been so far.
// A version that finds a higher number than its own leaves the town alone (main.cpp asks the player what to do).
constexpr int kTownFormat = 1;
int townFormat();
// The newest backup this version can open, for that question. False if there's none.
bool newestReadable(Backup& backup);

// Moves the game file and what was made from it (apk/ and game/) aside, into previous-setup/<date_time>/, so the
// next launch asks for a copy of the game again. The town and the content stay. `movedTo` is that folder.
bool setUpAgain(std::string& movedTo, std::string& error);

// The game, as the launcher's Delete takes it away (MacUI::deleteGameFile): the game file (apk/), what setup made from
// it (game/, and previous-setup/ from Set Up Again), the built-in server's content, and the game's own content in its
// folder (its downloads, what it unpacked from the game file, and its notes of both). Only what exists, and the space
// it takes. The town, its backups, the install's IDs and the game's other files stay, so adding the game again brings
// the town back; the game then downloads its content again.
struct GameFile {
    struct Part {
        std::string path;  // where it is now
        std::string as;    // where it goes in the folder that goes to the Trash; the game file sits at its top
    };
    std::vector<Part> parts;
    long long bytes = 0;
};
GameFile gameFile();

// The content folder: how many packages it holds and how much space they take.
struct Content {
    std::string folder;
    size_t packages = 0;
    long long bytes = 0;
};
Content content();

// The app's and the server's logs in one text, with keys, tokens, IDs that identify the device, and the home folder's
// name taken out, for a bug report.
std::string cleanLog();
std::string maskSecrets(const std::string& text);  // the masking cleanLog() applies, for tests

// Importing a town: findTown() looks through what the player chose for towns, in every form the server reads them
// (src/thumbsons-town.js: a plain town such as a .land or .pb file, the game's own copy with its 12-byte header as
// teamtsto.org's backups are, either one gzipped). What they chose can be one file of any name, a folder, a zip, or an
// archive macOS's tar reads (7z, rar, tar). With one town there, that's the one; with several, findTown returns false
// with `choices` listing them, and is called again with `choice` set to one's name. The chosen town is copied beside the
// saves folder as the server keeps towns, the player's file staying where it is, with its donuts when a donuts file
// sits beside it (`donuts`; forgetDonuts() leaves them out). importTown() then backs up the town as it is and puts
// that copy in its place: the player's town file (the game's own copies of the old town go, so the game doesn't send
// them back over it), or, before the first session, saves/.imported-town.land, which the server makes the new player's
// town the first time the game asks for it. Only while the game and the server aren't running. The town brings its own
// money; the donuts stay as they are unless the town brought its own.
struct TownFile {
    std::string from;  // the file or folder the player chose
    std::string name;  // the town's file, as found in it ("towns/mytown")
    int level = 0;
    int buildings = 0;
    long long savedAt = 0;  // when it was last played, seconds since 1970 (0: the town doesn't say)
    std::string savedOn;    // the same, as a day ("20 Jan 2025"), or ""
    std::string format;     // "plain", "the game's own copy", "gzip, ..."
    int donuts = -1;        // the donuts that came with it (-1: none)
    struct Choice {
        std::string name;  // its file, as found in what the player chose
        int level = 0;
        int buildings = 0;
        long long savedAt = 0;
        std::string townName;  // the name the town has in the game, if it says
    };
    std::vector<Choice> choices;  // findTown found several towns, and chose none
};
bool findTown(const std::string& input, TownFile& town, std::string& error, const std::string& choice = "");
// `waiting` says it went to saves/.imported-town.land (there's no town yet).
bool importTown(bool& waiting, std::string& error);
// A second town, one the game doesn't open: 1.0.x could sign a player in twice, and the town under the first account (an
// imported one, say) was never seen again. False when there's none. switchTown() has the two change places (their donuts
// too), after a backup: the game opens the other one from then on. Only while the game and the server aren't running.
struct OtherTown {
    int level = 0;
    int buildings = 0;
    std::string savedOn;  // "20 Jan 2025", or ""
};
bool hasTown();  // whether there's a town here at all (one imported before the first session isn't one yet)
bool otherTown(OtherTown& town);
bool switchTown(OtherTown& town, std::string& error);
void forgetTown();   // the player said no: findTown's copies go
void forgetDonuts(); // import the town without the donuts that came with it

// Mods (the Mods window, and --mod, --clear-junk, --skip-ahead, --finish-all, --undo-mod). They change the town's files (the
// built-in server's thumbsons-mods.js does it, in every copy of the town), so only while the game and the server aren't
// running: over the game, the window asks the game to quit first (Pending::MODS). One player's town at a time: the one
// named, or the one the game opens. Each batch backs up the town first and remembers how to undo all of it at once.
// `summary` is a line for the player and the log.
bool readMods(std::string& json, std::string& error);  // {"ok":true,"players":[{"id","level","xp","money","donuts",
                                                        //   "currency":{"TYPE":N},"junk":N,
                                                        //   "tutorial":true|false}]}
struct ModBatch {
    std::string player;      // the player's id ("": the one whose town the game opens)
    std::string changes;     // JSON: {"donuts","money","level","xp","currency":{"TYPE":N}}, any of them ("": none)
    bool clearJunk = false;  // then all the junk goes (not during the tutorial, which needs it)
    int skipHours = 0;       // then every time in the town this many hours earlier: what was building is done
    bool undoFirst = false;  // first undo the last batch
};
constexpr int kFinishHours = 7 * 24;  // Finish everything now: a week ahead
bool applyMods(const ModBatch& batch, std::string& summary, std::string& error);
bool undoMod(std::string& summary, std::string& error);
std::string undoableMod();  // what Undo would undo, in words ("" if nothing)

// Events: which event the game plays (the built-in server chooses, by Settings::events()). Changing it takes effect the
// next time the game starts.
bool eventsToday(std::string& json, std::string& error);  // what the next start will choose, as the server says
bool eventsList(std::string& json, std::string& error);   // the server's calendar
// "auto", "off", an event's id or "pin:ID" (pinned from now), "pin:ID:repeat" (again and again), "date:YYYY-MM-DD"
// (the game's clock on that day from now), or "repeat:on"/"repeat:off" (for the event pinned). `summary` says what the
// game will play.
bool setEvent(const std::string& choice, std::string& summary, std::string& error);
// Automatic's switches: a season (its key in the calendar: christmas, halloween, ...) or "story", on or off.
bool setEventSeason(const std::string& name, bool on, std::string& summary, std::string& error);

// Something to do once the game has quit.
struct Pending {
    enum Kind { NONE, RESTORE, SET_UP_AGAIN, IMPORT_TOWN, SWITCH_TOWN, MODS } kind = NONE;
    std::string backup;  // for RESTORE
    // For MODS, any of: mods to apply (JSON), junk to clear, hours to skip ahead, the last mod to undo, for one player. Event changes
    // need nothing here: they're settings, read at the next start.
    std::string mods;
    bool clearJunk = false;
    int skipHours = 0;
    bool undo = false;
    std::string player;
    bool reopen = false;  // open The Thumbsons again afterwards, straight into the game (--play)
};
void request(const Pending& p);
Pending requested();
// Runs what was requested; returns a line for the log ("" if nothing was). When it couldn't be done, `failed` says so
// to the player ("The town wasn't restored") and `why` the reason: the game has quit by then, and nothing else would.
// Then, if it asked to, opens The Thumbsons again (reopenIfRequested, the last thing before exiting).
std::string runRequested(std::string& failed, std::string& why);
void reopenIfRequested();

}  // namespace Manage
