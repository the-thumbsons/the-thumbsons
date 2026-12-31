#!/bin/bash
# Builds The Thumbsons.app and installs it to ~/Applications (until December 14, 2026 it was called Springfield.app:
# an older copy of ours there goes to the Trash).
#
#   Contents/MacOS/Thumbsons     the native host (loads the game's arm64 engine from Application Support)
#   Contents/Frameworks/         ANGLE (OpenGL ES on Metal)
#   Contents/Helpers/node        runs the built-in save server, hidden, on 127.0.0.1 only
#   Contents/Resources/server/   the save server (GameServer-Reborn with our changes) and its npm packages
#   Contents/Resources/android/  the Android-side libc, liblog and JNI support libraries the engine links against
#   Contents/Resources/          an original icon, Credits.html for the About window, and Notices/ (every license text)
#
# The game files, the server's config, the content and the saves stay in ~/Library/Application Support/The Thumbsons,
# so rebuilding or replacing the app never touches the town.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
BUILD="$ROOT/mcpelauncher/build"
OUT="$ROOT/dist"
APP="$OUT/The Thumbsons.app"
DEST_DIR="${THUMBSONS_INSTALL_DIR:-$HOME/Applications}"
DEST="$DEST_DIR/The Thumbsons.app"
BUNDLE_ID="local.thumbsons.app"
OLDER="$DEST_DIR/Springfield.app"            # the app under its older name
OLDER_BUNDLE_ID="local.springfield.app"
NODE="${THUMBSONS_NODE:-$HOME/.local/node/bin/node}"
. "$ROOT/deps/versions.env"   # APP_VERSION and APP_BUILD
MIN_MACOS="13.0"              # the oldest macOS the app runs on; the build targets it (deps/versions.env)
# Only a release looks for new versions (host/src/updater.h): THUMBSONS_RELEASE=1 gives the app the release page's
# address and the public half of the key updates are signed with. A copy you build yourself has neither: it never asks,
# and an update never replaces it.
RELEASE="${THUMBSONS_RELEASE:-0}"
RELEASES="https://github.com/the-thumbsons/the-thumbsons/releases"
UPDATE_KEYS=""
if [ "$RELEASE" = 1 ]; then
    UPDATE_KEYS="    <key>ThumbsonsUpdateFeed</key><string>$RELEASES/latest/download/update.json</string>
    <key>ThumbsonsUpdateKey</key><string>$(tr -d '\n' < "$HERE/update-key.txt")</string>
    <key>ThumbsonsReleasePage</key><string>$RELEASES/latest</string>
"
fi
IDENTITY="${SIGN_IDENTITY:--}"  # a "Developer ID Application" identity, or - for ad hoc

step() { printf '\n== %s\n' "$*"; }

step "Building the host"
ninja -C "$BUILD" thumbsons-host

step "Assembling $APP"
rm -rf "$APP" "$OUT/Springfield.app" "$OUT/Springfield.iconset"  # (the last two: builds from before the new name)
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Frameworks" "$APP/Contents/Helpers" "$APP/Contents/Resources"
cp "$BUILD/thumbsons-host/thumbsons-host" "$APP/Contents/MacOS/Thumbsons"
cp "$ROOT/third_party/angle/libEGL.dylib" "$ROOT/third_party/angle/libGLESv2.dylib" "$APP/Contents/Frameworks/"
cp "$(readlink -f "$NODE")" "$APP/Contents/Helpers/node"
# The Android-side support libraries the engine links against (mcpelauncher-mac-bin, prebuilt: see CREDITS.md). The
# game needs these three; the folder's libsqliteX.so is for Minecraft only.
ANDROID_LIBS="$ROOT/mcpelauncher/mcpelauncher-mac-bin/lib/arm64-v8a"
mkdir -p "$APP/Contents/Resources/android"
cp "$ANDROID_LIBS/libc.so" "$ANDROID_LIBS/liblog.so" "$ANDROID_LIBS/libjnivmsupport.so" "$APP/Contents/Resources/android/"

EXE="$APP/Contents/MacOS/Thumbsons"
FW="$APP/Contents/Frameworks"
# Its debug symbols only point at this Mac's build folder (object files and sources): the app doesn't need them.
strip -S "$EXE"

