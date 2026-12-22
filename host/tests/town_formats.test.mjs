// Tests the forms a town comes in (src/thumbsons-town.js in the save server): plain, the game's own copy (a 12-byte
// header, as teamtsto.org's backups are), gzip; donuts files; and what the server does with an imported town and
// donuts that wait for a new player. Towns are made up; nothing goes over the network.
//
//   node --test host/tests/town_formats.test.mjs
//
// THUMBSONS_TEST_REAL_TOWN=<file> also scans a real town (one downloaded for testing; never part of the repo).
import test from "node:test";
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import { createRequire } from "node:module";
import os from "node:os";
import path from "node:path";
import zlib from "node:zlib";
import { fileURLToPath, pathToFileURL } from "node:url";

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const serverDir = path.resolve(process.env.THUMBSONS_SERVER_DIR || path.join(repo, "third_party/gameserver-reborn"));
const load = (f) => import(pathToFileURL(path.join(serverDir, "src", f)).href);
const town = await load("thumbsons-town.js");
const save = await load("thumbsons-save.js");
const protobuf = createRequire(path.join(serverDir, "package.json"))("protobufjs");
const root = protobuf.loadSync(path.join(serverDir, "TappedOut.proto"));
const landType = root.lookupType("Data.LandMessage");
const currencyType = root.lookupType("Data.CurrencyData");

const DAY = 86400;
const now = Math.floor(Date.now() / 1000);
const madeTown = (t = now, level = 12) =>
  Buffer.from(
    landType
      .encode(
        landType.fromObject({
          id: "1402700000000000000000000000000000000001",
          friendData: { name: "Made Up", lastPlayedTime: t },
          userData: { level, experience: 500, money: 1000 },
          innerLandData: { updateTime: t - 50 * DAY, creationTime: t - 50 * DAY },
          buildingData: [{ building: 1, updateTime: t - 60 }, { building: 2, updateTime: t - 30 }],
          jobData: [{ updateTime: t - 5 }],
        }),
      )
      .finish(),
  );
const withHeader = (body, saved = now, length = body.length) => {
  const out = Buffer.alloc(12 + body.length);
  out.writeUInt32LE(saved, 0);
  out.writeUInt32LE(length, 8);
  body.copy(out, 12);
  return out;
};
const donutsFile = (balance, id = "3042000000000091") =>
  Buffer.from(currencyType.encode(currencyType.create({ id, vcTotalPurchased: 0, vcTotalAwarded: balance, vcBalance: balance, createdAt: 1715911362, updatedAt: Date.now() })).finish());

function tempDir(t) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "thumbsons-formats-"));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  return dir;
}

test("a plain town, the game's own copy and gzip of either all read as the same town", async () => {
  const body = madeTown();
  const cases = [
    [body, "plain"],
    [withHeader(body), "the game's own copy"],
    [zlib.gzipSync(body), "gzip, plain"],
    [zlib.gzipSync(withHeader(body)), "gzip, the game's own copy"],
    [Buffer.concat([withHeader(body, now, body.length + 7), Buffer.alloc(0)]), "the game's own copy"], // a length that doesn't match
  ];
  for (const [bytes, format] of cases) {
    const t = await town.readTownBytes(bytes);
    assert.ok(t.ok, format);
    assert.equal(t.format, format);
    assert.equal(t.level, 12);
    assert.equal(t.buildings, 2);
    assert.equal(t.savedAt, now, "saved when it was last played");
    assert.equal(t.name, "Made Up");
    assert.ok(Buffer.from(t.body).equals(body), `${format}: the town itself, byte for byte`);
  }
});

test("a copy whose header has the wrong length reads the same whenever it was saved", async () => {
  // The header starts with that time: at some seconds its bytes happen to read as part of a town.
  const body = madeTown();
  const wrong = [];
  for (let at = 1734000000; at < 1734002000; at++) {
    const t = await town.readTownBytes(withHeader(body, at, body.length + 7));
    if (t.format !== "the game's own copy" || !Buffer.from(t.body).equals(body)) wrong.push(at);
  }
  assert.deepEqual(wrong.slice(0, 3), [], wrong.length + " of 2000");
});

test("what isn't a town is refused, with a reason", async () => {
  const body = madeTown();
  const refused = async (bytes, why) => {
    const t = await town.readTownBytes(bytes);
    assert.equal(t.ok, false, why);
    return t.error;
  };
  assert.equal(await refused(Buffer.alloc(0), "empty"), "The file is empty.");
  assert.equal(await refused({ length: 11 * 1024 * 1024 }, "too big"), "The file is too big to be a town.");
  await refused(body.subarray(0, Math.floor(body.length / 2)), "cut in half");
  await refused(Buffer.alloc(12), "the game's Extra file (a header alone)");
  await refused(Buffer.alloc(400, 0xff), "not protobuf");
  await refused(Buffer.from(landType.encode(landType.fromObject({ id: "x", userData: { level: 0 } })).finish()), "level 0");
  await refused(donutsFile(50), "donuts aren't a town");
  // More than 10 MB once unpacked: refused without unpacking it all.
  await refused(zlib.gzipSync(Buffer.alloc(11 * 1024 * 1024)), "a gzip bomb");
  for (let i = 0; i < 20; i++) await refused(crypto.randomBytes(200 + i * 37), "random bytes");
});

