#!/bin/bash
# Backups of the town (host/src/saves.cpp, Manage::restore): one that couldn't be finished never counts as one, never
# pushes out a good one, and never lets a change to the town go ahead.
#
#   host/tests/backups.sh [HOST_BINARY]
#
# THUMBSONS_TEST_DATA names a data folder that has a town (default: this Mac's own). It's only read: each case works on
# a clone of it in a throwaway folder, deleted at the end. One case makes a small disk image, to fill it up.
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HOST="${1:-$ROOT/mcpelauncher/build/thumbsons-host/thumbsons-host}"
SRC="${THUMBSONS_TEST_DATA:-$HOME/Library/Application Support/The Thumbsons}"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/thumbsons-backup-test.XXXXXX")"
cleanup() {
    chmod -R u+rwX "$WORK" 2>/dev/null
    hdiutil detach "$WORK/small" -force -quiet 2>/dev/null
    rm -rf "$WORK"
}
trap cleanup EXIT
passes=0
failures=0
ok() { passes=$((passes + 1)); echo "ok    $*"; }
no() { failures=$((failures + 1)); echo "FAIL  $*"; }
is() { if [ "$2" = "$3" ]; then ok "$1"; else no "$1: '$2', not '$3'"; fi; }
has() { case "$2" in *"$3"*) ok "$1" ;; *) no "$1: '$2' doesn't say '$3'" ;; esac; }

ID="$(cd "$SRC/saves" && for d in */; do d="${d%/}"; [ -f "$d/$d.land" ] && echo "$d"; done | head -1)"
[ -n "$ID" ] || { echo "error: $SRC has no town" >&2; exit 2; }

place() {  # place CASE [PARENT]: a copy of the town, without its backups
    CASE="$1"
    DATA="${2:-$WORK}/$CASE"
    mkdir -p "$DATA/data/files" "$DATA/backend"
    for x in game saves; do ditto "$SRC/$x" "$DATA/$x"; done
    ditto "$SRC/data/files/save" "$DATA/data/files/save"
    [ ! -f "$SRC/settings.json" ] || cp "$SRC/settings.json" "$DATA/"
    rm -rf "$DATA/saves/backups"
    B="$DATA/saves/backups"
    LAND="$DATA/saves/$ID/$ID.land"
}
host() { "$HOST" --data-dir "$DATA" "$@" 2>&1; }
town() { (cd "$DATA" && find saves data/files/save -type f ! -path 'saves/backups/*' -print0 | sort -z | xargs -0 shasum -a 256 | shasum -a 256 | cut -c1-64); }
listed() { ls -A "$B" 2>/dev/null | tr '\n' ' '; }
older() {  # older N: N good backups of the town, from last year
    local i
    mkdir -p "$B"
    for i in $(seq -w "$1"); do
        ditto "$FIRST" "$B/2025-01-01_00-00-$i"
        echo "$i" > "$B/2025-01-01_00-00-$i/number"
    done
}
same() { diff -rq -x backups -x .thumbsons-signature -x game-save "$DATA/saves" "$1" > /dev/null && diff -rq "$DATA/data/files/save" "$1/game-save" > /dev/null; }
touched() { sleep 0.05; touch "$LAND"; }

