// Tests "Clear all junk" (src/thumbsons-mods.js in the save server: clear and unclear) on made-up towns: the server's
// copy and the game's own two, which may differ. Nothing goes over the network.
//
//   node --test host/tests/clear_junk.test.mjs
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const serverDir = path.resolve(process.env.THUMBSONS_SERVER_DIR || path.join(repo, "third_party/gameserver-reborn"));
const load = (f) => import(pathToFileURL(path.join(serverDir, "src", f)).href);
const { clear, unclear, read, JUNK } = await load("thumbsons-mods.js");
const { landType } = await load("thumbsons-save.js");
const Land = await landType();

const ID = "3042000000000091";
const HOUSE = 1000, PINE = 1033, VEIN = 250513; // a building, a bought shrub (also in the game's junk group) and a donut vein: they stay
const kinds = [HOUSE, 1026, 1034, PINE, 1035, 1036, VEIN, 1037, 1026, HOUSE];
const town = ({ buildings = kinds, quests = [{ questID: 6, questState: 5, timesCompleted: 1 }], money = 1000 } = {}) =>
  Land.fromObject({
    id: ID,
    userData: { level: 12, money },
    innerLandData: { nextInstanceID: 500, numBuildings: buildings.length },
    buildingData: buildings.map((building, i) => ({ header: { id: 100 + i }, building, creationTime: 1702310098 + i, positionX: i, positionY: 2 * i, buildState: 5 })),
    questData: quests,
  });

// A data folder with the town's three copies; `local` and `older` are the game's own.
function folder(t, server, local = server, older = local) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "thumbsons-junk-"));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  const config = { dataDirectory: path.join(dir, "saves"), thumbsonsGameSaves: path.join(dir, "game") };
  fs.mkdirSync(path.join(config.dataDirectory, ID), { recursive: true });
  fs.mkdirSync(config.thumbsonsGameSaves);
  const encode = (land) => Buffer.from(Land.encode(land).finish());
  fs.writeFileSync(path.join(config.dataDirectory, ID, `${ID}.land`), encode(server));
  for (const [name, land] of [[ID, local], [`${ID}B`, older]]) {
    const body = encode(land), head = Buffer.alloc(12);
    head.writeUInt32LE(1702330000, 0);
    head.writeUInt32LE(body.length, 8);
    fs.writeFileSync(path.join(config.thumbsonsGameSaves, name), Buffer.concat([head, body]));
  }
  const files = [path.join(config.dataDirectory, ID, `${ID}.land`), path.join(config.thumbsonsGameSaves, ID), path.join(config.thumbsonsGameSaves, `${ID}B`)];
  const bytes = () => files.map((f) => fs.readFileSync(f).toString("hex"));
  const lands = () => files.map((f, i) => Land.decode(fs.readFileSync(f).subarray(i ? 12 : 0)));
  return { config, files, bytes, lands };
}

test("every piece goes from every copy, and nothing else changes", async (t) => {
  const f = folder(t, town());
  const before = f.lands()[0].buildingData.filter((b) => !JUNK.has(b.building)).map((b) => Land.encode(Land.create({ buildingData: [b] })).finish());
  const r = await clear(f.config);
  assert.equal(r.cleared, 6);
  assert.deepEqual(r.removed.map((x) => x.copies), [["server", ID, `${ID}B`]], "the same pieces are kept once");
  for (const land of f.lands()) {
    assert.deepEqual(land.buildingData.map((b) => b.building), [HOUSE, PINE, VEIN, HOUSE]);
    assert.deepEqual(land.buildingData.map((b) => Land.encode(Land.create({ buildingData: [b] })).finish()), before);
    assert.equal(land.innerLandData.numBuildings, 4);
    assert.equal(land.innerLandData.nextInstanceID, 500);
    assert.equal(land.userData.money, 1000);
  }
  const p = (await read(f.config)).players[0];
  assert.deepEqual([p.junk, p.tutorial], [0, false]);
});

test("undo puts every copy back byte for byte, copies that differ too", async (t) => {
  const f = folder(t, town(), town({ money: 900 }), town({ buildings: [1026, ...kinds, 1037], money: 800 }));
  const before = f.bytes();
  const r = await clear(f.config);
  assert.equal(r.removed.length, 2, "the older copy had other pieces");
  assert.notDeepEqual(f.bytes(), before);
  assert.equal((await unclear(f.config, JSON.parse(JSON.stringify(r.removed)), r.id)).restored, 6);
  assert.deepEqual(f.bytes(), before);
});

test("a town that is all junk, and a copy with none", async (t) => {
  const f = folder(t, town({ buildings: [1026, 1037] }), town({ buildings: [HOUSE] }));
  const before = f.bytes();
  const r = await clear(f.config);
  assert.equal(r.cleared, 2);
  assert.deepEqual(f.bytes().slice(1), before.slice(1), "nothing to take: not written");
  await unclear(f.config, r.removed, r.id);
  assert.deepEqual(f.bytes(), before);
});

test("refused, with nothing written: the tutorial, no junk, no town", async (t) => {
  for (const quests of [[], [{ questID: 0, questState: 5, timesCompleted: 1 }], [{ questID: 6, questState: 3 }]]) {
    const f = folder(t, town({ quests })), before = f.bytes();
    assert.equal((await read(f.config)).players[0].tutorial, true);
    await assert.rejects(clear(f.config), /tutorial still needs/);
    assert.deepEqual(f.bytes(), before);
  }
  const none = folder(t, town({ buildings: [HOUSE, PINE] })), before = none.bytes();
  await assert.rejects(clear(none.config), /no junk/);
  assert.deepEqual(none.bytes(), before);
  await assert.rejects(clear(none.config, "42"), /no town for player 42/);
});

test("undo refuses a town or a record that isn't as clear left it", async (t) => {
  const f = folder(t, town());
  const { removed, id } = await clear(f.config);
  const after = f.bytes();
  await assert.rejects(unclear(f.config, [], id), /nothing to put back/);
  await assert.rejects(unclear(f.config, [{ ...removed[0], at: removed[0].at.slice(1) }], id), /isn't as it was/);
  await assert.rejects(unclear(f.config, [{ ...removed[0], at: [...removed[0].at].reverse() }], id), /isn't as it was/);
  assert.deepEqual(f.bytes(), after);
  const built = f.lands()[0];
  built.buildingData.push(built.buildingData[0]);
  fs.writeFileSync(f.files[0], Land.encode(built).finish());
  const now = f.bytes();
  await assert.rejects(unclear(f.config, removed, id), /isn't as it was after/);
  assert.deepEqual(f.bytes(), now);
});
