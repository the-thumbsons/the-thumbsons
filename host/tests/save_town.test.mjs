// Tests how the save server writes a town (replaceFile in src/thumbsons-save.js, and the game's own saves in
// src/routes/mhRoutes/games): stopped at any moment, or with no way to write, the last saved town must still be whole.
// The towns are made up; nothing goes over the network.
//
//   node --test host/tests/save_town.test.mjs
//
// It runs the server copy that tools/get_deps.sh makes (third_party/gameserver-reborn), or THUMBSONS_SERVER_DIR.
import test from "node:test";
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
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
const saveModule = pathToFileURL(path.join(serverDir, "src/thumbsons-save.js")).href;
const { replaceFile } = await import(saveModule);
const sqlite3 = createRequire(path.join(serverDir, "package.json"))("sqlite3");
const landType = createRequire(path.join(serverDir, "package.json"))("protobufjs")
  .loadSync(path.join(serverDir, "TappedOut.proto")).lookupType("Data.LandMessage");
const ID = "3042000000000077";
const pause = (ms) => new Promise((r) => setTimeout(r, ms));

function folder(t) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "thumbsons-save-test-"));
  t.after(() => {
    fs.chmodSync(dir, 0o755);
    fs.rmSync(dir, { recursive: true, force: true });
  });
  return dir;
}
// A town whose every byte says which one it is: half of one, or two mixed, shows.
const whole = (bytes, size) => bytes.length === size && bytes.every((b) => b === bytes[0]);
const madeTown = (which, buildings) =>
  Buffer.from(landType.encode(landType.fromObject({
    id: ID, userData: { level: which }, buildingData: Array.from({ length: buildings }, () => ({ building: which, updateTime: 1700000000 })),
  })).finish());
function wholeTown(file, buildings) {
  const land = landType.decode(fs.readFileSync(file));
  return land.buildingData.length === buildings && land.buildingData.every((b) => b.building === land.userData.level) ? land.userData.level : 0;
}

test("killed at any moment while writing, the file is one whole version", async (t) => {
  const file = path.join(folder(t), "town.land");
  const size = 4 << 20;
  fs.writeFileSync(file, Buffer.alloc(size, 1));
  const writer = `import { replaceFile } from ${JSON.stringify(saveModule)};
    for (let i = 2; ; i = (i % 250) + 1) { replaceFile(${JSON.stringify(file)}, Buffer.alloc(${size}, i)); if (i === 3) console.log("writing"); }`;
  let moved = 0;
  for (let round = 0; round < 20; round++) {
    const child = spawn(process.execPath, ["--input-type=module", "-e", writer], { stdio: ["ignore", "pipe", "inherit"] });
    const gone = new Promise((r) => child.once("exit", r));
    await new Promise((r) => child.stdout.once("data", r));
    await pause(Math.random() * 40);
    child.kill("SIGKILL");
    await gone;
    const now = fs.readFileSync(file);
    assert.ok(whole(now, size), `round ${round}: ${now.length} bytes, from ${now[0]} to ${now.at(-1)}`);
    if (now[0] !== 1) moved++;
  }
  assert.ok(moved > 0, "it was writing");
});

test("a write that can't finish leaves the file as it was, and nothing beside it", (t) => {
  const dir = folder(t);
  const file = path.join(dir, "town.land");
  fs.writeFileSync(file, "the town");
  fs.chmodSync(dir, 0o555);
  assert.throws(() => replaceFile(file, Buffer.from("another")), /EACCES/);
  fs.chmodSync(dir, 0o755);
  assert.equal(fs.readFileSync(file, "utf8"), "the town");
  assert.throws(() => replaceFile(file, 12), TypeError); // stopped after its new file was opened
  assert.equal(fs.readFileSync(file, "utf8"), "the town");
  assert.deepEqual(fs.readdirSync(dir), ["town.land"]);
});

