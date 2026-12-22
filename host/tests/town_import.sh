#!/bin/bash
# Importing a town (Manage::findTown and importTown, through --import-town), on copies of a data folder.
#
#   host/tests/town_import.sh [HOST_BINARY]
#
# THUMBSONS_TEST_DATA names a data folder that has a town and backups (default: this Mac's own). It's only read:
# each case works on an APFS clone of it in a throwaway folder, deleted at the end. The towns imported are its own
# backups, one of them re-encoded under another player's ID, as a town from someone else would be, and the game's own
# copy of its town (with the 12-byte header teamtsto.org's backups have too). THUMBSONS_TEST_REAL_TOWN can name a
# town from elsewhere to import as well (one downloaded for testing; never part of the repo).
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HOST="${1:-$ROOT/mcpelauncher/build/thumbsons-host/thumbsons-host}"
SRC="${THUMBSONS_TEST_DATA:-$HOME/Library/Application Support/The Thumbsons}"
SERVER="${THUMBSONS_SERVER_DIR:-$ROOT/third_party/gameserver-reborn}"
NODE="${THUMBSONS_NODE:-$(command -v node || echo "$HOME/Applications/The Thumbsons.app/Contents/Helpers/node")}"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/thumbsons-town-test.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

ID="$(cd "$SRC/saves" && for d in */; do d="${d%/}"; [ -f "$d/$d.land" ] && echo "$d"; done | head -1)"
OLDEST="$(ls -d "$SRC/saves/backups/"*/ 2>/dev/null | head -1)"
if [ -z "$ID" ] || [ -z "$OLDEST" ] || [ ! -f "$OLDEST$ID/$ID.land" ]; then
    echo "error: $SRC has no town with a backup to import" >&2
    exit 1
fi

