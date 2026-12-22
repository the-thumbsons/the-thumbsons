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
import zlib from "node:zlib";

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
  // No saves folder unless the test made one: a new player has none, and the server has to make it.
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
      if (child.exitCode !== null || child.signalCode !== null) return resolve();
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

// The game's first request for an account: a new player without an EA login.
const signIn = "/connect/auth?authenticator_login_type=mobile_anonymous&response_type=code%20lnglv_token";
const within = (ms, promise, what) =>
  Promise.race([promise, new Promise((_, reject) => setTimeout(() => reject(new Error(what())), ms).unref())]);

test("a brand-new player, with no saves folder yet, can sign in", async (t) => {
  // Up to 1.0.2 nothing made the folder: the players' database couldn't open, the sign-in was never answered, and
  // the game showed "Cannot Connect to Server ... After January 24th 2025".
  const data = tempData();
  const s = await saveServer(data, { downloads: false });
  t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
  const r = await within(5000, get(s.port, signIn), () => "no answer to the sign-in:\n" + s.output());
  assert.equal(r.status, 200);
  const { code, lnglv_token } = JSON.parse(r.body);
  assert.ok(code && lnglv_token);
  assert.doesNotMatch(s.output(), /SQLITE/);
  const rows = await rowsOf(path.join(data, "saves/users.db"), "SELECT MayhemId FROM UserData");
  assert.equal(rows.length, 1);
});

for (const [what, breakIt] of [
  ["can't be made", (saves) => fs.writeFileSync(saves, "a file, where the folder goes")],
  ["has a players' database that isn't one", (saves) => {
    fs.mkdirSync(saves);
    fs.writeFileSync(path.join(saves, "users.db"), "not a database, ".repeat(100));
  }],
])
  test(`a saves folder that ${what}: the server says why and stops, instead of leaving the game waiting`, async (t) => {
    const data = tempData();
    t.after(() => fs.rmSync(data, { recursive: true, force: true }));
    breakIt(path.join(data, "saves"));
    await assert.rejects(
      saveServer(data, { downloads: false }).then((s) => s.stop()),
      /the server exited:[^]*Can't start: /,
    );
  });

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
  const misses = path.join(s.backend, "content-misses.json");
  assert.deepEqual(Object.keys(JSON.parse(fs.readFileSync(misses, "utf8"))), ["dlc/Gone.zip"]);
  await s.stop();
  s = await saveServer(data, { downloads: true, origin: cdn.origin });
  assert.equal((await get(s.port, "/dlc/dlc/Gone.zip")).status, 404);
  assert.equal(cdn.count("/simpsons/dlc/Gone.zip"), 1);
  // Not for good: the "not found" may have been a hotel's Wi-Fi. A day later it's asked for again.
  for (const old of [JSON.stringify({ "dlc/Gone.zip": Date.now() - 25 * 3600 * 1000 }), '["dlc/Gone.zip"]' /* as 1.0.x kept it */]) {
    await s.stop();
    fs.writeFileSync(misses, old);
    const before = cdn.count("/simpsons/dlc/Gone.zip");
    s = await saveServer(data, { downloads: true, origin: cdn.origin });
    assert.equal((await get(s.port, "/dlc/dlc/Gone.zip")).status, 404);
    assert.equal(cdn.count("/simpsons/dlc/Gone.zip"), before + 1, old);
  }
});

test("the content's index is always asked for again: without it no game starts", async (t) => {
  const files = {};
  const cdn = await contentServer(files);
  const data = tempData();
  const s = await saveServer(data, { downloads: true, origin: cdn.origin });
  t.after(async () => (await s.stop(), cdn.close(), fs.rmSync(data, { recursive: true, force: true })));
  assert.equal((await get(s.port, "/dlc/dlc/DLCIndex.zip")).status, 404);
  files["/simpsons/dlc/DLCIndex.zip"] = zipLike(3000);
  assert.equal((await get(s.port, "/dlc/dlc/DLCIndex.zip")).status, 200);
});

