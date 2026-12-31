#pragma once
#include <string>
#include <vector>

// Native macOS stand-ins for the Android dialogs the game opens (AlertDialog, the text-entry keyboard dialog,
// the NumberPicker dialog). All are modal and must be called on the main thread, between frames.
namespace MacUI {

// Returns the index of the button pressed, in the order given (Android order).
int alert(const std::string& title, const std::string& message, const std::vector<std::string>& buttons);

// Text entry. False if cancelled. maxChars > 0 limits the length (in characters).
bool askText(const std::string& title, const std::string& initial, const std::string& hint, int maxChars, bool numeric,
             std::string& out);

// Picks one of `choices`; returns the chosen index (the initial one if the dialog is dismissed).
int pick(const std::string& title, const std::vector<std::string>& choices, int initial);

// Trackpad pinch (magnify gesture), which SDL does not report. Install once; then takeMagnify() returns the
// magnification gathered since the last call (0 if none; > 0 means the fingers spread apart).
void installMagnifyMonitor();
float takeMagnify();
void addMagnify(float m);  // testing: as if the trackpad had reported `m`

// A web page the game wants to show (EA's help site, its terms). Asks first; if the player agrees, opens it in
// their browser without its query and fragment, which carry the device's IDs and EA tokens. Only http(s)
// addresses. True if it was opened.
bool offerLink(const std::string& url);

// A page that ships with the game (its help page) in a window that loads nothing from the web. Returns the
// address of a link the player clicked (the window closes then, as on Android), or "" if they just closed it.
std::string showPage(const std::string& html, const std::string& closeLabel);

// Testing: renders `html` the way showPage does, off screen, and writes a PNG of it. False if it couldn't.
bool snapshotPage(const std::string& html, const std::string& pngPath);

// The game's videos (its intro and story cutscenes), played over the whole game window the way Android's video
// surface covers the game, which keeps running underneath. `window` is the game's NSWindow. A click skips a
// skippable video (keys go to the game window: the host calls skipVideo for them). False if the video can't be
// played; the game is then told it finished, as Android does.
// `headless` (test runs): muted, and nothing shown; everything else as usual.
bool startVideo(void* window, const std::string& path, bool skippable, bool headless = false);
// Once a frame while a video is up: true while it plays; false once it ended, was skipped or failed (gone then).
bool videoPlaying();
void skipVideo();             // only skips a skippable video
void pauseVideo(bool pause);  // the game went to the background / came back
void stopVideo();             // removes it now, whatever its state
std::string lastVideoEnd();   // how the last one ended, for the log ("skipped at 3.2 of 40.8 s")
// Testing: plays `path` muted over an off-screen window and checks it decodes, shows, advances, ends and can be
// skipped. Writes one decoded frame to `pngPath`. False if any of that fails.
bool testVideo(const std::string& path, const std::string& pngPath);

// Testing: opens the standard About window the way app menu > About does, reads back what it shows (the menu
// item's title, then each new window's texts), closes it, and returns that as one line for the log.
std::string checkAboutWindow();

// The launcher, on every start a player makes (call after GlesBridge::initVideo). While it isn't set up (setUp
// false), the player adds their own copy of the game: it's checked and installed (setup/setup.h), and they choose
// whether the built-in server may download the game's content. Once set up, it welcomes them back, and its Delete
// (deleteGameFile, after asking) turns it into the launcher a new player sees. True once they pressed Play; false if
// they closed it.
bool runLauncher(bool setUp);
// Testing: the next launcher stays off the screen. It closes by itself once it's up (`quitWhenOpen`), or presses its
// Update button, saving pictures and <updatePng>.txt, what it showed at each step.
void testLauncherUnseen(bool quitWhenOpen, const std::string& updatePng);
// The town was saved by a newer version, in a way this one can't read (Manage::kTownFormat): asks what to do. True if a
// backup was put back and this version can go on; false to quit.
bool newerTown();
// Moves the game and its content (Manage::gameFile) into one folder, "The Thumbsons game", and that folder to the Trash.
// Dropped on the launcher, that folder sets the game up again. Only while the game isn't running. All or nothing: after an error, every part is back
// where it was. `trashed` is where the folder went.
bool deleteGameFile(std::string& trashed, std::string& error);
// "Manage The Thumbsons…" in the app menu (once the game window is up). takeManageRequest() is true once after the
// player chose it; then showManage() opens the window (modal: the game waits). If the player asked to restore a
// backup or set up again, Manage::requested() says so, and the host quits to do it.
void installManageMenuItem();
bool takeManageRequest();
// Returns what the window showed when a test script opened it ("window manage"), else nothing.
std::string showManage();
// Mods… in the app menu (Cmd+Shift+M; installManageMenuItem adds it). takeModsRequest() is true once after the player
// chose it (or requestMods() was called, for the key in the game window); then showMods() opens the window (modal).
// In the game (`inGame`), its changes are gathered: if the player pressed Apply and Restart, Manage::requested() says
// so, and the host quits, applies them and opens again. From the launcher they happen at once. THUMBSONS_TEST_MODS=PNG
// makes it save a picture, note what it shows (returned) and close by itself.
void requestMods();
bool takeModsRequest();
std::string showMods(bool inGame);
// For test scripts: choose Mods… in the app menu, as a click does. `then`: empty, the window closes itself; or the
// changes to gather, as the page keeps them ({"event": ID, "mods": {...}, "skip": H}), then Apply and Restart.
std::string chooseModsFromMenu(const std::string& then);
// For test scripts: choose Manage The Thumbsons in the app menu, as a click does. The window then shows between frames
// and closes by itself.
std::string chooseManageFromMenu();
// Testing, off screen: the setup window with `inputs` as if dropped on it, then Play; and the manage window with
// its file check. PNGs of each state go to <pngPrefix>-*.png; `text` / the return value is what the page shows.
bool testSetupWindow(const std::vector<std::string>& inputs, const std::string& pngPrefix, std::string& text);
std::string testManageWindow(const std::string& pngPrefix);
// Testing: the Mods window off screen, over the launcher (sets donuts, pins an event, undoes, back to Automatic: real
// changes, so only on a copy of the data folder) and over the game (gathers changes, presses Apply and Restart; nothing
// quits). Saves PNGs and returns what it showed at each step.
std::string testModsWindow(const std::string& pngPrefix);
// Testing, off screen: the launcher as it opens once set up (read only). A PNG goes to <pngPrefix>-welcome.png; the
// return value is what the page shows.
std::string testLauncherWindow(const std::string& pngPrefix);
// Testing, off screen, on a throwaway data folder (it deletes the game): the launcher once set up, then its Delete (the
// question answered yes), then a copy of the game dropped on it, as a new player adds theirs: `inputs[0]`, or else the
// folder Delete put in the Trash. PNGs go to <pngPrefix>-welcome.png, -deleted.png and -setup.png; the return value is
// what the page showed at each step, and whether it took a drop before and after the delete. `ok` is true if it
// refused the first, took the second and ended set up again.
std::string testLauncherDelete(const std::string& pngPrefix, const std::vector<std::string>& inputs, bool& ok);
}  // namespace MacUI
