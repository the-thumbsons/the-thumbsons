#!/bin/zsh
# rss_watch.sh OUT: every 30 s, the game host's memory (RSS, MB) and CPU, until it exits.
out=$1; : > "$out"
for i in {1..20}; do pid=$(pgrep -x thumbsons-host | head -1); [[ -n $pid ]] && break; sleep 3; done
[[ -z $pid ]] && { print "no host" >> "$out"; exit 1; }
while kill -0 $pid 2>/dev/null; do
  ps -o rss=,%cpu= -p $pid | awk -v t="$(date +%H:%M:%S)" '{printf "%s %7.1f MB %5.1f%%\n", t, $1/1024, $2}' >> "$out"
  sleep 30
done
print "exited $(date +%H:%M:%S)" >> "$out"
