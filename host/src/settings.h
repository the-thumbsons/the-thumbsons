#pragma once
// The player's choices, kept in <data>/settings.json. Keys this version doesn't know are kept as they are.
#include <set>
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

// The game's language as the player chose it (Language::choice): "auto", a code like "es", or "" before the first start.
std::string language();
bool setLanguage(const std::string& code, std::string& error);

// Whether the launcher asks the release page for a new version when it opens (updater.h). On unless the player switches
// it off; a copy that wasn't made for a release never asks.
bool updateChecks();
bool setUpdateChecks(bool on, std::string& error);

// Which event the game plays (the built-in server's thumbsons-events.js chooses by these): "auto" (by today's date,
// the default), "off" (the real date), "pinned" to one event (its id in the server's calendar) from `pinnedAt`
// (milliseconds since 1970, when the player chose it) until it's over, or again and again with `repeat`; or "date",
// the game's clock on `date` (YYYY-MM-DD) when it was chosen (`dateSetAt`), then running. `seasonsOff` and `story`
// are Automatic's switches; they stay whatever the mode.
struct Events {
    std::string mode = "auto";
    std::string pinned;
    long long pinnedAt = 0;
    bool repeat = false;
    std::string date;
    long long dateSetAt = 0;
    std::set<std::string> seasonsOff;  // seasons Automatic leaves out (christmas, halloween, ...)
    bool story = true;                 // story events too
};
Events events();
bool setEvents(const Events& e, std::string& error);
// The same, as the built-in server takes them (config.thumbsonsEvents), as JSON text.
std::string eventsJson();

// How to undo the last mod (Manage::undoMod), as JSON text: {"what", "skip": hours} or {"what", "players": [the
// values before]}. "" if there's nothing to undo; setLastMod("") forgets it.
std::string lastMod();
bool setLastMod(const std::string& json, std::string& error);

}  // namespace Settings
