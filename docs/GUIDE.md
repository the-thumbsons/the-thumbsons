# The Thumbsons: the guide

Everything the README leaves out: how setup works, where your town lives, what goes over the network, and how
the app works inside.

## First start

The launcher asks for your copy of the game: drop it on the window, or press Install. It checks that the copy is
the right game and version, that EA's certificate signed it, and that its engine is exactly the one The Thumbsons
was made for. Then it keeps its own copy in the data folder. Your file isn't changed.

Next it offers to download the game's content, with the box ticked. Leave it ticked: without its content, the game
can't get past its loading screen. Press Play. The game asks for your age and shows EA's user agreement, then asks
to download updates: allow it. The first time, that takes a while. Then choose to play without an account: EA's
accounts are gone.

After that, the launcher says Welcome back, and Play starts the game. Delete, next to the game's size, moves the game
and its content to the Trash, in one folder. Your town stays. To play again, add your copy again (that folder from
the Trash works too), and the content downloads again.

## Your town
Your town is saved in `~/Library/Application Support/The Thumbsons/`, the data folder. It's backed up before and
after each session, and the 20 newest backups are kept.

**Settings**, at the top right of the launcher, opens Manage The Thumbsons, a window where you can (while you play,
it's in the app menu, Cmd+,):
- back up the town now, or restore a backup
- import a town from elsewhere (see below)
- switch content downloads on and off
- check the files: your kept game file against EA's signature and the tested engine, and what was made from it
- set the game up again from a new copy (your town and the content stay)
- open the data folder, and save a log for a bug report, with keys, tokens and device IDs taken out

**Importing a town.** Drop a town file on the launcher, or choose Import a Town in Settings. It takes a `.land`
file, like the ones GameServer-Reborn's dashboard exports, or a zip or folder with exactly one in it. The file is
checked first, the way the save server reads towns, and your file stays where it is. Your town as it is goes into
the backups, so you can go back with Restore. Only the town comes over: your donuts and money stay as they are.
Before your first session there's no town to replace, so the imported one becomes your town when you first play.

To remove The Thumbsons, quit it and drag it to the Trash. Your town, the game file and the content stay in the
data folder until you delete that folder too. The town exists only there, so keep a copy of `saves/backups/` if
you might come back.

## What goes over the network
- The save server runs on your Mac and listens on 127.0.0.1 only, so other computers can't reach it.
- The app's own web client, and the game's network calls, reach only that server.
- The one exception is the game's content: while content downloads are on, the save server fetches each package the
  game asks for, and doesn't have yet, from EA's content server. The address comes from your copy of the game.
  Downloads are on for a new setup, and switch off by themselves after a session in which your town was saved and
  nothing new had to be downloaded. Manage The Thumbsons switches them on and off.

The Thumbsons itself has no accounts, analytics or update checks. The game's own tracking calls go to the save
server on your Mac, and no further.

## How it works
The game's own arm64 engine runs directly on the Mac's processor. mcpelauncher's Android linker loads it, and the
Android and Java pieces it expects are rebuilt in C++. It draws through ANGLE (OpenGL ES on Metal), plays sound
through OpenAL, and shows the game's movies with the Mac's own video player. The save server is GameServer-Reborn,
from the Tapped Out: Reborn project, running on a copy of Node.js inside the app.

When the game starts, the app points its own copy of the engine at the built-in server instead of EA's. It keeps the
original next to it, and changes nothing else.

## Limits
- Only version 4.69.5 of the Android game works: the app is made for that exact engine.
- New players depend on EA's content server staying up. Installed copies keep their content.
- Features that needed EA's online services work only as far as the built-in server provides them.
- It has run on one Mac so far. Reports from other Macs, and other macOS versions, are welcome.

## Build it yourself
`docs/SETUP.md` builds the app from source, and `docs/TESTING.md` covers the tests. In short:

    tools/get_deps.sh
    host/package/make_app.sh
    host/package/make_dmg.sh

What's where:
- `host/`: the Mac host. `src/` has the loader, the stand-in Java classes, window and input, the movie player,
  save-server control, town backups, setup from your copy (`setup/`, `apk/`), the launcher and Manage windows
  (`mac_ui.mm`, `ui_pages.h`) and the test-script engine. `tests/` has the tests. `package/` builds the app and its
  disk image, and draws its icon.
- `deps/versions.env`: the exact third-party code and game build used. `deps/patches/`: our changes to that code.
- `tools/`: fetching the dependencies, collecting license notices, test helpers (`tools/test/`), and APK analysis
  and originality checks (`tools/analysis/`).
