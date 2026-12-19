#!/bin/bash
# Collects the license texts of everything The Thumbsons is built from or carries, from files already on this Mac
# (nothing is downloaded), then checks that nothing the app links or carries is left without one.
#
#   tools/gather_notices.sh [OUT] [APP]
#
# OUT defaults to dist/notices. With APP (the built app), the libraries and helpers inside it are
# checked too. host/package/make_app.sh runs this and copies OUT into Contents/Resources/Notices.
#
# Optional: THUMBSONS_SERVER_DIR=<save server folder> adds GameServer-Reborn and its npm packages (for when the
# app carries the server); THUMBSONS_CHROMIUM_LICENSES=<LICENSES.chromium.html of the Electron build that
# provided ANGLE>, when it isn't Visual Studio Code's.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$ROOT/dist/notices}"
APP="${2:-}"
M="$ROOT/mcpelauncher"
B="$M/build"
NODE_BIN="${THUMBSONS_NODE:-$HOME/.local/node/bin/node}"
NODE_DIR="$(cd "$(dirname "$(readlink -f "$NODE_BIN")")/.." && pwd)"
CHROMIUM_LICENSES="${THUMBSONS_CHROMIUM_LICENSES:-/Applications/Visual Studio Code.app/Contents/Resources/LICENSES.chromium.html}"
SERVER_DIR="${THUMBSONS_SERVER_DIR:-}"

problems=0
problem() { echo "notices: $*" >&2; problems=$((problems + 1)); }

rm -rf "$OUT"
mkdir -p "$OUT"
put() {  # put COMPONENT SOURCE [NAME]
    local comp="$1" src="$2" name="${3:-$(basename "$2")}"
    if [ ! -f "$src" ]; then
        problem "missing $src"
        return 0
    fi
    mkdir -p "$OUT/$comp"
    cp "$src" "$OUT/$comp/$name"
}

# --- The Thumbsons itself
put thumbsons "$ROOT/LICENSE"
cp "$ROOT/CREDITS.md" "$OUT/CREDITS.md"

# --- mcpelauncher and the parts of it that are built in
put mcpelauncher "$M/LICENSE"
put mcpelauncher-linker "$M/mcpelauncher-linker/LICENSE"
# Android code compiled into the linker (bionic's linker and parts of libc and libdl; libbase, liblog,
# libcutils and libziparchive from system/core), under the notices Android ships with it.
for n in bionic/linker/NOTICE bionic/libc/NOTICE bionic/libdl/NOTICE core/NOTICE core/liblog/NOTICE core/libcutils/NOTICE; do
    put mcpelauncher-linker "$M/mcpelauncher-linker/$n" "android-$(echo "$n" | tr / -)"
