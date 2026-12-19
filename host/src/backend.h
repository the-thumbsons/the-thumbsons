#pragma once
#include <string>

// The built-in save server (GameServer-Reborn on node), run as a hidden child of the game.
// It listens on 127.0.0.1:4242 only, starts with the game and stops with it. If the game process dies
// without stopping it, the server sees its stdin close and exits by itself.
namespace Backend {

// Starts the server. One already answering on 127.0.0.1:4242 is used only if it's this app's own server for this
// data folder (left from a session that didn't end cleanly); any other program there stops it, and problem() says
// what to quit. False if it could not be started.
bool start();

// Who answers on 127.0.0.1:4242 now. For Taken, `who` names the program when it can be found ("node, process 812").
enum class PortState { Free, Ours, Taken };
PortState portState(std::string& who);

// Why start() returned false, in words for the player; empty when there's nothing they can do about it.
std::string problem();

// Waits until the server accepts connections. False on timeout or if it exited.
bool waitReady(int timeoutMs);

// True if start() launched our own server process (false when an existing one is being used).
bool owned();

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

}  // namespace Backend
