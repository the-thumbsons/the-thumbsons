#!/bin/bash
# The Update button (host/src/updater.h), on real copies of the app against a release page made up on this Mac: what a
# player goes through, and everything that could go wrong on the way. After every case the town must be the same, byte
# for byte, and there must be a whole app that opens.
#
#   host/tests/update.sh [APP] [GROUP...]      GROUP: normal, downloads, killed, broken, places, game (default: all)
#
# One more only when asked for, because it uses the internet: `github` downloads the project's published 1.1.1 disk
# image (57 MB) from GitHub with the app's own code, as the button will.
#
# APP is the app to update from (default: dist/The Thumbsons.app). Nothing of yours is touched: each case has its own
# copy of it, with its own name for macOS (bundle ID) and a test key, and its own copy of a data folder with a town.
# THUMBSONS_TEST_DATA names that folder (default: this Mac's own; it's only read). THUMBSONS_NEW_APP names the app to
# update to (the release rehearsal: the one in the disk image); by default it's APP itself, called 99.0.0.
# No window shows, but the Dock may flicker. The groups can run at the same time (each in its own process), but `game`
# only alone: it plays, on the save server's port.
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
APP="$ROOT/dist/The Thumbsons.app"
case "${1:-}" in *.app | *.app/) APP="${1%/}"; shift ;; esac
GROUPS_WANTED="${*:-normal downloads killed broken places game}"
SRC="${THUMBSONS_TEST_DATA:-$HOME/Library/Application Support/The Thumbsons}"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/thumbsons-update-test.XXXXXX")"
WORK="$(cd "$WORK" && pwd -P)"
NAME="The Thumbsons.app"
PIDS=""
MOUNTS=""
cleanup() {
    chmod -R u+w "$WORK" 2>/dev/null
    for p in $PIDS; do kill "$p" 2>/dev/null; wait "$p" 2>/dev/null; done
    for m in $MOUNTS; do hdiutil detach "$m" -force -quiet 2>/dev/null; done
    rm -rf "$WORK"
}
trap cleanup EXIT
passes=0
failures=0
ok() { passes=$((passes + 1)); echo "ok    $*"; }
no() { failures=$((failures + 1)); echo "FAIL  $*"; }
is() { if [ "$2" = "$3" ]; then ok "$1"; else no "$1: '$2', not '$3'"; fi; }
has() { case "$2" in *"$3"*) ok "$1" ;; *) no "$1: '$2' doesn't say '$3'" ;; esac; }

[ -d "$APP" ] || { echo "error: no app at $APP: run host/package/make_app.sh" >&2; exit 2; }
[ -f "$SRC/saves/users.db" ] || { echo "error: $SRC has no town" >&2; exit 2; }
plist() { /usr/libexec/PlistBuddy -c "$2" "$1/Contents/Info.plist"; }
version_of() { plist "$1" "Print :CFBundleShortVersionString"; }
OLD_VERSION="$(version_of "$APP")"

