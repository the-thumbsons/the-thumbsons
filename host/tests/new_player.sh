#!/bin/bash
# A brand-new player's first start: an empty data folder, set up from your copy of the game, then started. Run it
# before every release: up to 1.0.2 nothing made the saves folder, so no new player could sign in, and every other
# test began with a folder that already had one.
#
#   host/tests/new_player.sh APK [HOST]
#   host/tests/new_player.sh APK [HOST] --play CONTENT
#
# The first form needs no content: this Mac serves an empty index, and it checks that the game's sign-in is answered,
# and what the app says when the game can't start. --play goes on to
# the new town and starts it a second time, with the content served from CONTENT (a data folder's backend/dlc) by this
# Mac. It answers the age screen and accepts EA's User Agreement (host/tests/first_town.script): run it only if you
# accept that agreement.
# Run it with nothing on 127.0.0.1:4242 and The Thumbsons not running. It uses throwaway data folders only.
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
[ $# -ge 1 ] || { echo "usage: $0 APK [HOST] [--play CONTENT]"; exit 1; }
APK="$1"; shift
HOST="$ROOT/mcpelauncher/build/thumbsons-host/thumbsons-host"; CONTENT=""
while [ $# -gt 0 ]; do
    case "$1" in
    --play) CONTENT="${2:?--play needs a content folder}"; shift 2 ;;
    *) HOST="$1"; shift ;;
    esac
done
WORK="$(mktemp -d "${TMPDIR:-/tmp}/thumbsons-new-player.XXXXXX")"
pass=0; fail=0; web=""
cleanup() { [ -n "$web" ] && kill "$web" 2>/dev/null && wait "$web" 2>/dev/null; if [ "$fail" = 0 ]; then rm -rf "$WORK"; else echo "Kept: $WORK"; fi; }
trap cleanup EXIT
ok() { echo "ok   $1"; pass=$((pass + 1)); }
no() { echo "FAIL $1"; fail=$((fail + 1)); }
check() { if eval "$2"; then ok "$1"; else no "$1"; fi; }
free_port() { for _ in $(seq 50); do nc -z 127.0.0.1 4242 || return 0; sleep 0.2; done; return 1; }

nc -z 127.0.0.1 4242 && { echo "Something is already on 127.0.0.1:4242: stop it first."; exit 1; }
pgrep -f "The Thumbsons.app/Contents/MacOS" >/dev/null && { echo "The Thumbsons is running: quit it first."; exit 1; }

# One start of the folder $1 for $2 seconds; the rest goes to the app. Leaves its exit code in rc, the app's log in
# $OUT, and the server's in $SRV without the requests' queries (they carry the player's tokens).
start() {
    local d="$1" secs="$2"; shift 2
    rm -f "$d"/logs/*.log
    OUT="$WORK/start.out"; SRV="$WORK/server.out"
    "$HOST" --data-dir "$d" --probe --dump-every 1000000 --seconds "$secs" "$@" > "$OUT" 2>&1; rc=$?
    cat "$d/logs/thumbsons.log" >> "$OUT" 2>/dev/null  # the installed app logs there, a development build to the terminal
    sed -E 's/\?[^ ]*//' "$d/logs/backend.log" > "$SRV" 2>/dev/null
    free_port || no "the save server was left running"
}
players() { sqlite3 "file:$1/saves/users.db?mode=ro" "SELECT count(*) FROM UserData" 2>/dev/null; }

# 1. Set up from the copy of the game, into nothing.
A="$WORK/new"; mkdir -p "$A"
"$HOST" --data-dir "$A" --setup-from "$APK" > "$WORK/setup.out" 2>&1 && ok "an empty folder is set up" ||
    { no "setup: $(tail -1 "$WORK/setup.out")"; echo "$pass passed, $fail failed"; exit 1; }

# The content's index, which the app wants before it starts the game: an empty one, from this Mac.
mkdir -p "$WORK/index/dlc" "$WORK/web"
(cd "$WORK/web" && python3 -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1], "w").close()' "$WORK/index/dlc/DLCIndex.zip")
serve() { (cd "$WORK/web" && exec python3 -m http.server 8090 --bind 127.0.0.1 --directory "$1" > /dev/null 2>&1) & web=$!
          for _ in $(seq 50); do nc -z 127.0.0.1 8090 2>/dev/null && return; sleep 0.1; done; }
unserve() { kill "$web" 2>/dev/null; wait "$web" 2>/dev/null; web=""; }
nc -z 127.0.0.1 8090 && { echo "Something is already on 127.0.0.1:8090: stop it first."; exit 1; }
serve "$WORK/index"
export THUMBSONS_CONTENT_ORIGIN=http://127.0.0.1:8090/
"$HOST" --data-dir "$A" --content-downloads on > /dev/null 2>&1
cp -c -R "$A" "$WORK/offline"; cp -c -R "$A" "$WORK/blocked"; cp -c -R "$A" "$WORK/play"; cp -c -R "$A" "$WORK/off"; cp -c -R "$A" "$WORK/spanish"