// A zip with one file, compressed as EA's content server's are.
function zipOf(name, text) {
  const data = Buffer.from(text), body = zlib.deflateRawSync(data), n = Buffer.from(name);
  const head = Buffer.alloc(30);
  head.writeUInt32LE(0x04034b50, 0);
  head.writeUInt16LE(20, 4);
  head.writeUInt16LE(8, 8);
  head.writeUInt32LE(body.length, 18);
  head.writeUInt32LE(data.length, 22);
  head.writeUInt16LE(n.length, 26);
  return Buffer.concat([head, n, body, Buffer.alloc(40)]); // (the central directory isn't read)
}
const pack = (lang, tier, file, platform = "android") =>
  `<Package platform="${platform}" unzip="false" minVersion="4.69.0" tier="${tier}" xml="" type="" ignore="false">
     <LocalDir name="dlc" /><FileSize val="3" /><FileName val="${file}" /><Language val="${lang}" /></Package>`;

test("a language is ready once its files are here, or can be downloaded; otherwise the app starts in English", async (t) => {
  const files = {
    "/simpsons/dlc/DLCIndex.zip": zipOf("DLCIndex.xml", '<MasterDLCIndex><IndexFile index="dlc:DLCIndex-v4.zip" version="4.69.0" /></MasterDLCIndex>'),
    "/simpsons/dlc/DLCIndex-v4.zip": zipOf("DLCIndex-v4.xml", "<DlcIndex>" + [
      pack("en", "all", "a:textpools-en.zip", "all"), pack("es", "ipad3", "v:movie-es.zip"), pack("es", "all", "a:textpools-es.zip", "all"),
      pack("es", "ipad3", "v:movie-ios-es.zip", "ios"), pack("es", "iphone", "v:movie-small-es.zip"), pack("fr", "all", "a:textpools-fr.zip", "all"),
    ].join("\n") + "</DlcIndex>"),
    "/simpsons/a/textpools-es.zip": zipLike(3000),
    "/simpsons/v/movie-es.zip": zipLike(4000),
  };
  const cdn = await contentServer(files);
  const data = tempData();
  let s = await saveServer(data, { downloads: true, origin: cdn.origin });
  t.after(async () => (await s.stop(), cdn.close(), fs.rmSync(data, { recursive: true, force: true })));
  const ask = async (code) => JSON.parse((await get(s.port, "/thumbsons/language/" + code)).body);
  assert.deepEqual(await ask("es"), { ready: true, missing: 1 }, "the texts come first");
  assert.ok(filesUnder(s.dlc).includes("a/textpools-es.zip"));
  assert.deepEqual(await ask("es"), { ready: true, missing: 0 });
  assert.deepEqual(filesUnder(s.dlc).filter((f) => f.includes("-es")), ["a/textpools-es.zip", "v/movie-es.zip"], "not iOS's, nor a phone's");
  assert.deepEqual(await ask("fr"), { ready: false, missing: 1 }, "it can't be had");
  assert.deepEqual(await ask("xx"), { ready: false, missing: 0 }, "no such language");
  await s.stop();
  s = await saveServer(data, { downloads: false });
  assert.deepEqual(await ask("es"), { ready: true, missing: 0 }, "all here: downloads aren't needed");
  fs.rmSync(path.join(s.dlc, "v/movie-es.zip"));
  assert.deepEqual(await ask("es"), { ready: false, missing: 1 }, "downloads off, and a file isn't here");
  fs.rmSync(path.join(s.dlc, "dlc"), { recursive: true });
  assert.deepEqual(await ask("es"), { ready: false, missing: 0 }, "no index");
});

