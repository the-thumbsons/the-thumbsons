#pragma once
// The game's language. EA translated the game into 15 languages besides English, and on a phone it follows the phone's.
// Here it follows this Mac's for a new player; someone who already has a town (it was always English up to 1.0.2) keeps
// English until they choose, in Settings (Manage The Thumbsons). The app's own windows are in English.
#include <ctime>
#include <string>
#include <vector>

namespace Language {

struct Entry {
    const char* code;      // in the content's index, and in settings.json: "es"
    const char* name;      // in the language itself: "Español"
    const char* language;  // as Android names it to the game (Locale.getLanguage()): "es"
    const char* locale;    // the same with a country (Locale.toString()): "es_ES"
};
const std::vector<Entry>& all();  // the ones offered, English first

// The player's choice: "auto" (the same as this Mac) or a code. Before the first choice: "auto" with no town yet, else
// "en". choose() keeps it (applies at the next start) and, for one that isn't English, has content downloads on until
// its files are here.
std::string choice();
bool choose(const std::string& code, std::string& error);

// This Mac's language, of the ones the game has: the first in the Mac's list that's here, or "en".
std::string macs();
// The code the choice comes to.
std::string wanted();

// At start: keeps the first choice, so a new player's language stays when they have a town.
void settle();
// What the game gets this time (wanted(), or "en" when that one's files can't be had).
void use(const std::string& code);
const Entry& current();

// As Android writes them in the game's language. `text` is UTF-8.
std::string upper(const std::string& text);
std::string lower(const std::string& text);
enum class Date { DateTime, Day, Time };  // "20 de enero de 2025, 14:05", "20 de enero", "14:05"
std::string date(time_t when, Date kind, bool gmt);

}  // namespace Language
