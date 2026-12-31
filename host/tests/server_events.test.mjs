// Tests the save server's events and clock (src/thumbsons-events.js, -clock.js, -save.js in the server): the
// calendar, the choice of today's event, the game's running clock, and moving a town's times when the clock goes back.
// Towns are made up; nothing goes over the network.
//
//   node --test host/tests/server_events.test.mjs
//
// It runs the server copy that tools/get_deps.sh makes (third_party/gameserver-reborn), or THUMBSONS_SERVER_DIR.
import test from "node:test";
import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import http from "node:http";
import { createRequire } from "node:module";
import net from "node:net";
import os from "node:os";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const serverDir = path.resolve(process.env.THUMBSONS_SERVER_DIR || path.join(repo, "third_party/gameserver-reborn"));
const sample = JSON.parse(fs.readFileSync(path.join(serverDir, "config.json"), "utf8"));
const load = (f) => import(pathToFileURL(path.join(serverDir, "src", f)).href);
const events = await load("thumbsons-events.js");
const save = await load("thumbsons-save.js");
const list = JSON.parse(fs.readFileSync(path.join(serverDir, "src/routes/dashboardRoutes/assets/events.json"), "utf8"));
const protobuf = createRequire(path.join(serverDir, "package.json"))("protobufjs");
const sqlite3 = createRequire(path.join(serverDir, "package.json"))("sqlite3");
const landType = protobuf.loadSync(path.join(serverDir, "TappedOut.proto")).lookupType("Data.LandMessage");

const DAY = 86400;
const at = (iso) => Date.parse(iso + "T18:00:00Z");
const ymd = (ms) => new Date(ms).toISOString().slice(0, 10);

// -- The calendar --

