#!/bin/bash
# Mods and events (--events, --set-event, --mods, --mod, --clear-junk, --skip-ahead, --undo-mod, --test-mods-window), on copies of a
# data folder.
#
#   host/tests/mods.sh [HOST_BINARY] [--play]
#
# THUMBSONS_TEST_DATA names a data folder that has a town (default: this Mac's own). It's only read: each case works on
# an APFS clone of it in a throwaway folder, deleted at the end, and the real one is checked to be unchanged.
# --play also plays (a development build only, about 5 minutes; the app must not be running): into the town, Mods…
# from the app menu, Halloween 2023 and 4,242 donuts gathered, Apply and Restart; then the copy that opens again plays
# into the town and the test checks that the game made Halloween 2023's event, kept the donuts, and left the junk gone.
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HOST="$ROOT/mcpelauncher/build/thumbsons-host/thumbsons-host"
PLAY=0
for a in "$@"; do
    if [ "$a" = --play ]; then PLAY=1; else HOST="$a"; fi
done
SRC="${THUMBSONS_TEST_DATA:-$HOME/Library/Application Support/The Thumbsons}"
SERVER="${THUMBSONS_SERVER_DIR:-$ROOT/third_party/gameserver-reborn}"
NODE="${THUMBSONS_NODE:-$(command -v node || echo "$HOME/Applications/The Thumbsons.app/Contents/Helpers/node")}"
# No spaces: THUMBSONS_TEST_REOPEN's options are split on them.
WORK="$(mktemp -d /tmp/thumbsons-mods-test.XXXXXX)"
trap 'rm -rf "$WORK"' EXIT

if nc -z 127.0.0.1 4242 2>/dev/null; then
    echo "error: something answers on 127.0.0.1:4242 (The Thumbsons running?): quit it first" >&2
    exit 1
fi
ID="$(cd "$SRC/saves" && for d in */; do d="${d%/}"; [ -f "$d/$d.land" ] && echo "$d"; done | head -1)"
if [ -z "$ID" ]; then
    echo "error: $SRC has no town" >&2
    exit 1
fi

