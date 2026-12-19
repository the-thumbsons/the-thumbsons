#pragma once
#include <string>

// The built-in save server (GameServer-Reborn on node), run as a hidden child of the game.
// It listens on 127.0.0.1:4242 only, starts with the game and stops with it. If the game process dies
// without stopping it, the server sees its stdin close and exits by itself.
namespace Backend {

// Starts the server unless one is already answering on 127.0.0.1:4242 (then that one is used).
// False if it could not be started.
bool start();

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