# --- The made-up release page: serves $PAGE (set per group); `mode` says how it misbehaves; `asked` keeps the requests.
cat > "$WORK/page.py" <<'PY'
import http.server, os, socketserver, sys, time
root = sys.argv[1]
class H(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def do_GET(self):
        with open(root + "/asked", "a") as f:
            f.write(self.path + " " + " ".join(f"{k}={v}" for k, v in self.headers.items()) + "\n")
        mode = open(root + "/mode").read().strip() if os.path.exists(root + "/mode") else ""
        name = os.path.basename(self.path)
        p = root + "/" + name
        dmg = name.endswith(".dmg")
        if mode == "500" or not os.path.exists(p) or (mode == "404dmg" and dmg):
            self.send_response(500 if mode == "500" else 404)
            self.send_header("Content-Length", "0"); self.end_headers(); return
        if dmg and mode == "redirect" and "/moved/" not in self.path:
            self.send_response(302); self.send_header("Location", "/moved/" + name)
            self.send_header("Content-Length", "0"); self.end_headers(); return
        size = os.path.getsize(p)
        self.send_response(200)
        if mode == "nolength" and dmg: self.send_header("Connection", "close")
        else: self.send_header("Content-Length", str(size))
        self.end_headers()
        sent = 0
        with open(p, "rb") as f:
            while (b := f.read(1 << 20)):
                if dmg and mode == "cut" and sent > size // 2:
                    self.close_connection = True; self.connection.close(); return
                if dmg and mode == "slow": time.sleep(0.25)
                try: self.wfile.write(b)
                except OSError: return
                sent += len(b)
        if mode == "nolength" and dmg: self.close_connection = True
class S(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
s = S(("127.0.0.1", 0), H)
open(root + "/port", "w").write(str(s.server_port))
s.serve_forever()
PY

# A stand-in for a new version that's broken in one way (Contents/Resources/stub says which). --can-open goes to the
# real program unless that's what's broken.
cat > "$WORK/stub.m" <<'M'
#import <AppKit/AppKit.h>
int main(int argc, char** argv) {
    @autoreleasepool {
        NSString* how = [[NSString stringWithContentsOfFile:[NSBundle.mainBundle pathForResource:@"stub" ofType:@""] encoding:NSUTF8StringEncoding error:nil]
            stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        for(int i = 1; i < argc; i++)
            if(!strcmp(argv[i], "--can-open")) {
                if([how isEqual:@"wrong"]) return puts("{\"ok\":true,\"players\":[]}"), 0;
                if([how isEqual:@"refuse"]) return puts("{\"ok\":false,\"why\":\"no reason\"}"), 1;
                if([how isEqual:@"mute"]) return 0;
                NSString* real = [NSBundle.mainBundle.executablePath stringByAppendingString:@"-real"];
                argv[0] = (char*)real.fileSystemRepresentation;
                execv(argv[0], argv);
                return 9;
            }
        if([how isEqual:@"crash"]) kill(getpid(), SIGKILL);  // not abort(): macOS would show its crash window
        if([how isEqual:@"exits"]) return 0;
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        double stay = [how isEqual:@"hangs"] ? 9 : 120;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(stay * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ exit(0); });
        [NSApp run];
    }
}
M

clang -fobjc-arc -mmacosx-version-min=13.0 -framework AppKit -o "$WORK/stub" "$WORK/stub.m" || exit 2
openssl ecparam -name prime256v1 -genkey -noout -out "$WORK/key.pem" 2>/dev/null
openssl ecparam -name prime256v1 -genkey -noout -out "$WORK/other.pem" 2>/dev/null
PUBLIC="$(openssl ec -in "$WORK/key.pem" -pubout -outform DER 2>/dev/null | tail -c 65 | openssl base64 -A)"
ENTITLEMENTS="$ROOT/host/package/entitlements.plist"
# Nothing here waits forever: a program that's still going after so many seconds is stopped, and the case fails.
within() { perl -e 'alarm shift; exec @ARGV or exit 127' "$@"; }
seal() { codesign --force --sign - --entitlements "$ENTITLEMENTS" "$1" 2>/dev/null; }

# dress APP VERSION BUILD: makes a copy one of this group's: its bundle ID, the test key, and this page.
dress() {
    local k
    plist "$1" "Set :CFBundleShortVersionString $2" && plist "$1" "Set :CFBundleVersion $3"
    plist "$1" "Set :CFBundleIdentifier $ID"
    for k in ThumbsonsUpdateFeed ThumbsonsUpdateKey ThumbsonsReleasePage NSAppTransportSecurity; do plist "$1" "Delete :$k" 2>/dev/null; done
    plist "$1" "Add :ThumbsonsUpdateFeed string http://127.0.0.1:$PORT/update.json"
    plist "$1" "Add :ThumbsonsUpdateKey string $PUBLIC"
    plist "$1" "Add :ThumbsonsReleasePage string http://127.0.0.1:$PORT/"
    plist "$1" "Add :NSAppTransportSecurity dict" && plist "$1" "Add :NSAppTransportSecurity:NSAllowsArbitraryLoads bool true"
    seal "$1"
}
# image APP OUT: a disk image with that app.
image() {
    local stage="$WORK/stage-$GROUP"
    rm -rf "$stage" "$2" && mkdir -p "$stage" && cp -c -R "$1" "$stage/$NAME" && ln -s /Applications "$stage/Applications"
    hdiutil create -quiet -volname "The Thumbsons" -srcfolder "$stage" -fs HFS+ -format ULFO "$2" && rm -rf "$stage"
}
# offer VERSION BUILD DMG [KEY]: puts it on the page.
offer() {
    printf 'Snow stays in winter\nThe town loads faster\n' > "$PAGE/notes"
    local pub="$WORK/pub-$GROUP" key="${4:-$WORK/key.pem}"
    openssl ec -in "$key" -pubout -outform DER 2>/dev/null | tail -c 65 | openssl base64 -A > "$pub"
    UPDATE_KEY="$key" UPDATE_PUBLIC="$pub" UPDATE_VERSION="$1" UPDATE_BUILD="$2" UPDATE_DMG="$3" UPDATE_NOTES="$PAGE/notes" \
        UPDATE_OUT="$PAGE/update.json" UPDATE_URL="http://127.0.0.1:$PORT/$(basename "$3")" python3 -I - <<'PY'
import base64, hashlib, json, os, subprocess
e = os.environ
dmg = open(e["UPDATE_DMG"], "rb").read()
text = json.dumps({"version": e["UPDATE_VERSION"], "build": int(e["UPDATE_BUILD"]), "minMacOS": e.get("MIN", "13.0"), "url": e["UPDATE_URL"],
                   "size": len(dmg), "sha256": hashlib.sha256(dmg).hexdigest(), "notes": open(e["UPDATE_NOTES"]).read().split("\n")[:2]})
sig = subprocess.run(["openssl", "dgst", "-sha256", "-sign", e["UPDATE_KEY"]], input=text.encode(), capture_output=True, check=True).stdout
json.dump({"update": text, "signature": base64.b64encode(sig).decode()}, open(e["UPDATE_OUT"], "w"))
PY
}

# A group's page, apps and images.
begin() {
    GROUP="$1"
    ID="local.thumbsons.updatetest.$GROUP$$"
    PAGE="$WORK/page-$GROUP"
    mkdir -p "$PAGE"
    python3 -I "$WORK/page.py" "$PAGE" &
    PIDS="$PIDS $!"
    for _ in $(seq 50); do [ -s "$PAGE/port" ] && break; sleep 0.1; done
    PORT="$(cat "$PAGE/port")"
    BASE="$WORK/base-$GROUP"
    mkdir -p "$BASE"
    cp -c -R "$APP" "$BASE/old.app" && dress "$BASE/old.app" "$OLD_VERSION" "$(plist "$APP" "Print :CFBundleVersion")"
}
new_version() {  # the good one, 99.0.0
    if [ -n "${THUMBSONS_NEW_APP:-}" ]; then
        cp -c -R "$THUMBSONS_NEW_APP" "$BASE/new.app"
        NEW_VERSION="$(version_of "$BASE/new.app")"
        NEW_BUILD="$(plist "$BASE/new.app" "Print :CFBundleVersion")"
    else
        cp -c -R "$APP" "$BASE/new.app"
        NEW_VERSION=99.0.0
        NEW_BUILD=9900
    fi
    dress "$BASE/new.app" "$NEW_VERSION" "$NEW_BUILD"
    image "$BASE/new.app" "$PAGE/new.dmg"
    offer "$NEW_VERSION" "$NEW_BUILD" "$PAGE/new.dmg"
    # Without a new version to offer, every case below would fail for a reason that isn't the app's.
    [ -s "$PAGE/new.dmg" ] && [ -s "$PAGE/update.json" ] || { echo "error: the new version couldn't be made for the group $GROUP" >&2; exit 2; }
}
broken_version() {  # broken_version HOW: 99.0.0, broken so
    local a="$BASE/broken.app"
    rm -rf "$a" && cp -c -R "$APP" "$a"
    mv "$a/Contents/MacOS/Thumbsons" "$a/Contents/MacOS/Thumbsons-real"
    codesign --force --sign - --entitlements "$ENTITLEMENTS" "$a/Contents/MacOS/Thumbsons-real" 2>/dev/null  # no longer the main program
    cp "$WORK/stub" "$a/Contents/MacOS/Thumbsons"
    echo "$1" > "$a/Contents/Resources/stub"
    dress "$a" 99.0.0 9900
    image "$a" "$PAGE/broken-$1.dmg"
    offer 99.0.0 9900 "$PAGE/broken-$1.dmg"
}

# A case: its own folder for the app, its own copy of the town.
town() { (cd "$DATA" && find saves data/files/save -type f ! -path 'saves/backups/*' -print0 2>/dev/null | sort -z | xargs -0 shasum -a 256 | shasum -a 256 | cut -c1-64); }
place() {
    CASE="$1"
    HERE="$WORK/$GROUP-$CASE"
    APPS="$HERE/Applications"
    DATA="$HERE/data"
    mkdir -p "$APPS" "$DATA/backend" "$DATA/data/files"
    cp -c -R "$BASE/old.app" "$APPS/$NAME"
    for x in apk game saves; do cp -c -R "$SRC/$x" "$DATA/"; done
    cp -c -R "$SRC/data/files/save" "$DATA/data/files/"
    cp "$SRC/settings.json" "$DATA/"
    rm -f "$PAGE/mode" "$PAGE/asked"
    TOWN="$(town)"
    EXE="$APPS/$NAME/Contents/MacOS/Thumbsons"
}
# The new one was opened through macOS, in a process of its own: wait until it has closed and nothing is left to clear.
settled() {
    for _ in $(seq 300); do
        if ! pgrep -f "^$APPS/" > /dev/null && [ ! -f "$DATA/updates/state.json" ]; then return 0; fi
        sleep 0.1
    done
    no "$CASE: still running, or not cleared up, after 30 s"
}
# What the app there sees in the town: its answer is the last line, after the log's.
sees() { within 90 "$EXE" --data-dir "$DATA" --can-open 2>/dev/null | tail -1; }
players() { echo "$1" | sed 's/.*"players"/"players"/; s/,"version.*//'; }
opens() {  # the app there opens its launcher, by itself
    within 60 "$EXE" --data-dir "$DATA" --quit-when-open > /dev/null 2>&1
    grep -q "Launcher closed without playing" "$DATA/logs/thumbsons.log"
}
# after VERSION: what must hold whatever happened.
after() {
    is "$CASE: the town is the same, byte for byte" "$(town)" "$TOWN"
    is "$CASE: the app there is $1" "$(version_of "$APPS/$NAME")" "$1"
    if codesign --verify --deep --strict "$APPS/$NAME" 2>/dev/null && opens; then ok "$CASE: it's whole, and opens"; else no "$CASE: it isn't whole, or doesn't open"; fi
    is "$CASE: nothing is left beside it" "$(ls -A "$APPS")" "$NAME"
    is "$CASE: nor in the data folder" "$(ls -A "$DATA/updates" 2>/dev/null | grep -vxE 'previous|previous.json|didnt-start.json' | tr '\n' ' ')" ""
}
update() { within 180 "$EXE" --data-dir "$DATA" --update-now --quit-when-open 2>&1; }
card() {  # card WHAT SAYS: what the launcher that opened afterwards told the player
    local log
    log="$(cat "$DATA/logs/thumbsons.prev.log" "$DATA/logs/thumbsons.log" 2>/dev/null)"
    has "$CASE: $1" "$log" "The launcher's card: $2"
    [ -z "${KEEP_PICTURES:-}" ] || cp "$DATA/logs/launcher.png" "$KEEP_PICTURES/card-$CASE.png" 2>/dev/null
}
backed_up() {  # the backup it made holds the town as it was
    local b
    b="$(ls -d "$DATA/update-backups/"* 2>/dev/null | tail -1)"
    if [ -n "$b" ] && diff -rq -x backups -x .thumbsons-signature -x game-save "$DATA/saves" "$b" > /dev/null &&
        diff -rq "$DATA/data/files/save" "$b/game-save" > /dev/null; then ok "$CASE: its backup is the town"; else no "$CASE: its backup isn't the town"; fi
}

group_normal() {
    begin normal
    new_version
    place button
    within 180 "$EXE" --data-dir "$DATA" --test-update-window "$HERE/shown" > /dev/null 2>&1
    settled
    has "$CASE: the launcher says it's out" "$(cat "$HERE/shown.txt")" "$NEW_VERSION is out"
    has "$CASE: and what's new" "$(cat "$HERE/shown.txt")" "Snow stays in winter"
    has "$CASE: the new one started, with the town as it was left" "$(cat "$DATA/logs/thumbsons.log" "$DATA/logs/thumbsons.prev.log")" "First start of $NEW_VERSION after $OLD_VERSION; the town is as it was left"
    card "and tells the player" "Updated to $NEW_VERSION | Your town is just as you left it."
    backed_up
    after "$NEW_VERSION"
    is "$CASE: the version before is kept" "$(version_of "$DATA/updates/previous/$OLD_VERSION/$NAME" 2>/dev/null)" "$OLD_VERSION"
    # What the page is told: nothing about the player.
    is "$CASE: it asked for two files" "$(cut -d' ' -f1 "$PAGE/asked" | sort -u | tr '\n' ' ')" "/new.dmg /update.json "
    if grep -iE 'cookie|referer|authorization' "$PAGE/asked" > /dev/null || grep -v 'User-Agent=The Thumbsons' "$PAGE/asked" > /dev/null; then
        no "$CASE: its requests say more than they should: $(head -1 "$PAGE/asked")"
    else ok "$CASE: its requests say nothing about the player"; fi
    # Settings has the version, and the way back.
    settings="$(within 90 "$EXE" --data-dir "$DATA" --test-manage-window "$HERE/settings" 2>&1)"
    has "$CASE: Settings says the version" "$settings" "Version $NEW_VERSION"
    has "$CASE: and offers the one before" "$settings" "Go Back to $OLD_VERSION"
    has "$CASE: and lists the backup" "$settings" "Before updating to $NEW_VERSION"
    # And back.
    CASE="back"
    said="$("$EXE" --data-dir "$DATA" --go-back --quit-when-open 2>&1)"
    settled
    has "$CASE: it says so" "$said" "$OLD_VERSION is in place"
    card "so does the launcher" "Back to $OLD_VERSION | Your town is just as you left it."
    after "$OLD_VERSION"
    is "$CASE: now the newer one is kept" "$(version_of "$DATA/updates/previous/$NEW_VERSION/$NAME" 2>/dev/null)" "$NEW_VERSION"
    CASE="again"
    update > /dev/null
    settled
    after "$NEW_VERSION"
    # One from before updating and one from before going back. The town is the same still, so the third time uses the first.
    is "$CASE: every update's backup is still there" "$(ls "$DATA/update-backups" | wc -l | tr -d ' ')" 2
    CASE="latest"
    has "$CASE: nothing more to install" "$(update)" "This is the latest version"
    [ -z "${KEEP_PICTURES:-}" ] || cp "$HERE"/shown* "$HERE"/settings* "$KEEP_PICTURES/"

    place off  # looking for new versions switched off
    python3 -I -c 'import json, sys; p = sys.argv[1]; j = json.load(open(p)); j["updateChecks"] = False; json.dump(j, open(p, "w"))' "$DATA/settings.json"
    opens
    sleep 1
    is "$CASE: the page isn't asked" "$(cat "$PAGE/asked" 2>/dev/null)" ""
    place redirect  # as GitHub does
    echo redirect > "$PAGE/mode"
    update > /dev/null
    settled
    after "$NEW_VERSION"
    place newplayer  # no town yet
    rm -rf "$DATA/saves" "$DATA/data/files/save"
    TOWN="$(town)"
    update > /dev/null
    settled
    is "$CASE: the new version is there" "$(version_of "$APPS/$NAME")" "$NEW_VERSION"
    is "$CASE: there was nothing to back up" "$(ls -A "$DATA/update-backups" 2>/dev/null)" ""
}

refused() {  # refused WHAT IT SAYS
    has "$CASE: it says why" "$(update)" "$1"
    after "$OLD_VERSION"
}
group_downloads() {
    begin downloads
    new_version
    place cut
    echo cut > "$PAGE/mode"
    refused "The download didn't finish"
    place nopage
    echo 500 > "$PAGE/mode"
    refused "the page answered 500"
    place missing
    echo 404dmg > "$PAGE/mode"
    refused "the page answered 404"
    place onebyte
    cp "$PAGE/new.dmg" "$PAGE/new-good.dmg"
    printf '\001' | dd of="$PAGE/new.dmg" bs=1 seek=5000000 conv=notrunc 2>/dev/null
    refused "isn't the file it should be"
    place toobig
    cp "$PAGE/new-good.dmg" "$PAGE/new.dmg" && echo more >> "$PAGE/new.dmg"
    refused "bigger than it should be"
    place short
    head -c 9000000 "$PAGE/new-good.dmg" > "$PAGE/new.dmg"
    refused "cut short"
    mv "$PAGE/new-good.dmg" "$PAGE/new.dmg"
    place otherkey
    offer "$NEW_VERSION" "$NEW_BUILD" "$PAGE/new.dmg" "$WORK/other.pem"
    refused "isn't signed by The Thumbsons"
    place edited
    offer "$NEW_VERSION" "$NEW_BUILD" "$PAGE/new.dmg"
    sed -i '' 's/The town loads faster/The town loads slower/' "$PAGE/update.json"
    refused "isn't signed by The Thumbsons"
    place garbage
    echo '<html>Not found</html>' > "$PAGE/update.json"
    refused "didn't answer with an update"
    place older
    offer 1.0.0 1 "$PAGE/new.dmg"
    refused "This is the latest version"
    place mislabelled
    offer 99.0.1 9901 "$PAGE/new.dmg"
    refused "the app in it isn't 99.0.1"
    # Another app, and a damaged one, both signed for as if they were ours.
    mkdir -p "$BASE/other.app/Contents/MacOS" && cp "$WORK/stub" "$BASE/other.app/Contents/MacOS/Thumbsons"
    cp "$BASE/old.app/Contents/Info.plist" "$BASE/other.app/Contents/Info.plist"
    dress "$BASE/other.app" 99.0.0 9900 && plist "$BASE/other.app" "Set :CFBundleIdentifier com.example.other" && seal "$BASE/other.app"
    image "$BASE/other.app" "$PAGE/other.dmg"
    place otherapp
    offer 99.0.0 9900 "$PAGE/other.dmg"
    refused "isn't The Thumbsons"
    plist "$BASE/other.app" "Set :CFBundleIdentifier $ID"
    image "$BASE/other.app" "$PAGE/damaged.dmg"
    place damaged
    offer 99.0.0 9900 "$PAGE/damaged.dmg"
    refused "is damaged"
    place newermac
    MIN=99.0 offer 99.0.0 9900 "$PAGE/new.dmg"
    refused "needs macOS 99.0"
    place offline
    kill "$(pgrep -f "page.py $PAGE")" && sleep 0.3
    refused "Couldn't check"
}

group_killed() {
    begin killed
    new_version
    for stage in backed-up downloaded unpacked tried before-swap; do
        place "$stage"
        THUMBSONS_TEST_UPDATE_STOP="$stage" update > /dev/null
        is "$CASE: the town is the same right after" "$(town)" "$TOWN"
        after "$OLD_VERSION"
        update > /dev/null
        settled
        is "$CASE: updating again works" "$(version_of "$APPS/$NAME")" "$NEW_VERSION"
        is "$CASE: with the one backup" "$(ls "$DATA/update-backups" | wc -l | tr -d ' ')" 1
    done
    place swapped
    THUMBSONS_TEST_UPDATE_STOP=swapped update > /dev/null
    is "$CASE: the town is the same right after" "$(town)" "$TOWN"
    opens
    after "$NEW_VERSION"
    is "$CASE: the version before is kept" "$(version_of "$DATA/updates/previous/$OLD_VERSION/$NAME" 2>/dev/null)" "$OLD_VERSION"
}

group_broken() {
    begin broken
    export THUMBSONS_TEST_UPDATE_WAIT=4
    for how in crash exits hangs; do
        broken_version "$how"
        place "$how"
        update > /dev/null
        settled
        has "$CASE: the version before was put back" "$(cat "$DATA/logs/"*.log 2>&1)" "99.0.0 didn't go in (put back)"
        card "and the player is told" "99.0.0 didn't open on this Mac | So The Thumbsons put $OLD_VERSION back. Your town is just as you left it."
        after "$OLD_VERSION"
        backed_up
        opens
        has "$CASE: the launcher doesn't offer it again by itself" "$(cat "$DATA/logs/thumbsons.log")" "99.0.0 didn't start on this Mac: not offering it by itself"
        has "$CASE: Check Now still does" "$(within 60 "$EXE" --data-dir "$DATA" --check-update 2>&1)" "99.0.0 is out"
    done
    for how in wrong refuse mute; do
        broken_version "$how"
        place "$how"
        case "$how" in wrong) refused "didn't read a copy of your town the way this version does" ;; *) refused "couldn't open a copy of your town" ;; esac
    done
}