place normal
has "$CASE: it says so" "$(host --back-up)" "The town is backed up"
FIRST="$WORK/first"
ditto "$B/$(ls "$B")" "$FIRST"
if same "$FIRST"; then ok "$CASE: the backup is the town"; else no "$CASE: the backup isn't the town"; fi
before="$(listed)"
host --back-up > /dev/null
is "$CASE: an unchanged town isn't backed up twice" "$(listed)" "$before"
rm -f "$DATA"/saves/backups/*/"$ID/$ID.land"
sleep 1
host --back-up > /dev/null
is "$CASE: unless that backup lost something" "$(ls "$B" | wc -l | tr -d ' ')" 2
if same "$B/$(ls "$B" | tail -1)"; then ok "$CASE: the new one is the town"; else no "$CASE: the new one isn't the town"; fi

place keeps
older 20
mkdir -p "$DATA/update-backups" && ditto "$FIRST" "$DATA/update-backups/2025-01-01_00-00-00_1.2.0-to-1.2.1"
mkdir "$B/.making-2025-01-02_00-00-00" "$B/mine"
touched
host --back-up > /dev/null
is "$CASE: the newest 20 are kept, and what isn't a backup" "$(ls "$B" | wc -l | tr -d ' ')" 21
[ ! -e "$B/2025-01-01_00-00-01" ] && [ -e "$B/2025-01-01_00-00-02" ] && [ -d "$B/mine" ] && ok "$CASE: only the oldest went" || no "$CASE: not only the oldest went"
[ -d "$DATA/update-backups/2025-01-01_00-00-00_1.2.0-to-1.2.1" ] && ok "$CASE: one from before an update stays" || no "$CASE: one from before an update went"
[ ! -e "$B/.making-2025-01-02_00-00-00" ] && ok "$CASE: one a crash stopped is cleared away" || no "$CASE: one a crash stopped is still there"

place locked
older 20
touched
before="$(listed)"
TOWN="$(town)"
chmod 555 "$B"
has "$CASE: it says why" "$(host --back-up)" "Couldn't back up the town"
has "$CASE: a mod doesn't go ahead without a backup" "$(host --mod donuts=5)" "back"
has "$CASE: nor does putting back another town" "$(host --restore-backup 2025-01-01_00-00-05)" "back"
chmod 755 "$B"
is "$CASE: the town is the same" "$(town)" "$TOWN"
is "$CASE: every backup is still there" "$(listed)" "$before"

place unreadable
older 20
touched
before="$(listed)"
chmod 000 "$LAND"
has "$CASE: it says why" "$(host --back-up)" "Couldn't back up the town"
chmod 644 "$LAND"
is "$CASE: every backup is still there, and no half one" "$(listed)" "$before"

hdiutil create -quiet -size 200m -fs APFS -volname small "$WORK/small.dmg" && mkdir "$WORK/small" &&
    hdiutil attach "$WORK/small.dmg" -nobrowse -noautoopen -mountpoint "$WORK/small" -quiet
place full "$WORK/small" 2> /dev/null
older 20
touched
before="$(listed)"
TOWN="$(town)"
dd if=/dev/zero of="$WORK/small/filler" bs=64k 2> /dev/null
dd if=/dev/zero of="$WORK/small/filler2" bs=4k 2> /dev/null
has "$CASE: it says why" "$(host --back-up)" "Couldn't back up the town"
is "$CASE: every backup is still there, and no half one" "$(listed)" "$before"
is "$CASE: the town is the same" "$(town)" "$TOWN"
rm -f "$WORK/small/filler" "$WORK/small/filler2"
has "$CASE: with room again, it works" "$(host --back-up)" "The town is backed up"

place restore
mkdir -p "$DATA/update-backups" "$B"
for x in "$DATA/update-backups/2025-01-01_00-00-00_1.2.0-to-1.2.1" "$B/2025-01-01_00-00-01" "$B/2025-01-01_00-00-02"; do ditto "$FIRST" "$x"; done
head -c 1000 "$FIRST/$ID/$ID.land" > "$B/2025-01-01_00-00-01/$ID/$ID.land"
rm "$B/2025-01-01_00-00-02/game-save/$ID"
TOWN="$(town)"
has "$CASE: a backup that's cut short is refused" "$(host --restore-backup 2025-01-01_00-00-01)" "cut short"
has "$CASE: so is one with something missing" "$(host --restore-backup 2025-01-01_00-00-02)" "missing"
is "$CASE: the town is the same" "$(town)" "$TOWN"
printf 'spoiled' > "$LAND"
has "$CASE: the one from before an update goes back" "$(host --restore-backup 2025-01-01_00-00-00_1.2.0-to-1.2.1)" "Restored"
cmp -s "$LAND" "$FIRST/$ID/$ID.land" && ok "$CASE: it's that town" || no "$CASE: it isn't that town"
newest="$(ls "$B" | tail -1)"
is "$CASE: the town it replaced was backed up first" "$(cat "$B/$newest/$ID/$ID.land")" "spoiled"

echo "$passes passed, $failures failed"
[ "$failures" = 0 ]