# The towns to import.
T="$WORK/towns"
mkdir -p "$T/folder/$ID" "$T/empty-folder/sub" "$T/two"
cp "$OLDEST$ID/$ID.land" "$T/older.land"
cp "$OLDEST$ID/$ID.land" "$T/folder/$ID/$ID.land"
cp "$OLDEST$ID/$ID.land" "$T/two/a.land"
cp "$OLDEST$ID/$ID.land" "$T/two/b.land"
(cd "$SERVER" && "$NODE" --input-type=module -e '
import fs from "fs"; import protobuf from "protobufjs";
const Land = (await protobuf.load("TappedOut.proto")).lookupType("Data.LandMessage");
const land = Land.decode(fs.readFileSync(process.argv[1]));
land.id = "1999000000000001";
fs.writeFileSync(process.argv[2], Land.encode(land).finish());' "$T/older.land" "$T/someone-elses.land") || exit 1
(cd "$T" && zip -q -j town.zip older.land && zip -q -j two.zip two/a.land two/b.land)
# The game's own copy (a header, then the town), gzipped, and the forms other tools give: .pb, no extension, a 7z with
# its donuts, a folder laid out like the game's save folder.
GAMECOPY="$SRC/data/files/save/$ID"
HAVE_GAMECOPY=0
if [ -f "$GAMECOPY" ]; then
    HAVE_GAMECOPY=1
    cp "$GAMECOPY" "$T/game-copy"
    tail -c +13 "$GAMECOPY" > "$T/game-copy.body"
    mkdir -p "$T/game-folder"
    cp "$SRC/data/files/save/$ID"* "$T/game-folder/"
fi
gzip -c "$T/older.land" > "$T/older.land.gz"
mkdir -p "$T/pb-folder" "$T/noext/towns" "$T/with-donuts" "$T/seven/backup"
cp "$T/older.land" "$T/pb-folder/mytown.pb"
cp "$T/older.land" "$T/noext/towns/mytown"
(cd "$T/noext" && zip -q -r ../noext.zip towns)
cp "$T/someone-elses.land" "$T/with-donuts/mytown.land"
(cd "$SERVER" && "$NODE" --input-type=module -e '
import fs from "fs"; import protobuf from "protobufjs";
const C = (await protobuf.load("TappedOut.proto")).lookupType("Data.CurrencyData");
const m = C.create({ id: "1999000000000001", vcTotalPurchased: 0, vcTotalAwarded: 31337, vcBalance: 31337, createdAt: 1715911362, updatedAt: Date.now() });
fs.writeFileSync(process.argv[1], C.encode(m).finish());' "$T/with-donuts/mytown.currency") || exit 1
cp "$T/with-donuts/"* "$T/seven/backup/"
echo "notes" > "$T/seven/backup/readme.txt"
(cd "$T/seven" && bsdtar --format 7zip -cf ../town.7z backup)
# One of our own backups from 1.1 on: the town, its donuts, and the game's copies of it (the same town again).
mkdir -p "$T/our-backup/$ID" "$T/our-backup/game-save" "$T/friends/mine" "$T/single"
cp "$T/older.land" "$T/our-backup/$ID/$ID.land"
cp "$T/with-donuts/mytown.currency" "$T/our-backup/$ID/$ID.currency"
[ -f "$GAMECOPY" ] && cp "$SRC/data/files/save/$ID"* "$T/our-backup/game-save/"
cp "$SRC/saves/users.db" "$T/our-backup/"
# Two towns in one folder, one donuts file named after one of them; and one town file with its donuts beside it.
cp "$T/older.land" "$T/friends/mine/mine.land"
cp "$T/someone-elses.land" "$T/friends/mine/friend.land"
cp "$T/with-donuts/mytown.currency" "$T/friends/mine/mine.currency"
cp "$T/someone-elses.land" "$T/single/mytown.land"
cp "$T/with-donuts/mytown.currency" "$T/single/mytown.currency"
REAL="${THUMBSONS_TEST_REAL_TOWN:-}"
: > "$T/empty.land"
head -c 6000 /dev/urandom > "$T/random.land"
head -c $((11 * 1024 * 1024)) /dev/zero > "$T/big.land"

pass=0 fail=0
ok() { pass=$((pass + 1)); echo "ok    $1"; }
bad() { fail=$((fail + 1)); echo "FAIL  $1"; [ -n "${2:-}" ] && echo "$2" | sed 's/^/        /'; }
# A fresh clone of the data folder, for each case (it runs in $(...), so the name can't come from a counter).
clone() { local d; d="$(mktemp -u "$WORK/data-XXXXXX")"; cp -c -R "$SRC" "$d" || exit 1; echo "$d"; }
fingerprint() { (cd "$1/saves" && find . -type f -exec shasum {} + | sort | shasum | cut -c1-16); }

# imports NAME FILE [EXPECTED [OPTION...]]: imported in place of the town, the town before it backed up (with the
# game's own copies), users.db as it was, the game's copies of the old town gone. LAST is the clone it worked on.
LAST=""
imports() {
    local name="$1" file="$2" expect="${3:-$2}" d out
    shift; shift; [ $# -gt 0 ] && shift
    d="$(clone)"
    LAST="$d"
    local db before
    db="$(shasum < "$d/saves/users.db")"
    cp "$d/saves/$ID/$ID.land" "$WORK/before.land"
    out="$("$HOST" --data-dir "$d" --import-town "$file" "$@" 2>&1)"
    if [ $? != 0 ]; then bad "$name" "$out"; return; fi
    if ! cmp -s "$d/saves/$ID/$ID.land" "$expect"; then bad "$name: the town isn't the imported one"; return; fi
    local newest
    newest="$(ls -d "$d/saves/backups/"*/ | tail -1)"
    if ! cmp -s "$newest$ID/$ID.land" "$WORK/before.land"; then bad "$name: the town before isn't the newest backup"; return; fi
    if [ $HAVE_GAMECOPY = 1 ] && ! cmp -s "$newest/game-save/$ID" "$GAMECOPY"; then bad "$name: the backup lacks the game's copy"; return; fi
    if [ -e "$d/data/files/save/$ID" ] || [ -e "$d/data/files/save/${ID}B" ]; then bad "$name: the game's copy of the old town is still there"; return; fi
    if [ "$(shasum < "$d/saves/users.db")" != "$db" ]; then bad "$name: users.db changed"; return; fi
    if [ -e "$d/.import-incoming.land" ] || [ -e "$d/.import-incoming.currency" ] || [ -e "$d/.import-unpack" ]; then bad "$name: left its copies behind"; return; fi
    ok "$name"
}
# The clone's donuts, as the server reads them: "BALANCE ID".
donuts() {
    (cd "$SERVER" && "$NODE" --input-type=module -e '
import fs from "fs"; import protobuf from "protobufjs";
const C = (await protobuf.load("TappedOut.proto")).lookupType("Data.CurrencyData");
const c = C.decode(fs.readFileSync(process.argv[1]));
console.log(c.vcBalance + " " + c.id);' "$1/saves/$ID/$ID.currency")
}

# refuses NAME TEXT FILE [OPTION...]: refused with TEXT, and saves/ (backups included) is byte for byte as it was.
refuses() {
    local name="$1" text="$2" file="$3" d out before
    shift 3
    d="$(clone)"
    before="$(fingerprint "$d")"
    out="$("$HOST" --data-dir "$d" --import-town "$file" "$@" 2>&1)"
    local got=$?
    if [ $got = 0 ] || [[ "$out" != *"$text"* ]]; then bad "$name (exit $got; wanted: $text)" "$out"; return; fi
    if [ "$(fingerprint "$d")" != "$before" ]; then bad "$name: saves/ changed"; return; fi
    if [ -e "$d/.import-incoming.land" ]; then bad "$name: left its copy behind"; return; fi
    ok "$name"
}

imports "an older town"                  "$T/older.land"
imports "a town from another player"     "$T/someone-elses.land"
imports "a zip with one town"            "$T/town.zip" "$T/older.land"
imports "a folder with one town"         "$T/folder" "$T/older.land"
refuses "an empty file"                  "The file is empty"           "$T/empty.land"
refuses "random bytes"                   "isn't a Tapped Out town"     "$T/random.land"
refuses "a file too big to be a town"    "too big to be a town"        "$T/big.land"
refuses "a zip with two towns"           "holds 2 towns"               "$T/two.zip"
refuses "a folder with two towns"        "holds 2 towns"               "$T/two"
refuses "a folder with none"             "There's no town"             "$T/empty-folder"
refuses "nothing there"                  "There's nothing at"          "$T/nothing-here.land"
refuses "a zip, asked for a town it hasn't" "no town called"           "$T/two.zip" --town-choice c.land

# Several towns: the one asked for.
imports "a zip with two towns, one chosen"  "$T/two.zip" "$T/two/b.land" --town-choice b.land
imports "a gzipped town"                    "$T/older.land.gz" "$T/older.land"
imports "a .pb town in a folder"            "$T/pb-folder" "$T/older.land"
imports "a town file with no extension, in a zip" "$T/noext.zip" "$T/older.land"
if [ $HAVE_GAMECOPY = 1 ]; then
    imports "the game's own copy (a 12-byte header, as teamtsto.org's backups)" "$T/game-copy" "$T/game-copy.body"
    imports "a folder like the game's save folder (<id>, <id>B, <id>Extra)" "$T/game-folder" "$T/game-copy.body"
fi
# Donuts that come with the town: theirs, made the player's own; or left out.
imports "a town with its donuts beside it"  "$T/with-donuts" "$T/someone-elses.land"
if [ "$(donuts "$LAST")" = "31337 $ID" ]; then ok "  its donuts came too, as the player's own"; else bad "  its donuts came too, as the player's own" "$(donuts "$LAST")"; fi
before_donuts="$(donuts "$(clone)")"
imports "a town with its donuts, left out"  "$T/with-donuts" "$T/someone-elses.land" --no-donuts
if [ "$(donuts "$LAST")" = "$before_donuts" ]; then ok "  the player's donuts stayed"; else bad "  the player's donuts stayed" "$(donuts "$LAST")"; fi
imports "a 7z with a town and its donuts"   "$T/town.7z" "$T/someone-elses.land"
if [ "$(donuts "$LAST")" = "31337 $ID" ]; then ok "  its donuts came too"; else bad "  its donuts came too" "$(donuts "$LAST")"; fi
imports "one of our own backups (the town is in it twice)" "$T/our-backup" "$T/older.land"
if [ "$(donuts "$LAST")" = "31337 $ID" ]; then ok "  its donuts came too"; else bad "  its donuts came too" "$(donuts "$LAST")"; fi
imports "a town file with its donuts beside it" "$T/single/mytown.land" "$T/someone-elses.land"
if [ "$(donuts "$LAST")" = "31337 $ID" ]; then ok "  its donuts came too"; else bad "  its donuts came too" "$(donuts "$LAST")"; fi
imports "two towns and one's donuts: the other town" "$T/friends" "$T/someone-elses.land" --town-choice mine/friend.land
if [ "$(donuts "$LAST")" = "$before_donuts" ]; then ok "  the other's donuts stayed behind"; else bad "  the other's donuts stayed behind" "$(donuts "$LAST")"; fi
refuses "a donuts file on its own"          "holds donuts, not a town"    "$T/with-donuts/mytown.currency"
if [ -n "$REAL" ] && [ -f "$REAL" ]; then
    imports "a town from the internet ($(basename "$REAL"))" "$REAL"
fi

# Restore with the game's own copies: a backup from before 1.1 (none kept) takes the game's away, so the game asks the
# server for the restored town instead of sending its own over it; one made since puts them back with the town.
d="$(clone)"
pre="$(cd "$d/saves/backups" && for b in */; do [ -d "$b/game-save" ] || echo "${b%/}"; done | tail -1)"
if [ $HAVE_GAMECOPY = 1 ] && [ -n "$pre" ]; then
    out="$("$HOST" --data-dir "$d" --restore-backup "$pre" 2>&1)"
    if [ $? = 0 ] && [ ! -e "$d/data/files/save/$ID" ] && [ ! -e "$d/data/files/save/${ID}B" ] &&
       cmp -s "$d/saves/$ID/$ID.land" "$SRC/saves/backups/$pre/$ID/$ID.land"; then
        ok "restoring a backup from before 1.1 takes the game's copies away"
    else
        bad "restoring a backup from before 1.1 takes the game's copies away" "$out"
    fi
    made="$(basename "$(ls -d "$d/saves/backups/"*/ | tail -1)")"   # the one made before restoring: with the copies
    out="$("$HOST" --data-dir "$d" --restore-backup "$made" 2>&1)"
    if [ $? = 0 ] && cmp -s "$d/data/files/save/$ID" "$GAMECOPY" && cmp -s "$d/data/files/save/${ID}B" "$SRC/data/files/save/${ID}B" &&
       cmp -s "$d/saves/$ID/$ID.land" "$SRC/saves/$ID/$ID.land" && [ ! -e "$d/saves/game-save" ]; then
        ok "restoring a backup made since puts the game's copies back with the town"
    else
        bad "restoring a backup made since puts the game's copies back with the town" "$out"
    fi
fi

# Two towns, as 1.0.x could leave them: it signed a player in twice, and the first town (an imported one, say) stayed
# with the account the game no longer used. Import replaces the one the game opens; Settings offers the other one.
d="$(clone)"
HIDDEN=3042000000000000
mkdir -p "$d/saves/$HIDDEN"
(cd "$SERVER" && "$NODE" --input-type=module -e '
import fs from "fs"; import protobuf from "protobufjs";
const Land = (await protobuf.load("TappedOut.proto")).lookupType("Data.LandMessage");
const land = Land.decode(fs.readFileSync(process.argv[1])); land.id = process.argv[3]; land.userData.level = 42;
fs.writeFileSync(process.argv[2], Land.encode(land).finish());' "$T/older.land" "$d/saves/$HIDDEN/$HIDDEN.land" "$HIDDEN")
sqlite3 "$d/saves/users.db" "INSERT INTO UserData (MayhemId, UserId, UserAccessToken, UserAccessCode, LandSavePath)
    VALUES ('$HIDDEN', 999999999999, 'at-test', 'ac-test', '$d/saves/$HIDDEN/$HIDDEN.land')"
cp "$d/saves/$HIDDEN/$HIDDEN.land" "$WORK/hidden.land"
out="$("$HOST" --data-dir "$d" --import-town "$T/someone-elses.land" 2>&1)"
if [ $? = 0 ] && cmp -s "$d/saves/$ID/$ID.land" "$T/someone-elses.land" && cmp -s "$d/saves/$HIDDEN/$HIDDEN.land" "$WORK/hidden.land"; then
    ok "two towns: the import replaces the one the game opens, not the other"
else
    bad "two towns: the import replaces the one the game opens, not the other" "$out"
fi
out="$("$HOST" --data-dir "$d" --test-manage-window "$WORK/manage" 2>&1)"
if [[ "$out" == *"Another town is kept here"*"level 42"* ]]; then ok "  Settings shows the other one"; else bad "  Settings shows the other one" "$out"; fi
out="$("$HOST" --data-dir "$d" --switch-town 2>&1)"
if [ $? = 0 ] && [[ "$out" == *"level 42"* ]] && cmp -s "$d/saves/$ID/$ID.land" "$WORK/hidden.land" &&
   cmp -s "$d/saves/$HIDDEN/$HIDDEN.land" "$T/someone-elses.land" && [ ! -e "$d/data/files/save/$ID" ] &&
   cmp -s "$(ls -d "$d/saves/backups/"*/ | tail -1)$ID/$ID.land" "$T/someone-elses.land"; then
    ok "  and brings it back: backed up first, the two change places"
else
    bad "  and brings it back: backed up first, the two change places" "$out"
fi
out="$("$HOST" --data-dir "$(clone)" --switch-town 2>&1)"
if [ $? = 1 ] && [[ "$out" == *"no other town"* ]]; then ok "  with one town there's none to bring back"; else bad "  with one town there's none to bring back" "$out"; fi

# Before the first session there's no town to replace: it waits for the server, in saves/.imported-town.land.
d="$WORK/new"
out="$("$HOST" --data-dir "$d" --import-town "$T/someone-elses.land" 2>&1)"
if [ $? = 0 ] && [[ "$out" == *"first session"* ]] && cmp -s "$d/saves/.imported-town.land" "$T/someone-elses.land"; then
    ok "a new install keeps it for the first session"
else
    bad "a new install keeps it for the first session" "$out"
fi

# The launcher, set up (placeholder game files are enough for the window): a town dropped on it is imported.
d="$(clone)"
mkdir -p "$d/apk" "$d/game/lib/arm64-v8a"
for f in apk/tsto-4.69.5.apk game/lib/arm64-v8a/libscorpio.so game/plist.txt; do [ -e "$d/$f" ] || echo placeholder > "$d/$f"; done
out="$(THUMBSONS_TEST_TOWN="$T/someone-elses.land" "$HOST" --data-dir "$d" --test-launcher-window "$WORK/launcher" 2>&1)"
if [[ "$out" == *"Town dropped: imported"* ]] && cmp -s "$d/saves/$ID/$ID.land" "$T/someone-elses.land"; then
    ok "a town dropped on the launcher is imported"
else
    bad "a town dropped on the launcher is imported" "$(echo "$out" | tail -5)"
fi
# Several towns dropped: the chooser (answered by THUMBSONS_TEST_TOWN_CHOICE in tests).
out="$(THUMBSONS_TEST_TOWN="$T/two.zip" THUMBSONS_TEST_TOWN_CHOICE="a.land" "$HOST" --data-dir "$d" --test-launcher-window "$WORK/launcher2" 2>&1)"
if [[ "$out" == *"Test: chose the town a.land"* ]] && [[ "$out" == *"Town dropped: imported"* ]] && cmp -s "$d/saves/$ID/$ID.land" "$T/two/a.land"; then
    ok "two towns dropped on the launcher: the one chosen is imported"
else
    bad "two towns dropped on the launcher: the one chosen is imported" "$(echo "$out" | tail -5)"
fi
[ -n "${THUMBSONS_TEST_SHOTS:-}" ] && cp "$WORK"/launcher-*.png "$WORK"/manage-*.png "$THUMBSONS_TEST_SHOTS"/ 2>/dev/null

echo "$pass passed, $fail failed"
[ $fail = 0 ]
