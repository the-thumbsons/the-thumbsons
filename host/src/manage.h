#pragma once
// What the Manage The Thumbsons window does (mac_ui.mm shows it; the same functions back the command-line options).
// Restoring a town and setting up again change files the running game uses, so they wait until it has quit:
// request one, quit, and the host runs it after the server has stopped and the town has been backed up.
#include <string>
#include <vector>

namespace Manage {

struct Backup {
    std::string name;  // the folder in saves/backups, e.g. 2026-12-11_14-05-20
    long long bytes = 0;
};
std::vector<Backup> backups();  // newest first

// Puts a backup back as the town. Only while the game and the server aren't running. The town as it was is backed
// up first, so this can be undone the same way.
bool restore(const std::string& name, std::string& error);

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

// Importing a town: findTown() finds the town in what the player chose (a .land file, or a zip or folder holding
// exactly one) and checks it the way the server reads towns (Backend::checkTown). It keeps a copy beside the saves
// folder, so the player's file stays where it is. importTown() then backs up the town as it is and puts that copy in
// its place: the player's town file, or, before the first session, saves/.imported-town.land, which the server makes
// the new player's town the first time the game asks for it. Only while the game and the server aren't running.
// Only the town: the donuts and money stay as they are.
struct TownFile {
    std::string from;  // the file or folder the player chose
    int level = 0;
    int buildings = 0;
};
bool findTown(const std::string& input, TownFile& town, std::string& error);
// `waiting` says it went to saves/.imported-town.land (there's no town yet).
bool importTown(bool& waiting, std::string& error);
void forgetTown();  // the player said no: findTown's copy goes

// Something to do once the game has quit.
struct Pending {
    enum Kind { NONE, RESTORE, SET_UP_AGAIN, IMPORT_TOWN } kind = NONE;
    std::string backup;  // for RESTORE
};
void request(const Pending& p);
Pending requested();
// Runs what was requested; returns a line for the log ("" if nothing was).
std::string runRequested();

}  // namespace Manage
