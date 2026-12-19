"""Originality check: which lines of our code also appear, word for word, in the code we build on.

    python3 -I tools/analysis/overlap.py [--ours host] [--theirs mcpelauncher] [--strict]

Each source line of 40 or more characters in --ours is compared with every source line in the --theirs trees.
Comments, #include lines and blank lines are skipped, and runs of spaces count as one. Identical lines that sit
close together are grouped into blocks, and each block is matched to the upstream file that shares most of it.

A block of 3 or more identical lines must sit under (or inside) a comment that starts with "Origin:" and names
the upstream repository it follows, e.g. "Origin: follows mcpelauncher-client's src/main.cpp ...". Shorter
blocks are listed for review only: single calls into a library's API are usually written the same way by anyone.

With --strict the exit status is 1 when a 3-line block has no such note, so the check can gate a build.
"""
import argparse
import collections
import os
import re
import sys

SOURCE_EXT = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".m", ".mm", ".inl"}
SKIP_DIRS = {".git", "build", "node_modules"}
MIN_LEN = 40
GAP = 4          # identical lines at most this far apart belong to one block
NOTE_REACH = 150  # how far above a block an "Origin:" note may sit
BLOCK_NEEDS_NOTE = 3


def norm(line):
    s = re.sub(r"\s+", " ", line.strip())
    if len(s) < MIN_LEN:
        return None
    if s.startswith(("//", "/*", "*", "#include", "#import")):
        return None
    return s


def sources(root):
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(d for d in dirnames if d not in SKIP_DIRS)
        for name in sorted(filenames):
            if os.path.splitext(name)[1] in SOURCE_EXT:
                yield os.path.join(dirpath, name)


def read_lines(path):
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            return f.read().splitlines()
    except OSError:
        return []


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ours", default="host")
    ap.add_argument("--theirs", action="append")
    ap.add_argument("--strict", action="store_true")
    args = ap.parse_args()
    theirs = args.theirs or ["mcpelauncher"]

    index = collections.defaultdict(set)  # normalized line -> upstream files
    upstream_files = 0
    for root in theirs:
        for path in sources(root):
            upstream_files += 1
            rel = os.path.relpath(path, root)
            for line in read_lines(path):
                s = norm(line)
                if s:
                    index[s].add(rel)

    total_ours = 0
    blocks = []
    for path in sources(args.ours):
        lines = read_lines(path)
        hits = []
        for i, line in enumerate(lines):
            s = norm(line)
            if not s:
                continue
            total_ours += 1
            if s in index:
                hits.append(i)
        group = []
        for i in hits:
            if group and i - group[-1] > GAP:
                blocks.append((path, lines, group))
                group = []
            group.append(i)
        if group:
            blocks.append((path, lines, group))

    unnoted = 0
    identical = 0
    print(f"Compared {total_ours} lines of {args.ours}/ with {upstream_files} upstream files in {', '.join(theirs)}.\n")
    for path, lines, group in blocks:
        identical += len(group)
        file_votes = collections.Counter()
        repo_votes = collections.Counter()
        for i in group:
            files = index[norm(lines[i])]
            file_votes.update(files)
            repo_votes.update({f.split(os.sep)[0] for f in files})
        upstream, _ = file_votes.most_common(1)[0]
        best = repo_votes.most_common(1)[0][1]
        repos = {r for r, n in repo_votes.items() if n == best}  # every repository that holds the most of the block

        # An "Origin:" comment (with the two lines after it) above or inside the block, naming one of those repos.
        lo = max(0, group[0] - NOTE_REACH)
        noted = False
        for j in range(lo, group[-1] + 1):
            if "Origin:" in lines[j]:
                note = " ".join(lines[j:j + 3]).lower()
                if any(r.lower() in note for r in repos):
                    noted = True
                    break
        # A run of calls to one and the same function (SDL_GL_SetAttribute(...) x 3) is how that API is used.
        callees = set()
        for i in group:
            m = re.match(r"[\w:.>-]+\(", norm(lines[i]))
            callees.add(m.group(0) if m else None)
        api_run = len(callees) == 1 and None not in callees
        need = len(group) >= BLOCK_NEEDS_NOTE and not api_run
        mark = "noted" if noted else ("NEEDS AN ORIGIN NOTE" if need else ("API calls" if api_run else "review"))
        if need and not noted:
            unnoted += 1
        print(f"{path}:{group[0] + 1}-{group[-1] + 1}  {len(group)} line(s)  ~ {upstream}  [{mark}]")
        for i in group:
            print(f"    {i + 1:5}  {lines[i].strip()[:120]}")
    print(f"\n{identical} identical lines in {len(blocks)} blocks; "
          f"{unnoted} block(s) of {BLOCK_NEEDS_NOTE}+ lines without an origin note.")
    return 1 if (args.strict and unnoted) else 0


if __name__ == "__main__":
    sys.exit(main())
