#!/bin/bash
# Importing a town (Manage::findTown and importTown, through --import-town), on copies of a data folder.
#
#   host/tests/town_import.sh [HOST_BINARY]
#
# THUMBSONS_TEST_DATA names a data folder that has a town and backups (default: this Mac's own). It's only read:
# each case works on an APFS clone of it in a throwaway folder, deleted at the end. The towns imported are its own
# backups, one of them re-encoded under another player's ID, as a town from someone else would be.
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
: > "$T/empty.land"
head -c 6000 /dev/urandom > "$T/random.land"
head -c $((11 * 1024 * 1024)) /dev/zero > "$T/big.land"

pass=0 fail=0 n=0
ok() { pass=$((pass + 1)); echo "ok    $1"; }
bad() { fail=$((fail + 1)); echo "FAIL  $1"; [ -n "${2:-}" ] && echo "$2" | sed 's/^/        /'; }
clone() { n=$((n + 1)); local d="$WORK/data-$n"; cp -c -R "$SRC" "$d" || exit 1; echo "$d"; }
fingerprint() { (cd "$1/saves" && find . -type f -exec shasum {} + | sort | shasum | cut -c1-16); }

# imports NAME FILE: imported in place of the town, the town before it backed up, users.db as it was.
imports() {
    local name="$1" file="$2" expect="${3:-$2}" d out
    d="$(clone)"
    local db before
    db="$(shasum < "$d/saves/users.db")"
    cp "$d/saves/$ID/$ID.land" "$WORK/before.land"
    out="$("$HOST" --data-dir "$d" --import-town "$file" 2>&1)"
    if [ $? != 0 ]; then bad "$name" "$out"; return; fi
    if ! cmp -s "$d/saves/$ID/$ID.land" "$expect"; then bad "$name: the town isn't the imported one"; return; fi
    local newest
    newest="$(ls -d "$d/saves/backups/"*/ | tail -1)"
    if ! cmp -s "$newest$ID/$ID.land" "$WORK/before.land"; then bad "$name: the town before isn't the newest backup"; return; fi
    if [ "$(shasum < "$d/saves/users.db")" != "$db" ]; then bad "$name: users.db changed"; return; fi
    if [ -e "$d/.import-incoming.land" ]; then bad "$name: left its copy behind"; return; fi
    ok "$name"
}

# refuses NAME TEXT FILE: refused with TEXT, and saves/ (backups included) is byte for byte as it was.
refuses() {
    local name="$1" text="$2" file="$3" d out before
    d="$(clone)"
    before="$(fingerprint "$d")"
    out="$("$HOST" --data-dir "$d" --import-town "$file" 2>&1)"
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
[ -n "${THUMBSONS_TEST_SHOTS:-}" ] && cp "$WORK"/launcher-*.png "$THUMBSONS_TEST_SHOTS"/ 2>/dev/null

echo "$pass passed, $fail failed"
[ $fail = 0 ]
