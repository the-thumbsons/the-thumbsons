# The Thumbsons: the guide

Everything the README leaves out: how setup works, where your town lives, what goes over the network, and how
the app works inside.

## First start

The launcher asks for your copy of the game: drop it on the window, or press Install. It checks that the copy is
the right game and version, that EA's certificate signed it, and that its engine is exactly the one The Thumbsons
was made for. Then it keeps its own copy in the data folder. Your file isn't changed.

Next it offers to download the game's content, with the box ticked. Leave it ticked: the game can't start without
its content, and if it can't be downloaded (no internet, say), the app says so. Press Play. The game asks for your
age and shows EA's user agreement, then asks to download updates: allow it. The first time, that takes a while. You
can quit during the download: the next start goes on from there. Then choose to play without an account: EA's
accounts are gone. With no town imported, the game starts a new one from the beginning. A town imported before the
first Play opens once all the content is in.

After that, the launcher says Welcome back, and Play starts the game. Delete, next to the game's size, moves the game
and its content to the Trash, in one folder. Your town stays. To play again, add your copy again (that folder from
the Trash works too), and the content downloads again.

## Your town
Your town is saved in `~/Library/Application Support/The Thumbsons/`, the data folder. It's backed up before and
after each session, and the 20 newest backups are kept. A backup counts only once every file in it is the same as the
town's: if one can't be finished (a full disk, say), you're told, and the ones before it stay.

