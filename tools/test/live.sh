#!/bin/zsh
# live.sh NAME [STEP...]: drives a running game one step at a time. Appends the steps and "dump NAME" to the live
# script, waits for that frame, and writes NAME.png (500 px wide) for viewing. Start the host with
#   thumbsons-host --probe --script LIVE --script-follow --frames-dir FRAMES [--play-videos]
#
#   LIVE    the live script file (default: ./live.script)
#   FRAMES  the host's --frames-dir (default: ./frames)
#   OUT     where NAME.png goes (default: .)
F="${FRAMES:-$PWD/frames}"
L="${LIVE:-$PWD/live.script}"
O="${OUT:-$PWD}"
name=$1; shift
start=$(date +%s)
for step in "$@"; do print -r -- "$step" >> "$L"; done
print -r -- "dump $name" >> "$L"
for i in {1..300}; do
  if [[ -f "$F/$name.bmp" ]] && (( $(stat -f %m "$F/$name.bmp") >= start )); then
    sleep 0.5; sips -s format png -Z 500 "$F/$name.bmp" --out "$O/$name.png" >/dev/null && print "frame $name ready"; exit 0
  fi
  sleep 0.5
done
print "timed out waiting for $name"; exit 1