step "Bundling the save server"
# From tools/get_deps.sh: the pinned commit with deps/patches/gameserver-reborn.patch and the npm packages in
# deps/gameserver-reborn.package-lock.json. The app runs it from here, read-only: its config, its log, the town and
# the content are all in the data folder.
SERVER_SRC="$ROOT/third_party/gameserver-reborn"
SERVER="$APP/Contents/Resources/server"
if [ ! -f "$SERVER_SRC/src/thumbsons-content.js" ] ||
   ! cmp -s "$ROOT/deps/gameserver-reborn.package-lock.json" "$SERVER_SRC/node_modules/.thumbsons-lock"; then
    echo "error: the save server isn't ready: run tools/get_deps.sh" >&2
    exit 1
fi
# Left out: what only its web dashboards use and isn't ours to pass on (the user dashboard's picture; the app never
# opens the dashboards), and the server's own data, logs and lock files.
rsync -a --exclude .git --exclude .gitignore --exclude latest.log --exclude /dlc --exclude /data --exclude .env \
    --exclude '*.orig' --exclude '*.rej' --exclude node_modules/.thumbsons-lock \
    --exclude /src/routes/dashboardRoutes/assets/userdash.jpg "$SERVER_SRC/" "$SERVER/"
echo "server: $(du -sh "$SERVER" | cut -f1)"
# The app's own node runs the app's own server against a stand-in content server: nothing leaves this Mac.
THUMBSONS_SERVER_DIR="$SERVER" "$APP/Contents/Helpers/node" --test "$ROOT/host/tests/server_content.test.mjs" \
    "$ROOT/host/tests/server_events.test.mjs" "$ROOT/host/tests/town_formats.test.mjs" "$ROOT/host/tests/clear_junk.test.mjs" \
    "$ROOT/host/tests/save_town.test.mjs" \
    > "$OUT/server-test.log" 2>&1 || { tail -30 "$OUT/server-test.log" >&2; echo "error: the bundled server failed its tests" >&2; exit 1; }
echo "server tests: $(grep -E '^# pass' "$OUT/server-test.log" | cut -c3-)"

step "Icon"
ICONSET="$OUT/Thumbsons.iconset"
rm -rf "$ICONSET"
mkdir -p "$ICONSET"
swift "$HERE/make_icon.swift" "$OUT/icon-1024.png"
for s in 16 32 128 256 512; do
    sips -z $s $s "$OUT/icon-1024.png" --out "$ICONSET/icon_${s}x${s}.png" >/dev/null
    d=$((s * 2))
    sips -z $d $d "$OUT/icon-1024.png" --out "$ICONSET/icon_${s}x${s}@2x.png" >/dev/null
done
iconutil -c icns -o "$APP/Contents/Resources/Thumbsons.icns" "$ICONSET"

step "Credits and license notices"
# Every license text, gathered from the files on this Mac; fails if anything the app links or carries has none.
THUMBSONS_SERVER_DIR="$SERVER" bash "$ROOT/tools/gather_notices.sh" "$OUT/notices" "$APP"
cp -R "$OUT/notices" "$APP/Contents/Resources/Notices"
# The standard About window (app menu > About The Thumbsons) shows Credits.html under the copyright line.
cp "$HERE/Credits.html" "$APP/Contents/Resources/Credits.html"

step "Info.plist"
cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key><string>en</string>
    <key>CFBundleDisplayName</key><string>The Thumbsons</string>
    <key>CFBundleExecutable</key><string>Thumbsons</string>
    <key>CFBundleIconFile</key><string>Thumbsons</string>
    <key>CFBundleIdentifier</key><string>${BUNDLE_ID}</string>
    <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
    <key>CFBundleName</key><string>The Thumbsons</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleShortVersionString</key><string>${APP_VERSION}</string>
    <key>CFBundleVersion</key><string>${APP_BUILD}</string>
    <key>LSApplicationCategoryType</key><string>public.app-category.simulation-games</string>
    <key>LSMinimumSystemVersion</key><string>13.0</string>
    <key>LSSupportsGameMode</key><true/>
    <key>NSHighResolutionCapable</key><true/>
    <key>NSHumanReadableCopyright</key><string>The Thumbsons contributors. GPL-3.0. Not affiliated with EA, Fox or Disney.</string>
    <key>NSPrincipalClass</key><string>NSApplication</string>
${UPDATE_KEYS}</dict>
</plist>
PLIST
plutil -lint "$APP/Contents/Info.plist"
echo "looks for new versions: $([ "$RELEASE" = 1 ] && echo yes || echo "no (THUMBSONS_RELEASE=1 makes a release)")"