done
put libjnivm "$M/libjnivm/LICENSE"
put epoll-shim "$M/epoll-shim/LICENSE"
put epoll-shim "$M/epoll-shim/NOTICE"
put logger "$M/logger/LICENSE"
put file-util "$M/file-util/LICENSE"
# The Android-side support libraries the app carries, prebuilt. The repository has no license file; its README names
# their sources. libc.so is LLVM's libc: its license comes from Chromium's notices, below.
put mcpelauncher-mac-bin "$M/mcpelauncher-mac-bin/lib/arm64-v8a/README.md" SOURCES.md
cat > "$OUT/no-license-file.txt" <<'EOF'
These parts of mcpelauncher (https://github.com/minecraft-linux) are built into The Thumbsons, carried by it, or
followed by its code, but have no license file in their own repositories at the commits pinned in
deps/versions.env. The Thumbsons distributes them under GPL-3.0, the license of mcpelauncher's main repository
(mcpelauncher-manifest: see mcpelauncher/LICENSE here) and of the builds the mcpelauncher project publishes itself.

  libc-shim                maps the game's Android C library calls onto macOS
  mcpelauncher-core        loader helpers
  mcpelauncher-common      shared helpers
  android-support-headers  Android headers used while building
  mcpelauncher-client      The Thumbsons' engine-loading steps and one Java stand-in follow its code
                           (marked "Origin:" in the source)
  mcpelauncher-mac-bin     the Android-side libc.so, liblog.so and libjnivmsupport.so the app carries, prebuilt.
                           Its README (mcpelauncher-mac-bin/SOURCES.md here) names their sources: libc.so is
                           LLVM's libc (license: mcpelauncher-mac-bin/llvm-libc-LICENSE.txt); the other two come
                           from ChristopherHX's mcpelauncher-updates

If you're one of their authors and see this differently, please open an issue, and these parts will be replaced.
EOF

# --- Other libraries
put sdl3 "$M/sdl3/LICENSE.txt"
put curl "$B/curl_ext-prefix/src/curl_ext/COPYING"
# nlohmann/json's download has no separate license file; its header opens with the MIT license text.
JSON_HPP="$B/_deps/nlohmann_json_ext-src/single_include/nlohmann/json.hpp"
if grep -q "Permission is hereby" "$JSON_HPP" 2>/dev/null; then
    mkdir -p "$OUT/nlohmann-json"
    awk 'NR == 1 && /^\/\*/ {next} /\*\// {exit} {print}' "$JSON_HPP" > "$OUT/nlohmann-json/LICENSE.txt"
else
    problem "no license text found at the top of $JSON_HPP"
fi
put node "$NODE_DIR/LICENSE"
mkdir -p "$OUT/angle"
if [ -f "$CHROMIUM_LICENSES" ]; then
    python3 -I "$ROOT/tools/notices_from_chromium.py" "$CHROMIUM_LICENSES" "$OUT/angle/LICENSES.txt" \
        "Almost Native Graphics Layer Engine" "Abseil" "Vulkan API headers" "Volk Meta loader for Vulkan API" \
        || problem "could not take ANGLE's licenses from $CHROMIUM_LICENSES"
    mkdir -p "$OUT/mcpelauncher-mac-bin"
    python3 -I "$ROOT/tools/notices_from_chromium.py" "$CHROMIUM_LICENSES" \
        "$OUT/mcpelauncher-mac-bin/llvm-libc-LICENSE.txt" "llvm-libc" \
        || problem "could not take llvm-libc's license from $CHROMIUM_LICENSES"
else
    problem "no LICENSES.chromium.html for ANGLE (set THUMBSONS_CHROMIUM_LICENSES)"
fi

# --- The save server, when the app carries it
if [ -n "$SERVER_DIR" ]; then
    put gameserver-reborn "$SERVER_DIR/LICENSE"
    "$NODE_BIN" "$ROOT/tools/npm_notices.cjs" "$SERVER_DIR/node_modules" "$OUT/gameserver-reborn/npm-packages.txt" \
        >/dev/null || problem "could not list the server's npm packages"
fi

# --- Index
{
    echo "License texts for The Thumbsons and everything it is built from or carries."
    echo "CREDITS.md says what each part does for The Thumbsons. One folder per part:"
    echo
    (cd "$OUT" && find . -mindepth 2 -type f | sed 's#^\./#  #' | sort)
    echo
    echo "no-license-file.txt lists the parts that have no license file of their own."
} > "$OUT/README.txt"

# --- Check: everything linked into the host or carried by the app has a notice and a line in CREDITS.md
component_for() {
    case "$1" in
        liblinker.a) echo mcpelauncher-linker ;;
        libjnivm.a | libbaron.a | libfake-jni.a) echo libjnivm ;;
        libepoll-shim.a) echo epoll-shim ;;
        libcurl.a) echo curl ;;
        libfile-util.a) echo file-util ;;
        liblogger.a) echo logger ;;
        libSDL3.a) echo sdl3 ;;
        liblibc-shim.a) echo "no-license-file:libc-shim" ;;
        libmcpelauncher-core.a) echo "no-license-file:mcpelauncher-core" ;;
        libmcpelauncher-common.a) echo "no-license-file:mcpelauncher-common" ;;
        libEGL.dylib | libGLESv2.dylib) echo angle ;;
        libc.so | liblog.so | libjnivmsupport.so) echo mcpelauncher-mac-bin ;;
        node) echo node ;;
        *) echo "" ;;
    esac
}
check() {  # check WHAT-IT-IS NAME
    local c
    c="$(component_for "$2")"
    if [ -z "$c" ]; then
        problem "$1 $2 has no notice: add it to tools/gather_notices.sh and CREDITS.md"
    elif [ "${c%%:*}" = "no-license-file" ]; then
        grep -q "${c#*:}" "$OUT/no-license-file.txt" || problem "$2 is not in no-license-file.txt"
        grep -qi "${c#*:}" "$ROOT/CREDITS.md" || problem "${c#*:} is not in CREDITS.md"
    else
        [ -n "$(ls -A "$OUT/$c" 2>/dev/null)" ] || problem "$1 $2: no license text in $c/"
        grep -qi "$c" "$ROOT/CREDITS.md" || problem "$c ($2) is not in CREDITS.md"
    fi
}
checked=0
if [ -f "$B/build.ninja" ]; then
    libs="$(awk '/^build thumbsons-host\/thumbsons-host:/{f=1} f&&/LINK_LIBRARIES/{print; exit}' "$B/build.ninja" |
        tr ' ' '\n' | grep -E '\.(a|dylib)$' || true)"
    while IFS= read -r l; do
        [ -n "$l" ] || continue
        check "linked library" "$(basename "$l")"
        checked=$((checked + 1))
    done <<< "$libs"
else
    problem "no build at $B: build the host first so its link line can be checked"
fi
grep -q "nlohmann" "$ROOT/CREDITS.md" || problem "nlohmann/json (compiled in) is not in CREDITS.md"
if [ -n "$APP" ] && [ -d "$APP/Contents/Resources/server" ]; then
    [ "$(cd "$SERVER_DIR" 2>/dev/null && pwd -P)" = "$(cd "$APP/Contents/Resources/server" && pwd -P)" ] ||
        problem "the app carries the save server, but THUMBSONS_SERVER_DIR doesn't name it, so its notices would be missing"
    checked=$((checked + 1))
fi
if [ -n "$APP" ]; then
    for f in "$APP"/Contents/Frameworks/* "$APP"/Contents/Helpers/* "$APP"/Contents/Resources/android/*; do
        [ -e "$f" ] || continue
        check "app file" "$(basename "$f")"
        checked=$((checked + 1))
    done
fi
for v in MCPELAUNCHER_URL GAMESERVER_URL DLC_DOWNLOADER_URL; do
    url="$(grep -E "^$v=" "$ROOT/deps/versions.env" | cut -d= -f2- | sed -E 's#\.git$##')"
    grep -q "$url" "$ROOT/CREDITS.md" || problem "CREDITS.md does not link $url ($v)"
done

if [ "$problems" -gt 0 ]; then
    echo "notices: $problems problem(s); see above" >&2
    exit 1
fi
echo "notices: $(find "$OUT" -type f | wc -l | tr -d ' ') files in $OUT; $checked linked or carried parts checked, all covered"