async function freePort() {
  const s = net.createServer().listen(0, "127.0.0.1");
  await new Promise((r) => s.once("listening", r));
  const { port } = s.address();
  await new Promise((r) => s.close(r));
  return port;
}
async function server(data) {
  const port = await freePort();
  const configPath = path.join(data, "backend/config.json");
  fs.mkdirSync(path.dirname(configPath), { recursive: true });
  fs.writeFileSync(
    configPath,
    JSON.stringify({
      ...sample, ip: "127.0.0.1", listenPort: port, dataDirectory: path.join(data, "saves"), serveDlcsLocally: false,
      useTSTO_API: false, useSMTP: false, adminKey: crypto.randomBytes(24).toString("hex"), thumbsonsContentDownloads: false,
    }),
  );
  const child = spawn(process.execPath, ["src/index.js"], {
    cwd: serverDir,
    env: { ...process.env, THUMBSONS_SERVER_CONFIG: configPath, IP: "127.0.0.1", LISTEN_PORT: String(port) },
    stdio: "ignore",
  });
  const gone = new Promise((r) => child.once("exit", r));
  for (const end = Date.now() + 20000; ; await pause(50)) {
    assert.equal(child.exitCode, null, "the server exited");
    assert.ok(Date.now() < end, "the server didn't start");
    const up = await new Promise((r) => {
      const s = net.connect(port, "127.0.0.1", () => (s.end(), r(true)));
      s.on("error", () => r(false));
    });
    if (up) break;
  }
  return { port, stop: (signal = "SIGTERM") => (child.kill(signal), gone) };
}
// As the game does, every time it saves (PUT is for a town given whole).
function post(port, body, method = "POST") {
  return new Promise((resolve, reject) => {
    const req = http.request(
      { host: "127.0.0.1", port, method, path: `/mh/games/bg_gameserver_plugin/protoland/${ID}`,
        headers: { host: `127.0.0.1:${port}`, "content-type": "application/x-protobuf", nucleus_token: "a-test-token", "content-length": body.length } },
      (res) => (res.resume(), res.on("end", () => resolve(res.statusCode)), res.on("error", reject)),
    );
    req.on("error", reject);
    req.end(body);
  });
}
async function dataWithTown(t, body) {
  const data = folder(t);
  const town = path.join(data, "saves", ID, `${ID}.land`);
  fs.mkdirSync(path.dirname(town), { recursive: true });
  fs.writeFileSync(town, body);
  await new Promise((resolve, reject) => {
    const db = new sqlite3.Database(path.join(data, "saves/users.db"));
    db.serialize(() => {
      db.run(
        "CREATE TABLE UserData (MayhemId text unique, UserId int unique, UserName text unique, UserEmail text unique, UserCred int, " +
          "UserAccessToken string unique, UserAccessCode string unique, UserRefreshToken string unique, SessionId string unique, " +
          "SessionKey string unique, WholeLandToken string, LandSavePath string, CurrencySavePath string)",
      );
      db.run("INSERT INTO UserData (MayhemId, UserId, UserAccessToken, LandSavePath) VALUES (?, 1, 'a-test-token', ?)", [ID, town]);
    });
    db.close((e) => (e ? reject(e) : resolve()));
  });
  return { data, town };
}

test("the game's save goes in whole, also a big town's", async (t) => {
  const { data, town } = await dataWithTown(t, "old");
  const s = await server(data);
  try {
    for (const [i, buildings] of [100, 5000, 50000, 200000].entries())
      for (const method of ["POST", "PUT"]) {
        const which = 10 * (i + 1) + (method === "PUT" ? 1 : 0);
        const body = madeTown(which, buildings);
        assert.equal(await post(s.port, body, method), 200, `${method}, ${body.length} bytes`);
        assert.equal(wholeTown(town, buildings), which, `${method}, ${body.length} bytes`);
      }
    // No town in it, or not one: the last saved one stays.
    for (const bad of [Buffer.alloc(0), Buffer.alloc(5000, 0xff), madeTown(99, 5000).subarray(0, 20001)])
      assert.equal(await post(s.port, bad), 500, `${bad.length} bytes`);
    assert.equal(wholeTown(town, 200000), 41);
  } finally {
    await s.stop();
  }
});

test("when the town can't be written, the game is told, and the last saved town stays", async (t) => {
  const { data, town } = await dataWithTown(t, "the last saved town");
  const s = await server(data);
  const dir = path.dirname(town);
  try {
    fs.chmodSync(dir, 0o555);
    for (const method of ["POST", "PUT"]) assert.equal(await post(s.port, madeTown(9, 500), method), 500);
    assert.equal(fs.readFileSync(town, "utf8"), "the last saved town");
    fs.chmodSync(dir, 0o755);
    assert.equal(await post(s.port, madeTown(9, 500)), 200, "and once it can, it's saved");
    assert.equal(wholeTown(town, 500), 9);
    assert.deepEqual(fs.readdirSync(dir), [`${ID}.land`]);
  } finally {
    fs.chmodSync(dir, 0o755);
    await s.stop();
  }
});

test("the server killed in the middle of saves leaves a whole town", async (t) => {
  const buildings = 20000;
  const { data, town } = await dataWithTown(t, madeTown(1, buildings));
  let saved = 0;
  for (let round = 0; round < 5; round++) {
    const s = await server(data);
    let on = true;
    const saving = (async () => {
      for (let i = 2; on; i = (i % 250) + 1) await post(s.port, madeTown(i, buildings)).then(() => saved++, () => (on = false));
    })();
    await pause(300 + Math.random() * 100);
    await s.stop("SIGKILL");
    await saving;
    assert.ok(wholeTown(town, buildings), `round ${round}`);
  }
  assert.ok(saved > 5, `it was saving (${saved} times)`);
});