pass=0 fail=0
ok() { pass=$((pass + 1)); echo "ok    $1"; }
bad() { fail=$((fail + 1)); echo "FAIL  $1"; [ -n "${2:-}" ] && echo "$2" | sed 's/^/        /'; }
# A fresh clone of the data folder, for each case (it runs in $(...), so the name can't come from a counter).
clone() { local d; d="$(mktemp -u "$WORK/data-XXXXXX")"; cp -c -R "$SRC" "$d" || exit 1; echo "$d"; }
# Every copy of the town: the server's and the game's own.
fingerprint() { (cd "$1" && find saves/$ID data/files/save -maxdepth 1 -type f -name "$ID*" -exec shasum {} + 2>/dev/null | sort | shasum | cut -c1-16); }
real_before="$(fingerprint "$SRC")"
run() { "$HOST" --data-dir "$D" "$@" 2>&1 | grep -vE '\[(Backend|Saves)\]'; return "${PIPESTATUS[0]}"; }
# expect NAME PATTERN COMMAND...: exits 0 and prints PATTERN.
expect() {
    local name="$1" want="$2" out; shift 2
    out="$(run "$@")"
    if [ $? = 0 ] && grep -qE "$want" <<< "$out"; then ok "$name"; else bad "$name" "$out"; fi
}
# refuses NAME PATTERN COMMAND...: exits 1 (or 2, for input refused before anything runs) and prints PATTERN.
refuses() {
    local name="$1" want="$2" out; shift 2
    out="$(run "$@")"
    if [ $? != 0 ] && grep -qE "$want" <<< "$out"; then ok "$name"; else bad "$name" "$out"; fi
}
# exits NAME CODE PATTERN COMMAND...: exits CODE and prints PATTERN.
exits() {
    local name="$1" code="$2" want="$3" out; shift 3
    out="$(run "$@")"
    local got=$?
    if [ $got = "$code" ] && grep -qE "$want" <<< "$out"; then ok "$name"; else bad "$name (exit $got)" "$out"; fi
}
# The town's values as the server reads them: "level L xp X money M donuts D currency {TYPE:N}" for player $2.
values() {
    (cd "$SERVER" && "$NODE" --input-type=module -e '
import { read } from "./src/thumbsons-mods.js";
const [d, id] = process.argv.slice(1);
const p = (await read({ dataDirectory: d + "/saves" })).players.find((x) => x.id === id);
console.log(p ? `level ${p.level} xp ${p.xp} money ${p.money} donuts ${p.donuts} currency ${JSON.stringify(p.currency)}` : "none");' "$1" "${2:-$ID}")
}

D="$(clone)"
start="$(run --mods | grep '^Player')"
expect "--events says what the next start plays" "^Events: automatic.*" --events
expect "--mods reads the town" "^Player $ID: level [0-9]+" --mods
expect "--mod sets donuts, money and level" "Set donuts 7,000, money 250,000 and level 20" \
    --mod donuts=7000 --mod money=250000 --mod level=20
expect "  ...and --mods reads them back" "level 20, XP 0, money 250000, donuts 7000" --mods
expect "--undo-mod puts them back" "^Undid" --undo-mod
if [ "$(run --mods | grep '^Player')" = "$start" ]; then ok "  ...as they were"; else bad "  ...as they were" "$(run --mods)"; fi
before="$(fingerprint "$D")"
expect "--skip-ahead moves the town's times" "^Skipped ahead 8 hours" --skip-ahead 8
[ "$(fingerprint "$D")" != "$before" ] && ok "  ...in its files" || bad "  ...in its files"
expect "--undo-mod moves them back" "^Undid skip ahead 8 hours" --undo-mod
[ "$(fingerprint "$D")" = "$before" ] && ok "  ...byte for byte, in every copy" || bad "  ...byte for byte, in every copy"
refuses "nothing left to undo" "no mod to undo" --undo-mod
refuses "a level past the last" "1 to 939" --mod level=5000
exits "a mod that isn't one" 2 "donuts=N, money=N, level=N, xp=N or currency:TYPE=N" --mod gold=5
exits "a number too big to be one (no crash)" 2 "whole number" --mod donuts=99999999999999999999
exits "a number that isn't one" 2 "whole number" --mod money=12abc
exits "skipping no time" 2 "1 to 720" --skip-ahead 0
exits "skipping a time that isn't a number" 2 "1 to 720" --skip-ahead 8h
exits "skipping more than a month" 2 "1 to 720" --skip-ahead 721

# XP; Finish everything; a batch (mods, then time) undone in one step, byte for byte.
before="$(fingerprint "$D")"
start_values="$(values "$D")"
expect "--mod xp sets XP" "Set XP 1,234" --mod xp=1234
[[ "$(values "$D")" == *"xp 1234 "* ]] && ok "  ...and the town has it" || bad "  ...and the town has it" "$(values "$D")"
expect "  ...undone" "^Undid XP 1,234" --undo-mod
expect "--finish-all moves the town a week ahead" "^Finished everything" --finish-all
expect "  ...undone" "^Undid finish everything" --undo-mod
[ "$(fingerprint "$D")" = "$before" ] && ok "  ...byte for byte, in every copy" || bad "  ...byte for byte, in every copy"
expect "mods and time together" "Set donuts 9,999 and level 12\. Skipped ahead 24 hours" \
    --mod donuts=9999 --mod level=12 --skip-ahead 24
expect "  ...one Undo for all of it" "^Undid donuts 9,999 and level 12 and skip ahead 24 hours" --undo-mod
[ "$(fingerprint "$D")" = "$before" ] && ok "  ...byte for byte, in every copy" || bad "  ...byte for byte, in every copy"
[ "$(values "$D")" = "$start_values" ] && ok "  ...every value as it was" || bad "  ...every value as it was" "$(values "$D")"
run --mod money=5 > /dev/null
expect "undo, then a mod, in one go" "^Undid money 5\. Set money 1\." --undo-mod --mod money=1
[[ "$(values "$D")" == *"money 1 "* ]] && ok "  ...the town has the new one" || bad "  ...the town has the new one" "$(values "$D")"
run --undo-mod > /dev/null
[ "$(values "$D")" = "$start_values" ] && ok "  ...and its Undo goes back to before both" || bad "  ...and its Undo goes back to before both" "$(values "$D")"
[ "$(ls "$D/saves/backups" | tail -1)" \> "$(ls "$SRC/saves/backups" 2>/dev/null | tail -1)" ] &&
    ok "mods back the town up first" || bad "mods back the town up first"

# Clear all junk: every piece goes from every copy, Undo puts it back byte for byte; not in the tutorial, which needs it.
D="$(clone)"
junk="$(run --mods | sed -nE 's/^  Junk: ([0-9]+)$/\1/p' | head -1)"
if [ "${junk:-0}" -gt 0 ]; then
    before="$(fingerprint "$D")"
    start_values="$(values "$D")"
    commas="$(sed -E -e ':a' -e 's/([0-9])([0-9]{3})($|,)/\1,\2\3/' -e 'ta' <<< "$junk")"
    expect "--clear-junk clears it all" "^Cleared all the junk: $commas pieces?\." --clear-junk
    expect "  ...and --mods says there's none" "^  Junk: 0$" --mods
    [ "$(values "$D")" = "$start_values" ] && ok "  ...with the town's values as they were" || bad "  ...with the town's values as they were" "$(values "$D")"
    expect "  ...undone" "^Undid clear all junk" --undo-mod
    [ "$(fingerprint "$D")" = "$before" ] && ok "  ...byte for byte, in every copy" || bad "  ...byte for byte, in every copy"
    expect "a mod, the junk and time together" "Set money 5\. Cleared all the junk: $commas pieces?\. Skipped ahead 3 hours" \
        --mod money=5 --clear-junk --skip-ahead 3
    expect "  ...one Undo for all of it" "^Undid money 5, clear all junk and skip ahead 3 hours" --undo-mod
    [ "$(values "$D")" = "$start_values" ] && [ "$(fingerprint "$D")" = "$before" ] && ok "  ...byte for byte, in every copy" ||
        bad "  ...byte for byte, in every copy" "$(values "$D")"
    run --clear-junk > /dev/null
    refuses "no junk left to clear" "There's no junk in the town" --clear-junk
    (cd "$SERVER" && "$NODE" --input-type=module -e '
import fs from "fs"; import { landType } from "./src/thumbsons-save.js";
const L = await landType(), f = process.argv[1], land = L.decode(fs.readFileSync(f)); land.userData.money = 4242;
fs.writeFileSync(f, L.encode(land).finish());' "$D/saves/$ID/$ID.land")
    refuses "cleared junk, once the town is played since, isn't put back" "played since.*something may stand where the junk was" --undo-mod
    D="$(clone)"
    (cd "$SERVER" && "$NODE" --input-type=module -e '
import { changeTown } from "./src/thumbsons-save.js";
await changeTown(process.argv[1] + "/saves", process.argv[1] + "/data/files/save", process.argv[2], (land) => {
  land.questData = land.questData.filter((q) => q.questID !== 6 && q.questID !== 98);
});' "$D" "$ID")
    before="$(fingerprint "$D")"
    refuses "junk the tutorial still needs" "tutorial still needs the junk" --clear-junk
    [ "$(fingerprint "$D")" = "$before" ] && ok "  ...stays" || bad "  ...stays"
else
    echo "skip  Clear all junk: this town has none (--mods: $(run --mods | head -2))"
fi

# A player with no donuts file yet: Undo takes the one the mod made away again.
D="$(clone)"
rm -f "$D/saves/$ID/$ID.currency"
expect "donuts for a player who had none" "Set donuts 500" --mod donuts=500
expect "  ...undone" "^Undid donuts 500" --undo-mod
[ ! -e "$D/saves/$ID/$ID.currency" ] && ok "  ...and there's no donuts file again" || bad "  ...and there's no donuts file again"

# Two towns: mods go to the one the game opens (never the other), or to the one named.
D="$(clone)"
OTHER=1999000000000001
mkdir -p "$D/saves/$OTHER"
(cd "$SERVER" && "$NODE" --input-type=module -e '
import fs from "fs"; import { landType } from "./src/thumbsons-save.js";
const L = await landType(), land = L.decode(fs.readFileSync(process.argv[1])); land.id = process.argv[3];
fs.writeFileSync(process.argv[2], L.encode(land).finish());' "$D/saves/$ID/$ID.land" "$D/saves/$OTHER/$OTHER.land" "$OTHER")
other="$(values "$D" "$OTHER")"
expect "two towns: the one the game opens" "Set donuts 5" --mod donuts=5
[[ "$(values "$D")" == *"donuts 5 "* ]] && [ "$(values "$D" "$OTHER")" = "$other" ] && ok "  ...and only that town changed" ||
    bad "  ...and only that town changed" "$(values "$D" "$OTHER") / $(values "$D")"
out="$(run --mods | grep '^Player' | head -1)"
[[ "$out" == "Player $ID:"* ]] && ok "  ...listed first" || bad "  ...listed first" "$out"
mine="$(values "$D")"
expect "  ...--player says whose" "Set money 777" --player "$OTHER" --mod money=777
[[ "$(values "$D" "$OTHER")" == *"money 777 "* ]] && [ "$(values "$D")" = "$mine" ] && ok "  ...and only that town changed" ||
    bad "  ...and only that town changed" "$(values "$D" "$OTHER") / $(values "$D")"
refuses "  ...a player there isn't" "no town for player 42" --player 42 --mod money=1

# Event currency: only one the town has (the game makes them when the event starts in it).
D="$(clone)"
refuses "an event currency the town doesn't have yet" "doesn't have it yet" --mod currency:275000=500
refuses "a currency no event has" "not an event's currency" --mod currency:57=5
(cd "$SERVER" && "$NODE" --input-type=module -e '
import { changeTown, proto } from "./src/thumbsons-save.js";
const E = (await proto()).lookupType("Data.SpendableElement");
await changeTown(process.argv[1] + "/saves", process.argv[1] + "/data/files/save", process.argv[2], (land) => {
  land.spendablesData.spendable.push(E.create({ type: 275000, amount: 3 }));
});' "$D" "$ID")
before="$(fingerprint "$D")"
expect "an event currency the town has" "Set an event currency" --mod currency:275000=500
[[ "$(values "$D")" == *'"275000":500'* ]] && ok "  ...set in the town" || bad "  ...set in the town" "$(values "$D")"
run --set-event xmas2023 > /dev/null
expect "  ...--mods shows it with its label" "Act 1 currency \(currency:275000\): 500" --mods
expect "  ...undone" "^Undid an event currency" --undo-mod
[ "$(fingerprint "$D")" = "$before" ] && ok "  ...byte for byte, in every copy" || bad "  ...byte for byte, in every copy"
exits "  ...more than an event takes" 1 "0 to 99999" --mod currency:275000=100000

# Another program on the save server's port: said as it is (not "The Thumbsons is running").
"$NODE" -e 'require("net").createServer((s) => s.end()).listen(4242, "127.0.0.1")' &
OTHERPID=$!
for _ in $(seq 1 25); do nc -z 127.0.0.1 4242 2>/dev/null && break; sleep 0.2; done
refuses "another program on port 4242" "Another program is using the save server's port" --mod donuts=5
kill "$OTHERPID" 2>/dev/null; wait "$OTHERPID" 2>/dev/null
# Played since: a batch that moved the town's times can't be undone then (its "before mod" backup can be restored).
D="$(clone)"
run --mod donuts=123 --skip-ahead 2 > /dev/null
(cd "$SERVER" && "$NODE" --input-type=module -e '
import fs from "fs"; import { landType } from "./src/thumbsons-save.js";
const L = await landType(), f = process.argv[1], land = L.decode(fs.readFileSync(f)); land.userData.money = 4242;
fs.writeFileSync(f, L.encode(land).finish());' "$D/saves/$ID/$ID.land")
refuses "a skip, once the town is played since, isn't undone" "played since" --undo-mod
[[ "$(run --mods)" != *"Undo would undo"* ]] && ok "  ...and isn't offered" || bad "  ...and isn't offered" "$(run --mods)"
run --mod money=9 > /dev/null
(cd "$SERVER" && "$NODE" --input-type=module -e '
import fs from "fs"; import { landType } from "./src/thumbsons-save.js";
const L = await landType(), f = process.argv[1], land = L.decode(fs.readFileSync(f)); land.userData.level = 7;
fs.writeFileSync(f, L.encode(land).finish());' "$D/saves/$ID/$ID.land")
expect "values, once the town is played since, still go back" "^Undid money 9" --undo-mod
[[ "$(values "$D")" == *"money 4242 "* ]] && ok "  ...to what they were" || bad "  ...to what they were" "$(values "$D")"
refuses "an event the game has no content for" "isn't in this version of the game" --set-event \
    "$(cd "$SERVER" && "$NODE" -e 'console.log(require("./src/thumbsons-calendar.json").events.find((e) => e.packaged === false).id)')"
D="$(clone)"
expect "--set-event pins an event" "Halloween 2023 from the next start" --set-event thohxxxiv
expect "  ...and --events says so" "Next start: Halloween 2023 \(thohxxxiv\)" --events
refuses "an event that isn't one" "." --set-event no-such-event
expect "--set-event off" "." --set-event off
expect "  ...the real date, no event" "^Events: off" --events
expect "--set-event auto" "from the next start" --set-event auto
expect "  ...--events says what's coming up" "^Coming up: " --events
expect "--set-event date: a day of your choosing" "The game's date is 20 Oct 2019 from the next start" --set-event date:2019-10-20
expect "  ...and --events says so" "The game's date: 2019-10-2[01]" --events
expect "  ...as how it's chosen" "^Events: from a date of your choosing \(2019-10-20\)" --events
refuses "a date after the game's last days" "a day from 2014-01-01 to 2024-09-25" --set-event date:2030-01-01
refuses "a day of EA's farewell" "a day from 2014-01-01 to 2024-09-25" --set-event date:2024-12-01
refuses "a day there wasn't" "a day from 2014-01-01 to 2024-09-25" --set-event date:2019-02-29
expect "--set-event pin:ID:repeat" "Halloween 2023 from the next start, again and again" --set-event pin:thohxxxiv:repeat
expect "  ...and --events says so" "^Events: one chosen event, repeating" --events
refuses "  ...pin:ID:something else" "pin:ID or pin:ID:repeat" --set-event pin:thohxxxiv:twice
expect "--event-season leaves a season out of Automatic" "Automatic leaves out Christmas" --event-season christmas=off
run --set-event auto > /dev/null
expect "  ...and it stays when the mode changes" "leaving out christmas" --events
expect "  ...and comes back" "Automatic chooses Christmas" --event-season christmas=on
expect "  ...story events too" "Automatic leaves out story events" --event-season story=off --event-season story=on --event-season story=off
expect "  ...(--events)" "leaving out story" --events
refuses "a season there isn't" "no season called nope" --event-season nope=off
exits "a switch that's neither on nor off" 2 "NAME=on or NAME=off" --event-season christmas=maybe

# The window, off screen: over the launcher (real changes) and over the game (gathered; Apply and Restart).
D="$(clone)"
out="$(run --test-mods-window "$WORK/mods")"
grep -q "^set donuts: .*donuts 4321" <<< "$out" && ok "Mods window: Set changes the donuts" || bad "Mods window: Set changes the donuts" "$out"
grep -q "^pin Halloween: Pinned: Halloween 2023" <<< "$out" && ok "Mods window: a season pins its event" || bad "Mods window: a season pins its event" "$out"
grep -q "^undo: .*donuts $(sed -E 's/.*donuts ([0-9]+).*/\1/' <<< "$start")" <<< "$out" && ok "Mods window: Undo" || bad "Mods window: Undo" "$out"
grep -qE "^gathered: .*On restart: event Christmas 2022 · donuts 5,000 · skip 8 h / (Undo [^/]* / )?APPLY AND RESTART" <<< "$out" &&
    ok "Mods window over the game gathers changes" || bad "Mods window over the game gathers changes" "$out"
grep -q '^after Apply and Restart: mods requested: {"donuts":5000}, skip 8 h, then open again' <<< "$out" &&
    ok "  ...and Apply and Restart asks for them" || bad "  ...and Apply and Restart asks for them" "$out"
grep -q "^finish: .*Finished everything: the town moved a week ahead" <<< "$out" && ok "Mods window: Finish everything now" || bad "Mods window: Finish everything now" "$out"
grep -q "^undo finish: .*Undid finish everything" <<< "$out" && ok "  ...and its Undo" || bad "  ...and its Undo" "$out"
if [ "${junk:-0}" -gt 0 ]; then
    grep -qE "^junk: Clear all junk \($commas\) / A few side quests need some" <<< "$out" && ok "Mods window: Clear all junk says how much there is" || bad "Mods window: Clear all junk says how much there is" "$out"
    grep -q "^clear junk: .*Cleared all the junk: $commas " <<< "$out" && grep -q "^junk after: Clear all junk (off) / There's none in your town" <<< "$out" &&
        ok "  ...clears it, then has nothing to do" || bad "  ...clears it, then has nothing to do" "$out"
    grep -q "^undo clear junk: .*Undid clear all junk" <<< "$out" && grep -q "^junk back: Clear all junk ($commas) /" <<< "$out" &&
        ok "  ...and its Undo" || bad "  ...and its Undo" "$out"
    grep -q "^with junk: Clear all junk ($commas) (off) .*clear all junk · skip 8 h" <<< "$out" && grep -q "^after Apply and Restart: .*, clear all junk;" <<< "$out" &&
        ok "  ...over the game, it waits for Apply and Restart" || bad "  ...over the game, it waits for Apply and Restart" "$out"
fi
grep -q "^launcher: .*, XP [0-9]" <<< "$out" && ok "Mods window: the XP field shows the town's XP" || bad "Mods window: the XP field shows the town's XP" "$out"
grep -q "^unpackaged: greyed, no Play, not in this game version, in no season" <<< "$out" &&
    ok "Mods window: an event the game has no content for is greyed, not offered" || bad "Mods window: an event the game has no content for is greyed, not offered" "$out"
clips="$(grep "^clipped" <<< "$out" | grep -v ": none$")"
[ "$(grep -c "^clipped" <<< "$out")" -ge 9 ] && [ -z "$clips" ] &&
    ok "Mods window: nothing cut off, on every tab, over the launcher and the game" || bad "Mods window: nothing cut off, on every tab, over the launcher and the game" "$(grep "^clipped" <<< "$out")"
grep -q "^date: .*Date: .*the game's date 20 Oct 2019 .*The game's date is 20 Oct 2019 from the next start" <<< "$out" &&
    ok "Mods window: the Date tab sets the game's date" || bad "Mods window: the Date tab sets the game's date" "$out"
grep -q "^date tab: Automatic Pick Date\*^ Off" <<< "$out" && ok "  ...and its tab is the one on" || bad "  ...and its tab is the one on" "$out"
grep -q "^leave out Christmas: .*Automatic leaves out Christmas" <<< "$out" && grep -q "^switches: .*christmas- .*story+" <<< "$out" &&
    ok "Mods window: Automatic's switches" || bad "Mods window: Automatic's switches" "$out"
grep -q '^after Apply and Restart: .*"pinned":"xmas2022",.*"repeat":true,"seasons":{"halloween":false}' <<< "$out" &&
    ok "  ...over the game, a switch and Repeat wait for Apply and Restart, then are saved" || bad "  ...over the game, a switch and Repeat wait for Apply and Restart, then are saved" "$out"
grep -q "^with undo: .*On restart: undo skip ahead 1 hour · event Christmas 2022, repeating" <<< "$out" &&
    ok "Mods window over the game: Undo waits for the restart too" || bad "Mods window over the game: Undo waits for the restart too" "$out"
grep -q "^after Apply and Restart: .*then open again, undo first, player $ID" <<< "$out" &&
    ok "  ...and goes with the rest, for the town shown" || bad "  ...and goes with the rest, for the town shown" "$out"
grep -q "^too much: .*Level goes from 1 to 939.* note: .*donuts 5,000 · skip 8 h" <<< "$out" &&
    ok "Mods window over the game: a level past the last is refused when Set is pressed" || bad "Mods window over the game: a level past the last is refused when Set is pressed" "$out"
grep -q "^set twice: .*donuts 5000, money [0-9]*, level 50, .*donuts 5,000, level 50 · " <<< "$out" &&
    ok "  ...what's waiting stays in the boxes, and a second Set keeps it" || bad "  ...what's waiting stays in the boxes, and a second Set keeps it" "$out"
grep -q "^typed back: .*On restart: event Christmas 2022 · donuts 5,000 · skip 8 h" <<< "$out" &&
    ok "  ...and typing the old value back takes the change off the list" || bad "  ...and typing the old value back takes the change off the list" "$out"
[ -s "$WORK/mods-launcher.png" ] && [ -s "$WORK/mods-game.png" ] && ok "  ...pictures saved" || bad "  ...pictures saved"

if [ "$PLAY" = 1 ]; then
    if pgrep -f "The Thumbsons.app/Contents/MacOS|thumbsons-host" > /dev/null; then
        bad "play: The Thumbsons is running; quit it first"
    else
        # Changes that can't be made once the game has quit: the player is told, and the game opens again.
        D="$(clone)"
        mkdir -p "$WORK/frames"
        printf 'wait 2\nwindow mods {"mods":{"level":1000}}\nwait 30\n' > "$WORK/refused.script"
        THUMBSONS_TEST_REOPEN="--probe --seconds 1 --frames 100000 --frames-dir $WORK/frames" \
            "$HOST" --data-dir "$D" --probe --seconds 60 --frames 100000 --frames-dir "$WORK/frames" \
            --script "$WORK/refused.script" > "$WORK/refused.log" 2>&1
        for _ in $(seq 1 60); do pgrep -f "thumbsons-host --play --data-dir $D" > /dev/null || break; sleep 0.5; done
        grep -q "Told the player: The changes weren.t made: .*1 to 939" "$WORK/refused.log" && ok "play: changes that couldn't be made are said, not only logged" ||
            bad "play: changes that couldn't be made are said, not only logged" "$(grep -E 'Mods|Told|Opening' "$WORK/refused.log")"
        D="$(clone)"
        cp "$ROOT/host/tests/mods_reopened.script" "$WORK/"
        THUMBSONS_TEST_REOPEN="--probe --seconds 150 --frames 100000 --frames-dir $WORK/frames --script $WORK/mods_reopened.script" \
            "$HOST" --data-dir "$D" --probe --seconds 200 --frames 100000 --frames-dir "$WORK/frames" \
            --script "$ROOT/host/tests/mods_restart.script" > "$WORK/play.log" 2>&1
        for _ in $(seq 1 120); do pgrep -f "thumbsons-host --play --data-dir $D" > /dev/null || break; sleep 2; done
        grep -q "Opening again: .* --play --data-dir $D" "$WORK/play.log" && ok "play: Apply and Restart opens the game again" ||
            bad "play: Apply and Restart opens the game again" "$(grep -E 'Mods|Opening|Quitting' "$WORK/play.log")"
        grep -q "Clock: pinned, game date 2023-10-04, Halloween 2023" "$D/logs/backend.log" && ok "  ...on Halloween 2023's first day" ||
            bad "  ...on Halloween 2023's first day" "$(grep Clock "$D/logs/backend.log")"
        made="$(cd "$SERVER" && "$NODE" --input-type=module -e '
import fs from "fs"; import { landType, currencyType } from "./src/thumbsons-save.js";
const [d, id] = process.argv.slice(1), L = await landType(), C = await currencyType();
const land = L.toObject(L.decode(fs.readFileSync(`${d}/saves/${id}/${id}.land`)), { longs: String });
const thoh = (land.specialEventsData?.specialEvent ?? []).some((e) => (e.variables?.variable ?? []).some((v) => v.name.startsWith("THOHXXXIV")));
const junk = land.buildingData.filter((b) => [1026, 1034, 1035, 1036, 1037].includes(b.building)).length;
console.log(`halloween ${thoh} donuts ${C.decode(fs.readFileSync(`${d}/saves/${id}/${id}.currency`)).vcBalance} junk ${junk}`);' "$D" "$ID")"
        [ "$made" = "halloween true donuts 4242 junk 0" ] && ok "  ...the game made Halloween 2023's event, kept the donuts, and saved the town with no junk" ||
            bad "  ...the game made Halloween 2023's event, kept the donuts, and saved the town with no junk" "$made"
    fi
fi

[ "$(fingerprint "$SRC")" = "$real_before" ] && ok "the data folder tested from is unchanged" || bad "the data folder tested from CHANGED"
echo "$pass passed, $fail failed"
[ "$fail" = 0 ]
