# Testing The Thumbsons

What the tests cover, how to run them, and what was tested for each release. Paths are relative to the repository,
after `docs/SETUP.md` steps 1 to 3. `<host>` is the development binary,
`mcpelauncher/build/thumbsons-host/thumbsons-host`, or `The Thumbsons.app/Contents/MacOS/Thumbsons`.

**Use a throwaway data folder for anything that changes data:** `--data-dir DIR` (or `THUMBSONS_DATA=DIR`). Without
it, a test uses your real data folder, and your town.

## Without the game
- **The save server:** `make_app.sh` runs these with the app's own node, and stops if any fails. To run them yourself:
  `THUMBSONS_SERVER_DIR=third_party/gameserver-reborn node --test host/tests/server_content.test.mjs`. They run the
  server against a stand-in content server on this Mac: a missing package is fetched once, saved and served; with
  downloads off, nothing is fetched; requests for other hosts are refused; a copied data folder keeps to its own
  saves. A package the content server doesn't have is asked for again after a day, and the content's index every time.
  A language is ready when its files are here or can be had. A new player with no saves folder can sign in; a players'
  database that can't be opened stops the server with the reason; signing in again is the same player, the one with a
  town; a town left under another account comes along with its donuts, but never from an EA login or when it isn't
  clear whose it is; with a town in each account, the one the game opens is told from the other, and they switch
  places with their donuts; and donuts work before the town is first saved.
- **Events and the game's clock:** `node --test host/tests/server_events.test.mjs` (also in `make_app.sh`): the
  calendar against the game's own list of events, Automatic's choice for dates through the year, each holiday's years in turn and day by day for 20 years, a chosen event and
  its end, Off, no creep across leap years, a date of the player's choosing, a repeating event coming round again, the
  season switches, Automatic keeping its event, and what's coming up; a town's times moved back and forward again byte
  for byte in every copy, the game's save times with them, and nothing written when a copy isn't a town; the server's
  running clock, Christmas 2023's snow and Christmas 2022's own dates, a one-time move of the town, a restart that moves nothing, and the dashboard's own clock setting.
- **Mods:** `host/tests/mods.sh [<host>] [--play]`, on APFS clones of a data folder with a town (as town import). Each
  option sets what it says and Undo puts it back, a skip and its undo byte for byte in every copy of the town; XP,
  event currencies, Finish everything, the player chosen, the event choices (a date, Repeat, the season switches), one
  Undo for a whole batch, and none once the town was played since a skip; values out of range, unknown mods and
  unknown events are refused; with two towns, the one the game opens is changed; the Mods window, off screen, over the
  launcher (changes at once) and over the game (gathered, then Apply and Restart; past a limit, set twice, typed
  back), with nothing cut off on any tab. `--play` also plays (about 5 minutes, development build, the app not
  running): into the town, Mods… from the app menu, Apply and Restart, and the copy that opens again must start on
  Halloween 2023's first day, and its save must hold that event and the new donuts. Changes that can't be made after
  the game quits must be told to the player.
- **Clearing the junk:** `node --test host/tests/clear_junk.test.mjs` (also in `make_app.sh`): on made-up towns, every
  piece goes from every copy and nothing else changes; Undo puts each copy back byte for byte, also when the copies
  differ; a tutorial town, a town with no junk and a town changed since are refused with nothing written. `mods.sh`
  does the same on a real town, from the command line and in the Mods window, and `--play` checks that the game saves
  the town without it.
- **Setup's inputs:** `host/tests/setup_inputs.sh [<host>]`. Made-up APKs (`tools/test/fake_apks.py`) stand in for
  split APKs, `.apks` and `.xapk` bundles and broken files. Setup must find the right parts in each, then refuse
  them, because EA didn't sign them.
