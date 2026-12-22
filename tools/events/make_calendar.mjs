#!/usr/bin/env node
// Makes the save server's event calendar from its event list.
//
//   node tools/events/make_calendar.mjs [--index DLCINDEX.xml] [--scripts GAMESCRIPTS] [SERVER]
//                                                                         SERVER: third_party/gameserver-reborn
//
// --index: the game's content index (unzipped from a data folder's backend/dlc/dlc/DLCIndex-*.zip). Events with no
// package named for them there get "packaged": false, and Automatic leaves them out: the game may not have them.
// Without --index, the flags already in the calendar are kept.
//
// --scripts: the game's scripts package, unzipped (gamescripts-*.zip in the same folder). Each event's
// <event>_spendables.xml lists its own currencies (its prize track's, its tokens); the calendar keeps their types,
// with a plain label of ours, for the Mods window: "currencies": [{"type", "label"}]. Counters an event keeps for
// itself (totals, scores, things tapped) are left out. Without --scripts, the currencies already in the calendar are
// kept.
//
// The server's list (src/routes/dashboardRoutes/assets/events.json) has every date the game's events used: thousands
// of markers, one per act, store item and reminder. The calendar keeps one line per event: when it ran, which season
// it belongs to, and a plain name to show. src/thumbsons-events.js reads it to choose the event for today's date.
//
// Each event runs from its <Name>_Start marker (or its first marker) to its <Name>_End marker, or else to its last
// marker within 75 days (kill dates and reminders aside). A few old events have a stray marker a year away; the
// 75 days leave it out. The list names some events for the year after they began (xmas2016 began in December 2015):
// the calendar names each by the year it began, the year the game's clock is set to. host/tests/server_events.test.mjs
// checks the result.
import fs from "fs";
import path from "path";
import { fileURLToPath } from "url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..", "..");
const args = process.argv.slice(2);
const indexAt = args.indexOf("--index");
const indexPath = indexAt >= 0 ? args.splice(indexAt, 2)[1] : null;
const scriptsAt = args.indexOf("--scripts");
const scriptsPath = scriptsAt >= 0 ? args.splice(scriptsAt, 2)[1] : null;
const server = path.resolve(args[0] || path.join(root, "third_party", "gameserver-reborn"));
const listPath = path.join(server, "src/routes/dashboardRoutes/assets/events.json");
const outPath = path.join(server, "src/thumbsons-calendar.json");

const DAY = 86400;
const MAX_DAYS = 75;

// The seasons, in the order the launcher shows them, and how an event's id says which one it is.
export const seasons = [
  ["newyear", "New Year", /^newyears?\d|^nyme/],
  ["valentines", "Valentine's", /^valentines|^loveandwar$/],
  ["spring", "Spring", /^steaster$|^springcleaning$/],
  ["pride", "Pride", /^pride/],
  ["summer", "Summer", /^july4th|^julyfourth|^summergames|^summerofourdiscontent$/],
  ["halloween", "Halloween", /^thoh(?!.*tie)|^halloween/],
  ["thanksgiving", "Thanksgiving", /^thanksgiving|^coldturkey$|^blargsgiving$/],
  ["christmas", "Christmas", /^xmas(?!.*(teaser|promo|tiein|takedown))\d|^abesintoyland$|^holidaysoffuturepast$/],
];

// Markers that aren't the event being played: they don't stretch its window.
const notPlay = /kill|reminder|promo_?end|takedown/i;
// Events kept only in "All events": teasers, promos, tie-ins and other short add-ons.
const hidden = /teaser|promo|tiein|tie_in|takedown|^firsttimemtx$|^22for30$|^economy$/;

function window(id, markers) {
  const sorted = [...markers].sort((a, b) => a.timestamp - b.timestamp);
  const starts = sorted.filter((m) => /(^|_)start(date)?$/i.test(m.raw_name) && !/_merch_/i.test(m.raw_name));
  // The event's own start: the earliest *_Start, or else its first marker.
  let start = (starts[0] ?? sorted[0]).timestamp;
  const plays = sorted.filter((m) => !notPlay.test(m.raw_name) && m.timestamp >= start - 7 * DAY);
  let end = start;
  const own = sorted.find((m) => /^[^_]+_End$/i.test(m.raw_name) && m.timestamp > start && m.timestamp <= start + 150 * DAY);
  if (own) end = own.timestamp;
  else for (const m of plays) if (m.timestamp <= start + MAX_DAYS * DAY) end = Math.max(end, m.timestamp);
  if (end - start < DAY) end = start + 14 * DAY; // a one-day marker (a character drop): two weeks to show it
  return [start, end];
}

function seasonOf(id) {
  for (const [key, , re] of seasons) if (re.test(id)) return key;
  return "story";
}

// "SummerOfOurDiscontent_Start" -> "Summer Of Our Discontent"; the id when no marker names it better.
function nameOf(id, markers, season, year) {
  if (season !== "story") return `${seasons.find(([k]) => k === season)[1]} ${year}`;
  const counts = {};
  for (const m of markers) {
    const prefix = m.raw_name.split("_")[0];
    counts[prefix] = (counts[prefix] ?? 0) + 1;
  }
  const best = Object.entries(counts).sort((a, b) => b[1] - a[1])[0]?.[0] ?? id;
  return best
    .replace(/([a-z])([A-Z])/g, "$1 $2")
    .replace(/([A-Z]+)([A-Z][a-z])/g, "$1 $2")
    .replace(/(\D)(\d)/g, "$1 $2")
    .trim();
}