# 2. The first start: the game's sign-in gets its answer, and the player is on record.
start "$A" 8
check "the first start ends well (exit $rc)" '[ $rc = 0 ]'
check "the sign-in is answered" 'grep -qE "GET /connect/auth \[200\]" "$SRV"'
check "the sign-in didn't time out" '! grep -q "Auth code request for .* failed" "$OUT"'
check "the players' database works" '! grep -q SQLITE "$SRV"'
check "one new player is on record" '[ "$(players "$A")" = 1 ]'

# 3. A folder from 1.0.0-1.0.2, where that start failed: the game's own files are there, the saves folder isn't.
rm -rf "$A/saves"
start "$A" 8
check "a folder whose first start failed on 1.0.2: the sign-in is answered" 'grep -qE "GET /connect/(auth|token|tokeninfo) \[200\]" "$SRV"'
check "and the player is on record" '[ "$(players "$A")" = 1 ]'

# 3b. The save server dies while the game runs: the app starts it again, so the town keeps being saved.
(for _ in $(seq 100); do nc -z 127.0.0.1 4242 2>/dev/null && break; sleep 0.1; done; sleep 3
 pid="$(lsof -nP -iTCP:4242 -sTCP:LISTEN -t 2>/dev/null | head -1)"
 [ -n "$pid" ] && ps -o args= -p "$pid" | grep -qF "$(basename "$WORK")/new/" && kill -9 "$pid" && touch "$WORK/killed") &
start "$A" 12
check "the save server, killed while the game runs, is started again" \
    '[ -e "$WORK/killed" ] && [ "$(grep -c "Started the built-in server" "$OUT")" = 2 ] && grep -q "Listening on port" "$SRV"'
check "and the session ends well (exit $rc)" '[ $rc = 0 ]'

# 3d. The game's language. A new player gets this Mac's, unless its files can't be had: English then, not an error.
settings() { python3 -I -c 'import json, sys; print(json.load(open(sys.argv[1])).get("language"))' "$1/settings.json"; }
check "a new player's choice is this Mac's language" '[ "$(settings "$A")" = auto ]'
start "$A" 8 -AppleLanguages "(es-AR)"
check "a Mac in Spanish, and no Spanish to download: starts in English (exit $rc)" \
    '[ $rc = 0 ] && grep -q "files for the language es aren.t here" "$OUT" && grep -q "Language: en (chosen: auto)" "$OUT"'
check "and the sign-in is answered" 'grep -qE "GET /connect/(auth|token|tokeninfo) \[200\]" "$SRV"'
# With its files there (made-up ones: an index with one Spanish package), the engine must stay in Spanish. It asks for
# the language twice; the second answer used to be freed memory, so it read none of its own and went to English.
# (Every entry of EA's index has an IndexFileCRC, and the engine crashes on one without it.)
mkdir -p "$WORK/index-es/dlc" "$WORK/index-es/a"
python3 -I - "$WORK/index-es" <<'EOF'
import sys, zipfile
def put(path, name, text):
    with zipfile.ZipFile(sys.argv[1] + "/" + path, "w") as z: z.writestr(name, text)
put("dlc/DLCIndex.zip", "DLCIndex.xml", '<MasterDLCIndex><IndexFile index="dlc:DLCIndex-v4.zip" version="4.69.0" /></MasterDLCIndex>')
put("dlc/DLCIndex-v4.zip", "DLCIndex-v4.xml", """<DlcIndex><Package platform="all" unzip="false" minVersion="4.69.0" tier="all" xml="" type="" ignore="false">
  <LocalDir name="dlc" /><FileSize val="3" /><IndexFileCRC val="1" /><Version val="1" /><FileName val="a:textpools-es.zip" /><Language val="es" /></Package></DlcIndex>""")
put("a/textpools-es.zip", "readme.txt", "no texts here " * 100)
EOF
unserve; serve "$WORK/index-es"
start "$WORK/spanish" 8 -AppleLanguages "(es-AR)"
unserve; serve "$WORK/index"
check "a Mac in Spanish, and its files there: starts in Spanish (exit $rc)" '[ $rc = 0 ] && grep -q "Language: es (chosen: auto)" "$OUT"'
check "and the engine stays in Spanish" 'grep -q "^last_language=es$" "$WORK/spanish/data/shared_prefs/SimpsonsActivity.prefs"'
L="$WORK/town-there"; mkdir -p "$L/saves/3042000000000009"; touch "$L/saves/3042000000000009/3042000000000009.land"
"$HOST" --data-dir "$L" --test-manage-window "$WORK/manage" -AppleLanguages "(pt-BR)" > "$WORK/manage.out" 2>&1
check "someone with a town keeps English until they choose" 'grep -q "Game language: English" "$WORK/manage.out"'
check "a language the game has is taken" '"$HOST" --data-dir "$L" --game-language pt > /dev/null && [ "$(settings "$L")" = pt ]'
check "one it hasn't is refused" '! "$HOST" --data-dir "$L" --game-language xx > /dev/null 2>&1 && [ "$(settings "$L")" = pt ]'

