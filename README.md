# The Thumbsons

![The Thumbsons: Tapped Out, running natively on Apple Silicon Macs](docs/screens/flyer.png)

Runs your own copy of The Simpsons: Tapped Out 4.69.5 for Android natively on Apple Silicon Macs, with no emulator,
and keeps your town on your Mac. EA shut the game's servers down on January 24, 2025. The Thumbsons brings its own
save server, which runs hidden while you play and stops when you quit.

**The save server is [GameServer-Reborn](https://github.com/TappedOutReborn/GameServer-Reborn), by the
[Tapped Out: Reborn](https://github.com/TappedOutReborn) contributors.** They worked out how to keep the game
running after EA's servers closed; The Thumbsons builds on their work, adds a Mac app around it, and shares its
changes under the same license (GPL-3.0). Thank you to everyone there.

**The Thumbsons isn't made, endorsed or supported by EA, Fox, Disney or anyone connected with the game or the
show.** Their names are used here only to say which game it runs. None of the game is in it: no game file, engine,
content, art or sound. You bring your own copy, and the game's content comes to your Mac from EA's own content
server.

## What you need
- A Mac with Apple silicon (M1 or later). The game's engine is built for ARM; Intel Macs can't run it natively.
- macOS 13 or later. It's built for macOS 13, and has been tried on macOS 27 on one M2 Mac so far.
- Your own copy of the game, **version 4.69.5 for Android**, as one of these:
  - the APK
  - the split APKs copied off a phone (the main one plus the arm64 part), as files or in a folder
  - an `.apks` or `.xapk` bundle
- About 7 GB of free space: the app, a copy of your game file, and the game's content, which the game also unpacks
  (about 3 GB each).
- An internet connection for the first session, while the game gets its content.

## Install
1. Download `The-Thumbsons-1.0.2.dmg` from the [releases page](../../releases). To check it, compare
   `shasum -a 256 The-Thumbsons-1.0.2.dmg` with the `.sha256` file next to it.
2. Open the disk image and drag The Thumbsons to Applications.
3. Open it. The app isn't notarized by Apple, so the first time, macOS stops it:
   - macOS 15 and later: open System Settings > Privacy & Security, find the message about The Thumbsons near the
     bottom, and choose Open Anyway.
   - macOS 13 and 14: Control-click the app, choose Open, then Open again.

   macOS remembers that choice for this copy of the app.

## First start

<img src="docs/screens/launcher.png" alt="The launcher, ready to play" width="700">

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

## Credits and licenses
The Thumbsons' own code is GPL-3.0 (`LICENSE`). `CREDITS.md` names everyone whose work it builds on and what each
part does for it:
- mcpelauncher, by the minecraft-linux contributors
- libjnivm, by ChristopherHX
- GameServer-Reborn and DLC-Downloader, by the Tapped Out: Reborn contributors
- tehfens' `patch_native.py`, the idea behind pointing the engine at another server
- SDL3, ANGLE, curl, nlohmann/json, epoll-shim and Node.js

The app carries every license text in `Contents/Resources/Notices/`; `tools/gather_notices.sh` collects them, and
stops the build if something the app links or carries has none. `tools/analysis/overlap.sh` lists the lines of our
code that also appear in mcpelauncher's code. The two places where our code follows mcpelauncher-client say so in an
"Origin:" note.

| Piece | Source | License |
| --- | --- | --- |
| mcpelauncher-linker (with Android's bionic and system/core code) | github.com/minecraft-linux | MIT; the Android code is Apache-2.0 and BSD |
| libc-shim, mcpelauncher-core, mcpelauncher-common, android-support-headers; mcpelauncher-client (followed by our code) | github.com/minecraft-linux | No license file of their own: distributed here under GPL-3.0, the license of mcpelauncher's main repository |
| mcpelauncher-mac-bin: the prebuilt Android-side libc.so (LLVM's libc), liblog.so and libjnivmsupport.so the app carries | github.com/minecraft-linux | No license file of its own: distributed here under GPL-3.0, like the row above; libc.so also under LLVM's license (Apache-2.0 with LLVM exceptions) |
| logger, file-util | github.com/minecraft-linux | Unlicense |
| epoll-shim | github.com/minecraft-linux (from jiixyj/epoll-shim) | MIT |
| libjnivm (Baron, fake-jni) | github.com/ChristopherHX/libjnivm | MIT |
| SDL3 | libsdl.org | zlib |
| curl | curl.se | curl license |
| nlohmann/json | github.com/nlohmann/json | MIT |
| GameServer-Reborn | github.com/TappedOutReborn/GameServer-Reborn | GPL-3.0 |
| DLC-Downloader (optional, `tools/download_content.sh`) | github.com/TappedOutReborn/DLC-Downloader | GPL-3.0 |
| ANGLE | copied from an Electron app (`third_party/angle/README.md`) | BSD-3-Clause, plus the code inside it |
| node | nodejs.org | MIT, plus its bundled parts |

The parts with no license file of their own have been asked about upstream. If their authors see it differently,
those parts will be replaced.

The game, its content, its names and its art belong to EA and the show's owners. None of it is in this repository
or in the app.