// An event's currencies, from its spendables file's <SpendableCurrency Type="..." name="..."> entries. The labels are
// ours and plain ("Act 2 currency", "Tokens"); one the entry's name doesn't place is "Event item 1", "Event item 2"...
// (the game's own names for them stay in the game).
const counter = /total|tapped|exchanges|turnins|region|reward|score|multiplier|count|tracker/i;
export function currenciesOf(xml, id) {
  const found = [...xml.matchAll(/<SpendableCurrency\b[^>]*?\bType="(\d+)"[^>]*?\bname="([^"]*)"/g)].map((m) => ({
    type: Number(m[1]),
    name: m[2],
  }));
  const acts = found.some((c) => /Act\d+PrizeTrackCurrency$|PrizeTrackAct\d+Currency$/i.test(c.name));
  const out = [];
  let items = 0;
  for (const c of found) {
    if (counter.test(c.name)) continue;
    if (/ActivePrizeTrack/i.test(c.name) && acts) continue; // the act on now, beside the acts' own
    let label = currencyLabel(c.name, id) ?? `Event item ${++items}`;
    for (let n = 2; out.some((o) => o.label === label); n++) label = `${currencyLabel(c.name, id)} ${n}`;
    out.push({ type: c.type, label });
  }
  return out;
}

function currencyLabel(name, id) {
  const rest = name.replace(new RegExp("^" + id.replace(/[^a-z0-9]/gi, ""), "i"), "").replace(/^[_\d]+/, "");
  const act = rest.match(/Act(\d+)PrizeTrackCurrency$|PrizeTrackAct(\d+)Currency$|^PT(\d+)(?:Currency)?$|^PrizeTrack(\d+)$|_Act(\d+)$/i);
  if (act) return `Act ${act.slice(1).find((x) => x)} currency`;
  if (/ActivePrizeTrack/i.test(rest)) return "Prize track currency";
  if (/MysteryBox/i.test(rest)) return "Mystery box tokens";
  if (/CraftingXP/i.test(rest)) return "Crafting XP";
  if (/Crafting/i.test(rest)) return "Crafting currency";
  if (/Token$/i.test(rest)) return "Tokens";
  if (/^(?:[A-Za-z]+\d*_)?Currency$/i.test(rest)) return "Event currency";
  return null;
}

// Names for story events whose markers name them badly.
const names = { tstote: "Farewell", tmdg: "Tis The Season" };

export function makeCalendar(list, packages = null, previous = null, scripts = null) {
  const events = [];
  for (const [id, markers] of Object.entries(list)) {
    if (!Array.isArray(markers) || markers.length === 0) continue;
    const [start, end] = window(id, markers);
    const year = new Date(start * 1000).getUTCFullYear();
    const season = seasonOf(id);
    events.push({
      id,
      name: names[id] ? `${names[id]} ${year}` : nameOf(id, markers, season, year),
      season,
      year,
      start,
      end,
      hidden: hidden.test(id) || undefined,
      packaged: packages
        ? packages.some((p) => p.includes(id.replace(/[^a-z0-9]/gi, "").toLowerCase())) ? undefined : false
        : previous?.events?.find((e) => e.id === id)?.packaged,
      currencies: scripts ? scripts(id) : previous?.events?.find((e) => e.id === id)?.currencies,
    });
  }
  events.sort((a, b) => a.start - b.start || a.id.localeCompare(b.id));
  // Two seasonal events of one season in the same year (a short one beside the main one): the shorter is hidden, so
  // "Halloween 2015" means one event.
  for (const e of events) {
    if (e.season === "story" || e.hidden) continue;
    const twin = events.find((o) => o !== e && !o.hidden && o.season === e.season && o.year === e.year);
    if (twin && twin.end - twin.start > e.end - e.start) e.hidden = true;
  }
  return {
    about:
      "Made by tools/events/make_calendar.mjs from events.json. Times are seconds since 1970 (UTC). " +
      "season 'story' = not a holiday.",
    seasons: seasons.map(([key, label]) => ({ key, label })),
    events,
  };
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const list = JSON.parse(fs.readFileSync(listPath, "utf8"));
  const packages = indexPath
    ? [...fs.readFileSync(indexPath, "utf8").matchAll(/FileName val="([^":]*)/g)].map((m) =>
        m[1].replace(/[^a-z0-9]/gi, "").toLowerCase(),
      )
    : null;
  const previous = fs.existsSync(outPath) ? JSON.parse(fs.readFileSync(outPath, "utf8")) : null;
  const scripts = scriptsPath
    ? (id) => {
        const file = path.join(scriptsPath, `${id}_spendables.xml`);
        if (!fs.existsSync(file)) return undefined;
        const c = currenciesOf(fs.readFileSync(file, "utf8"), id);
        return c.length ? c : undefined;
      }
    : null;
  const calendar = makeCalendar(list, packages, previous, scripts);
  fs.writeFileSync(outPath, JSON.stringify(calendar, null, 1) + "\n");
  const shown = calendar.events.filter((e) => !e.hidden);
  const unpackaged = calendar.events.filter((e) => e.packaged === false).length;
  const withCurrencies = calendar.events.filter((e) => e.currencies).length;
  console.log(
    `${calendar.events.length} events (${shown.length} shown, ${unpackaged} without packages, ` +
      `${withCurrencies} with currencies) -> ` +
      path.relative(root, outPath),
  );
}
