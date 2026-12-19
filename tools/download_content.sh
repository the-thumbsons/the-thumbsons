#!/bin/sh
# Downloads every English content package that every one of the game's content indexes lists, in every size,
# into the folder the built-in server serves them from: about 20 GB, for keeping a full copy. Not needed to play.
# The game follows only the newest index, and of that it uses one picture size and one sound format: about 3.3 GB,
# which the built-in server fetches the first time the game asks for each package (with content downloads on).
# Uses TappedOutReborn's DLC-Downloader at the pinned commit, set to English only by
# deps/patches/dlc-downloader.patch. This takes hours.
#
#   THUMBSONS_DATA   the data folder (default: ~/Library/Application Support/The Thumbsons, or Springfield, its
#                      older name, until the app has moved it)
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/deps/versions.env"
DATA="${THUMBSONS_DATA:-$HOME/Library/Application Support/The Thumbsons}"
if [ -z "${THUMBSONS_DATA:-}" ] && [ ! -d "$DATA" ] && [ -d "$HOME/Library/Application Support/Springfield" ]; then
    DATA="$HOME/Library/Application Support/Springfield"
fi
TOOL="$DATA/backend/dlc-downloader"
# The content folder, as the app picks it (HostPaths::contentDir): where older setups kept it, or backend/dlc.
CONTENT="$DATA/backend/dlc"
[ -d "$DATA/backend/server/dlc" ] && CONTENT="$DATA/backend/server/dlc"
mkdir -p "$DATA/backend"
[ -d "$TOOL/.git" ] || git clone -q "$DLC_DOWNLOADER_URL" "$TOOL"
if [ "$(git -C "$TOOL" rev-parse HEAD)" != "$DLC_DOWNLOADER_COMMIT" ]; then
    git -C "$TOOL" checkout -q --detach "$DLC_DOWNLOADER_COMMIT" 2>/dev/null || {
        git -C "$TOOL" fetch -q origin "$DLC_DOWNLOADER_COMMIT"
        git -C "$TOOL" checkout -q --detach "$DLC_DOWNLOADER_COMMIT"
    }
fi
PATCH="$ROOT/deps/patches/dlc-downloader.patch"
git -C "$TOOL" apply --reverse --check "$PATCH" 2>/dev/null || git -C "$TOOL" apply "$PATCH"
[ -x "$TOOL/venv/bin/python3" ] || python3 -m venv "$TOOL/venv"
"$TOOL/venv/bin/pip" -q install requests colorama

# The downloader writes to ./dlc, so it runs from the content folder's parent.
mkdir -p "$DATA/logs" "$CONTENT"
echo "Downloading into $CONTENT. Progress: $DATA/logs/dlc-download.log"
cd "$(dirname "$CONTENT")"
"$TOOL/venv/bin/python3" -u "$TOOL/downloadDlcs.py" > "$DATA/logs/dlc-download.log" 2>&1
echo "Done: $(du -sh "$CONTENT" | cut -f1)"
