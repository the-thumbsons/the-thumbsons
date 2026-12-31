#pragma once
#include <string>

// Town backups. The built-in server keeps the town under <data>/saves (users.db plus one folder per
// town); while the server is stopped, that folder is copied to saves/backups/<date_time>/, with the game's own
// copies of the town (<data>/data/files/save) in its game-save/. Only the newest 20 backups are kept, and an
// unchanged town is not backed up twice.
//
// A backup is made under a hidden name, every file in it is compared with the town's, and only then does it get its
// name. One that can't be finished is taken away again: it never counts, and never pushes an older one out.
namespace Saves {

// True when the town is backed up: a new backup was made, the last one already holds it as it is, or there's no town
// yet. False when it couldn't be, with why in `problem`: whatever was going to change the town must not go on.
bool backup(const char* reason, std::string& problem);

// The same before the app updates itself (or goes back) from version `from` to `to`, in
// <data>/update-backups/<date_time>_<from>-to-<to>/: apart from the others, so it's never pushed out. `name` is that
// folder's name ("": no town yet).
bool backupForUpdate(const std::string& from, const std::string& to, std::string& name, std::string& problem);

// Whether a backup folder holds every file its own list says, at the right size. (One made before 1.1 has no list:
// that's true too.) `problem` says what's missing.
bool complete(const std::string& folder, std::string& problem);

// What the town's files are now: the path, size and time of each. The same text means nothing was written since.
std::string signature();

// True if a file of the town (backups aside) was written at or after `since` (seconds since 1970).
bool changedSince(long long since);

}  // namespace Saves
