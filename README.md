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
- Imports a town from elsewhere: a `.land`, a `.pb`, the game's own save file or a backup, alone or in a zip, 7z
  or folder. Drop it on the launcher
- Seasonal events come back by themselves: Halloween in October, Christmas in December, and the rest of the year's
  holidays. Each one plays a different year every time it comes, starting with the latest. Or choose any event
  yourself, play it again and again, or start the game on a date of your choosing
- Mods: set your donuts, money, level, XP and event currency, clear all the junk, skip time ahead or finish
  everything now, from the launcher or in the game (Cmd+Shift+M)
- The game in its own languages: English, Spanish, Portuguese, French, German, Italian, Russian, Korean, Chinese and
  more (the app's own windows are in English)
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
Then choose to play without an account: with no town imported, the game starts a new one. After that, the launcher
says Welcome back and Play goes straight in.

## Your town
Your town lives in `~/Library/Application Support/The Thumbsons/`, and the 20 newest backups are kept. **Settings**,
at the top right of the launcher, backs up and restores the town, imports one, sets the game's language, switches
content downloads, checks your files, and saves a log for bug reports with keys and tokens taken out.

Your town isn't inside the app, so a new version doesn't touch it. From 1.2 on, the launcher says when one is out:
press Update, and it backs up your town, checks the new version on a copy of it, and installs it. Don't remove the app
with an uninstaller app: those delete the folder your town is in.

## Events and mods
The game decides its events by its own date, so The Thumbsons sets the game's date to the same day in an earlier
year: on December 20, 2026, the game plays December 20, 2023, and Christmas 2023 is on. That's **Automatic**, on
for everyone. **Mods**, at the top right of the launcher or Cmd+Shift+M in the game, also lets you choose one event
(it plays from its first day, then goes back to Automatic, or starts again with Repeat), start the game on any day
from 2014 to September 25, 2024, leave seasons out of Automatic, or switch events off. It also sets your donuts,
money, level, XP and the event's currencies, clears all the junk lying around, and skips time ahead or finishes
everything at once. Each change backs your town up first and can be undone. In the game, changes wait for Apply and
Restart, which quits and opens the game again with them.

## If it says "Cannot Connect to Server"
The game's message goes on "After January 24th 2025, the TSTO servers will no longer be available". The Thumbsons
doesn't use those servers. In versions 1.0.0 to 1.0.2 new players got it because of a bug: install the latest version
over the old one and press Play. If you still see it, open Settings on the launcher, choose Save a Log for a Bug
Report, and [open an issue](../../issues) with it.

## Limits
- Only version 4.69.5 of the Android game works: the app is made for that exact engine.
- New players depend on EA's content server staying up. Installed copies keep their content.
- An event needs its content: with downloads off, only events whose content is already on your Mac show.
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
