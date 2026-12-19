# Testing The Thumbsons

What the tests cover, how to run them, and what was tested for each release. Paths are relative to the repository,
after `docs/SETUP.md` steps 1 to 3. `<host>` is the development binary,
`mcpelauncher/build/thumbsons-host/thumbsons-host`, or `The Thumbsons.app/Contents/MacOS/Thumbsons`.

**Use a throwaway data folder for anything that changes data:** `--data-dir DIR` (or `THUMBSONS_DATA=DIR`). Without
it, a test uses your real data folder, and your town.

## Without the game
- **The save server:** `make_app.sh` runs these with the app's own node, and stops if any fails. To run them
  yourself: `THUMBSONS_SERVER_DIR=third_party/gameserver-reborn node --test host/tests/server_content.test.mjs`.
  They run the server against a stand-in content server on this Mac: a missing package is fetched once, saved and
  served; with downloads off, nothing is fetched; requests for other hosts are refused; a copied data folder keeps
  to its own saves.
- **Setup's inputs:** `host/tests/setup_inputs.sh [<host>]`. Made-up APKs (`tools/test/fake_apks.py`) stand in for
  split APKs, `.apks` and `.xapk` bundles and broken files. Setup must find the right parts in each, then refuse
  them, because EA didn't sign them.
- **Town import:** `host/tests/town_import.sh [<host>]`, on APFS clones of a data folder with a town and backups
  (`THUMBSONS_TEST_DATA`, default this Mac's own, which is only read). It imports an older backup, the same town
  under another player's ID, and both from a zip and from a folder. Each must replace the town, with the town before
  it as the newest backup and `users.db` unchanged. It must refuse an empty file, random bytes, an 11 MB file,
  two towns in a zip or a folder, and a folder with none, leaving `saves/` byte for byte as it was. A new install
  must keep the town for its first session, and a town dropped on the launcher must be imported. The save server's
  tests cover the server's side: the checker, and a waiting town served to a new player under their own ID.
- **Originality:** `tools/analysis/overlap.sh --strict` lists the lines of our code that also appear in
  mcpelauncher's. A block of 3 or more must sit under an "Origin:" note.
- **The app's build:** `host/package/make_app.sh` stops if any program or library in the app needs a macOS newer
  than 13, loads a library from outside the app and macOS, or comes without a license text, or if any file in the
  app names the folder it was built in or the home folder of whoever built it.

## With your copy of the game
- **Setup's inputs, in full:** `THUMBSONS_TEST_APK=<your copy> host/tests/setup_inputs.sh`. On top of the made-up
  files, your copy must be accepted, alone and inside an `.xapk`, and copies that are cut short, have a changed
  engine or lost their signatures must be refused, leaving the data folder empty. 21 cases.
- **The windows, off screen:** each saves pictures of the window as PNGs:
  - `<host> --data-dir DIR --test-setup-window PREFIX --setup-from <your copy>`: the launcher before setup, through
    Install
  - `<host> --data-dir DIR --test-launcher-window PREFIX`: the launcher once set up (Welcome back), then its
    Settings, which opens Manage over it (the window closes by itself) and comes back to the launcher
  - `<host> --data-dir DIR --test-launcher-delete PREFIX [--setup-from <your copy>]`: the launcher once set up,
    then Delete (its question answered yes), then a copy dropped on it, which sets it up again: yours, or else the
    folder Delete put in the Trash. It won't run without `--data-dir` (or `THUMBSONS_DATA`). The game and its content
    go to the Trash of the disk DIR is on: put DIR on a disk image (`hdiutil create`) to keep them out of yours
  - `<host> --data-dir DIR --test-manage-window PREFIX`: Manage The Thumbsons, with its file check
- **The windows, for real:** `THUMBSONS_TEST_SETUP_DROP=<your copy> <host> --data-dir DIR` opens the launcher,
  drops your copy on it, presses Install, then Play. Test runs skip the launcher otherwise;
  `THUMBSONS_TEST_LAUNCHER=1` shows it.
- **The game:** `<host> --data-dir DIR --probe --script host/tests/NAME.script [--seconds N]` runs a test script:
  taps, drags, keys and waits, with frames saved to `DIR/logs/frames`. `--probe` stops after 600 frames unless
  `--seconds` says otherwise. The frames show the game's own screens: keep them on your Mac, and never commit them.

| Script | What it checks |
| --- | --- |
| `first_launch.script` | The first launch: the age screen and EA's user agreement |
| `first_town.script` | A whole first launch: the content download, the title screen, then the new town |
| `port_check.sh` | The save server's port: free, the app's own server (reused), and any other program (the game doesn't start) |
| `relaunch.script` | The next launch: the town it made loads from the built-in server |
| `server_check.script` | The game logs in to the built-in server and loads the town (no frames) |
| `movies.script` | Movies inside the game, and keys and clicks while one plays |
| `explore_tutorial.script` | The tutorial and the camera, a frame after each action |
| `town_frames.script` | A few frames of the town, a few seconds apart |
| `manage_window.script` | Manage The Thumbsons over the running game |
| `about.script` | The About window's credits and notice |
| `window_limits.script` | The window keeps to landscape shapes, and a smallest size |
| `audio_check.script` | A while in the town, for checking the sound |

`first_launch.script` and `first_town.script` answer the game's age question for you (a birth date in 1990) and
accept EA's User Agreement: run them only if you accept it.

## A new player, without EA's server
To try a whole first launch without fetching anything from EA, serve a folder of content from this Mac and point the
app at it:

    python3 -m http.server 8090 --bind 127.0.0.1 --directory <a content folder>
    THUMBSONS_CONTENT_ORIGIN=http://127.0.0.1:8090/ <host> --data-dir DIR --setup-from <your copy>
    THUMBSONS_CONTENT_ORIGIN=http://127.0.0.1:8090/ <host> --data-dir DIR --content-downloads on
    THUMBSONS_CONTENT_ORIGIN=http://127.0.0.1:8090/ <host> --data-dir DIR --probe --seconds 600 --script host/tests/first_town.script

A content folder is what a data folder's `backend/dlc` holds after a first session.

## Your town after Delete
Delete keeps the town and the install's IDs, and takes the content. To see the town come back without EA's server,
and without touching your Trash:
1. On a disk image, a copy of your data folder (without `backend/`), then
   `<host> --data-dir DIR --test-launcher-delete PREFIX`: Delete, then the folder from the image's Trash dropped
   back, which sets it up again.
2. Copy DIR off the image, with your `backend/config.json` (Delete keeps it), serve a content folder as above, and:

       THUMBSONS_CONTENT_ORIGIN=http://127.0.0.1:8090/ <host> --data-dir DIR --content-downloads on
       THUMBSONS_CONTENT_ORIGIN=http://127.0.0.1:8090/ <host> --data-dir DIR --probe --seconds 1500 --script host/tests/after_delete.script

The game gets its content again through the built-in server and loads the same town: `saves/` keeps its one town,
and the server's log shows it loaded and saved.

Quit The Thumbsons before any test that plays: a copy of the app that starts a game uses whatever server already
answers on port 4242, a test's too.

## Tested for 1.0.2 (December 19, 2026)
The fix for another program on the save server's port, on the same Mac:
- `host/tests/port_check.sh` (9): nothing there; a stranger (a plain web server) is reported by name, a full start
  stops before the game with nothing changed and leaves it running; the app's own server for the same data folder is
  reused, and one for another folder isn't
- the save server's tests (14, with the new data-folder answer), in `make_app.sh` with the bundled node
- everything else as for 1.0.1: nothing else changed

## Tested for 1.0.1 (December 19, 2026)
On the same Mac, on the released build (its program is byte for byte the one played below, apart from the version
and signature):
- the save server's tests (13), `host/tests/town_import.sh` (13), setup's inputs with a real copy (21), the
  originality check, and `make_app.sh`'s checks
- the windows off screen: Settings over the launcher, Import a Town in Manage, and a town dropped on the launcher
- an imported town, played: an older town of this Mac's, under another player's ID, imported into a clone of the
  data folder, then played sandboxed with content from EA's content server (1,050 packages). The game loaded the
  imported town (level 1, not the level-6 town it replaced) and saved it four times; no server errors

## Tested for 1.0.0 (December 18, 2026)
On one MacBook Air with an M2, macOS 27.2.1, on the released build:
- the save server's tests (10, against the app's own copy of the server too), setup's inputs with a real copy (21,
  on the development binary), the originality check, and `make_app.sh`'s checks