group_places() {
    begin places
    new_version
    place locked
    chmod 555 "$APPS"
    has "$CASE: it says why" "$(update)" "This account can't change apps in"
    chmod 755 "$APPS"
    after "$OLD_VERSION"
    place image  # run from the disk image it came in
    image "$BASE/old.app" "$HERE/from.dmg"
    mkdir "$HERE/mount" && hdiutil attach "$HERE/from.dmg" -readonly -nobrowse -noautoopen -mountpoint "$HERE/mount" -quiet && MOUNTS="$MOUNTS $HERE/mount"
    has "$CASE: it says why" "$("$HERE/mount/$NAME/Contents/MacOS/Thumbsons" --data-dir "$DATA" --update-now 2>&1)" "running from its disk image"
    hdiutil detach "$HERE/mount" -quiet
    after "$OLD_VERSION"
    place translocated
    mkdir -p "$HERE/AppTranslocation/d" && cp -c -R "$BASE/old.app" "$HERE/AppTranslocation/d/$NAME"
    has "$CASE: it says why" "$("$HERE/AppTranslocation/d/$NAME/Contents/MacOS/Thumbsons" --data-dir "$DATA" --update-now 2>&1)" "drag The Thumbsons to your Applications folder"
    after "$OLD_VERSION"
    place smalldisk
    hdiutil create -quiet -size 420m -fs APFS -volname small "$HERE/small.dmg" && mkdir "$HERE/small" &&
        hdiutil attach "$HERE/small.dmg" -nobrowse -noautoopen -mountpoint "$HERE/small" -quiet && MOUNTS="$MOUNTS $HERE/small"
    ditto "$BASE/old.app" "$HERE/small/$NAME"
    has "$CASE: it says why" "$("$HERE/small/$NAME/Contents/MacOS/Thumbsons" --data-dir "$DATA" --update-now 2>&1)" "enough free space"
    is "$CASE: the app there is $OLD_VERSION" "$(version_of "$HERE/small/$NAME")" "$OLD_VERSION"
    hdiutil detach "$HERE/small" -force -quiet
    after "$OLD_VERSION"
    # Another copy of it open, somewhere else.
    place twocopies
    cp -c -R "$BASE/old.app" "$HERE/second.app" && cp "$WORK/stub" "$HERE/second.app/Contents/MacOS/Thumbsons" && seal "$HERE/second.app"
    open -n "$HERE/second.app" && sleep 2
    has "$CASE: it says why" "$(update)" "Another copy of The Thumbsons is open"
    pkill -f "^$HERE/second.app/"
    sleep 0.5
    after "$OLD_VERSION"
    # The launcher's buttons, pressed for real.
    for what in cancel twice close; do
        place "$what"
        [ "$what" = twice ] || echo slow > "$PAGE/mode"
        THUMBSONS_TEST_UPDATE_DO="$what" within 180 "$EXE" --data-dir "$DATA" --test-update-window "$HERE/shown" > /dev/null 2>&1
        settled
        if [ "$what" = twice ]; then after "$NEW_VERSION"; is "$CASE: one update, one backup" "$(ls "$DATA/update-backups" | wc -l | tr -d ' ')" 1
        else after "$OLD_VERSION"; fi
        if [ "$what" = cancel ]; then has "$CASE: Play is back, and the offer" "$(tail -1 "$HERE/shown.txt")" "is out"; has "$CASE: Play works again" "$(tail -1 "$HERE/shown.txt")" "|| Play"; fi
        [ -z "${KEEP_PICTURES:-}" ] || for f in "$HERE"/shown*; do cp "$f" "$KEEP_PICTURES/$what-$(basename "$f")"; done
    done
    # A town a newer version saved in a way this one can't read.
    place newertown
    echo 2 > "$DATA/saves/.thumbsons-format"
    TOWN="$(town)"
    has "$CASE: mods leave it alone" "$("$EXE" --data-dir "$DATA" --mod donuts=5 2>&1)" "a newer version of The Thumbsons"
    has "$CASE: so does a trial" "$("$EXE" --data-dir "$DATA" --can-open 2>&1)" '"why":"a newer version saved it"'
    touch "$HERE/empty.script"
    "$EXE" --data-dir "$DATA" --script "$HERE/empty.script" > /dev/null 2>&1
    is "$CASE: the game doesn't start on it" "$?" 4
    is "$CASE: the town is the same, byte for byte" "$(town)" "$TOWN"
    newest="$(ls "$DATA/saves/backups" | tail -1)"
    has "$CASE: a backup from before can be put back" "$("$EXE" --data-dir "$DATA" --restore-backup "$newest" 2>&1)" "Restored"
    has "$CASE: and this version opens it" "$("$EXE" --data-dir "$DATA" --can-open)" '"ok":true'
    # A copy someone built themselves.
    place selfbuilt
    for k in ThumbsonsUpdateFeed ThumbsonsUpdateKey ThumbsonsReleasePage; do plist "$APPS/$NAME" "Delete :$k"; done
    seal "$APPS/$NAME"
    has "$CASE: it doesn't update" "$(update)" "wasn't made for a release"
    opens
    is "$CASE: it never asks" "$(cat "$PAGE/asked" 2>/dev/null)" ""
}

