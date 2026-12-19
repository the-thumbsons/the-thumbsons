#!/bin/bash
# Tests setup's input handling: which files it accepts, which part it takes from each, and what it says when
# something is wrong. Runs the host with --setup-from into throwaway data folders. Nothing touches the real one.
#
#   host/tests/setup_inputs.sh [HOST_BINARY]
#
# Made-up APKs (tools/test/fake_apks.py) cover split APKs, .apks and .xapk bundles and the error cases. Setup
# should find the right parts in them, then refuse them at the signature check.
#
# With THUMBSONS_TEST_APK set to the player's own copy of the game, it also checks:
#   - that copy is accepted, alone and inside an .xapk bundle
#   - copies that are cut short, have a changed engine, or lost their signatures are refused
#   - a refused copy leaves the data folder empty
# The altered copies are made in the throwaway folder and deleted with it.
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HOST="${1:-$ROOT/mcpelauncher/build/thumbsons-host/thumbsons-host}"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/thumbsons-setup-test.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
python3 -I "$ROOT/tools/test/fake_apks.py" "$WORK/in" || exit 1

pass=0 fail=0
n=0
# expect NAME EXIT_CODE TEXT INPUT...: setup's output must contain TEXT, and it must exit with EXIT_CODE.
expect() {
    local name="$1" code="$2" text="$3"
    shift 3
    n=$((n + 1))
    local data="$WORK/data-$n"
    local out
    out="$("$HOST" --data-dir "$data" --setup-from "$@" 2>&1)"
    local got=$?
    if [ "$got" = "$code" ] && [[ "$out" == *"$text"* ]]; then
        pass=$((pass + 1))
        echo "ok    $name"
    else
        fail=$((fail + 1))
        echo "FAIL  $name (exit $got, wanted $code; wanted the text: $text)"
        echo "$out" | sed 's/^/        /'
    fi
    # A refused copy must not leave anything behind.
    if [ "$code" != 0 ] && { [ -e "$data/apk" ] || [ -e "$data/game" ] || [ -e "$data/setup-staging" ]; }; then
        fail=$((fail + 1))
        echo "FAIL  $name left files in the data folder"
    fi
}

I="$WORK/in"
expect "split APKs in a folder"  1 "Found: split APKs (main: base.apk, engine: split_config.arm64_v8a.apk)" "$I/split"
expect "split APKs as files"     1 "Found: split APKs (main: base.apk, engine: split_config.arm64_v8a.apk)" "$I/split/base.apk" "$I/split/split_config.arm64_v8a.apk"
expect "split APKs get checked"  1 "base.apk isn't signed" "$I/split"
expect ".apks bundle"            1 "main: game.apks > splits/base-master.apk, engine: game.apks > splits/base-arm64_v8a.apk" "$I/game.apks"
expect ".xapk bundle"            1 "engine: game.xapk > config.arm64_v8a.apk" "$I/game.xapk"
expect "one APK"                 1 "Found: APK (universal.apk)" "$I/universal.apk"
expect "another version"         1 "This is version 4.60.0 of the game" "$I/old-version.apk"
expect "another app"             1 "This is a different app (com.example.other)" "$I/other-app.apk"
expect "engine for other phones" 1 "engine is for other phones" "$I/armv7"
expect "engine part missing"     1 "The game engine is missing" "$I/split/base.apk"
expect "main part missing"       1 "The main part of the game is missing" "$I/split/split_config.arm64_v8a.apk"
expect "two main APKs"           1 "There are two main APKs here" "$I/two-bases"
expect "a zip with no game"      1 "isn't an Android game file" "$I/no-manifest.zip"
expect "not a zip"               1 "can't be read as an Android game file" "$I/not-a-zip.apk"
expect "an empty folder"         1 "has no APK files" "$I/empty-folder"
expect "a missing file"          1 "Can't find" "$I/nothing-here.apk"

if [ -n "${THUMBSONS_TEST_APK:-}" ]; then
    APK="$THUMBSONS_TEST_APK"
    expect "the player's copy"         0 "This is exactly the file The Thumbsons was tested with" "$APK"
    python3 -I - "$APK" "$WORK/real" <<'EOF'
import os, shutil, sys, zipfile
apk, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
size = os.path.getsize(apk)
with open(apk, "rb") as f, open(os.path.join(out, "cut-short.apk"), "wb") as g:
    g.write(f.read(size * 2 // 5))
def rewrite(dest, change):
    with zipfile.ZipFile(apk) as src, zipfile.ZipFile(dest, "w") as dst:
        for info in src.infolist():
            data = change(info.filename, src.read(info))
            if data is not None:
                dst.writestr(info, data)
def engine(name, data):
    if name == "lib/arm64-v8a/libscorpio.so":
        data = bytearray(data); data[len(data) // 2] ^= 0xFF; return bytes(data)
    return data
rewrite(os.path.join(out, "changed-engine.apk"), engine)
rewrite(os.path.join(out, "unsigned.apk"), lambda n, d: None if n.startswith("META-INF/") else d)
with zipfile.ZipFile(os.path.join(out, "game.xapk"), "w") as z:
    z.writestr("manifest.json", "{}")
    z.write(apk, "com.ea.game.simpsons4_row.apk")
EOF
    expect "the player's copy in an .xapk" 0 "Found: bundle (game.xapk > com.ea.game.simpsons4_row.apk)" "$WORK/real/game.xapk"
    expect "a copy cut short"          1 "can't be read as an Android game file" "$WORK/real/cut-short.apk"
    expect "a changed engine"          1 "The game engine in this copy is different" "$WORK/real/changed-engine.apk"
    expect "signatures removed"        1 "isn't signed" "$WORK/real/unsigned.apk"
fi

echo "$pass passed, $fail failed"
[ "$fail" = 0 ]