- the app alone: an existing town through `server_check.script`, with macOS's `sandbox-exec` refusing every read
  from this repository (`(deny file-read* (subpath "<repository>"))`, the script copied outside it). The town loaded
  from the built-in server and was saved. The development binary did the same from the build folder
- the windows off screen: the launcher before setup through Install, the launcher once set up and its Settings
  (Manage over the launcher, and back), its Delete and setting up again from the trashed folder (on a disk image),
  and Manage with its file check
- a Delete made to fail halfway (`data/files` read-only): every file went back where it was, and nothing went to
  the Trash
- your town after Delete (above), on the development binary: the content came again from a stand-in on this Mac
  (1,050 packages, 3.0 GB; the game unpacked its 2,106 files), and the same town loaded and was saved, in 306 s.
  Again on the released build, sandboxed, after a real Delete: the content came from EA's content server
  (1,052 packages); it took two runs of the script, since the first ended before the download did
- the disk image: its app is the same build as the one tested above. macOS's own check (`spctl`) rejects a
  downloaded copy, as it does any app that isn't notarized, so players allow it once (the README says how)
- a fresh clone of this repository builds the app from scratch, following `docs/SETUP.md`, passing the same checks

On the build before it (December 17): the same code, except that it read three Android-side support libraries from
the build folder (so it ran only on the Mac that built it) and was compiled with that Mac's folder names:
- while the game runs, the only code in it is the app's own, macOS's (OpenAL included) and the engine the app
  loads from your copy (`vmmap`)
- an existing town: the launcher's Welcome back, Play, then `server_check.script`. The town loaded from the
  built-in server and was saved and backed up, and the game sent sound through macOS's OpenAL for the whole
  session (CoreAudio's list of processes playing sound)
- a new setup in a throwaway folder, from the APK alone, plus a copy of a town and the game's answers from an
  earlier first launch (so the age screen and EA's agreement didn't come up): the launcher set it up, the game
  fetched its content (1,050 packages, 2.96 GB) through the built-in server from a stand-in on this Mac, and the
  town was saved and backed up. The next launch fetched nothing new, and content downloads switched off by
  themselves. Nothing was asked of EA's content server
- the hardened runtime: the app, signed ad hoc with it and `host/package/entitlements.plist`, loads the engine and
  draws
- EA's content server: the master index and two packages, fetched over https through the built-in server, each
  identical to the copy already on this Mac

On earlier builds (December 11 to 14), before the macOS 13 build and the switch to macOS's own OpenAL: the other
test scripts in the table, including a brand-new player's first launch (`first_launch.script`,
`first_town.script`) and the sound check with OpenAL Soft's recording (`audio_check.script`).

Not tested: other Macs, macOS 13 to 26, and split APKs copied off a real phone (only test files shaped like them).