# 3c. It dies again each time: after a few tries the player is told, once. A download that failed before it died still
# counts, so a first session's downloads stay on; and the town is backed up, as it was last saved.
(for _ in $(seq 100); do nc -z 127.0.0.1 4242 2>/dev/null && break; sleep 0.1; done; sleep 2
 unserve; curl -s -o /dev/null "http://127.0.0.1:4242/dlc/dlc/Unreachable.zip"
 mkdir -p "$A/saves/3042000000000008"; echo "saved while playing" > "$A/saves/3042000000000008/3042000000000008.land"
 for _ in $(seq 60); do
     pid="$(lsof -nP -iTCP:4242 -sTCP:LISTEN -t 2>/dev/null | head -1)"
     [ -n "$pid" ] && ps -o args= -p "$pid" | grep -qF "$(basename "$WORK")/new/" && kill -9 "$pid"
     sleep 0.3
 done) &
start "$A" 22
unserve; serve "$WORK/index"
check "the save server, dying each time: the player is told" 'grep -q "Told the player: Your town isn.t being saved" "$OUT"'
check "and only once" '[ "$(grep -c "Told the player" "$OUT")" = 1 ]'
check "the town is still backed up at the end" 'grep -q "Backed up the town (after playing)" "$OUT"'
check "a download that failed before the restarts is remembered" 'grep -q "Some of the content the game asked for couldn.t be downloaded" "$OUT"'
rm -rf "$A/saves/3042000000000008"

# 4. The saves folder can't be made: the app says why and stops, instead of the game's "After January 24th 2025".
B="$WORK/blocked"; echo "a file, where the folder goes" > "$B/saves"
start "$B" 8
check "no saves folder possible: stops before the game (exit $rc)" '[ $rc = 3 ]'
check "and says why" 'grep -q "Not starting the game: The save server, which keeps your town, couldn.t start: the players. database" "$OUT"'
check "and the game didn't start" '! grep -q "ScorpioJNI.init" "$OUT"'

# 4b. The same when the data folder can't be written.
rm -f "$B/saves" "$B"/logs/*; rm -rf "$B/backend"; chmod 555 "$B"
start "$B" 8
chmod 755 "$B"
check "a data folder that can't be written: stops before the game (exit $rc)" '[ $rc = 3 ]'
check "and says why" 'grep -q "Not starting the game: The save server, which keeps your town, couldn.t start: its settings can.t be written" "$OUT"'

unserve

# 5. No content: offline (nothing answers at the content server's address), or with downloads off.
start "$WORK/offline" 8
check "offline, with no content yet: stops before the game (exit $rc)" '[ $rc = 3 ]'
check "and says why" 'grep -q "Not starting the game: The game.s content couldn.t be downloaded" "$OUT"'
"$HOST" --data-dir "$WORK/off" --content-downloads off > /dev/null 2>&1
start "$WORK/off" 8
check "downloads off, with no content: stops before the game (exit $rc)" '[ $rc = 3 ]'
check "and says why" 'grep -q "Not starting the game: The game.s content isn.t on this Mac yet, and downloading it is off" "$OUT"'

# 6. All the way to the new town, then a second start.
if [ -n "$CONTENT" ]; then
    C="$WORK/play"
    serve "$CONTENT"
    towns() { find "$C/saves" -maxdepth 2 -name '*.land' | wc -l | tr -d ' '; }
    cp "$ROOT"/host/tests/{first_town,server_check}.script "$WORK/"  # an app kept from reading the repository needs them
    start "$C" 1800 --script "$WORK/first_town.script" --frames-dir "$WORK/pictures"
    check "the first town: ends well (exit $rc)" '[ $rc = 0 ]'
    check "the title screen and the town came up" 'grep -q "town-09-3m" "$OUT"'
    check "the town is saved" '[ "$(towns)" = 1 ]'
    check "no server errors" '! grep -qE "SQLITE|\[5[0-9][0-9]\]" "$SRV"'
    start "$C" 600 --script "$WORK/server_check.script" --frames-dir "$WORK/pictures-2"
    check "the second start: ends well (exit $rc)" '[ $rc = 0 ]'
    check "it's the same town and player" '[ "$(towns)" = 1 ] && [ "$(players "$C")" = 1 ]'
    check "the server sent that town" 'grep -qE "GET /mh/games/bg_gameserver_plugin/protoland/[0-9]+/ \[200\]" "$SRV"'
    # Look at the pictures too: set THUMBSONS_KEEP_PICTURES to a folder to get them.
    [ -n "${THUMBSONS_KEEP_PICTURES:-}" ] && cp -R "$WORK/pictures" "$THUMBSONS_KEEP_PICTURES"
fi
echo "$pass passed, $fail failed"
[ "$fail" = 0 ]
