#!/bin/bash
# Originality check: lists the lines of our host code that also appear, word for word, in mcpelauncher's code
# (the pinned tree in mcpelauncher/). Blocks of 3 or more such lines must sit under an "Origin:" note that names
# the repository they follow. Run before sharing anything; --strict makes a missing note an error.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"
[ -d mcpelauncher ] || { echo "mcpelauncher/ is missing: run tools/get_deps.sh first" >&2; exit 1; }
exec python3 -I tools/analysis/overlap.py --ours host --theirs mcpelauncher "$@"