# The whole of it with the game: update, play, save, quit, play again.
group_game() {
    begin game
    new_version
    place running  # something on the save server's port
    python3 -I -c 'import socket, time
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("127.0.0.1", 4242)); s.listen(5); time.sleep(8)' &
    sleep 1
    has "$CASE: it says why" "$(update)" "The game is still running"
    wait $!
    after "$OLD_VERSION"
    place play
    for x in backend data; do rm -rf "${DATA:?}/$x" && cp -c -R "$SRC/$x" "$DATA/"; done
    TOWN="$(town)"
    before="$(sees)"
    has "$CASE: there's a town to compare" "$before" '"level":'
    update > /dev/null
    settled
    after "$NEW_VERSION"
    is "$CASE: the new version sees the same town" "$(players "$(sees)")" "$(players "$before")"
    # Into the town and out again, twice: the second time it opens what the updated app saved. The save must be new: a
    # game that never left its title screen quits just as quietly.
    local land saved
    land="$(find "$DATA/saves" -name '*.land' ! -path '*/backups/*' | head -1)"
    for round in 1 2; do
        saved="$(shasum -a 256 "$land")"
        "$EXE" --data-dir "$DATA" --probe --seconds 110 --frames 100000 --script "$ROOT/host/tests/update_play.script" --frames-dir "$HERE/frames" > "$HERE/play$round.log" 2>&1
        if [ -f "$HERE/frames/update-town.bmp" ]; then ok "$CASE: round $round: past the title, into the town"; else no "$CASE: round $round: not past the title: $(grep Script "$DATA/logs/thumbsons.log" | tail -1)"; fi
        if [ "$(shasum -a 256 "$land")" != "$saved" ]; then ok "$CASE: round $round: the game saved the town"; else no "$CASE: round $round: the game didn't save the town"; fi
        [ -z "${KEEP_PICTURES:-}" ] || cp "$HERE/frames/update-town.bmp" "$KEEP_PICTURES/played-$round.bmp" 2>/dev/null
        rm -rf "$HERE/frames"
        has "$CASE: round $round: the town still opens" "$(sees)" '"ok":true'
    done
    seen="$(sees)"
    level() { echo "$1" | sed -E 's/.*"level":([0-9]+).*/\1/'; }
    is "$CASE: the same level after playing" "$(level "$seen")" "$(level "$before")"
    count() { echo "$1" | sed -E 's/.*"buildings":([0-9]+).*/\1/'; }
    is "$CASE: as many buildings after playing" "$(count "$seen")" "$(count "$before")"
}

