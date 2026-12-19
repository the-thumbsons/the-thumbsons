# The Thumbsons

![The Thumbsons: Tapped Out, running natively on Apple Silicon Macs](docs/screens/flyer.png)

The Simpsons: Tapped Out, running natively on Apple Silicon Macs. No emulator, no account, and your town stays on
your Mac. EA shut the game's servers down in January 2025; The Thumbsons brings its own save server, which runs
hidden while you play and stops when you quit. You bring your own copy of the game.

![A town in The Thumbsons, in a Mac window](docs/screens/gameplay.png)

## Features
- Runs the real game on M1 and newer Macs, in a resizable window or full screen
- Works offline once the game's content has downloaded
- Backs up your town before and after every session, with one-click restore
- Imports a town from elsewhere: drop its `.land` file on the launcher
- Checks your copy of the game against EA's signature before setting anything up
- Nothing leaves your Mac except the game's content downloads, and only while they're on

## What you need
- A Mac with Apple silicon (M1 or later) and macOS 13 or later
- Your own copy of the game, **version 4.69.5 for Android**: the APK, the split APKs off a phone, or an `.apks` or
  `.xapk` bundle
- About 7 GB of free space, and an internet connection for the first session

## Install
1. Download the latest `.dmg` from the [releases page](../../releases). To check it, compare
   `shasum -a 256` of the file with the `.sha256` next to it.
2. Open it and drag The Thumbsons to Applications.
3. The app isn't notarized, so macOS stops it the first time. On macOS 15 and later, choose Open Anyway in System
   Settings > Privacy & Security. On macOS 13 and 14, Control-click the app and choose Open.

## First start
Drop your copy of the game on the launcher, or press Install. Leave content downloads ticked and press Play. The
game asks for your age, shows EA's user agreement and downloads its updates, which takes a while the first time.
Then choose to play without an account. After that, the launcher says Welcome back and Play goes straight in.

## Your town
Your town lives in `~/Library/Application Support/The Thumbsons/`, and the 20 newest backups are kept. **Settings**,
at the top right of the launcher, backs up and restores the town, imports one, switches content downloads, checks
your files, and saves a log for bug reports with keys and tokens taken out.

## Limits
- Only version 4.69.5 of the Android game works: the app is made for that exact engine.
- New players depend on EA's content server staying up. Installed copies keep their content.
- Tested on one Mac so far (an M2). Reports from other Macs are welcome.

## Build it yourself
    tools/get_deps.sh
    host/package/make_app.sh
    host/package/make_dmg.sh

[docs/SETUP.md](docs/SETUP.md) covers building, [docs/TESTING.md](docs/TESTING.md) the tests, and
[docs/GUIDE.md](docs/GUIDE.md) everything else: setup in detail, the network, and how it works inside.

## Credits
The save server is [GameServer-Reborn](https://github.com/TappedOutReborn/GameServer-Reborn), by the
[Tapped Out: Reborn](https://github.com/TappedOutReborn) contributors. Thank you for keeping this game alive.
The Thumbsons also builds on mcpelauncher, libjnivm, SDL3, ANGLE and Node.js; [CREDITS.md](CREDITS.md) lists everyone
and every license. Its own code is GPL-3.0.

Not made, endorsed or supported by EA, Fox or Disney. No game files are included: the game, its content, names and
art belong to their owners.
