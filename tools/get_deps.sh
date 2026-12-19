#!/bin/sh
# Fetches the Android loader The Thumbsons builds on (mcpelauncher) into ./mcpelauncher, at the exact commits it was
# built and tested with, and applies our changes from deps/patches/. Safe to run again: it skips what's
# already done, including an existing checkout.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/deps/versions.env"
DEST="$ROOT/mcpelauncher"
PATCHES="$ROOT/deps/patches"

if [ ! -e "$DEST/.git" ]; then
    git init -q "$DEST"
    git -C "$DEST" remote add origin "$MCPELAUNCHER_URL"
fi
if [ "$(git -C "$DEST" rev-parse -q --verify HEAD || true)" != "$MCPELAUNCHER_COMMIT" ]; then
    echo "Fetching mcpelauncher at $MCPELAUNCHER_COMMIT"
    git -C "$DEST" fetch -q --depth 1 origin "$MCPELAUNCHER_COMMIT"
    git -C "$DEST" checkout -q --detach "$MCPELAUNCHER_COMMIT"
fi
echo "Fetching its submodules at the commits it records (about 30 repositories)"
git -C "$DEST" submodule update -q --init --recursive --depth 1

# apply DIR PATCH: applies a patch once. A patch that applies in reverse is already in.
apply() {
    if git -C "$1" apply --reverse --check "$2" 2>/dev/null; then
        echo "  already applied: ${2##*/}"
    else
        git -C "$1" apply "$2"
        echo "  applied: ${2##*/}"
    fi
}
echo "Applying our changes"
apply "$DEST" "$PATCHES/mcpelauncher-manifest.patch"
apply "$DEST/libc-shim" "$PATCHES/libc-shim.patch"
apply "$DEST/libjnivm" "$PATCHES/libjnivm.patch"

# The save server the app carries: GameServer-Reborn at the pinned commit with our changes, and the npm
# packages it was tested with (deps/gameserver-reborn.package-lock.json, installed with node from THUMBSONS_NODE).
SERVER="$ROOT/third_party/gameserver-reborn"
NODE="${THUMBSONS_NODE:-$HOME/.local/node/bin/node}"
PATH="$(dirname "$NODE"):$PATH"
export PATH
if [ ! -e "$SERVER/.git" ]; then
    git init -q "$SERVER"
    git -C "$SERVER" remote add origin "$GAMESERVER_URL"
fi
if [ "$(git -C "$SERVER" rev-parse -q --verify HEAD || true)" != "$GAMESERVER_COMMIT" ]; then
    echo "Fetching GameServer-Reborn at $GAMESERVER_COMMIT"
    git -C "$SERVER" fetch -q --depth 1 origin "$GAMESERVER_COMMIT"
    git -C "$SERVER" checkout -q --detach "$GAMESERVER_COMMIT"
fi
apply "$SERVER" "$PATCHES/gameserver-reborn.patch"
LOCK="$ROOT/deps/gameserver-reborn.package-lock.json"
if cmp -s "$LOCK" "$SERVER/node_modules/.thumbsons-lock"; then
    echo "  the server's npm packages are installed"
else
    echo "Installing the server's npm packages"
    cp "$LOCK" "$SERVER/package-lock.json"
    (cd "$SERVER" && npm ci --omit=dev --no-fund --no-audit --loglevel=error)
    cp "$LOCK" "$SERVER/node_modules/.thumbsons-lock"
fi

cat <<EOF
Done. To build the host:
  cmake -S mcpelauncher -B mcpelauncher/build $MCPELAUNCHER_CMAKE_ARGS
  ninja -C mcpelauncher/build thumbsons-host
EOF