test("the calendar's events come from the server's event list", () => {
  const { events: all } = events.calendar();
  assert.equal(all.length, Object.keys(list).length);
  for (const e of all) {
    const markers = list[e.id].map((m) => m.timestamp);
    assert.ok(markers.includes(e.start), `${e.id}: its start is one of its markers`);
    assert.ok(markers.includes(e.end) || e.end === e.start + 14 * DAY, `${e.id}: its end is one of its markers`);
    assert.ok(e.end > e.start && e.end - e.start <= 150 * DAY, `${e.id}: a window of ${(e.end - e.start) / DAY} days`);
    assert.equal(e.year, new Date(e.start * 1000).getUTCFullYear());
    assert.match(e.name, /^[A-Za-z0-9' ]+$/, `${e.id}: a plain name`);
  }
});

test("each holiday has a newest year that Automatic can play, and one name per season and year", () => {
  const { events: all } = events.calendar();
  const shown = all.filter((e) => !e.hidden);
  for (const season of ["newyear", "valentines", "halloween", "thanksgiving", "christmas", "summer"])
    assert.ok(shown.some((e) => e.season === season && e.packaged !== false), `a ${season} event`);
  const names = shown.filter((e) => e.season !== "story").map((e) => e.name);
  assert.equal(new Set(names).size, names.length, "no two shown holidays share a name");
  assert.equal(all.find((e) => e.id === "xmas2023").name, "Christmas 2023");
  assert.equal(all.find((e) => e.id === "xmas2016").name, "Christmas 2015", "named for the year it began");
});

// -- Choosing the event --

test("Automatic plays today's date in a year that had a holiday on it, the newest the first time round", () => {
  const cases = [
    ["2026-12-20", 3, "xmas2023"],
    ["2027-01-17", 3, "newyears2024"],
    ["2027-10-20", 4, "thohxxxiv"],
    ["2027-11-20", 4, "coldturkey"],
    ["2027-06-20", 3, "summerofourdiscontent"],
  ];
  for (const [day, years, id] of cases) {
    const c = events.chooseAuto(at(day));
    assert.equal(c.event?.id, id, day);
    assert.equal(c.years, years, day);
  }
});

test("each holiday plays a year older each time it comes, then the newest again", () => {
  const christmases = ["xmas2023", "xmas2022", "xmas2021", "xmas2020", "xmas2018", "xmas2017", "xmas2016", "xmas2015"];
  for (let i = 0; i < 2 * christmases.length; i++) {
    const c = events.chooseAuto(at(`${2026 + i}-12-20`));
    assert.equal(c.event?.id, christmases[i % christmases.length], `Christmas ${2026 + i}`);
    assert.equal(c.years, 2026 + i - c.event.year);
  }
  assert.equal(events.chooseAuto(at("2028-01-05")).event?.id, "xmas2022", "January is still December's Christmas");
  assert.equal(events.chooseAuto(at("2027-10-20")).event?.id, "thohxxxiv");
  assert.equal(events.chooseAuto(at("2028-10-20")).event?.id, "thohxxxiii");
  // Every holiday plays each of its years once before any comes again.
  for (const { key } of events.calendar().seasons) {
    const all = events.calendar().events.filter((e) => e.season === key && !e.hidden && e.packaged !== false);
    if (key === "story" || !all.length) continue;
    const seen = new Set(all.map((_, i) => events.turnOf(key, 2027 + i).id));
    assert.equal(seen.size, all.length, key);
  }
  assert.equal(events.turnOf("christmas", 2025).id, "xmas2015", "a clock set to before the first turn still has one");
  assert.equal(events.turnOf("nope", 2027), null);
});

test("day by day for 20 years, a holiday plays only in its turn, and each turn gets its days", () => {
  const { events: all } = events.calendar();
  let last = null;
  const played = new Map(); // season and real year -> the events played
  for (let d = at("2026-12-20"); d < at("2046-12-20"); d += DAY * 1000) {
    const c = events.decide({ mode: "auto" }, last, d);
    last = { mode: c.mode, years: c.years, offsetMs: c.offsetMs, event: c.event ? { id: c.event.id } : null };
    assert.ok(d - c.offsetMs < events.FAREWELL, `${ymd(d)}: before EA's farewell`);
    if (!c.event || c.event.season === "story") continue;
    const key = `${c.event.season} ${c.event.year + c.years}`;
    played.set(key, (played.get(key) ?? new Set()).add(c.event.id));
  }
  const seasons = new Set(all.filter((e) => e.season !== "story" && !e.hidden && e.packaged !== false).map((e) => e.season));
  for (const season of seasons)
    for (let year = 2027; year < 2046; year++)
      assert.deepEqual([...(played.get(`${season} ${year}`) ?? [])], [events.turnOf(season, year).id], `${season} ${year}`);
});

test("with no holiday on, a story event; with nothing at all, the clock stays in its year", () => {
  const story = events.chooseAuto(at("2027-03-25"));
  assert.equal(story.event.season, "story");
  const made = [{ id: "a", name: "A", season: "story", year: 2023, start: Date.parse("2023-01-01") / 1000, end: Date.parse("2023-01-10") / 1000 }];
  assert.deepEqual(events.chooseAuto(at("2027-06-01"), 5, made), { years: 5, event: null });
  assert.equal(events.chooseAuto(at("2027-01-05"), 5, made).years, 4);
});

test("Automatic never picks an event without content, and a hidden one only on demand", () => {
  for (let d = at("2026-01-01"); d < at("2028-01-01"); d += 3 * DAY * 1000) {
    const c = events.chooseAuto(d);
    if (c.event) assert.ok(!c.event.hidden && c.event.packaged !== false, ymd(d));
  }
});

test("a pinned event starts on its first day, runs, then goes back to Automatic", () => {
  const xmas = events.calendar().events.find((e) => e.id === "xmas2020");
  const pinnedAt = at("2026-12-20");
  const settings = { mode: "pinned", pinned: "xmas2020", pinnedAt };
  const first = events.decide(settings, null, pinnedAt);
  assert.equal(first.event.id, "xmas2020");
  assert.equal(pinnedAt - first.offsetMs, xmas.start * 1000 + 3600000);
  const later = events.decide(settings, null, pinnedAt + 10 * DAY * 1000);
  assert.equal(later.offsetMs, first.offsetMs, "the clock runs: the same offset");
  const over = events.decide(settings, null, pinnedAt + (xmas.end - xmas.start + DAY) * 1000);
  assert.equal(over.mode, "auto");
  assert.match(over.note, /is over: back to Automatic/);
  assert.equal(events.decide({ mode: "pinned", pinned: "nope" }, null, pinnedAt).mode, "auto");
});

test("Off is the real date; the same year as last time keeps the same offset", () => {
  assert.equal(events.decide({ mode: "off" }, null, at("2026-12-20")).offsetMs, 0);
  // January and March 2027 both land in 2024 (3 years back), on either side of February 29, 2024.
  const a = events.decide({ mode: "auto" }, null, at("2027-01-20"));
  const b = events.decide({ mode: "auto" }, { mode: "auto", years: a.years, offsetMs: a.offsetMs }, at("2027-03-25"));
  assert.equal(a.years, 3);
  assert.equal(b.years, a.years);
  assert.equal(b.offsetMs, a.offsetMs, "no leap-day creep");
  const fresh = events.decide({ mode: "auto" }, null, at("2027-03-25"));
  assert.notEqual(fresh.offsetMs, a.offsetMs, "without the last offset it would have moved by a day");
});

test("a date of the player's choosing: that day when it was chosen, then the clock runs", () => {
  const setAt = Date.parse("2026-12-20T15:30:00Z");
  const settings = { mode: "date", date: "2019-10-20", dateSetAt: setAt };
  const first = events.decide(settings, null, setAt);
  assert.equal(new Date(setAt - first.offsetMs).toISOString(), "2019-10-20T15:30:00.000Z", "that day, at the time of day chosen");
  const later = events.decide(settings, null, setAt + 3 * DAY * 1000);
  assert.equal(later.offsetMs, first.offsetMs, "set once: the clock runs from there");
  assert.equal(events.decide({ ...settings, date: "2013-12-31" }, null, setAt).mode, "auto", "before the first date");
  assert.equal(events.decide({ ...settings, date: "2024-09-26" }, null, setAt).mode, "auto", "EA's farewell days");
  assert.equal(events.decide({ ...settings, date: "2024-09-25" }, null, setAt).mode, "date", "the last day before it");
  assert.match(events.decide({ ...settings, date: "2019-02-29" }, null, setAt).note, /no date/, "a day there wasn't");
  // The event the game had on that day is the one on.
  const xmas = events.decide({ mode: "date", date: "2023-12-20", dateSetAt: setAt }, null, setAt);
  assert.equal(xmas.event?.id, "xmas2023");
});

test("a date runs on until EA's farewell, then it's Automatic", () => {
  const setAt = Date.parse("2026-12-20T09:00:00Z");
  const settings = { mode: "date", date: "2024-09-25", dateSetAt: setAt };
  const before = events.decide(settings, null, setAt);
  assert.equal(before.mode, "date");
  assert.ok(setAt - before.offsetMs < events.FAREWELL);
  const after = events.decide(settings, null, setAt + 2 * DAY * 1000);
  assert.equal(after.mode, "auto", "past 26 Sep 2024 14:01 the game's date goes back to Automatic");
  assert.match(after.note, /farewell/);
  assert.ok(setAt + 2 * DAY * 1000 - after.offsetMs < events.FAREWELL, "and Automatic's date is before the farewell");
});

test("a pinned event, repeating: when it ends, its first day comes again", () => {
  const xmas = events.calendar().events.find((e) => e.id === "xmas2020");
  const pinnedAt = at("2026-12-20");
  const settings = { mode: "pinned", pinned: "xmas2020", pinnedAt, repeat: true };
  const first = events.decide(settings, null, pinnedAt);
  const length = xmas.end * 1000 - (xmas.start * 1000 + 3600000);
  const again = events.decide(settings, null, pinnedAt + length + DAY * 1000);
  assert.equal(again.mode, "pinned");
  assert.equal(again.event.id, "xmas2020");
  assert.equal(again.offsetMs - first.offsetMs, length, "the clock went back one event's length");
  const gameNow = pinnedAt + length + DAY * 1000 - again.offsetMs;
  assert.ok(gameNow >= xmas.start * 1000 && gameNow < xmas.end * 1000, "inside the event again");
  const thrice = events.decide(settings, null, pinnedAt + 3 * length + DAY * 1000);
  assert.equal(thrice.offsetMs - first.offsetMs, 3 * length, "as many times round as have passed");
  assert.equal(events.decide({ ...settings, repeat: false }, null, pinnedAt + length + DAY * 1000).mode, "auto");
});

test("Automatic's switches: a season or story events switched off aren't chosen", () => {
  const noXmas = events.decide({ mode: "auto", seasons: { christmas: false } }, null, at("2026-12-20"));
  assert.notEqual(noXmas.event?.season, "christmas");
  for (let d = at("2027-01-01"); d < at("2028-01-01"); d += 2 * DAY * 1000) {
    const c = events.decide({ mode: "auto", story: false, seasons: { halloween: false } }, null, d);
    if (c.event) assert.ok(c.event.season !== "story" && c.event.season !== "halloween", ymd(d) + " " + c.event.id);
  }
  // All switched off: the game runs with no event, the clock where it was.
  const all = Object.fromEntries(events.calendar().seasons.map((x) => [x.key, false]));
  const none = events.decide({ mode: "auto", seasons: all, story: false }, { mode: "auto", years: 3, offsetMs: 1 }, at("2026-12-20"));
  assert.equal(none.event, null);
  assert.equal(none.years, 3);
});

test("Automatic keeps the event it chose while it's on, so the clock moves only when it must", () => {
  const first = events.decide({ mode: "auto" }, null, at("2027-01-08"));
  assert.ok(first.event);
  const next = events.decide({ mode: "auto" }, { mode: "auto", years: first.years, offsetMs: first.offsetMs, event: { id: first.event.id } }, at("2027-01-09"));
  if (at("2027-01-09") - first.offsetMs < first.event.end * 1000) {
    assert.equal(next.event.id, first.event.id);
    assert.equal(next.offsetMs, first.offsetMs);
  }
  // Over a year, day by day: far fewer jumps than one a day in January's tail.
  let last = null, changes = 0;
  for (let d = 0; d < 365; d++) {
    const c = events.decide({ mode: "auto" }, last, at("2027-01-01") + d * DAY * 1000);
    if (last && (last.event?.id ?? null) !== (c.event?.id ?? null)) changes++;
    last = { mode: c.mode, years: c.years, offsetMs: c.offsetMs, event: c.event ? { id: c.event.id } : null };
  }
  assert.ok(changes <= 30, `${changes} event changes in a year`);
});

test("what's coming up: the next start's event, then each change, in order", () => {
  const list = events.upcoming({ mode: "auto" }, null, at("2026-12-20"), 120);
  assert.equal(list[0].event?.id, "xmas2023", "first, the next start");
  for (let i = 1; i < list.length; i++) {
    assert.ok(list[i].at > list[i - 1].at);
    assert.notEqual(list[i].event?.id ?? null, list[i - 1].event?.id ?? null, "only changes");
  }
  const pinned = events.upcoming({ mode: "pinned", pinned: "thohxxxiv", pinnedAt: at("2026-12-20") }, null, at("2026-12-20"), 120);
  assert.equal(pinned[0].event.id, "thohxxxiv");
  assert.ok(pinned.length >= 2 && pinned[1].event?.id !== "thohxxxiv", "then Automatic again");
  const off = events.upcoming({ mode: "off" }, null, at("2026-12-20"), 120);
  assert.deepEqual(off.map((u) => u.event), [null]);
});

// -- Moving a town's times --

const now = Math.floor(Date.now() / 1000);
function madeTown(id, t = now) {
  return landType.fromObject({
    id,
    userData: { level: 41, experience: 1500000000, money: 1600000000 }, // amounts that look like times stay put
    innerLandData: { updateTime: t, creationTime: t - 100 * DAY, timeSpentPlaying: 7200 },
    buildingData: [
      { building: 1, updateTime: t - 60, creationTime: t - 50 * DAY },
      { building: 2, updateTime: t - 30 },
    ],
    friendData: { lastPlayedTime: t },
    jobData: [{ updateTime: t - 5 }],
  });
}
const encode = (m) => Buffer.from(landType.encode(m).finish());
// The game's own copy: when it was saved (seconds), 4 zero bytes, the town's length, then the town.
const local = (body, saved = now) => {
  const out = Buffer.alloc(12 + body.length);
  out.writeUInt32LE(saved, 0);
  out.writeUInt32LE(body.length, 8);
  body.copy(out, 12);
  return out;
};
const extraOf = (saved = now) => {
  const out = Buffer.alloc(12);
  out.writeUInt32LE(saved, 0);
  return out;
};
const fromLocal = (bytes) => landType.decode(bytes.subarray(12));

test("shifting a town moves its times, and only its times, in every copy", async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "thumbsons-shift-"));
  try {
    const id = "3042000000000071";
    const saves = path.join(dir, "saves"), game = path.join(dir, "game");
    fs.mkdirSync(path.join(saves, id), { recursive: true });
    fs.mkdirSync(game);
    const body = encode(madeTown(id));
    fs.writeFileSync(path.join(saves, id, id + ".land"), body);
    fs.writeFileSync(path.join(game, id), local(body));
    fs.writeFileSync(path.join(game, id + "B"), local(body, now - 1));
    fs.writeFileSync(path.join(game, id + "Extra"), extraOf());
    const moved = await save.shiftTown(saves, game, id, -1000 * DAY);
    assert.deepEqual(moved, [7, 7, 7]);
    assert.equal(fs.readFileSync(path.join(game, id)).readUInt32LE(0), now - 1000 * DAY, "the game's save time moved");
    assert.equal(fs.readFileSync(path.join(game, id + "B")).readUInt32LE(0), now - 1 - 1000 * DAY);
    assert.equal(fs.readFileSync(path.join(game, id + "Extra")).readUInt32LE(0), now - 1000 * DAY);
    for (const town of [landType.decode(fs.readFileSync(path.join(saves, id, id + ".land"))),
                        fromLocal(fs.readFileSync(path.join(game, id))), fromLocal(fs.readFileSync(path.join(game, id + "B")))]) {
      assert.equal(Number(town.innerLandData.updateTime), now - 1000 * DAY);
      assert.equal(Number(town.buildingData[0].creationTime), now - 1050 * DAY);
      assert.equal(Number(town.innerLandData.timeSpentPlaying), 7200, "a duration isn't a time");
      assert.equal(town.userData.money, 1600000000);
      assert.equal(town.userData.experience, 1500000000);
      assert.equal(town.userData.level, 41);
    }
    const g = fs.readFileSync(path.join(game, id));
    assert.equal(g.readUInt32LE(4), 0);
    assert.equal(g.readUInt32LE(8), g.length - 12);
    await save.shiftTown(saves, game, id, 1000 * DAY);
    assert.ok(fs.readFileSync(path.join(saves, id, id + ".land")).equals(body), "back again, byte for byte");
    assert.ok(fs.readFileSync(path.join(game, id)).equals(local(body)));
    assert.ok(fs.readFileSync(path.join(game, id + "B")).equals(local(body, now - 1)));
    assert.ok(fs.readFileSync(path.join(game, id + "Extra")).equals(extraOf()));
    // A mod (not a shift) leaves the save times alone.
    await save.changeTown(saves, game, id, (land) => (land.userData.money = 5));
    assert.equal(fs.readFileSync(path.join(game, id)).readUInt32LE(0), now);
    assert.equal(fromLocal(fs.readFileSync(path.join(game, id))).userData.money, 5);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("a town saved after the game's date comes back to it, copy by copy", async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "thumbsons-shift-"));
  try {
    const id = "3042000000000073";
    const saves = path.join(dir, "saves"), game = path.join(dir, "game");
    fs.mkdirSync(path.join(saves, id), { recursive: true });
    fs.mkdirSync(game);
    const gameNow = now - 1096 * DAY;
    const inGameTime = local(encode(madeTown(id, gameNow - 600)), gameNow - 600);
    fs.writeFileSync(path.join(saves, id, id + ".land"), encode(madeTown(id))); // restored: saved at the real date
    fs.writeFileSync(path.join(game, id), inGameTime);
    fs.writeFileSync(path.join(game, id + "B"), inGameTime);
    fs.writeFileSync(path.join(game, id + "Extra"), extraOf(gameNow - 600));
    const moved = await save.catchUpTown(saves, game, id, gameNow);
    assert.deepEqual(moved, [-1096 * DAY, 0, 0]);
    const t = landType.decode(fs.readFileSync(path.join(saves, id, id + ".land")));
    assert.equal(Number(t.innerLandData.updateTime), gameNow);
    assert.equal(Number(t.buildingData[1].updateTime), gameNow - 30);
    for (const f of [id, id + "B"]) assert.ok(fs.readFileSync(path.join(game, f)).equals(inGameTime), `${f} untouched`);
    assert.ok(fs.readFileSync(path.join(game, id + "Extra")).equals(extraOf(gameNow - 600)));
    assert.deepEqual(await save.catchUpTown(saves, game, id, gameNow), [0, 0, 0], "once is enough");
    // Saved a few hours ahead (inside a day): left alone.
    fs.writeFileSync(path.join(saves, id, id + ".land"), encode(madeTown(id, gameNow + 3 * 3600)));
    assert.deepEqual(await save.catchUpTown(saves, game, id, gameNow), [0, 0, 0]);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("a game copy that isn't a town stops the change, and nothing is written", async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "thumbsons-shift-"));
  try {
    const id = "3042000000000072";
    fs.mkdirSync(path.join(dir, "saves", id), { recursive: true });
    fs.mkdirSync(path.join(dir, "game"));
    const body = encode(madeTown(id));
    fs.writeFileSync(path.join(dir, "saves", id, id + ".land"), body);
    fs.writeFileSync(path.join(dir, "game", id), crypto.randomBytes(300));
    await assert.rejects(save.shiftTown(path.join(dir, "saves"), path.join(dir, "game"), id, -DAY));
    assert.ok(fs.readFileSync(path.join(dir, "saves", id, id + ".land")).equals(body));
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("only named time fields move: edited values that look like times stay put", () => {
  const t = now;
  const town = landType.fromObject({
    id: "3042000000000074",
    userData: { level: 41, experience: 1999999999, money: 2147483647 },
    innerLandData: { updateTime: t - 100 * DAY, creationTime: t - 100 * DAY, timeSpentPlaying: 1700000000 },
    friendData: { lastPlayedTime: t },
    buildingData: [{ building: 1, updateTime: t - 60 }, { building: 2, updateTime: 2147483647 }],
    questData: [{ questID: 9, timesCompleted: 1700000000 }],
    spendablesData: { spendable: [{ type: 275000, amount: 1800000000, nextTime: t + 3600 }] },
    specialEventsData: {
      specialEvent: [{
        id: 275000,
        updateTime: t,
        variables: {
          variable: [
            { name: "TheVaultCycle_EndDate", value: t + 7 * DAY, dvalue: t + 7 * DAY },
            { name: "XMAS2023_PrizeCounter", value: 1700000000, dvalue: 1700000000 },
            { name: "XMAS2023_NeverEndDate", value: 2147483647 },
          ],
        },
        timeGateSet: { timegate: [{ gateId: 1, usesRemaining: 1999999999, refillTime: t + 600 }] },
      }],
    },
  });
  const before = encode(town);
  assert.equal(save.shiftTimes(town, -DAY), 9);
  assert.equal(town.userData.money, 2147483647);
  assert.equal(town.userData.experience, 1999999999);
  assert.equal(Number(town.innerLandData.timeSpentPlaying), 1700000000, "a duration, even a long one");
  assert.equal(Number(town.buildingData[1].updateTime), 2147483647, "'never' stays never");
  assert.equal(town.questData[0].timesCompleted, 1700000000);
  assert.equal(town.spendablesData.spendable[0].amount, 1800000000);
  assert.equal(Number(town.spendablesData.spendable[0].nextTime), t + 3600 - DAY);
  const [vault, counter, never] = town.specialEventsData.specialEvent[0].variables.variable;
  assert.equal(vault.value, t + 6 * DAY, "a variable named as a date moves");
  assert.equal(vault.dvalue, t + 6 * DAY);
  assert.equal(counter.value, 1700000000, "a counter doesn't, whatever its value");
  assert.equal(never.value, 2147483647);
  const gate = town.specialEventsData.specialEvent[0].timeGateSet.timegate[0];
  assert.equal(gate.usesRemaining, 1999999999);
  assert.equal(Number(gate.refillTime), t + 600 - DAY);
  save.shiftTimes(town, DAY);
  assert.ok(encode(town).equals(before), "and back, byte for byte");
});

test("every named time field is in the proto, as a number", () => {
  const root = protobuf.loadSync(path.join(serverDir, "TappedOut.proto"));
  for (const name of save.TIME_FIELDS) {
    const at = name.lastIndexOf(".");
    const type = root.lookupType("Data." + name.slice(0, at));
    const field = type.fields[name.slice(at + 1)];
    assert.ok(field, `${name} exists`);
    assert.match(field.type, /^(u?int|sint|s?fixed)(32|64)$|^double$/, `${name} is a number`);
  }
});

test("a town's save time is the game's 'last played', not the creation time it keeps in updateTime", () => {
  const t = now;
  const played = madeTown("3042000000000075", t);
  played.innerLandData.updateTime = t - 100 * DAY; // what the game really keeps there
  assert.equal(save.savedTime(played), t);
  const noFriend = madeTown("3042000000000075", t);
  noFriend.innerLandData.updateTime = t - 100 * DAY;
  noFriend.friendData = null;
  assert.equal(save.savedTime(noFriend), t - 5, "else the newest update (the job, 5 s before)");
  assert.equal(save.savedTime(landType.fromObject({ id: "x" })), 0);
});

test("catching up goes by the last save, so jobs aren't left days ahead of the game's clock", async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "thumbsons-shift-"));
  try {
    const id = "3042000000000076";
    const saves = path.join(dir, "saves");
    fs.mkdirSync(path.join(saves, id), { recursive: true });
    const gameNow = now - 1096 * DAY;
    const town = madeTown(id);
    town.innerLandData.updateTime = now - 8 * DAY; // created 8 days before it was last played
    fs.writeFileSync(path.join(saves, id, id + ".land"), encode(town));
    assert.deepEqual(await save.catchUpTown(saves, null, id, gameNow), [-1096 * DAY]);
    const t = landType.decode(fs.readFileSync(path.join(saves, id, id + ".land")));
    assert.equal(Number(t.friendData.lastPlayedTime), gameNow);
    assert.equal(Number(t.jobData[0].updateTime), gameNow - 5, "the job is in the game's past, not 8 days ahead");
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("a new level is also the one the game shows, so it doesn't celebrate every level in between; Undo puts both back", async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "thumbsons-level-"));
  try {
    const id = "3042000000000077";
    const file = path.join(dir, "saves", id, id + ".land");
    const config = { dataDirectory: path.join(dir, "saves"), thumbsonsGameSaves: path.join(dir, "game") };
    const levels = () => {
      const u = landType.decode(fs.readFileSync(file)).userData;
      return [u.level, u.visualLevel];
    };
    fs.mkdirSync(path.dirname(file), { recursive: true });
    const town = madeTown(id);
    town.userData.visualLevel = 40; // one celebration still to come
    fs.writeFileSync(file, encode(town));
    const mods = await load("thumbsons-mods.js");
    const { before } = await mods.apply(config, { level: 300 });
    assert.deepEqual(levels(), [300, 300]);
    await mods.put(config, JSON.parse(JSON.stringify(before)));
    assert.deepEqual(levels(), [41, 40]);
    await mods.apply(config, { level: 5 });
    assert.deepEqual(levels(), [5, 5], "a lower level too");
    await mods.apply(config, { xp: 10 });
    assert.deepEqual(levels(), [5, 5], "XP alone leaves them");
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

// -- The server --

function freePort() {
  return new Promise((resolve, reject) => {
    const s = net.createServer();
    s.once("error", reject);
    s.listen(0, "127.0.0.1", () => {
      const { port } = s.address();
      s.close(() => resolve(port));
    });
  });
}

async function server(data, { thumbsonsEvents, env = {} } = {}) {
  const backend = path.join(data, "backend");
  fs.mkdirSync(backend, { recursive: true });
  const port = await freePort();
  const config = {
    ...sample,
    ip: "127.0.0.1",
    listenPort: port,
    dataDirectory: path.join(data, "saves"),
    serveDlcsLocally: false,
    useTSTO_API: false,
    useSMTP: false,
    adminKey: crypto.randomBytes(24).toString("hex"),
    thumbsonsContentDownloads: false,
    thumbsonsGameSaves: path.join(data, "game"),
    thumbsonsEvents,
  };
  const configPath = path.join(backend, "config.json");
  fs.writeFileSync(configPath, JSON.stringify(config, null, 2) + "\n", { mode: 0o600 });
  const child = spawn(process.execPath, ["src/index.js"], {
    cwd: serverDir,
    env: { ...process.env, THUMBSONS_GAME_DATE: "", ...env, THUMBSONS_SERVER_CONFIG: configPath, IP: "127.0.0.1", LISTEN_PORT: String(port) },
    stdio: ["ignore", "pipe", "pipe"],
  });
  let output = "";
  child.stdout.on("data", (d) => (output += d));
  child.stderr.on("data", (d) => (output += d));
  const end = Date.now() + 20000;
  for (;;) {
    if (child.exitCode !== null) throw new Error("the server exited:\n" + output);
    const up = await new Promise((resolve) => {
      const s = net.connect(port, "127.0.0.1", () => (s.end(), resolve(true)));
      s.on("error", () => resolve(false));
    });
    if (up) break;
    if (Date.now() > end) throw new Error("the server didn't start:\n" + output);
    await new Promise((r) => setTimeout(r, 100));
  }
  const stop = () =>
    new Promise((resolve) => {
      if (child.exitCode !== null || child.signalCode !== null) return resolve();
      child.once("exit", resolve);
      child.kill("SIGTERM");
    });
  return { port, config, configPath, output: () => output, stop };
}

function request(port, method, urlPath, { body, headers = {} } = {}) {
  return new Promise((resolve, reject) => {
    const req = http.request({ host: "127.0.0.1", port, method, path: urlPath, headers: { host: `127.0.0.1:${port}`, ...headers } }, (res) => {
      const parts = [];
      res.on("data", (d) => parts.push(d));
      res.on("end", () => resolve({ status: res.statusCode, body: Buffer.concat(parts).toString() }));
    });
    req.on("error", reject);
    if (body) req.write(body);
    req.end();
  });
}
async function gameTime(port) {
  const r = await request(port, "GET", "/mh/games/lobby/time");
  return Number(/<epochMilliseconds>(\d+)</.exec(r.body)[1]);
}

async function dataWithTown(id) {
  const data = fs.mkdtempSync(path.join(os.tmpdir(), "thumbsons-events-test-"));
  const saves = path.join(data, "saves");
  fs.mkdirSync(path.join(saves, id), { recursive: true });
  fs.mkdirSync(path.join(data, "game"));
  const body = encode(madeTown(id));
  fs.writeFileSync(path.join(saves, id, id + ".land"), body);
  fs.writeFileSync(path.join(data, "game", id), local(body));
  await new Promise((resolve, reject) => {
    const db = new sqlite3.Database(path.join(saves, "users.db"));
    db.serialize(() => {
      db.run("CREATE TABLE UserData (MayhemId text unique, LandSavePath text, CurrencySavePath text)");
      db.run("INSERT INTO UserData VALUES (?, ?, '')", [id, path.join(saves, id, id + ".land")]);
      db.close((e) => (e ? reject(e) : resolve()));
    });
  });
  return { data, land: path.join(saves, id, id + ".land"), game: path.join(data, "game", id), body };
}

test("Automatic: the game's clock is today's event, it runs, and the town moves back with it once", async (t) => {
  const id = "3042000000000081";
  const town = await dataWithTown(id);
  let s = null;
  t.after(async () => (await s?.stop(), fs.rmSync(town.data, { recursive: true, force: true })));
  const expected = events.decide({ mode: "auto" }, null, Date.now());

  s = await server(town.data, { thumbsonsEvents: { mode: "auto" } });
  const g1 = await gameTime(s.port);
  assert.ok(Math.abs(Date.now() - g1 - expected.offsetMs) < 60000, "the clock is set back by the chosen years");
  await new Promise((r) => setTimeout(r, 1100));
  assert.ok((await gameTime(s.port)) - g1 >= 1000, "the clock runs");
  const state = JSON.parse(fs.readFileSync(path.join(town.data, "backend", "thumbsons-clock.json"), "utf8"));
  assert.equal(state.mode, "auto");
  assert.equal(state.event?.id ?? null, expected.event?.id ?? null);
  assert.match(s.output(), /Clock: moved player 3042000000000081's town/);
  const back = Math.round(state.offsetMs / 1000);
  for (const t of [landType.decode(fs.readFileSync(town.land)), fromLocal(fs.readFileSync(town.game))])
    assert.equal(Number(t.innerLandData.updateTime), now - back, "every copy moved back as far as the clock");
  assert.equal(fs.readFileSync(town.game).readUInt32LE(0), now - back, "and the game's own save time");
  await s.stop();

  // The next start, the same day: nothing moves again.
  const moved = fs.readFileSync(town.land);
  s = await server(town.data, { thumbsonsEvents: { mode: "auto" } });
  assert.ok(fs.readFileSync(town.land).equals(moved));
  assert.doesNotMatch(s.output(), /Clock: moved/);
  await s.stop();

  // A backup from before the clock moved is restored (the server's copy only): the next start brings it back to the
  // game's date, and leaves the game's own copy, already there, as it is.
  fs.writeFileSync(town.land, town.body);
  const gameCopy = fs.readFileSync(town.game);
  s = await server(town.data, { thumbsonsEvents: { mode: "auto" } });
  assert.match(s.output(), /town was saved after the game's date: moved back/);
  const caught = landType.decode(fs.readFileSync(town.land));
  assert.ok(Math.abs(Number(caught.innerLandData.updateTime) - (await gameTime(s.port)) / 1000) < 120, "saved at the game's date");
  assert.equal(Number(caught.buildingData[0].creationTime) - Number(caught.innerLandData.updateTime), -50 * DAY, "and the rest with it");
  assert.ok(fs.readFileSync(town.game).equals(gameCopy), "the game's copy wasn't touched");
  await s.stop();
  const restored = fs.readFileSync(town.land);

  // Off: the clock goes forward to the real date; the town stays as it is.
  s = await server(town.data, { thumbsonsEvents: { mode: "off" } });
  assert.ok(Math.abs((await gameTime(s.port)) - Date.now()) < 60000);
  assert.ok(fs.readFileSync(town.land).equals(restored));
  await s.stop();
});

// The game's final content has no art for Christmas 2023's own snow, so 2022's falls on its days (thumbsons-snow.js).
test("Christmas 2023 has snow: 2022's, on 2023's days, and only once Christmas 2022 is over", async (t) => {
  const early = "XMAS2022_GameConfig:Dates:XMAS2022_Early";
  const until = "XMAS2022_GameConfig:Dates:XMAS2022_Act2Start";
  const answer = protobuf.loadSync(path.join(serverDir, "TappedOut.proto")).lookupType("Data.GameplayConfigResponse");
  const own = JSON.parse(fs.readFileSync(path.join(serverDir, "configs/GameplayConfig.json"), "utf8")).item;
  const marker = (name) => list.xmas2023.find((m) => m.raw_name === name).timestamp * 1000;
  const utc = (value) => Date.parse(value.replace(" ", "T") + ":00Z");
  const town = await dataWithTown("3042000000000084");
  let s = null;
  t.after(async () => (await s?.stop(), fs.rmSync(town.data, { recursive: true, force: true })));
  const configOn = async (day) => {
    s = await server(town.data, { thumbsonsEvents: { mode: "auto" }, env: { THUMBSONS_GAME_DATE: day + "T18:00:00Z" } });
    const r = await fetch(`http://127.0.0.1:${s.port}/mh/gameplayconfig`);
    assert.equal(r.status, 200);
    const { item } = answer.toObject(answer.decode(Buffer.from(await r.arrayBuffer())));
    await s.stop();
    assert.deepEqual(item.slice(0, own.length), own, `${day}: the rest of the game's config as it was`);
    return Object.fromEntries(item.slice(own.length).map((i) => [i.name, i.value]));
  };

  const on = await configOn("2023-12-29");
  assert.deepEqual(Object.keys(on).sort(), [until, early].sort());
  assert.equal(utc(on[early]), marker("XMAS2023_Act1Start"), "from the day the game's own snow should start");
  assert.equal(utc(on[until]), marker("XMAS2023_ShatteredDreamsEnd"), "to the day it should stop");
  assert.deepEqual(await configOn("2022-12-20"), {}, "Christmas 2022 keeps its own dates");
});

test("a test date sets the clock without moving the town", async (t) => {
  const town = await dataWithTown("3042000000000082");
  const s = await server(town.data, { thumbsonsEvents: { mode: "auto" }, env: { THUMBSONS_GAME_DATE: "2023-10-20T18:00:00Z" } });
  t.after(async () => (await s.stop(), fs.rmSync(town.data, { recursive: true, force: true })));
  assert.ok(Math.abs((await gameTime(s.port)) - Date.parse("2023-10-20T18:00:00Z")) < 60000);
  assert.ok(fs.readFileSync(town.land).equals(town.body));
});

test("the dashboard's event setting takes the list's seconds and the clock runs from there", async (t) => {
  const town = await dataWithTown("3042000000000083");
  const s = await server(town.data, { thumbsonsEvents: { mode: "off" } });
  t.after(async () => (await s.stop(), fs.rmSync(town.data, { recursive: true, force: true })));
  const xmas = list.xmas2023.find((m) => m.raw_name === "XMAS2023_Start").timestamp;
  const r = await request(s.port, "POST", "/dashboard/api/event/set", {
    body: JSON.stringify({ timestamp: String(xmas) }),
    headers: { "content-type": "application/json", cookie: `adminKey=${s.config.adminKey}` },
  });
  assert.equal(r.status, 200);
  assert.ok(Math.abs((await gameTime(s.port)) - xmas * 1000) < 60000);
});

test("the events script answers what Play would choose, without changing anything", async (t) => {
  const town = await dataWithTown("3042000000000084");
  t.after(() => fs.rmSync(town.data, { recursive: true, force: true }));
  const configPath = path.join(town.data, "config.json");
  fs.writeFileSync(configPath, JSON.stringify({ dataDirectory: path.join(town.data, "saves"), thumbsonsEvents: { mode: "pinned", pinned: "thohxxxiv", pinnedAt: Date.now() } }));
  const r = spawnSync(process.execPath, ["src/thumbsons-events.js", "today", configPath], { cwd: serverDir, encoding: "utf8" });
  assert.equal(r.status, 0, r.stderr);
  const today = JSON.parse(r.stdout);
  assert.equal(today.mode, "pinned");
  assert.equal(today.event.name, "Halloween 2023");
  assert.ok(today.pinnedEnds > Date.now());
  assert.ok(fs.readFileSync(town.land).equals(town.body));
  assert.ok(!fs.existsSync(path.join(town.data, "thumbsons-clock.json")));
  const all = JSON.parse(spawnSync(process.execPath, ["src/thumbsons-events.js", "list"], { cwd: serverDir, encoding: "utf8" }).stdout);
  assert.ok(all.events.length > 100);
});