**Settings**, at the top right of the launcher, opens Manage The Thumbsons, a window where you can (while you play,
it's in the app menu, Cmd+,):
- back up the town now, or restore a backup
- import a town from elsewhere (see below)
- choose the game's language (see below)
- switch content downloads on and off
- check the files: your kept game file against EA's signature and the tested engine, and what was made from it
- set the game up again from a new copy (your town and the content stay)
- open the data folder, and save a log for a bug report, with keys, tokens and device IDs taken out
- see which version you have, look for a new one, switch that off, and go back to the version before (see Updating)

**Importing a town.** Drop a town on the launcher, or choose Import a Town in Settings. It takes a town file: a
`.land` (like the ones GameServer-Reborn's dashboard exports), a `.pb`, a file with no extension, the game's own
save file (as teamtsto.org's backups have it), or a backup from The Thumbsons, gzipped or not. Or a zip or 7z
archive, or a folder, with towns in it: when there's more than one, you choose which, by its name, level and
buildings. The file is checked first, the way the save server reads towns, and your file stays where it is.

The imported town brings its own money and level. If its donuts file (`.currency`) is beside it, the import offers
its donuts too; otherwise your donuts stay. Your town as it is goes into the backups, so you can go back with
Restore. A town saved later than the game's date is moved back to it when you first play, so nothing is left
waiting for months. Before your first session there's no town to replace, so the imported one becomes your town
when you first play.

Restore and Import also put back or remove the game's own copies of the town (in `data/files/save/`), so the game
can't send the old town back when it starts.

**Two towns.** Versions 1.0.0 to 1.0.2 could sign a player in twice, and leave the town they'd imported or started with
under the first sign-in. A town left like that comes back by itself. If there's a second one by now, Settings shows
the other with its level, and Switch to It makes it your town; the one you had takes its place, so you can switch back.
A backup is made first.

**The game's language.** The game's own translations: English, Dansk, Deutsch, Español, Français, Italiano, Nederlands,
Norsk, Português, Svenska, Türkçe, Русский, ไทย, 한국어, 简体中文 and 繁體中文. A new player gets this Mac's language, if the game
has it; a town made before 1.1.0 stays in English until you choose. Settings, under The game's content, changes it from
the next Play. A language's files are about 40 MB, from EA's content server, and choosing one switches downloads on for
them. If they can't be fetched, the game starts in English that time. The app's own windows are in English.

To remove The Thumbsons, quit it and drag it to the Trash. Your town, the game file and the content stay in the
data folder until you delete that folder too. The town exists only there, so keep a copy of `saves/backups/` if
you might come back. Don't use an app that uninstalls other apps: those look for an app's data folder too, and delete
it, town and backups included.

## Updating
Your town isn't inside the app, so replacing the app doesn't touch it. Never delete the data folder to update.

**From 1.2 on, with the Update button.** When a new version is out, the launcher says so, with what's new. Nothing
updates by itself, and Play works either way. Press Update, and The Thumbsons:
1. backs up your town, into `update-backups/` in the data folder. These backups are never deleted for you, and Settings
   lists them with the others ("Before updating to ...").
2. downloads the new version from the project's page on GitHub, the same disk image as anyone downloads there, and
   checks that it's whole and signed by The Thumbsons
3. has the new version open a copy of your town. Its level, XP, money, donuts and buildings must come out the same.
4. swaps the two apps in one step, and opens the new one. If the new one doesn't open, the old one comes back by itself.

You can cancel until the swap. If anything goes wrong, you keep the version you had, and it says why.

**Going back.** The version before is kept (about 170 MB) until the next update. Settings on the launcher has Go Back,
which backs your town up first, too. If a later version ever has to change how a town is saved, an older one won't open
that town: it says so, and offers the newest backup it can read.

**By hand** (1.1.1 and earlier, or if the button can't): quit The Thumbsons, download the new disk image, drag the app to
Applications and choose Replace. The button can't replace the app when it's run from its disk image or from Downloads
without having been moved, when your account can't change the folder it's in, or when there's too little space. It says so.

macOS may ask once whether The Thumbsons may change apps on your Mac, because it replaces itself. A copy you build
yourself has no Update button.

## Events and mods

**Events by the calendar.** The game turns its events on and off by its own clock, which it asks the save server for
when it starts. EA's events ran from 2014 to January 2025, so on Automatic the save server gives the game the same
day in an earlier year that had an event on it. Holidays (New Year, Valentine's, spring, Pride, summer, Halloween,
Thanksgiving, Christmas) come before story events. Each holiday takes its years in turn: the latest first, then a year
older every time it comes, and after the oldest, the latest again. Christmas is 2023's in December 2026, 2022's in
December 2027, 2021's in December 2028. The turn goes by the date alone, so a holiday you miss changes nothing, and
everyone has the same one. Story events always play the latest year with one on that day. So the year can differ from
one season to the next: on February 5, 2027 the game plays Valentine's 2021, and on October 20, 2027, Halloween 2023.
While the year stays the same, the game's clock simply runs on. If no year has an event on that day, the game keeps
the year it last played, with no event. Once Automatic has chosen an event, it keeps it until it ends (a holiday still
takes over from a story event), so the year changes only when it must; and when it chooses, it prefers an event with a
week or more left. A handful of events whose content packages aren't in the game's list are left out.

**On demand.** The Events card in Mods has four tabs. **Automatic** shows what's coming up, and switches that leave
a season, or story events, out of Automatic's choice. **Pick** lists the seasons, each with its latest year; the
menu beside a season picks another year (Automatic's turns stay as they are), and the search box finds any event. A
chosen event plays from its first day, as long as it ran, and then the game goes back to Automatic; with Repeat
ticked, it starts again from its first day instead. **Date** sets the game's clock to any day from January 1, 2014 to September 25, 2024 (after that, the
game showed EA's farewell, saying it could only be played until January 2025): the game starts on that day and runs
on from there, with whatever event the game had then. **Off** gives the game the real date: no events.

The game's clock changes only when it starts, so a new event or year needs a restart. When the clock goes back
(say, from Christmas to Halloween), every time in your town (buildings, jobs, timers) goes back with it, so nothing
is left waiting for weeks. Going forward needs nothing: whatever was waiting is done.

**Mods.** At the top right of the launcher, or Mods… in the app menu (Cmd+Shift+M) while you play:
- **Your town:** donuts (up to 1 million), money (up to 2 billion), level (1 to 939; a new level's XP starts from 0
  unless you set XP too) and XP. More XP than a level needs makes the game level up, with its "Level Up!" for each one:
  to go far, set the level instead. While an event is on, its currencies too (up to 99,999 each), once your town has
  them. With more than one player, a menu picks whose town.
- **Junk:** Clear all junk takes every barrel, weed and broken TV out of your town at once, on land you don't own yet
  too. It gives no cash or XP, as cleaning up by hand does. The tutorial needs some, so it waits until that's done. A
  few small side quests ("Springfield Cleaners", and one with Poochie) ask you to clean up a piece or two, and can't
  be finished without any. Trees, donut veins and buffalo stay.
- **Time:** skip 1, 8 or 24 hours ahead, or Finish everything now (a week ahead): whatever is building or waiting
  is done. The game's date and events stay.
- **Undo** puts back the last change, all of it: one Set, or everything one Apply and Restart made. Once you've
  played since a skip or clearing the junk, Undo is gone; restore the backup made before it
  instead ("before mod: …" in Settings).

From the launcher, changes happen at once. In the game, they're gathered, and Apply and Restart quits, makes them
and opens the game again straight into your town. Every change backs your town up first. They change your town in
the save server's copy and the game's own copies, so the game doesn't send an older one back.

The same from the command line, with the app not running: `--events`; `--set-event` with `auto`, `off`, an event's ID,
`pin:ID:repeat`, `date:YYYY-MM-DD` or `repeat:on|off`; `--event-season NAME=on|off`; `--mods`; `--mod` with
`donuts=N`, `money=N`, `level=N`, `xp=N` or `currency:TYPE=N`, as many as you like; `--player ID`; `--clear-junk`;
`--skip-ahead HOURS`; `--finish-all`; `--undo-mod`. And `--import-town PATH`, with `--town-choice NAME` and `--no-donuts`.
`--switch-town` switches to the other town, and `--game-language` takes `auto`, `en`, `es`, `pt`, `fr`, `de`, `it`,
`da`, `nl`, `no`, `sv`, `tr`, `ru`, `th`, `ko`, `zh` or `tc`.

## What goes over the network
- The save server runs on your Mac and listens on 127.0.0.1 only, so other computers can't reach it.
- The app's own web client, and the game's network calls, reach only that server.
- The one exception is the game's content: while content downloads are on, the save server fetches each package the
  game asks for, and doesn't have yet, from EA's content server. The address comes from your copy of the game.
  Downloads are on for a new setup, and switch off by themselves after a session in which your town was saved and
  nothing new had to be downloaded. Manage The Thumbsons switches them on and off. A package the content server doesn't
  have is asked for again after a day.

- When the launcher opens, the app asks this project's page on GitHub for one small file, `update.json`, which names
  the latest version. It sends no ID, and nothing about you, your Mac or your town. GitHub sees your internet address, as
  with any web page. The new version itself is downloaded only when you press Update. To switch the check off: Settings
  on the launcher, "Look for new versions when The Thumbsons opens".

The Thumbsons itself has no accounts and no analytics. The game's own tracking calls go to the save server on your Mac,
and no further.

## How it works
The game's own arm64 engine runs directly on the Mac's processor. mcpelauncher's Android linker loads it, and the
Android and Java pieces it expects are rebuilt in C++. It draws through ANGLE (OpenGL ES on Metal, at up to 60
frames a second), plays sound through OpenAL, and shows the game's movies with the Mac's own video player. The save
server is GameServer-Reborn, from the Tapped Out: Reborn project, running on a copy of Node.js inside the app.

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