# GitHub's real answers: its redirects, its file server, a file as big as the real one. 1.1.1 can't update itself, so
# it must be refused, but only once it's here whole and the app in it has been looked at.
group_github() {
    begin github
    place github
    local u=https://github.com/the-thumbsons/the-thumbsons/releases/download/v1.1.1/The-Thumbsons-1.1.1.dmg
    KEY="$WORK/key.pem" OUT="$PAGE/update.json" U="$u" python3 -I - <<'PY'
import base64, json, os, subprocess, urllib.request
e = os.environ
sums = urllib.request.urlopen(e["U"] + ".sha256").read().decode().split()[0]
size = int(urllib.request.urlopen(urllib.request.Request(e["U"], method="HEAD")).headers["Content-Length"])
text = json.dumps({"version": "99.0.0", "build": 9900, "minMacOS": "13.0", "url": e["U"], "size": size, "sha256": sums, "notes": ["GitHub"]})
sig = subprocess.run(["openssl", "dgst", "-sha256", "-sign", e["KEY"]], input=text.encode(), capture_output=True, check=True).stdout
json.dump({"update": text, "signature": base64.b64encode(sig).decode()}, open(e["OUT"], "w"))
PY
    said="$(update)"
    has "$CASE: it came whole, and the app in it was looked at" "$said" "Checking 99.0.0"
    has "$CASE: and refused, because it isn't what was promised" "$said" "The new version wasn't installed: "
    echo "      $(echo "$said" | tail -1)"
    after "$OLD_VERSION"
}

for g in $GROUPS_WANTED; do
    case "$g" in normal | downloads | killed | broken | places | game | github) "group_$g" ;; *) echo "no group $g" >&2; exit 2 ;; esac
done
echo "$passes passed, $failures failed"
[ "$failures" = 0 ]
