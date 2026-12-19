# Setting The Thumbsons up from scratch

How to build The Thumbsons from source, and what each part of a data folder is. The data folder is
`~/Library/Application Support/The Thumbsons/`, written `<data>` below. Versions and checksums are in
`deps/versions.env`. `docs/TESTING.md` covers the tests.

## 1. Tools
- An Apple Silicon Mac, and Xcode's command-line tools (`xcode-select --install`).
- Homebrew: `brew install cmake ninja pkgconf`. (`jadx` and `openjdk` are only for the analysis
  helpers in `tools/analysis/`; setting the game up doesn't need them.)
- node `v22.23.2`: the official darwin-arm64 build from nodejs.org, unpacked so that `~/.local/node/bin/node`
  exists. Another place works too, with `THUMBSONS_NODE=/path/to/node` for the scripts below.
- ANGLE's `libEGL.dylib` and `libGLESv2.dylib`, copied into `third_party/angle/`. Where to get them is in
  `third_party/angle/README.md`.

## 2. Code
    tools/get_deps.sh

This fetches two things at the pinned commits, then applies our changes from `deps/patches/`:
- mcpelauncher into `mcpelauncher/` (about 30 repositories)
- the save server, GameServer-Reborn, into `third_party/gameserver-reborn`, with the npm packages listed in
  `deps/gameserver-reborn.package-lock.json`

Afterwards, git shows 8 changed header files inside `mcpelauncher-linker/bionic`. Nothing changed: Linux has pairs
of those files whose names differ only in capital letters, and a Mac disk keeps one file of each pair. Nothing
uses them.

## 3. Build
    cmake -S mcpelauncher -B mcpelauncher/build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_UI=OFF \
        -DBUILD_WEBVIEW=OFF -DUSE_GAMECONTROLLERDB=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 -DCURL_EXT_NO_TLS=ON -DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=ON -DNO_OPENSSL=ON
    ninja -C mcpelauncher/build thumbsons-host

The development binary is `mcpelauncher/build/thumbsons-host/thumbsons-host`. It runs the game straight from
the build, with the same data folder as the app.

## 4. The game
Get your own copy of The Simpsons: Tapped Out 4.69.5 for Android (arm64). Then start the development binary (or,
from step 7 on, the app). It opens its launcher, laid out like a game launcher's. With nothing set up, it asks for
your copy: drop it anywhere on the window, or press Install at the bottom right to choose it. Or set up without a
window:

    mcpelauncher/build/thumbsons-host/thumbsons-host --setup-from <your copy>

`<your copy>` can be:
- the APK
- the split APKs copied off a phone, as several files or a folder holding them (the main one plus the arm64 part)
- an `.apks` or `.xapk` bundle

Setup checks the copy against `deps/versions.env`:
- it is the right game and version
- EA's certificate signed it
- its engine (`lib/arm64-v8a/libscorpio.so`) is exactly the one The Thumbsons was made for

Then it puts three things in `<data>`:
- the main APK as `apk/tsto-4.69.5.apk`
- the engine libraries in `game/lib/arm64-v8a/`
- the startup settings as `game/plist.txt`

It also writes a small record of what it did, `game/setup.json`.

If the check fails, it says what's wrong and changes nothing. Your own file is never changed, and nothing is
downloaded. `--data-dir DIR` (or `THUMBSONS_DATA=DIR`) sets up a different folder, for tests. The launcher
ends setup with the content choice (step 6). Install has turned into Play by then, and it starts the game. Closing
the window quits. From then on the launcher opens on every start and says Welcome back, and Play starts the game.

**`plist.txt` holds EA's and Facebook's app keys from the APK, so it stays in `<data>` and never goes in the repo.**
It holds the key=value settings that Android hands the engine at startup, pointed at the built-in server.

On each launch, the app points its copy of the engine at the built-in server for content, and keeps the original as
`libscorpio.so.orig`. If something made from the APK goes missing, the next launch rebuilds it from
`apk/tsto-4.69.5.apk`. `host/tests/setup_inputs.sh` tests setup's handling of different inputs.

## 5. The save server
The app carries its own save server: the copy from step 2, which `host/package/make_app.sh` puts in
`Contents/Resources/server`. The development binary uses `third_party/gameserver-reborn` directly. Our changes
(`deps/patches/gameserver-reborn.patch`) keep the server's config, log and content in the data folder, so its own
folder stays read-only. They also keep each town's saves in the data folder the server runs from: a copied data
folder never saves into the one it came from.

Each time the game starts, the app writes the server's config to `<data>/backend/config.json`:
- the server listens on 127.0.0.1:4242 only, and answers only requests addressed to this computer
- the town is kept in `<data>/saves`
- the TSTO API and email stay off
- the dashboard's admin key is random. A key from an older setup is kept.

**The config holds that key, so it stays in `<data>` and never goes in the repo.** The server's log is
`<data>/backend/latest.log`, and what it prints goes to `<data>/logs/backend.log`.
`node --test host/tests/server_content.test.mjs` tests its content handling against a stand-in content server
on this Mac, and that a copied data folder keeps to its own saves.

## 6. The game's content
The game gets its content packages from the built-in server, which serves them from `<data>/backend/dlc`. (Setups
from before the app carried its server keep them in `<data>/backend/server/dlc`, and they stay there.) There are two
ways to fill that folder:

- **As the game asks for them:** the server downloads each package it doesn't have the first time the game asks for
  it, and keeps it. They come from the game's own content server, whose address is read from your APK. If the
  content server doesn't have a package, the server remembers that and stops asking. Switching downloads on again
  clears that list.
  - A new setup with no content gets them from the launcher (its checkbox is ticked). They switch off again by
    themselves after a session in which the town was saved and nothing new had to be downloaded.
  - Manage The Thumbsons (step 8) switches them on and off, and so does
    `thumbsons-host --content-downloads on|off` (or `Thumbsons` inside the app). Off means nothing leaves the Mac.
- **All at once:** `tools/download_content.sh` downloads every English package that any of the game's content
  indexes lists, in every picture size and sound format: about 20 GB, for keeping a full copy. The game itself
  follows only the newest index, and uses one picture size and one sound format from it: about 3.3 GB.

EA's content servers were still up in December 2026. On first launch, the game copies what it needs from the
built-in server, and unpacks it into `<data>/data/files/dlc` (about 3 GB more).

## 7. The app
    host/package/make_app.sh

This builds the host and bundles ANGLE, node and the save server with it. It tests the bundled server with the
app's own node (`host/tests/server_content.test.mjs`), and gathers every license text into
`Contents/Resources/Notices/` with `tools/gather_notices.sh`. It checks that every program and library in the app
runs on macOS 13 and loads nothing from outside the app and macOS. Then it signs the app and installs
`~/Applications/The Thumbsons.app` (`THUMBSONS_INSTALL_DIR` picks another folder). The version comes from
`APP_VERSION` in `deps/versions.env`.

Signing:
- By default, ad hoc: it runs on the Mac that built it, and other Macs ask their owner to allow it once.
- `SIGN_IDENTITY="Developer ID Application: …"` signs it for other Macs, with the hardened runtime and the
  entitlements in `host/package/entitlements.plist`.
- `THUMBSONS_HARDENED=1` adds the hardened runtime to an ad hoc build, to try it on this Mac.

    host/package/make_dmg.sh

This makes the disk image from the app: `dist/The-Thumbsons-<version>.dmg`, with a link to Applications, and its
SHA-256 in a `.sha256` file next to it. With `SIGN_IDENTITY` and `NOTARY_PROFILE` (a profile saved with
`xcrun notarytool store-credentials`), it also notarizes the image and staples the ticket.

The notices step stops the build if anything the app links or carries has no license text. ANGLE's licenses come
from the `LICENSES.chromium.html` of the Electron app that provided the libraries. If that isn't Visual Studio
Code, set `THUMBSONS_CHROMIUM_LICENSES` to its path.

## 8. First launch
The launcher opens first: press Play. The game shows its age screen and EA's user agreement, then asks to download
updates: allow it. After that, choose to play without an account. `docs/TESTING.md` covers the test scripts in
`host/tests/`.

**Manage The Thumbsons** opens from Settings, at the top right of the launcher, or, while the game runs, from the
app menu (Cmd+,), over the game:
- the town's backups, with Restore (the app quits, puts the backup back, and keeps the town as it was as another
  backup), and Back Up Now
- Import a Town: a `.land` file, or a zip or folder with exactly one (`Manage::findTown`). It's checked with the
  server's own reader (`src/thumbsons-town.js`, run by `Backend::checkTown`), the town is backed up, and the file
  takes its place in one rename (`Manage::importTown`). Over the game, the app quits first, as for Restore. Before
  the first session it waits in `saves/.imported-town.land`, and the server makes it the new player's town the
  first time the game asks for one. A town dropped on the launcher, once it's set up, is imported the same way.
  `--import-town FILE` does it from the command line, while the app isn't running
- the content folder, and the switch for content downloads
- Check the Files (the kept game file against EA's signature and the tested engine, and what was made from it), and
  Set Up Again (the app quits and moves the game file, and what was made from it, to `previous-setup/`)
- Open the Data Folder, and Save a Log for a Bug Report (keys, tokens, device IDs and your home folder's name
  taken out)

Done, at the bottom right, closes it.

The same things work on the command line, with the app quit for the two that change the town or the setup:
`--backups`, `--restore-backup NAME`, `--check-files`, `--save-log FILE`, `--set-up-again`.
