#pragma once

// Town backups. The built-in server keeps the town under <data>/saves (users.db plus one folder per
// town); while the server is stopped, that folder is copied to saves/backups/<date_time>/, with the game's own
// copies of the town (<data>/data/files/save) in its game-save/. Only the newest 20 backups are kept, and an
// unchanged town is not backed up twice.
namespace Saves {

void backup(const char* reason);

// True if a file of the town (backups aside) was written at or after `since` (seconds since 1970).
bool changedSince(long long since);

}  // namespace Saves
