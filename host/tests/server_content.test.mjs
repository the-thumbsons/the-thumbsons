// Tests the built-in save server's content handling (src/thumbsons-content.js in the server) against a
// stand-in content server on this Mac. Nothing goes over the network, and the packages are made-up bytes.
//
//   node --test host/tests/server_content.test.mjs
//
// It runs the server copy that tools/get_deps.sh makes (third_party/gameserver-reborn), or THUMBSONS_SERVER_DIR.
// Each server gets a throwaway data folder, the way the app gives it one: config.json, the log, the town and the
// content all live there, and the server's own folder is left as it was.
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
import { fileURLToPath } from "node:url";

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const serverDir = path.resolve(process.env.THUMBSONS_SERVER_DIR || path.join(repo, "third_party/gameserver-reborn"));
const sample = JSON.parse(fs.readFileSync(path.join(serverDir, "config.json"), "utf8"));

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

const sqlite3 = createRequire(path.join(serverDir, "package.json"))("sqlite3");

// Runs statements on a SQLite file (each a string, or [sql, params]), then closes it.
function sql(file, statements) {
  return new Promise((resolve, reject) => {
    const db = new sqlite3.Database(file);
    db.serialize(() => {
      for (const st of statements) Array.isArray(st) ? db.run(st[0], st[1]) : db.run(st);
      db.close((e) => (e ? reject(e) : resolve()));
    });
  });
}

function rowsOf(file, query) {
  return new Promise((resolve, reject) => {
    const db = new sqlite3.Database(file, sqlite3.OPEN_READONLY);
    db.all(query, (e, rows) => db.close(() => (e ? reject(e) : resolve(rows))));
  });
}

const zipLike = (n) => Buffer.concat([Buffer.from("PK\x03\x04"), crypto.randomBytes(n)]);