- **Town import:** `host/tests/town_import.sh [<host>]`, on APFS clones of a data folder with a town and backups
  (`THUMBSONS_TEST_DATA`, default this Mac's own, which is only read). It imports an older backup, the same town under
  another player's ID, and both from a zip and from a folder; a `.pb`, a file with no extension in a zip, a gzipped
  town, the game's own save file and folder, a 7z, our own backup, a town with its donuts and without, and one of two
  towns, chosen. Each must replace the town, with the town before it as the newest backup, the game's own copies gone
  and `users.db` unchanged. It must refuse an empty file, random bytes, an 11 MB file, a donuts file alone and a
  folder with no town, leaving `saves/` byte for byte as it was. Restoring a backup from before 1.1 must remove the
  game's own copies, and a newer one put them back. With two towns, as 1.0.x could leave, the import must replace the
  one the game opens, and Settings must show the other and switch to it. A new install must keep the town for its
  first session, and a town dropped on the launcher must be imported. With `THUMBSONS_TEST_REAL_TOWN` set to a town
  file from elsewhere, it imports that too. The save server's tests cover the server's side: the checker, and a
  waiting town served to a new player under their own ID.
- **Town files:** `node --test host/tests/town_formats.test.mjs` (also in `make_app.sh`): towns plain, with the
  game's header, with a header whose length is wrong, gzipped, cut short, random bytes, empty and over 10 MB; donuts
  files plain and with the header; and what the server does with an imported town.
- **Saving the town:** `node --test host/tests/save_town.test.mjs` (also in `make_app.sh`): killed 20 times in the middle
  of writing, and the server killed in the middle of the game's saves, the town must be one whole version; when it can't
  be written, the game is told and the last saved town stays; an empty or cut-off save is refused.
- **Backups:** `host/tests/backups.sh [<host>]`, on copies of a data folder with a town: a backup is the town, byte for
  byte; the newest 20 are kept, and those from before an update always; with a locked folder, a file that can't be read
  or a full disk, it says why, every older backup stays, no half one is left, and mods and Restore don't go ahead; a
  backup that's cut short is made again, and Restore refuses it.
- **Updating:** `host/tests/update.sh [<app>] [group...]`, on copies of the app and of a data folder with a town, against a
  made-up release page on this Mac. After every case the town must be the same byte for byte, and a whole app must open.
  - `normal`: the launcher's own Update button; the new version tells the player; going back; updating again; the check
    switched off asks nothing; a new player with no town. The requests must say nothing about the player.
  - `downloads`: cut off, changed by a byte, too long, too short, signed with another key, an edited or garbled
    `update.json`, an older version, another app, a damaged one, one for a newer macOS, page errors, offline
  - `killed`: the app killed at every stage, just before and just after the swap too, then updating again
  - `broken`: new versions that crash, close at once, never finish opening, or read the town wrong
  - `places`: a locked folder, the disk image, a copy macOS runs from a temporary place, a disk that's too full, two copies
    open, Cancel, a second click, closing the window, a town from a newer version, a copy built by hand
  - `game`: with something on the save server's port; then update, play and save twice

  The groups can run side by side (about three minutes), but `game` only by itself: it plays, with the app not running.
- **Originality:** `tools/analysis/overlap.sh --strict` lists the lines of our code that also appear in
  mcpelauncher's. A block of 3 or more must sit under an "Origin:" note.
- **The app's build:** `host/package/make_app.sh` stops if any program or library in the app needs a macOS newer
  than 13, loads a library from outside the app and macOS, or comes without a license text, or if any file in the
  app names the folder it was built in or the home folder of whoever built it.

## With your copy of the game
- **Speed:** `host/tests/frame_times.script`, on a copy of a data folder with a town. The log's `Frames, …` lines say how
  long each frame took to draw, standing still, moving and zooming. Run it once as it is (Metal) and once with
  `ANGLE_DEFAULT_PLATFORM=gl`, which can't start and falls back to the Mac's old OpenGL: that also checks the fallback.
  The pictures it saves of both must look the same.
- **A new player, before every release:** `host/tests/new_player.sh <your copy> [<host>]`: an empty data folder, set up
  and started. The game's sign-in must be answered, with one player on record; the same for a folder whose first start
  failed on 1.0.0 to 1.0.2; and when the saves folder or the data folder can't be written, or there's no content and
  it can't be downloaded, the app must stop before the game and say why. A save server killed while the game runs
  must be started again, and one that dies each time must be told to the player, once. On a Mac in Spanish the game
  must start in Spanish with that language's files there, and in English without. It needs no content and takes 2
  minutes. `--play <a content folder>` goes on to the new town and
  starts it a second time, which must find the same town (it accepts EA's User Agreement, like `first_town.script`).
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
| `update_play.script` | After an update (`update.sh`, the group `game`): into the town, a picture of it, then quit, which saves it |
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

## Tested for 1.2.0 (December 31, 2026)
On the same Mac (M2, macOS 27.3). The suites ran on the program in the disk image; `mods.sh --play` needs a development
build, and ran on the same code.
- **Updating:** `update.sh`, from the same program called 0.9.0 to the app in the disk image: 302 checks (`normal` 39,
  `downloads` 90, `killed` 47, `broken` 48, `places` 57, `game` 21). The town was the same byte for byte after every
  update, failed or not. Then the game went into it, saved it, and did so again: same level, as many buildings
- **The real key:** the app's own code took the `update.json` signed for a release, and refused it with one number changed
- **From GitHub itself:** the app's own code downloaded the published 1.1.1 disk image whole, and refused it, because it
  isn't what the made-up `update.json` promised
- **Saving the town:** killed 20 times in the middle of writing, the town was whole every time. The way 1.1.1 wrote it left
  half a town 12 times of 20
- **Suites:** the save server's five files (74, in `make_app.sh` with the bundled node), `backups.sh` (26), `new_player.sh`
  with a real copy (31), `mods.sh --play` (119), `town_import.sh` (40), `setup_inputs.sh` with a real copy (21),
  `port_check.sh` (9), `overlap.sh --strict` (no unmarked block)
- **After Open Anyway:** a small stand-in, signed as the app is and marked as downloaded, was dragged to Applications and
  allowed by hand. It replaced itself the way the button does, and its version 2 opened a second later, with no question
  from macOS. Opened from its disk image instead, it asked to be moved first
- Not tested: The Thumbsons itself updated after a browser download (the stand-in was); an update from one published version
  to the next (1.2.0 is the first with the button); other Macs and other versions of macOS; `new_player.sh --play` (it
  accepts EA's User Agreement)
- the real data folder's town, checked by hash around the tests: unchanged

## Tested for 1.1.1 (December 31, 2026)
On the same Mac (M2, macOS 27.3). The suites and the long session ran on the app from the disk image; `mods.sh --play`
needs a development build, and ran on the same code.
- **Speed**, on clones of the real town (level 15, 1,324 objects), `frame_times.script`: 59 to 60 frames a second
  standing still, moving and zooming, and with the store open, where the old OpenGL gave 18 to 22. The same in a visible
  window and in full screen. Characters walk at the same speed either way
- **Looks**, Metal beside the old OpenGL, in pictures: the town, the store, the text and the snow. On Metal alone: a
  character's dialogue, a resized window, minimized and back, full screen, and the town after a movie (`movies.script`)
- **The fallback:** with `ANGLE_DEFAULT_PLATFORM=gl`, which can't start, the game says so in the log and plays on the old
  OpenGL
- **A long session:** ten laps of moving, zooming and the store, three minutes in the town: memory stayed at about 870 MB
  (881 at most, no growth), the open files at 101, and the frame rate at 60
- **Clearing the junk:** on a clone of the real town, 432 pieces gone from every copy, everything else as it was, and
  Undo put the files back byte for byte. The game opened the cleared town, saved it, and the junk stayed gone
- **Holidays in turn:** what Automatic plays, worked out every six hours from December 31, 2026 to the end of 2038:
  every Christmas is the one whose turn it is, and nothing goes past EA's farewell. In March 2036 one story event stays on
  a day longer than it ran. A level 15 town opened on each Christmas from 2014 to 2023; the older ones' stories weren't
  played through
- **Suites:** the save server's four files (69, in `make_app.sh` with the bundled node), `new_player.sh` with a real copy
  (31), `mods.sh --play` (119), `town_import.sh` (40), `setup_inputs.sh` with a real copy (21), `port_check.sh` (9),
  `overlap.sh --strict` (no unmarked block)
- Not run this time: `new_player.sh --play` (a whole first start, which accepts EA's User Agreement); other Macs
- the real data folder's town, checked by hash around the tests: unchanged

## Tested for 1.1.0 (December 22, 2026)
On the same Mac (M2, macOS 27.3), content served from this Mac except where it says otherwise. The suites, the
installed app's starts and the warnings ran on the final code; the other new-player starts and the languages, on the
builds just before it.
- **New players.** The published 1.0.2 in an empty folder showed "Cannot Connect to
  Server ... After January 24th 2025", as a player reported: `new_player.sh` fails on it. On 1.1.0, each to the new
  town (seen in pictures) with one player, one town, no database errors and no 5xx:
  - an empty folder, and its second start: the same town
  - the folder that start of 1.0.2 broke, and a folder with a town left under the other account: it came back
  - offline, then online; quit in the middle of the download, then started again; half the content and offline, then
    online
  - a town from elsewhere (level 9, 2016) imported before the first start: it opened once all the content was in
  - the app started in Spanish (Argentina) with Buenos Aires time; the Mac's own settings weren't changed
  - level 25, money, donuts and Halloween 2023 set on a brand-new town: all there after a session
  - the save server killed in the middle of a session: serving again a second later, and the next save arrived
- **The game's languages**, with their files from EA's content server: each of the 15 besides English on a new
  player's first start, to the new town, with the age screen, the title screen and the town in that language (seen in
  pictures). Spanish and Portuguese also a second start, then back to English with the same town
- **Two towns**, made with the published 1.0.2 (a town imported, then two starts): Settings showed the hidden one,
  Switch to It brought it back, and the next start opened and saved it, with the other kept
- **The warnings on screen**, outside test mode: a mod that couldn't be made, and a save server that dies each time
- **The installed app**, sandboxed (reads from the repository refused): `new_player.sh --play` (38) in a folder with
  accents and a space in its name; on clones of the real town, a start and a restore of a backup from before 1.1, each
  loaded, moved back 1,096 days and saved with no 5xx, and a start switched to Spanish; the folder a start of 1.0.2
  broke; a first session's downloads stay on after a session offline with content missing, and switch off after a whole
  one
- **Mods:** `mods.sh --play` (103): Apply and Restart opened the game again on Halloween 2023's first day with the new
  donuts. On clones of the real town, level 200 with money and donuts: no queue of "Level Up!", the game unlocked what
  comes with the level, and saved the same values back. 50,000 XP took it from level 6 to 15, as the game does it. The
  counters at the top weren't seen: the game's own dialogs covered them in each run
- **EA's content server**, live: a first start got the index and began on the packages; the sign-in was answered
- **Suites:** the save server's three files (61, also in `make_app.sh` with the bundled node), `town_import.sh` with a
  town from elsewhere (41), `setup_inputs.sh` with a real copy (21), `port_check.sh` (9), `overlap.sh --strict` (no
  unmarked block), and the launcher, setup and Manage windows off screen on a folder that was only set up
- Not checked in a running game: event currencies set in Mods. The game makes them once an event has started in the
  town, which no town here had reached; the suites cover the change to the town file
- the real data folder's town, checked by hash: unchanged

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
