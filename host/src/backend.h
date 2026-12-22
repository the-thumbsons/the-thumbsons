#pragma once
#include <string>
#include <vector>

// The built-in save server (GameServer-Reborn on node), run as a hidden child of the game.
// It listens on 127.0.0.1:4242 only, starts with the game and stops with it. If the game process dies
// without stopping it, the server sees its stdin close and exits by itself.
namespace Backend {

// Starts the server. One already answering on 127.0.0.1:4242 is used only if it's this app's own server for this
// data folder (left from a session that didn't end cleanly); any other program there stops it, and problem() says
// what to quit. Makes the saves folder when there's none yet. False if it could not be started; problem() says why.
bool start();

// Who answers on 127.0.0.1:4242 now. For Taken, `who` names the program when it can be found ("node, process 812").
enum class PortState { Free, Ours, Taken };
PortState portState(std::string& who);

// Why start(), waitReady() or contentReady() returned false, in words for the player.
std::string problem();

// Waits until the server accepts connections. False on timeout or if it exited.
bool waitReady(int timeoutMs);

// Once the server is ready: whether the game's content is there to start with. Its index is the first package the game
// asks for; when it isn't on this Mac yet, this has the server download it. False when it can't be had (problem() says
// why): the game would only say "Cannot Connect to Server".
bool contentReady();

// Whether the game can start in this language (a code in the content's index): its files are here, or the next one could
// be downloaded just now. Only once the server is ready.
bool languageReady(const std::string& code);

// Called every second while the game runs: if the server we started has died, starts it again. Without it the game
// plays on, showing nothing, and saves nothing. After 5 tries in 10 minutes it gives up, and returns false that once:
// the player has to know.
bool keepRunning();

// Whether a package the game asked for couldn't be downloaded this session.
bool contentFailed();

// True while the server process start() launched is there (false when an existing one is being used, or once ours died).
bool owned();
// True if start() launched one this session, even if it has died since.
bool launched();

// Stops the server we started (no-op otherwise) and waits for it to exit.
void stop();
// A town file, as the server reads it (its src/thumbsons-town.js, run with the app's node). Doesn't need the server
// running. True once the checker answered: `ok` says whether it's a town, `problem` why not.
struct TownCheck {
    bool ok = false;
    int level = 0;
    int buildings = 0;
    std::string problem;
};
bool checkTown(const std::string& file, TownCheck& out, std::string& error);

// Runs one of the built-in server's scripts with the app's node: `args` start with the script (e.g.
// {"src/thumbsons-mods.js", "read", configPath()}). Doesn't need the server running. `out` gets the last line it
// printed (the scripts answer one line of JSON). False with `error` if it couldn't run, took longer than `seconds`, or
// printed nothing; a script that ran and said no still returns true (its JSON says why).
bool runTool(const std::vector<std::string>& args, std::string& out, std::string& error, int seconds = 30);
// The same, with every line it printed (the town script's scan answers one line per file).
bool runToolLines(const std::vector<std::string>& args, std::vector<std::string>& lines, std::string& error,
                  int seconds = 30);

// The server's config file, as start() writes it. writeServerConfig() writes it now, from the player's settings, so a
// script run before Play reads them.
std::string configPath();
bool writeServerConfig();

}  // namespace Backend