// A stand-in for the content server: serves `files` (path -> bytes or handler), 404 otherwise, and counts requests.
async function contentServer(files) {
  const hits = [];
  const server = http.createServer((req, res) => {
    hits.push(req.url);
    const f = files[req.url];
    if (typeof f === "function") return f(req, res);
    if (!f) {
      res.writeHead(404);
      return res.end("not here");
    }
    res.writeHead(200, { "content-type": "application/zip", "content-length": f.length });
    res.end(f);
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  const origin = `http://127.0.0.1:${server.address().port}/simpsons/`;
  return { origin, hits, count: (p) => hits.filter((h) => h === p).length, close: () => server.close() };
}

// Starts the save server on a free port with a config in `data`, the way the app writes it.
async function saveServer(data, { downloads, origin }) {
  const backend = path.join(data, "backend");
  fs.mkdirSync(backend, { recursive: true });
  fs.mkdirSync(path.join(data, "saves"), { recursive: true });
  const port = await freePort();
  const config = {
    ...sample,
    ip: "127.0.0.1",
    listenPort: port,
    dataDirectory: path.join(data, "saves"),
    serveDlcsLocally: true,
    localDlcFolder: path.join(backend, "dlc"),
    useTSTO_API: false,
    useSMTP: false,
    adminKey: crypto.randomBytes(24).toString("hex"),
    thumbsonsContentDownloads: downloads,
    thumbsonsContentOrigin: origin,
    thumbsonsContentMisses: path.join(backend, "content-misses.json"),
  };
  const configPath = path.join(backend, "config.json");
  fs.writeFileSync(configPath, JSON.stringify(config, null, 2) + "\n", { mode: 0o600 });
  const child = spawn(process.execPath, ["src/index.js"], {
    cwd: serverDir,
    env: { ...process.env, THUMBSONS_SERVER_CONFIG: configPath, IP: "127.0.0.1", LISTEN_PORT: String(port) },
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
      if (child.exitCode !== null) return resolve();
      child.once("exit", resolve);
      child.kill("SIGTERM");
    });
  return { port, dlc: config.localDlcFolder, backend, output: () => output, stop };
}

function get(port, urlPath, host = `127.0.0.1:${port}`) {
  return new Promise((resolve, reject) => {
    const req = http.request({ host: "127.0.0.1", port, path: urlPath, headers: { host } }, (res) => {
      const parts = [];
      res.on("data", (d) => parts.push(d));
      res.on("end", () => resolve({ status: res.statusCode, body: Buffer.concat(parts) }));
    });
    req.on("error", reject);
    req.end();
  });
}

function tempData() {
  return fs.mkdtempSync(path.join(os.tmpdir(), "thumbsons-server-test-"));
}

function filesUnder(dir) {
  if (!fs.existsSync(dir)) return [];
  return fs.readdirSync(dir, { recursive: true }).filter((f) => fs.statSync(path.join(dir, f)).isFile()).sort();
}

test("with downloads off, a missing package is a 404 and nothing is fetched", async (t) => {
  const cdn = await contentServer({ "/simpsons/dlc/A.zip": zipLike(1000) });
  const data = tempData();
  const s = await saveServer(data, { downloads: false, origin: cdn.origin });
  t.after(async () => (await s.stop(), cdn.close(), fs.rmSync(data, { recursive: true, force: true })));
  assert.equal((await get(s.port, "/dlc/dlc/A.zip")).status, 404);
  assert.equal(cdn.hits.length, 0);
  assert.deepEqual(filesUnder(s.dlc), []);
});

test("a content server that closes the connection after each package doesn't take the server down", async (t) => {
  // Like a plain HTTP/1.0 server (Python's http.server): the package, then the connection closes, while the save
  // server may still be writing what it got to disk. Node's fetch threw an assertion here that ended the server.
  const files = new Map([1, 2, 3, 4, 5, 6].map((i) => [`/simpsons/big/P${i}.zip`, zipLike(6000000)]));
  const raw = net.createServer((socket) => {
    let head = "";
    socket.on("data", (d) => {
      head += d;
      if (!head.includes("\r\n\r\n")) return;
      const body = files.get(head.split(" ")[1]);
      if (!body) return socket.end("HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n");
      socket.write(`HTTP/1.0 200 OK\r\nContent-Type: application/zip\r\nContent-Length: ${body.length}\r\n\r\n`);
      socket.end(body);
    });
  });
  await new Promise((resolve) => raw.listen(0, "127.0.0.1", resolve));
  const data = tempData();
  const s = await saveServer(data, { downloads: true, origin: `http://127.0.0.1:${raw.address().port}/simpsons/` });
  t.after(async () => (await s.stop(), raw.close(), fs.rmSync(data, { recursive: true, force: true })));
  const paths = [...files.keys()];
  const got = await Promise.all(paths.map((p) => get(s.port, p.replace("/simpsons/", "/dlc/"))));
  paths.forEach((p, i) => {
    assert.equal(got[i].status, 200, p);
    assert.ok(got[i].body.equals(files.get(p)), p);
  });
  assert.equal((await get(s.port, "/dlc/big/P1.zip")).status, 200, "the server is still up:\n" + s.output());
});

test("a package already in the folder is served without fetching", async (t) => {
  const cdn = await contentServer({});
  const data = tempData();
  const local = zipLike(2000);
  fs.mkdirSync(path.join(data, "backend/dlc/1_0"), { recursive: true });
  fs.writeFileSync(path.join(data, "backend/dlc/1_0/Here.zip"), local);
  const s = await saveServer(data, { downloads: true, origin: cdn.origin });
  t.after(async () => (await s.stop(), cdn.close(), fs.rmSync(data, { recursive: true, force: true })));
  const r = await get(s.port, "/dlc/1_0/Here.zip");
  assert.equal(r.status, 200);
  assert.ok(r.body.equals(local));
  assert.equal(cdn.hits.length, 0);
});

test("with downloads on, a missing package is fetched once, saved and served", async (t) => {
  const a = zipLike(300000);
  const b = zipLike(50000);
  const cdn = await contentServer({ "/simpsons/dlc/A.zip": a, "/simpsons/4_69/Pkg-100-r1-X.zip": b });
  const data = tempData();
  const s = await saveServer(data, { downloads: true, origin: cdn.origin });
  t.after(async () => (await s.stop(), cdn.close(), fs.rmSync(data, { recursive: true, force: true })));

  const first = await get(s.port, "/dlc/dlc/A.zip");
  assert.equal(first.status, 200);
  assert.ok(first.body.equals(a));
  assert.ok(fs.readFileSync(path.join(s.dlc, "dlc/A.zip")).equals(a));
  const again = await get(s.port, "/dlc/dlc/A.zip");
  assert.equal(again.status, 200);
  assert.ok(again.body.equals(a));
  assert.equal(cdn.count("/simpsons/dlc/A.zip"), 1);

  // Five requests at once share one download.
  const many = await Promise.all([1, 2, 3, 4, 5].map(() => get(s.port, "/dlc/4_69/Pkg-100-r1-X.zip")));
  assert.ok(many.every((r) => r.status === 200 && r.body.equals(b)));
  assert.equal(cdn.count("/simpsons/4_69/Pkg-100-r1-X.zip"), 1);
  assert.deepEqual(filesUnder(s.dlc), ["4_69/Pkg-100-r1-X.zip", "dlc/A.zip"]);
});

test("a package the content server doesn't have is remembered, also after a restart", async (t) => {
  const cdn = await contentServer({});
  const data = tempData();
  let s = await saveServer(data, { downloads: true, origin: cdn.origin });
  t.after(async () => (await s.stop(), cdn.close(), fs.rmSync(data, { recursive: true, force: true })));
  assert.equal((await get(s.port, "/dlc/dlc/Gone.zip")).status, 404);
  assert.equal((await get(s.port, "/dlc/dlc/Gone.zip")).status, 404);
  assert.equal(cdn.count("/simpsons/dlc/Gone.zip"), 1);
  assert.deepEqual(JSON.parse(fs.readFileSync(path.join(s.backend, "content-misses.json"), "utf8")), ["dlc/Gone.zip"]);
  await s.stop();
  s = await saveServer(data, { downloads: true, origin: cdn.origin });
  assert.equal((await get(s.port, "/dlc/dlc/Gone.zip")).status, 404);
  assert.equal(cdn.count("/simpsons/dlc/Gone.zip"), 1);
});

test("an answer that isn't a zip, or a download cut short, isn't kept", async (t) => {
  const cdn = await contentServer({
    "/simpsons/dlc/Page.zip": (req, res) => {
      res.writeHead(200, { "content-type": "text/html" });
      res.end("<html>maintenance</html>");
    },
    "/simpsons/dlc/Short.zip": (req, res) => {
      res.writeHead(200, { "content-type": "application/zip", "content-length": 100000 });
      res.write(zipLike(1000));
      setTimeout(() => res.destroy(), 50);
    },
    "/simpsons/dlc/Error.zip": (req, res) => {
      res.writeHead(500);
      res.end("oops");
    },
  });
  const data = tempData();
  const s = await saveServer(data, { downloads: true, origin: cdn.origin });
  t.after(async () => (await s.stop(), cdn.close(), fs.rmSync(data, { recursive: true, force: true })));
  for (const name of ["Page", "Short", "Error"])
    assert.equal((await get(s.port, `/dlc/dlc/${name}.zip`)).status, 502, name);
  assert.deepEqual(filesUnder(s.dlc), []);
  // A failed download isn't remembered as missing, so the next request tries again.
  assert.equal((await get(s.port, "/dlc/dlc/Error.zip")).status, 502);
  assert.equal(cdn.count("/simpsons/dlc/Error.zip"), 2);
});

test("paths that leave the folder, or hidden ones, are never fetched", async (t) => {
  const cdn = await contentServer({});
  const data = tempData();
  const s = await saveServer(data, { downloads: true, origin: cdn.origin });
  t.after(async () => (await s.stop(), cdn.close(), fs.rmSync(data, { recursive: true, force: true })));
  for (const p of ["/dlc/..%2f..%2fsaves%2fusers.db", "/dlc/%2e%2e/x.zip", "/dlc/.hidden.zip", "/dlc/a//b.zip",
                   "/dlc/a%5cb.zip", "/dlc/http:%2f%2fexample.com%2fx.zip", "/dlc/a%00.zip"])
    assert.equal((await get(s.port, p)).status, 404, p);
  assert.equal(cdn.hits.length, 0);
});

test("a copied data folder uses its own saves, never those of the folder it came from", async (t) => {
  // users.db records each town by full path, so a copy of a data folder still names the original's files.
  const original = tempData();
  const copy = tempData();
  const id = "3042000000000099";
  const town = (dir, ext = ".land") => path.join(dir, "saves", id, id + ext);
  for (const dir of [original, copy]) fs.mkdirSync(path.dirname(town(dir)), { recursive: true });
  fs.writeFileSync(town(original), "the original's town");
  fs.writeFileSync(town(copy), "the copy's town");
  const db = path.join(copy, "saves", "users.db");
  await sql(db, [
    "CREATE TABLE UserData (MayhemId text unique, LandSavePath text, CurrencySavePath text)",
    ["INSERT INTO UserData VALUES (?, ?, ?)", [id, town(original), town(original, ".currency")]],
    ["INSERT INTO UserData VALUES (?, ?, ?)", ["3042000000000098", "", null]],
  ]);
  const untouched = fs.statSync(town(original)).mtimeMs;
  const s = await saveServer(copy, { downloads: false, origin: "" });
  t.after(async () => {
    await s.stop();
    for (const dir of [original, copy]) fs.rmSync(dir, { recursive: true, force: true });
  });
  const saves = path.join(copy, "saves");
  assert.deepEqual(await rowsOf(db, "SELECT MayhemId, LandSavePath, CurrencySavePath FROM UserData ORDER BY MayhemId"), [
    { MayhemId: "3042000000000098", LandSavePath: "", CurrencySavePath: null },
    { MayhemId: id, LandSavePath: `${saves}/${id}/${id}.land`, CurrencySavePath: `${saves}/${id}/${id}.currency` },
  ]);
  assert.equal(fs.readFileSync(town(original), "utf8"), "the original's town");
  assert.equal(fs.statSync(town(original)).mtimeMs, untouched);
  assert.match(s.output(), /pointed 1 player\(s\) at the saves in/);
});

// Town import (src/thumbsons-town.js): the app checks a town file with the script, and a town left waiting for a
// player with no town of their own is served to them the first time the game asks for its town.
const protobuf = createRequire(path.join(serverDir, "package.json"))("protobufjs");
const landType = protobuf.loadSync(path.join(serverDir, "TappedOut.proto")).lookupType("Data.LandMessage");
const makeTown = (id, level) =>
  Buffer.from(landType.encode(landType.fromObject({ id, userData: { level }, buildingData: [{}, {}, {}] })).finish());

function getTown(port, id) {
  return new Promise((resolve, reject) => {
    const req = http.request(
      { host: "127.0.0.1", port, path: `/mh/games/bg_gameserver_plugin/protoland/${id}/`,
        headers: { host: `127.0.0.1:${port}`, nucleus_token: "a-test-token" } },
      (res) => {
        const parts = [];
        res.on("data", (d) => parts.push(d));
        res.on("end", () => resolve({ status: res.statusCode, body: Buffer.concat(parts) }));
      },
    );
    req.on("error", reject);
    req.end();
  });
}

async function playerWithoutTown(data, id) {
  const saves = path.join(data, "saves");
  fs.mkdirSync(saves, { recursive: true });
  await sql(path.join(saves, "users.db"), [
    "CREATE TABLE UserData (MayhemId text unique, UserId int unique, UserName text unique, UserEmail text unique, " +
      "UserCred int, UserAccessToken string unique, UserAccessCode string unique, UserRefreshToken string unique, " +
      "SessionId string unique, SessionKey string unique, WholeLandToken string, LandSavePath string, CurrencySavePath string)",
    ["INSERT INTO UserData (MayhemId, UserId, UserAccessToken, LandSavePath) VALUES (?, 1, ?, '')", [id, "a-test-token"]],
  ]);
  return saves;
}

test("the town checker tells a town from other files", () => {
  const dir = tempData();
  try {
    const run = (bytes) => {
      const f = path.join(dir, "town.land");
      fs.writeFileSync(f, bytes);
      const r = spawnSync(process.execPath, ["src/thumbsons-town.js", "check", f], { cwd: serverDir, encoding: "utf8" });
      return { code: r.status, ...JSON.parse(r.stdout) };
    };
    assert.deepEqual(run(makeTown("3042000000000077", 12)), { code: 0, ok: true, level: 12, buildings: 3 });
    for (const bytes of [Buffer.alloc(0), crypto.randomBytes(4000), Buffer.alloc(11 * 1024 * 1024),
                         Buffer.from(landType.encode(landType.fromObject({ id: "x" })).finish())]) {
      const r = run(bytes);
      assert.equal(r.code, 1);
      assert.equal(r.ok, false);
      assert.match(r.error, /empty|too big|isn't a Tapped Out town/);
    }
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("an imported town waiting for a player with no town is served to them, under their own ID", async (t) => {
  const data = tempData();
  const id = "3042000000000055";
  const saves = await playerWithoutTown(data, id);
  fs.writeFileSync(path.join(saves, ".imported-town.land"), makeTown("1999000000000001", 939));
  const s = await saveServer(data, { downloads: false, origin: "" });
  t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
  const first = await getTown(s.port, id);
  assert.equal(first.status, 200);
  const served = landType.decode(first.body);
  assert.equal(served.id, id);
  assert.equal(served.userData.level, 939);
  const placed = path.join(saves, id, id + ".land");
  assert.ok(fs.existsSync(placed));
  assert.ok(!fs.existsSync(path.join(saves, ".imported-town.land")));
  assert.deepEqual(await rowsOf(path.join(saves, "users.db"), "SELECT LandSavePath FROM UserData"), [{ LandSavePath: placed }]);
  // From then on it's the player's own town file.
  const again = await getTown(s.port, id);
  assert.equal(again.status, 200);
  assert.equal(landType.decode(again.body).userData.level, 939);
  assert.match(s.output(), /the imported town is now player 3042000000000055's town/);
});

test("with no imported town waiting, a player with no town still gets none", async (t) => {
  const data = tempData();
  const id = "3042000000000056";
  const saves = await playerWithoutTown(data, id);
  const s = await saveServer(data, { downloads: false, origin: "" });
  t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
  assert.equal((await getTown(s.port, id)).status, 404);
  assert.deepEqual(filesUnder(saves), ["users.db"]);
});

test("the server says which data folder it keeps, so the app reuses only its own server", async (t) => {
  const data = tempData();
  const s = await saveServer(data, { downloads: false, origin: "" });
  t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
  const r = await get(s.port, "/thumbsons/data-folder");
  assert.equal(r.status, 200);
  assert.deepEqual(JSON.parse(r.body.toString()), { app: "The Thumbsons", dataDirectory: path.join(data, "saves") });
  assert.equal((await get(s.port, "/thumbsons/data-folder", "rebound.example")).status, 421);
});

test("requests for another host are refused", async (t) => {
  const cdn = await contentServer({ "/simpsons/dlc/A.zip": zipLike(100) });
  const data = tempData();
  const s = await saveServer(data, { downloads: true, origin: cdn.origin });
  t.after(async () => (await s.stop(), cdn.close(), fs.rmSync(data, { recursive: true, force: true })));
  assert.equal((await get(s.port, "/dlc/dlc/A.zip", "rebound.example:" + s.port)).status, 421);
  assert.equal((await get(s.port, "/", "rebound.example")).status, 421);
  assert.equal(cdn.hits.length, 0);
  assert.equal((await get(s.port, "/", `localhost:${s.port}`)).status, 200);
  assert.equal((await get(s.port, "/")).status, 200);
});

test("the server keeps its config and log in the data folder and leaves its own folder alone", async (t) => {
  const before = fs.readFileSync(path.join(serverDir, "config.json"));
  const logBefore = fs.existsSync(path.join(serverDir, "latest.log"));
  const cdn = await contentServer({});
  const data = tempData();
  const s = await saveServer(data, { downloads: false, origin: cdn.origin });
  t.after(async () => (await s.stop(), cdn.close(), fs.rmSync(data, { recursive: true, force: true })));
  await get(s.port, "/");
  assert.ok(fs.existsSync(path.join(s.backend, "latest.log")));
  assert.ok(fs.existsSync(path.join(data, "saves/users.db")));
  assert.ok(fs.readFileSync(path.join(serverDir, "config.json")).equals(before));
  assert.equal(fs.existsSync(path.join(serverDir, "latest.log")), logBefore);
  assert.equal(fs.statSync(path.join(s.backend, "config.json")).mode & 0o777, 0o600);
});
