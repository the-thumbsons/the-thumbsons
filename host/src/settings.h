#pragma once
// The player's choices, kept in <data>/settings.json. Keys this version doesn't know are kept as they are.
#include <string>

namespace Settings {

// Whether the built-in server may download content packages the content folder doesn't have, from the game's
// own content server. Off unless the player switches it on.
bool contentDownloads();

// Switches content downloads on or off. Switching them on also forgets which packages the content server didn't
// have, so those are tried again.
bool setContentDownloads(bool on, std::string& error);

// For a new setup with no content yet: downloads on until the game has its content. finishedSession() switches
// them off again after a session in which the town was saved and nothing new had to be downloaded. (The game can
// save the town before its content is in, so a saved town alone isn't enough.) Switching downloads on or off by
// hand ends this.
bool setContentDownloadsForFirstSession(std::string& error);
bool contentDownloadsForFirstSession();

// At quit, with whether the game has its content (see above). Returns true if it switched first-session downloads
// off.
bool finishedSession(bool hasContent);

}  // namespace Settings
