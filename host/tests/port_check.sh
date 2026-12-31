#!/bin/bash
# The save server's port (127.0.0.1:4242), as the app finds it at start. Run it with nothing on that port and The
# Thumbsons not running. Uses throwaway data folders only, plus one clone of THUMBSONS_TEST_DATA (default: your data
# folder, only read) for the full start; that folder is fingerprinted before and after.
#   host/tests/port_check.sh [HOST]
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HOST="${1:-$ROOT/mcpelauncher/build/thumbsons-host/thumbsons-host}"
SRC="${THUMBSONS_TEST_DATA:-$HOME/Library/Application Support/The Thumbsons}"
SERVER="${THUMBSONS_SERVER_DIR:-$ROOT/third_party/gameserver-reborn}"
NODE="${THUMBSONS_NODE:-$(command -v node || echo "$HOME/Applications/The Thumbsons.app/Contents/Helpers/node")}"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/thumbsons-port-test.XXXXXX")"
pass=0; fail=0; pids=()
cleanup() { for p in ${pids[@]+"${pids[@]}"}; do kill "$p" 2>/dev/null; wait "$p" 2>/dev/null; done; rm -rf "$WORK"; }
trap cleanup EXIT
ok() { echo "ok   $1"; pass=$((pass + 1)); }
no() { echo "FAIL $1"; fail=$((fail + 1)); }
fp() { (cd "$SRC" && find saves data/shared_prefs data/files/nimble -type f -exec stat -f '%z %m %N' {} + 2>/dev/null | sort | shasum -a 256); }
free_port() { for _ in $(seq 50); do nc -z 127.0.0.1 4242 || return 0; sleep 0.2; done; return 1; }
wait_port() { for _ in $(seq 100); do nc -z 127.0.0.1 4242 && return 0; sleep 0.2; done; return 1; }

nc -z 127.0.0.1 4242 && { echo "Something is already on 127.0.0.1:4242: stop it first."; exit 1; }
pgrep -f "The Thumbsons.app/Contents/MacOS" >/dev/null && { echo "The Thumbsons is running: quit it first."; exit 1; }
before="$(fp)"
A="$WORK/a"; B="$WORK/b"; mkdir -p "$A" "$B"

# 1. Nothing there.
out="$("$HOST" --data-dir "$A" --port-check 2>/dev/null)"
[ "$out" = free ] && ok "nothing on the port: free" || no "nothing on the port: got '$out'"

# 2. A stranger: a plain web server.
mkdir -p "$WORK/www"
(cd "$WORK/www" && exec python3 -m http.server 4242 --bind 127.0.0.1 >/dev/null 2>&1) & pids+=($!)
wait_port || no "the stranger didn't start"
out="$("$HOST" --data-dir "$A" --port-check 2>/dev/null)"; rc=$?
case "$out" in taken:*[Pp]ython*process*) [ $rc = 2 ] && ok "a stranger: $out" || no "a stranger: exit $rc";; *) no "a stranger: got '$out'";; esac

# 2b. The whole start, on a clone of a set-up data folder: it stops before the game, changes nothing, and leaves the
# stranger running.
C="$WORK/clone"; cp -c -R "$SRC" "$C"
rm -f "$C"/logs/*.log  # the logs came with the copy: only this start's may count
cfp() { (cd "$C" && find saves data/shared_prefs data/files/nimble -type f -exec stat -f '%z %m %N' {} + 2>/dev/null | sort | shasum -a 256); }
cbefore="$(cfp)"
"$HOST" --data-dir "$C" --probe --seconds 20 > "$WORK/start.out" 2>&1; rc=$?
# The installed app logs to the data folder, a development build to the terminal: look in both.
cat "$C"/logs/*.log >> "$WORK/start.out" 2>/dev/null
grep -q "Not starting the game: Another program is using the save server's place" "$WORK/start.out" &&
    [ $rc = 3 ] && ok "a full start with a stranger there: stops before the game (exit 3)" ||
    no "a full start with a stranger there: exit $rc, $(grep -m1 -E "Not starting|Started the built-in|ScorpioJNI" "$WORK/start.out")"
grep -q "ScorpioJNI.init" "$WORK/start.out" && no "the game started anyway" || ok "the game didn't start"
nc -z 127.0.0.1 4242 && kill -0 "${pids[0]}" 2>/dev/null && ok "the stranger is left alone" || no "the stranger was stopped"
# The start's own backup ("before playing") is the only change, and it's in backups/.
after_c="$(cd "$C" && find saves data/shared_prefs data/files/nimble -path saves/backups -prune -o -type f -exec stat -f '%z %m %N' {} + 2>/dev/null | sort | shasum -a 256)"
base_c="$(cd "$SRC" && find saves data/shared_prefs data/files/nimble -path saves/backups -prune -o -type f -exec stat -f '%z %m %N' {} + 2>/dev/null | sort | shasum -a 256)"
[ "$after_c" = "$base_c" ] && ok "the town and identity in the clone are unchanged" || no "the clone's town or identity changed"
kill "${pids[0]}" 2>/dev/null; wait "${pids[0]}" 2>/dev/null; pids=()
free_port || no "the stranger didn't stop"

# 3. Our own server, for folder A: A's app reuses it, B's doesn't.
mkdir -p "$A/backend" "$A/saves" "$A/content"
python3 -I - "$SERVER/config.json" "$A" > "$A/backend/config.json" <<'PY'
import json, sys
c = json.load(open(sys.argv[1])); a = sys.argv[2]
c.update(ip="127.0.0.1", listenPort=4242, dataDirectory=a + "/saves", serveDlcsLocally=True, localDlcFolder=a + "/content",
         useTSTO_API=False, useSMTP=False, adminKey="t" * 48, thumbsonsContentDownloads=False,
         thumbsonsContentMisses=a + "/backend/content-misses.json")
print(json.dumps(c, indent=2))
PY
(cd "$SERVER" && THUMBSONS_SERVER_CONFIG="$A/backend/config.json" IP=127.0.0.1 LISTEN_PORT=4242 exec "$NODE" src/index.js > "$WORK/server.log" 2>&1) & pids+=($!)
wait_port || no "our server didn't start: $(tail -3 "$WORK/server.log")"
sleep 1
out="$("$HOST" --data-dir "$A" --port-check 2>/dev/null)"
[ "$out" = ours ] && ok "this folder's own server: ours (reused)" || no "this folder's own server: got '$out'"
out="$("$HOST" --data-dir "$B" --port-check 2>/dev/null)"
case "$out" in taken*) ok "another folder's server: $out";; *) no "another folder's server: got '$out'";; esac

[ "$(fp)" = "$before" ] && ok "the real data folder is untouched" || no "THE REAL DATA FOLDER CHANGED"
echo "$pass passed, $fail failed"
[ "$fail" = 0 ]