test("donuts files read plain or with the header; towns and junk never read as donuts", async () => {
  for (const bytes of [donutsFile(96), withHeader(donutsFile(96))]) {
    const d = await town.readDonutsBytes(bytes);
    assert.ok(d.ok);
    assert.equal(d.donuts, 96);
  }
  assert.equal((await town.readDonutsBytes(madeTown())).ok, false);
  assert.equal((await town.readDonutsBytes(Buffer.alloc(37, 0xff))).ok, false);
  assert.equal((await town.readDonutsBytes(Buffer.alloc(0))).ok, false);
});

test("scan, prepare and donuts, as the app runs them", (t) => {
  const dir = tempDir(t);
  const files = {
    plain: madeTown(),
    game: withHeader(madeTown()),
    gz: zlib.gzipSync(madeTown()),
    "mine.currency": donutsFile(1234),
    "notes.txt": Buffer.from("hello"),
  };
  for (const [name, bytes] of Object.entries(files)) fs.writeFileSync(path.join(dir, name), bytes);
  const run = (...args) => spawnSync(process.execPath, ["src/thumbsons-town.js", ...args], { cwd: serverDir, encoding: "utf8" });
  const scan = run("scan", ...Object.keys(files).map((n) => path.join(dir, n)), dir);
  assert.equal(scan.status, 0, scan.stderr);
  const lines = scan.stdout.trim().split("\n").map((l) => JSON.parse(l));
  assert.deepEqual(lines.map((l) => l.kind), ["town", "town", "town", "donuts", null, null]);
  assert.equal(lines[3].donuts, 1234);
  assert.equal(lines[5].error, "not a file");

  const prepared = path.join(dir, "out", "town.land");
  const p = run("prepare", path.join(dir, "game"), prepared);
  assert.equal(p.status, 0, p.stdout);
  assert.equal(JSON.parse(p.stdout).format, "the game's own copy");
  assert.ok(fs.readFileSync(prepared).equals(madeTown()), "a plain town, for the server");
  assert.equal(run("prepare", path.join(dir, "notes.txt"), path.join(dir, "x")).status, 1);
  assert.ok(!fs.existsSync(path.join(dir, "x")), "nothing written for a file that isn't a town");

  const d = run("donuts", path.join(dir, "mine.currency"), path.join(dir, "out", "p.currency"), "3042000000000099");
  assert.equal(d.status, 0, d.stdout);
  const c = currencyType.decode(fs.readFileSync(path.join(dir, "out", "p.currency")));
  assert.equal(c.id, "3042000000000099", "made the player's");
  assert.equal(c.vcBalance, 1234);
  const check = JSON.parse(run("check", path.join(dir, "gz")).stdout);
  assert.deepEqual([check.ok, check.level, check.buildings], [true, 12, 2]);
});

test("donuts imported for a new player become theirs on their first ask, once", async (t) => {
  const dir = tempDir(t);
  const log = () => {};
  fs.writeFileSync(path.join(dir, town.importedDonutsName), donutsFile(777, "someone-else"));
  const savePath = path.join(dir, "3042000000000092", "3042000000000092.currency");
  assert.equal(await town.adoptImportedCurrency(dir, "3042000000000092", savePath, log), true);
  const c = currencyType.decode(fs.readFileSync(savePath));
  assert.equal(c.vcBalance, 777);
  assert.equal(c.id, "3042000000000092");
  assert.ok(!fs.existsSync(path.join(dir, town.importedDonutsName)));
  // A player who has donuts keeps them.
  fs.writeFileSync(path.join(dir, town.importedDonutsName), donutsFile(5));
  assert.equal(await town.adoptImportedCurrency(dir, "3042000000000092", savePath, log), false);
  assert.equal(currencyType.decode(fs.readFileSync(savePath)).vcBalance, 777);
  assert.equal(await town.adoptImportedCurrency(dir, "../evil", path.join(dir, "e"), log), false);
});

test("a waiting imported town saved after the game's date comes back to it", async (t) => {
  const dir = tempDir(t);
  const file = path.join(dir, town.importedTownName);
  fs.writeFileSync(file, madeTown());
  const gameNow = now - 1096 * DAY;
  assert.equal(await save.catchUpFile(file, gameNow), -1096 * DAY);
  const land = landType.decode(fs.readFileSync(file));
  assert.equal(Number(land.friendData.lastPlayedTime), gameNow);
  assert.equal(Number(land.jobData[0].updateTime), gameNow - 5);
  assert.equal(await save.catchUpFile(file, gameNow), 0, "once is enough");
  fs.writeFileSync(file, madeTown(now - 3000 * DAY)); // an old town (2018): nothing to do
  assert.equal(await save.catchUpFile(file, gameNow), 0);
});

test("a real town, when one is given", { skip: !process.env.THUMBSONS_TEST_REAL_TOWN && "THUMBSONS_TEST_REAL_TOWN not set" }, async () => {
  const f = await town.scanFile(process.env.THUMBSONS_TEST_REAL_TOWN);
  assert.equal(f.kind, "town", JSON.stringify(f));
  assert.ok(f.level >= 1 && f.buildings > 0);
});