step "Checking what the app needs"
# Every program and library in the app must run on macOS $MIN_MACOS and load only what's in the app or in macOS
# itself. The app carries no OpenSSL: curl is built for plain http (deps/versions.env).
version_le() {  # is the dotted version $1 at most $2?
    local IFS=. i
    local -a a=($1) b=($2)
    for i in 0 1 2; do
        (( ${a[i]:-0} < ${b[i]:-0} )) && return 0
        (( ${a[i]:-0} > ${b[i]:-0} )) && return 1
    done
    return 0
}
bad=0
while IFS= read -r -d '' f; do
    file -b "$f" | grep -q "^Mach-O" || continue
    minos="$(vtool -show-build "$f" 2>/dev/null |
             awk '/minos/ {print $2; exit} /LC_VERSION_MIN_MACOSX/ {old=1} old && /version/ {print $2; exit}')"
    if [ -z "$minos" ] || ! version_le "$minos" "$MIN_MACOS"; then
        echo "error: ${f#"$APP/"} needs macOS ${minos:-(unknown)}" >&2
        bad=1
    fi
    own="$(otool -D "$f" | tail -n +2)"  # a library's own install name isn't something it loads
    outside="$(otool -L "$f" | tail -n +2 | awk '{print $1}' | grep -v -x -F "${own:-//}" |
               grep -v -E '^(/System/|/usr/lib/|@rpath/|@executable_path/|@loader_path/)' || true)"
    if [ -n "$outside" ]; then
        echo "error: ${f#"$APP/"} links $(echo $outside)" >&2
        bad=1
    fi
done < <(find "$APP" -type f -print0)
if otool -L "$EXE" | grep -q -E "libssl|libcrypto"; then
    echo "error: the host still links OpenSSL" >&2
    bad=1
fi
[ "$bad" = 0 ] || exit 1
echo "every binary runs on macOS $MIN_MACOS and loads only the app and macOS"

step "Checking that the app names no folder of this Mac"
# The app is built here and runs on other Macs: nothing in it may point back at this one.
named="$(grep -r -l -F -e "$ROOT" -e "$HOME/" "$APP" || true)"
if [ -n "$named" ]; then
    echo "error: these files name $ROOT or $HOME:" >&2
    echo "$named" | sed "s#^$APP/#  #" >&2
    exit 1
fi
echo "none"

step "Signing"
# With SIGN_IDENTITY (a "Developer ID Application" identity), the app is signed for other Macs: with the hardened
# runtime, the entitlements it needs (entitlements.plist) and a secure timestamp, ready for make_dmg.sh to notarize.
# Without one it's signed ad hoc: it runs on this Mac, and other Macs ask their owner to allow it once.
# THUMBSONS_HARDENED=1 adds the hardened runtime to an ad hoc build, to try it on this Mac.
# node keeps its own Node.js signature (it runs as its own process); everything else is signed here.
SIGN=(codesign --force --sign "$IDENTITY")
if [ "$IDENTITY" != "-" ]; then
    SIGN+=(--options runtime --timestamp)
elif [ "${THUMBSONS_HARDENED:-0}" = 1 ]; then
    SIGN+=(--options runtime --timestamp=none)
fi
"${SIGN[@]}" "$FW/libEGL.dylib" "$FW/libGLESv2.dylib"
find "$SERVER" -name '*.node' -type f -print0 | xargs -0 "${SIGN[@]}"
"${SIGN[@]}" --entitlements "$HERE/entitlements.plist" "$APP"
codesign --verify --deep --strict "$APP"
echo "signature ok: $([ "$IDENTITY" = "-" ] && echo "ad hoc" || echo "$IDENTITY")$([ "${#SIGN[@]}" -gt 4 ] && echo ", hardened runtime")"

step "Installing to $DEST"
mkdir -p "$DEST_DIR"
if [ -e "$DEST" ]; then
    existing="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$DEST/Contents/Info.plist" 2>/dev/null || true)"
    if [ "$existing" != "$BUNDLE_ID" ]; then
        echo "error: $DEST exists and is not The Thumbsons; leaving it alone" >&2
        exit 1
    fi
    rm -rf "$DEST"
fi
ditto "$APP" "$DEST"
/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f "$DEST" || true
echo "installed: $DEST"
# Our app under its older name goes to the Trash (anything else by that name is left alone). Its data folder moves to
# the new name the first time the new app starts.
if [ -d "$OLDER" ]; then
    existing="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$OLDER/Contents/Info.plist" 2>/dev/null || true)"
    if [ "$existing" = "$OLDER_BUNDLE_ID" ]; then
        trashed="$HOME/.Trash/Springfield $(date +%Y-%m-%d_%H-%M-%S).app"
        mv "$OLDER" "$trashed"
        echo "moved the older app to the Trash: $trashed"
    else
        echo "note: $OLDER isn't ours; leaving it alone"
    fi
fi