test("a package the content server refuses for now (403) is asked for again, and comes when it can", async (t) => {
  let refuse = true;
  const pkg = zipLike(3000);
  const cdn = await contentServer({
    "/simpsons/dlc/B.zip": (req, res) => {
      res.writeHead(refuse ? 403 : 200, refuse ? {} : { "content-length": pkg.length });
      res.end(refuse ? "not now" : pkg);
    },
  });
  const data = tempData();
  const s = await saveServer(data, { downloads: true, origin: cdn.origin });
  t.after(async () => (await s.stop(), cdn.close(), fs.rmSync(data, { recursive: true, force: true })));
  assert.equal((await get(s.port, "/dlc/dlc/B.zip")).status, 502);
  assert.ok(!fs.existsSync(path.join(s.backend, "content-misses.json")));
  refuse = false;
  const r = await get(s.port, "/dlc/dlc/B.zip");
  assert.equal(r.status, 200);
  assert.ok(r.body.equals(pkg));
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

function getTown(port, id, what = "protoland") {
  return new Promise((resolve, reject) => {
    const req = http.request(
      { host: "127.0.0.1", port, path: `/mh/games/bg_gameserver_plugin/${what}/${id}/`,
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
    const town = run(makeTown("3042000000000077", 12));
    assert.deepEqual([town.code, town.ok, town.level, town.buildings, town.format], [0, true, 12, 3, "plain"]);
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

test("an imported town saved after the game's date is moved to it before it's served, with its donuts", async (t) => {
  const data = tempData();
  const id = "3042000000000057";
  const saves = await playerWithoutTown(data, id);
  const now = Math.floor(Date.now() / 1000);
  const town = landType.fromObject({
    id: "1999000000000002",
    userData: { level: 20 },
    friendData: { lastPlayedTime: now },
    buildingData: [{ building: 1, updateTime: now - 60 }],
    jobData: [{ updateTime: now - 5 }],
  });
  fs.writeFileSync(path.join(saves, ".imported-town.land"), landType.encode(town).finish());
  const currencyType = protobuf.loadSync(path.join(serverDir, "TappedOut.proto")).lookupType("Data.CurrencyData");
  const donuts = currencyType.create({ id: "1999000000000002", vcTotalAwarded: 4321, vcBalance: 4321, createdAt: 1715911362 });
  fs.writeFileSync(path.join(saves, ".imported-town.currency"), currencyType.encode(donuts).finish());
  const s = await saveServer(data, { downloads: false, origin: "" });
  t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
  assert.match(s.output(), /the imported town was saved after the game's date: moved back \d+ days/);
  const served = landType.decode((await getTown(s.port, id)).body);
  const time = await new Promise((resolve, reject) =>
    http.get({ host: "127.0.0.1", port: s.port, path: "/mh/games/lobby/time" }, (res) => {
      let body = "";
      res.on("data", (d) => (body += d));
      res.on("end", () => resolve(Number(/<epochMilliseconds>(\d+)</.exec(body)[1]) / 1000));
    }).on("error", reject),
  );
  assert.ok(Math.abs(Number(served.friendData.lastPlayedTime) - time) < 120, "last played on the game's date");
  assert.equal(Number(served.jobData[0].updateTime) - Number(served.friendData.lastPlayedTime), -5, "and the job with it");
  const c = await getTown(s.port, id, "protocurrency");
  assert.equal(c.status, 200);
  const got = currencyType.decode(c.body);
  assert.equal(got.vcBalance, 4321);
  assert.equal(got.id, id, "the donuts are the player's own");
  assert.ok(!fs.existsSync(path.join(saves, ".imported-town.currency")));
  assert.match(s.output(), /the 4321 donuts imported with the town are now player 3042000000000057's/);
});

// The game signs in without an EA account twice on a first start (by itself, then when the player taps "Tap to play
// anonymously"). Up to 1.0.2 each made a new account, so the next start didn't find the first one's town.
test("signing in anonymously again is the same player", async (t) => {
  const data = tempData();
  const s = await saveServer(data, { downloads: false });
  t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
  const first = JSON.parse((await get(s.port, signIn)).body);
  assert.deepEqual(JSON.parse((await get(s.port, signIn)).body), first);
  const rows = await rowsOf(path.join(data, "saves/users.db"), "SELECT MayhemId FROM UserData");
  assert.equal(rows.length, 1);
});

// A saves folder with these players: [{id, email, level, donuts}], tokens "at-<id>" and codes "ac-<id>".
async function savesWith(data, players) {
  const saves = path.join(data, "saves");
  fs.mkdirSync(saves, { recursive: true });
  const statements = [
    "CREATE TABLE UserData (MayhemId text unique, UserId int unique, UserName text unique, UserEmail text unique, " +
      "UserCred int, UserAccessToken string unique, UserAccessCode string unique, UserRefreshToken string unique, " +
      "SessionId string unique, SessionKey string unique, WholeLandToken string, LandSavePath string, CurrencySavePath string)",
  ];
  const currency = protobuf.loadSync(path.join(serverDir, "TappedOut.proto")).lookupType("Data.CurrencyData");
  players.forEach(({ id, email, level, donuts }, i) => {
    const file = (ext) => path.join(saves, id, id + ext);
    if (level) {
      fs.mkdirSync(path.join(saves, id), { recursive: true });
      fs.writeFileSync(file(".land"), makeTown(id, level));
    }
    if (donuts)
      fs.writeFileSync(file(".currency"), currency.encode(currency.create({ id, vcTotalAwarded: donuts, vcBalance: donuts })).finish());
    statements.push([
      "INSERT INTO UserData (MayhemId, UserId, UserEmail, UserAccessToken, UserAccessCode, LandSavePath, CurrencySavePath) " +
        "VALUES (?, ?, ?, ?, ?, ?, ?)",
      [id, 1000000000001 + i, email ?? null, "at-" + id, "ac-" + id, level ? file(".land") : null, donuts ? file(".currency") : null],
    ]);
  });
  await sql(path.join(saves, "users.db"), statements);
  return { saves, balance: (bytes) => Number(currency.decode(bytes).vcBalance) };
}

const [playerA, playerB, playerC] = ["3042000000000001", "3042000000000002", "3042000000000003"];

test("an anonymous sign-in finds the player who has a town, and never an EA login's", async (t) => {
  const data = tempData();
  await savesWith(data, [{ id: playerA, level: 12 }, { id: playerB }, { id: playerC, email: "someone@example.com", level: 30 }]);
  const s = await saveServer(data, { downloads: false });
  t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
  assert.deepEqual(JSON.parse((await get(s.port, signIn)).body), { code: "ac-" + playerA, lnglv_token: "at-" + playerA });
});

// With two towns (1.0.x could leave one under each of its two accounts), Import and Mods take the one the game opens.
test("whose town the game opens: the same player the sign-in gives, asked without the server", async (t) => {
  const current = (data) => {
    const config = path.join(data, "config.json");
    fs.writeFileSync(config, JSON.stringify({ dataDirectory: path.join(data, "saves") }));
    const run = (script, ...args) => {
      const r = spawnSync(process.execPath, ["src/" + script, args[0], config, ...args.slice(1)], { cwd: serverDir, encoding: "utf8" });
      return JSON.parse(r.stdout || '{"none":true}');
    };
    return { id: run("thumbsons-players.js", "current").id, mods: run("thumbsons-mods.js", "read"), run };
  };
  const data = tempData();
  await savesWith(data, [{ id: playerA, level: 40 }, { id: playerB, level: 3 }, { id: playerC }]);
  const s = await saveServer(data, { downloads: false });
  t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
  assert.equal(JSON.parse((await get(s.port, signIn)).body).code, "ac-" + playerB);
  const two = current(data);
  assert.equal(two.id, playerB);
  assert.deepEqual(two.mods.players.map((p) => p.id), [playerB, playerA], "Mods lists it first");
  const set = two.run("thumbsons-mods.js", "apply", JSON.stringify({ money: 777 }));
  assert.equal(set.id, playerB, "and changes it when no player is named");
  // Nothing on record (a town put there by hand): the only one, or it isn't clear.
  const byHand = tempData();
  t.after(() => fs.rmSync(byHand, { recursive: true, force: true }));
  for (const [id, want] of [[playerA, playerA], [playerB, ""]]) {
    fs.mkdirSync(path.join(byHand, "saves", id), { recursive: true });
    fs.writeFileSync(path.join(byHand, "saves", id, id + ".land"), makeTown(id, 5));
    assert.equal(current(byHand).id, want);
  }
});

test("the other town: found, switched to with its donuts, and back again; an EA login's is never offered", async (t) => {
  const data = tempData();
  const { saves, balance } = await savesWith(data, [
    { id: playerA, level: 40, donuts: 321 },
    { id: playerB, level: 3, donuts: 5 },
    { id: playerC, email: "someone@example.com", level: 60 },
  ]);
  t.after(() => fs.rmSync(data, { recursive: true, force: true }));
  const config = path.join(data, "config.json");
  fs.writeFileSync(config, JSON.stringify({ dataDirectory: saves }));
  const ask = (command) =>
    JSON.parse(spawnSync(process.execPath, ["src/thumbsons-players.js", command, config], { cwd: serverDir, encoding: "utf8" }).stdout);
  const other = ask("other");
  assert.deepEqual([other.id, other.level, other.buildings], [playerA, 40, 3]);
  const before = filesUnder(saves);
  const now = ask("switch");
  assert.deepEqual([now.ok, now.id, now.level], [true, playerB, 40]);
  assert.deepEqual(filesUnder(saves), before, "nothing left over, nothing lost");
  assert.equal(ask("current").id, playerB, "the same player");
  assert.deepEqual([ask("other").id, ask("other").level], [playerA, 3], "the town before is the other one now");
  const s = await saveServer(data, { downloads: false });
  assert.equal(landType.decode((await getTown(s.port, playerB)).body).userData.level, 40);
  assert.equal(balance((await getTown(s.port, playerB, "protocurrency")).body), 321);
  await s.stop();
  assert.equal(ask("switch").level, 3);
  assert.equal(ask("other").level, 40);
  const alone = tempData();
  t.after(() => fs.rmSync(alone, { recursive: true, force: true }));
  const { saves: one } = await savesWith(alone, [{ id: playerA, level: 4 }, { id: playerC, email: "someone@example.com", level: 60 }]);
  fs.writeFileSync(config, JSON.stringify({ dataDirectory: one }));
  assert.equal(ask("other").id, "");
  assert.match(ask("switch").error, /no other town/);
});

test("logging out of an EA login goes back to the player there was", async (t) => {
  const data = tempData();
  await savesWith(data, [{ id: playerA, level: 12 }, { id: playerB, email: "someone@example.com" }]);
  const s = await saveServer(data, { downloads: false });
  t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
  const r = await fetch(`http://127.0.0.1:${s.port}/connect/token?grant_type=remove_authenticator`, { method: "POST" });
  assert.equal((await r.json()).access_token, "at-" + playerA);
  assert.equal((await rowsOf(path.join(data, "saves/users.db"), "SELECT MayhemId FROM UserData")).length, 2);
});

test("a town left under the other account by 1.0.x comes along, with its donuts", async (t) => {
  const data = tempData();
  const { saves, balance } = await savesWith(data, [{ id: playerA, level: 7, donuts: 321 }, { id: playerB }]);
  const s = await saveServer(data, { downloads: false });
  t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
  const r = await getTown(s.port, playerB);
  assert.equal(r.status, 200, s.output());
  const served = landType.decode(r.body);
  assert.deepEqual([served.id, served.userData.level], [playerB, 7]);
  assert.equal(balance((await getTown(s.port, playerB, "protocurrency")).body), 321);
  assert.deepEqual(filesUnder(saves), [`${playerB}/${playerB}.currency`, `${playerB}/${playerB}.land`, "users.db"]);
  assert.match(s.output(), /player 3042000000000001's town is now player 3042000000000002's/);
  assert.equal((await getTown(s.port, playerA)).status, 200, "asked for as the old account, it follows again");
});

test("a town is never taken from an EA login, or when it isn't clear whose it is", async (t) => {
  for (const players of [
    [{ id: playerA, email: "someone@example.com", level: 7 }, { id: playerC }],
    [{ id: playerA, level: 7 }, { id: playerB, level: 9 }, { id: playerC }],
    [{ id: playerA, level: 7 }, { id: playerC, email: "someone@example.com" }],
  ]) {
    const data = tempData();
    const { saves } = await savesWith(data, players);
    const before = filesUnder(saves);
    const s = await saveServer(data, { downloads: false });
    t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
    assert.equal((await getTown(s.port, playerC)).status, 404);
    assert.deepEqual(filesUnder(saves), before);
  }
});

test("donuts work before the town is first saved, whichever the game asks first", async (t) => {
  const extra = protobuf.loadSync(path.join(serverDir, "TappedOut.proto")).lookupType("Data.ExtraLandMessage");
  for (const first of ["protocurrency", "extraLandUpdate"]) {
    const data = tempData();
    const { balance } = await savesWith(data, [{ id: playerA }]);
    const s = await saveServer(data, { downloads: false });
    t.after(async () => (await s.stop(), fs.rmSync(data, { recursive: true, force: true })));
    if (first === "extraLandUpdate") {
      const r = await within(5000, fetch(`http://127.0.0.1:${s.port}/mh/games/bg_gameserver_plugin/extraLandUpdate/${playerA}/protoland/`, {
        method: "POST",
        headers: { "content-type": "application/x-protobuf", nucleus_token: "at-" + playerA },
        body: extra.encode(extra.create({ currencyDelta: [{ id: 1, amount: 25 }] })).finish(),
      }), () => "no answer to the donuts update:\n" + s.output());
      assert.equal(r.status, 200);
    }
    const r = await within(5000, getTown(s.port, playerA, "protocurrency"), () => "no answer to the donuts request:\n" + s.output());
    assert.equal(r.status, 200);
    assert.equal(balance(r.body), first === "extraLandUpdate" ? 25 : 0);
  }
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
