#pragma once
// The launcher (it opens on every start) and Manage The Thumbsons: pages of our own, shown in a web view that loads
// nothing from the web (mac_ui.mm). They look like a game launcher: a big picture fills the window, the page sits on
// dark glass over it, and the next thing to do is the big button at the bottom right (Install, then Play). The picture
// is drawn below, by scene(): an original drawing of a donut. No game names or art here.
// A page sends {do: ...} messages to window.webkit.messageHandlers.thumbsons; the window answers by calling the
// page's functions.

namespace UiPages {

const char* const kStyle = R"CSS(
:root{color-scheme:dark;--fg:#fff;--muted:rgba(255,255,255,.75);--faint:rgba(255,255,255,.54);--line:rgba(255,255,255,.14);--glass:rgba(12,16,28,.66);--go:#28a952;--go-hi:#34c463;--bad:#ff7b72;--ok:#6ee39a}
*{box-sizing:border-box}
html,body{margin:0;height:100%;overflow:hidden;background:#0b1020;color:var(--fg);font:13px/1.45 -apple-system,BlinkMacSystemFont,sans-serif;-webkit-user-select:none;cursor:default}
.page{position:absolute;inset:0}
#art,#art svg{position:absolute;inset:0;width:100%;height:100%;display:block}
.shade{position:absolute;inset:0;background:linear-gradient(90deg,rgba(6,9,18,.78) 0%,rgba(6,9,18,.48) 34%,rgba(6,9,18,0) 50%),linear-gradient(180deg,rgba(6,9,18,.32) 0%,rgba(6,9,18,0) 22%)}
.manage .shade{background:linear-gradient(180deg,rgba(6,9,18,.55) 0%,rgba(6,9,18,.22) 34%,rgba(6,9,18,.5) 100%)}
.brand{position:absolute;left:44px;right:44px;top:48px}
.brand .name{margin:0;font:800 58px/1 ui-rounded,"SF Pro Rounded",-apple-system,sans-serif;letter-spacing:-1.5px;text-shadow:0 3px 24px rgba(0,0,0,.35)}
.brand .tag{margin-top:8px;font-size:16px;color:rgba(255,255,255,.88);text-shadow:0 1px 10px rgba(0,0,0,.45)}
.manage .brand{left:40px;top:44px}
.manage .brand .name{font-size:40px;letter-spacing:-1px}
.manage .brand .tag{margin-top:6px;font-size:14px}
h1{font-size:21px;font-weight:650;margin:0 0 6px}
h2{font-size:15px;font-weight:600;margin:0 0 4px}
p{margin:6px 0;color:var(--muted)}
.small{font-size:12px;color:var(--faint)}
.problem{color:var(--bad);font-weight:500}
.setup main{position:absolute;left:44px;top:162px;width:470px;bottom:116px;display:flex;flex-direction:column}
.setup main>section,.card{background:var(--glass);-webkit-backdrop-filter:blur(18px) saturate(1.4);backdrop-filter:blur(18px) saturate(1.4);border:1px solid var(--line);border-radius:16px;box-shadow:0 18px 50px rgba(0,0,0,.32)}
.setup main>section{padding:20px 22px;max-height:100%;overflow:auto}
.zone{margin:14px 0 10px;border:2px dashed rgba(255,255,255,.34);border-radius:12px;padding:18px 16px;text-align:center;background:rgba(255,255,255,.05);cursor:pointer;transition:background .15s,border-color .15s}
.zone:hover{background:rgba(255,255,255,.1)}
.zone.over{border-color:var(--go-hi);background:rgba(52,196,99,.16)}
.zone b{display:block;font-size:16px;font-weight:600}
.zone span{display:block;margin-top:5px;color:var(--muted);font-size:12.5px}
ol.steps{margin:10px 0 0;padding:9px 12px 9px 30px;background:rgba(0,0,0,.26);border-radius:10px;max-height:158px;overflow:auto;font-size:12px;color:var(--muted)}
ol.steps li{margin:2px 0}
ol.steps li:last-child{color:var(--fg)}
ol.steps li.problem{color:var(--bad)}
.gear{position:absolute;top:50px;right:44px;z-index:5;display:flex;align-items:center;gap:7px;padding:6px 14px;border-radius:99px;border:1px solid rgba(255,255,255,.22);background:rgba(7,10,19,.35);-webkit-backdrop-filter:blur(12px);backdrop-filter:blur(12px);color:rgba(255,255,255,.88);font-size:12.5px}
.gear:hover{background:rgba(7,10,19,.55);color:#fff}
.facts{margin-top:14px;border-top:1px solid var(--line)}
.facts>div{display:flex;align-items:center;gap:12px;min-height:44px;border-bottom:1px solid var(--line)}
.facts span{flex:0 0 100px;color:var(--faint)}
.facts b{flex:1;font-weight:500}
.facts button{padding:4px 12px;font-size:12px}
section>label{margin-top:14px}
label{display:flex;gap:9px;align-items:flex-start;margin-top:8px;color:var(--fg)}
input[type=checkbox]{accent-color:var(--go-hi);width:15px;height:15px;margin:1px 0 0;flex:0 0 auto}
button{font:inherit;font-size:12.5px;padding:6px 14px;border-radius:8px;border:1px solid rgba(255,255,255,.18);background:rgba(255,255,255,.1);color:#fff;cursor:pointer}
button:hover{background:rgba(255,255,255,.18)}
button:disabled{opacity:.45;cursor:default}
.buttons{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-top:8px}
.bar{position:absolute;left:0;right:0;bottom:0;height:96px;display:flex;align-items:center;gap:28px;padding:0 28px 0 44px;background:rgba(7,10,19,.8);-webkit-backdrop-filter:blur(20px) saturate(1.3);backdrop-filter:blur(20px) saturate(1.3);border-top:1px solid rgba(255,255,255,.08)}
.manage .bar{padding-left:40px}
.bar .info{flex:1;min-width:0}
.bar .status{font-size:15px;font-weight:600}
.track{position:relative;margin-top:10px;height:8px;border-radius:4px;background:rgba(255,255,255,.14);overflow:hidden}
.track .fill{position:absolute;left:0;top:0;bottom:0;width:0;border-radius:4px;background:var(--go-hi)}
.track.done .fill{width:100%}
.track.bad .fill{width:100%;background:var(--bad);opacity:.7}
/* busy: stripes that move, as launchers show work of unknown length; they still read as busy when standing still */
.track.busy .fill{width:100%;background-color:rgba(52,196,99,.6);background-image:linear-gradient(-45deg,rgba(255,255,255,.3) 25%,transparent 25%,transparent 50%,rgba(255,255,255,.3) 50%,rgba(255,255,255,.3) 75%,transparent 75%);background-size:16px 16px}
@media (prefers-reduced-motion:no-preference){.track.busy .fill{animation:stripes .8s linear infinite}}
@keyframes stripes{from{background-position:0 0}to{background-position:16px 0}}
button.big{flex:0 0 auto;width:236px;height:58px;padding:0;border:0;border-radius:12px;background:var(--go);color:#fff;font:800 19px/1 ui-rounded,"SF Pro Rounded",-apple-system,sans-serif;letter-spacing:2px;text-transform:uppercase;box-shadow:inset 0 1px 0 rgba(255,255,255,.3),0 8px 26px rgba(40,169,82,.38)}
button.big:hover{background:var(--go-hi)}
button.big:active{transform:translateY(1px)}
button.big:disabled{background:rgba(255,255,255,.13);color:rgba(255,255,255,.55);box-shadow:none}
#drop{position:absolute;inset:12px;border:3px dashed var(--go-hi);border-radius:18px;background:rgba(8,30,18,.8);-webkit-backdrop-filter:blur(8px);backdrop-filter:blur(8px);display:flex;align-items:center;justify-content:center;font:800 26px ui-rounded,-apple-system,sans-serif;letter-spacing:.5px;opacity:0;pointer-events:none;transition:opacity .15s}
#drop.on{opacity:1}
.manage main{position:absolute;left:40px;right:40px;top:134px;bottom:112px}
.manage #all{display:grid;grid-template-columns:1.08fr 1fr;grid-template-rows:auto 1fr;gap:14px;height:100%}
.card{padding:15px 18px;display:flex;flex-direction:column;min-height:0;overflow:auto}
.card.tall{grid-row:span 2}
.card p{margin:4px 0}
.card ol.steps{flex:1;min-height:40px;max-height:none}
.ellipsis{white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.list{flex:1;min-height:60px;overflow:auto;margin:8px -4px;padding:0 4px}
.row{display:flex;align-items:center;gap:10px;padding:5px 0;border-top:1px solid rgba(255,255,255,.08)}
.row:first-child{border-top:0}
.row span{flex:1}
.row .size{flex:0 0 auto;color:var(--faint);font-size:12px}
.row button{padding:3px 11px;font-size:12px}
.bar .help h2{margin:0;font-size:12px;font-weight:600;color:var(--faint);letter-spacing:.3px}
.bar .help .buttons{margin-top:6px}
.bar .help .small{display:block;margin-top:6px}
[hidden]{display:none!important}
)CSS";

const char* const kCommon = R"JS(
const post = (m) => window.webkit.messageHandlers.thumbsons.postMessage(m);
const $ = (id) => document.getElementById(id);
function show(id) { for (const s of document.querySelectorAll('main > section')) s.hidden = s.id !== id; }
function gb(b) { return b >= 1e9 ? (b / 1e9).toFixed(1).replace(/\.0$/, '') + ' GB' : Math.max(1, Math.round(b / 1e6)) + ' MB'; }

// A backup's name (2026-12-14_15-59-40) as a date and time to show.
function when(name) {
  const m = /^(\d{4})-(\d\d)-(\d\d)_(\d\d)-(\d\d)-(\d\d)/.exec(name);
  if (!m) return name;
  const d = new Date(+m[1], m[2] - 1, +m[3], +m[4], +m[5], +m[6]);
  return d.toLocaleString('en', {weekday: 'short', month: 'short', day: 'numeric', hour: 'numeric', minute: '2-digit'});
}

// The picture behind a page: one big donut, pink icing and sprinkles, on a burst of light. An original drawing, made
// here the same way every time: 'launch' in daylight blue, 'manage' after dark. The page's glass covers its left side
// and its bottom, so the donut sits right of the middle.
function scene(mode) {
  const night = mode === 'manage';
  const W = 1600, H = 1000, cx = 1168, cy = 452, R = 352, o = [];
  let seed = 20261214;
  const rnd = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
  const f = (n) => n.toFixed(1);
  const bg = night ? ['#7d5fcb', '#382878', '#120c2e'] : ['#a6e6ff', '#47a6ee', '#1a49a8'];
  const tones = ['#ffffff', '#ffd93d', '#6fd3ff', '#7ee8a1', '#ff9b4a', '#b48cff', '#ff5f7e'];
  o.push(`<svg viewBox="0 0 ${W} ${H}" preserveAspectRatio="xMidYMax slice" xmlns="http://www.w3.org/2000/svg" aria-hidden="true"><defs>`);
  o.push(`<radialGradient id="bg" gradientUnits="userSpaceOnUse" cx="${cx}" cy="${cy}" r="1350"><stop offset="0" stop-color="${bg[0]}"/>` +
         `<stop offset=".36" stop-color="${bg[1]}"/><stop offset="1" stop-color="${bg[2]}"/></radialGradient>`);
  o.push(`<radialGradient id="glow"><stop offset="0" stop-color="#fff" stop-opacity="${night ? 0.26 : 0.5}"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></radialGradient>`);
  o.push(`<radialGradient id="dough" gradientUnits="userSpaceOnUse" cx="0" cy="0" r="${R}"><stop offset=".33" stop-color="#8f4f24"/>` +
         `<stop offset=".45" stop-color="#c98443"/><stop offset=".65" stop-color="#f4bb78"/><stop offset=".86" stop-color="#df9952"/>` +
         `<stop offset="1" stop-color="#a9642f"/></radialGradient>`);
  o.push(`<linearGradient id="light" gradientUnits="userSpaceOnUse" x1="${-R}" y1="${-R}" x2="${R}" y2="${R}"><stop offset="0" stop-color="#fff" stop-opacity=".28"/>` +
         `<stop offset=".5" stop-color="#fff" stop-opacity="0"/><stop offset="1" stop-color="#000" stop-opacity=".28"/></linearGradient>`);
  o.push(`<linearGradient id="icing" gradientUnits="userSpaceOnUse" x1="${-R}" y1="${-R}" x2="${R}" y2="${R}"><stop offset="0" stop-color="#ffc2de"/>` +
         `<stop offset=".45" stop-color="#ff80b9"/><stop offset="1" stop-color="#e2478c"/></linearGradient>`);
  o.push(`<filter id="soft" x="-30%" y="-30%" width="160%" height="160%"><feGaussianBlur stdDeviation="26"/></filter>`);
  o.push(`<filter id="haze" x="-50%" y="-50%" width="200%" height="200%"><feGaussianBlur stdDeviation="4"/></filter>`);
  o.push(`<filter id="sheen" x="-20%" y="-20%" width="140%" height="140%"><feGaussianBlur stdDeviation="7"/></filter></defs>`);
  o.push(`<rect width="${W}" height="${H}" fill="url(#bg)"/>`);
  let rays = '';  // every other one of 56 wedges around the donut is lighter
  for (let i = 0; i < 56; i += 2) {
    const a = (i / 56) * 2 * Math.PI, b = ((i + 1) / 56) * 2 * Math.PI;
    rays += `M${cx} ${cy}L${f(cx + 2400 * Math.cos(a))} ${f(cy + 2400 * Math.sin(a))}L${f(cx + 2400 * Math.cos(b))} ${f(cy + 2400 * Math.sin(b))}Z`;
  }
  o.push(`<path d="${rays}" fill="#fff" opacity="${night ? 0.045 : 0.085}"/><circle cx="${cx}" cy="${cy}" r="${R * 1.9}" fill="url(#glow)"/>`);
  const capsule = (x, y, len, wid, ang, fill, extra) => `<rect x="${f(-len / 2)}" y="${f(-wid / 2)}" width="${f(len)}" height="${f(wid)}" ` +
    `rx="${f(wid / 2)}" fill="${fill}" transform="translate(${f(x)} ${f(y)}) rotate(${f(ang)})"${extra || ''}/>`;
  let floating = '';  // big sprinkles out of focus around it
  for (let n = 0, tries = 0; n < 16 && tries < 600; tries++) {
    const x = 900 + rnd() * (W - 900), y = rnd() * H * 0.82;  // well right of the title and the page's glass
    if (Math.hypot(x - cx, y - cy) < R + 80) continue;
    n++;
    floating += capsule(x, y, 62 + rnd() * 46, 20 + rnd() * 8, rnd() * 180, tones[Math.floor(rnd() * tones.length)],
                        ` opacity="${(0.5 + rnd() * 0.35).toFixed(2)}" filter="url(#haze)"`);
  }
  o.push(floating);
  // The donut, tipped a little towards you: drawn round about (0, 0), then turned and squashed into place.
  const T = `translate(${cx} ${cy}) rotate(-16) scale(1 .88)`;
  const ring = (a, b) => `M${a} 0A${a} ${a} 0 1 0 ${-a} 0A${a} ${a} 0 1 0 ${a} 0ZM${b} 0A${b} ${b} 0 1 0 ${-b} 0A${b} ${b} 0 1 0 ${b} 0Z`;
  o.push(`<g transform="translate(30 78)"><path d="${ring(R, R * 0.34)}" transform="${T}" fill="#000" fill-rule="evenodd" opacity="${night ? 0.55 : 0.32}" filter="url(#soft)"/></g>`);
  o.push(`<g transform="${T}"><path d="${ring(R, R * 0.34)}" fill="url(#dough)" fill-rule="evenodd"/><path d="${ring(R, R * 0.34)}" fill="url(#light)" fill-rule="evenodd"/>`);
  const drips = [[0.35, 26, 0.09], [1.2, 18, 0.07], [1.95, 30, 0.1], [2.75, 16, 0.06], [3.5, 24, 0.08], [4.35, 20, 0.07], [5.05, 28, 0.1], [5.8, 14, 0.06]];
  const outer = (t) => R * 0.86 * (1 + 0.028 * Math.sin(5 * t + 0.6) + 0.018 * Math.sin(8 * t + 2.1) + 0.01 * Math.sin(13 * t + 0.4)) +
    drips.reduce((sum, [a, h, w]) => { const d = Math.min(Math.abs(t - a), 2 * Math.PI - Math.abs(t - a)); return sum + h * Math.exp(-((d / w) ** 2)); }, 0);
  const inner = (t) => R * 0.45 * (1 + 0.05 * Math.sin(4 * t + 1.3) + 0.03 * Math.sin(9 * t + 0.2));
  const loop = (radius) => {
    let d = '';
    for (let i = 0; i <= 240; i++) {
      const t = (i / 240) * 2 * Math.PI, r = radius(t);
      d += (i ? 'L' : 'M') + f(r * Math.cos(t)) + ' ' + f(r * Math.sin(t));
    }
    return d + 'Z';
  };
  const icing = loop(outer) + loop(inner);
  const arc = (r, a0, a1) => {
    const [p, q] = [a0, a1].map((a) => (a * Math.PI) / 180);
    return `M${f(r * Math.cos(p))} ${f(r * Math.sin(p))}A${r} ${r} 0 0 1 ${f(r * Math.cos(q))} ${f(r * Math.sin(q))}`;
  };
  o.push(`<path d="${icing}" fill="#a8285f" fill-rule="evenodd" opacity=".55" transform="translate(5 9)"/><path d="${icing}" fill="url(#icing)" fill-rule="evenodd"/>`);
  o.push(`<g fill="none" stroke="#fff" stroke-linecap="round"><path d="${arc(R * 0.7, 195, 275)}" stroke-width="30" opacity=".32" filter="url(#sheen)"/>` +
         `<path d="${arc(R * 0.78, 222, 252)}" stroke-width="9" opacity=".7"/><path d="${arc(R * 0.52, 25, 70)}" stroke-width="8" opacity=".3"/></g>`);
  const placed = [];
  let sprinkles = '';
  for (let tries = 0; placed.length < 80 && tries < 4000; tries++) {
    const t = rnd() * 2 * Math.PI, u = rnd(), lo = inner(t) + 22, hi = outer(t) - 20;
    if (hi <= lo) continue;
    const r = Math.sqrt(lo * lo + u * (hi * hi - lo * lo)), x = r * Math.cos(t), y = r * Math.sin(t);
    if (placed.some(([px, py]) => Math.hypot(px - x, py - y) < 30)) continue;
    placed.push([x, y]);
    const ang = rnd() * 180, fill = tones[Math.floor(rnd() * tones.length)];
    sprinkles += capsule(x + 1.5, y + 3, 28, 9, ang, '#000', ' opacity=".16"') + capsule(x, y, 28, 9, ang, fill);
  }
  o.push(sprinkles, '</g></svg>');
  return o.join('');
}
function paint(mode) { $('art').innerHTML = scene(mode); }
)JS";

const char* const kSetupBody = R"HTML(
<div class="page setup">
<div id="art"></div><div class="shade"></div>
<div class="brand"><div class="name">The Thumbsons</div></div>
<button class="gear" id="settings" onclick="if (stage !== 'working') post({do: 'settings'})"><svg viewBox="0 0 24 24" width="14" height="14" fill="currentColor" aria-hidden="true"><path fill-rule="evenodd" d="M10.5 2h3l.5 3 2 .9 2.5-1.8 2.1 2.1-1.8 2.5.9 2 3 .5v3l-3 .5-.9 2 1.8 2.5-2.1 2.1-2.5-1.8-2 .9-.5 3h-3l-.5-3-2-.9-2.5 1.8-2.1-2.1 1.8-2.5-.9-2-3-.5v-3l3-.5.9-2-1.8-2.5 2.1-2.1 2.5 1.8 2-.9zM12 8.6a3.4 3.4 0 1 0 0 6.8a3.4 3.4 0 1 0 0-6.8z"/></svg>Settings</button>
<main>
<section id="start">
  <h1>Add your game</h1>
  <p>Your own copy, version 4.69.5 for Android.</p>
  <div class="zone" id="zone" onclick="post({do:'choose'})">
    <b>Drop it here</b>
    <span>APK, split APKs, .apks or .xapk</span>
  </div>
  <p class="small">It's checked before anything is set up. Your file stays where it is.</p>
</section>
<section id="working" hidden>
  <h1>Installing…</h1>
  <p>Checking your copy and setting it up. This takes a few seconds.</p>
</section>
<section id="failed" hidden>
  <h1>Can't use this file</h1>
  <p class="problem" id="why"></p>
  <p class="small">Drop another copy here, or press Install to choose one.</p>
</section>
<section id="ready" hidden>
  <h1>Ready to play</h1>
  <p>Your copy checks out, and everything is set up.</p>
  <label><input type="checkbox" id="downloads" onchange="note()"><span id="downloadsText"></span></label>
  <p class="small" id="contentNote"></p>
</section>
<section id="welcome" hidden>
  <h1>Welcome back</h1>
  <p id="welcomeLine">Your town is on this Mac, backed up before and after every session.</p>
  <div class="facts">
    <div><span>Last backup</span><b id="lastBackup"></b></div>
    <div><span>Game</span><b id="gameSize"></b><button id="deleteGame" onclick="post({do:'deletegame'})">Delete…</button></div>
  </div>
  <label id="welcomeDownloads" hidden><input type="checkbox" id="downloads2" checked><span>Download the game's content (about 3 GB)</span></label>
</section>
</main>
<div class="bar">
  <div class="info">
    <div class="status" id="status">Not installed</div>
    <div class="track" id="track"><div class="fill"></div></div>
  </div>
  <button class="big" id="main" onclick="mainButton()">Install</button>
</div>
<div id="drop">Drop to install</div>
</div>
<script>
paint('launch');
let info = {}, stage = 'start';
function bar(status, track, label, enabled) {
  $('status').textContent = status;
  $('track').className = 'track ' + track;
  $('main').textContent = label;
  $('main').disabled = !enabled;
}
function mainButton() { if (stage === 'ready' || stage === 'welcome') play(); else if (stage !== 'working') post({do: 'choose'}); }
function hover(on) { $('zone').classList.toggle('over', on); $('drop').classList.toggle('on', on && stage !== 'working'); }
function working() {
  stage = 'working';
  show('working');
  bar('Installing…', 'busy', 'Install', false);
}
function line(t) {}  // setup's steps go to the log (startSetup), not the page
function failed(why) {
  stage = 'failed';
  $('why').textContent = why;
  show('failed');
  bar('Not installed', 'bad', 'Install', true);
}
function ready(i) {
  info = i;
  stage = 'ready';
  const d = $('downloads');
  $('downloadsText').textContent = i.packages > 0 ? 'Download missing content' : 'Download the game\'s content (about 3 GB)';
  d.checked = i.packages === 0 && !!i.host;
  d.disabled = !i.host;
  note();
  show('ready');
  bar('Installed', 'done', 'Play', true);
}
function note() {
  const on = $('downloads').checked;
  $('contentNote').textContent = !info.host ? 'Downloads aren\'t available for this copy.'
      : info.packages === 0 ? (on ? 'Only the first time. It comes from EA\'s content server and stays on this Mac.'
                                  : 'The game won\'t load without it.')
      : on ? 'Only what\'s missing, from EA\'s content server.' : '';
}
// Every start once it's set up. The settings stay as they are, unless the game has no content and downloads are off.
function welcome(s) {
  stage = 'welcome';
  const b = s.backups[0], c = s.content;
  $('lastBackup').textContent = b ? when(b.name) : 'None yet';
  $('gameSize').textContent = gb(s.gameFile.bytes);
  $('welcomeDownloads').hidden = c.packages > 0 || c.downloads;
  show('welcome');
  bar('Ready', 'done', 'Play', true);
}
// After Settings closes: what's true now, if Welcome back is showing.
function refresh(s) { if (stage === 'welcome') welcome(s); }
// After a town was dropped and imported.
function imported(s) { refresh(s); $('welcomeLine').textContent = 'Town imported. Your town as it was is in the backups.'; }
// After Delete: the page a new player sees.
function fresh() {
  stage = 'start';
  show('start');
  bar('Not installed', '', 'Install', true);
}
function play() {
  if (stage !== 'welcome') post({do: 'play', downloads: $('downloads').checked});
  else if (!$('welcomeDownloads').hidden) post({do: 'play', downloads: $('downloads2').checked});
  else post({do: 'play'});
}
</script>
)HTML";

const char* const kManageBody = R"HTML(
<div class="page manage">
<div id="art"></div><div class="shade"></div>
<div class="brand"><h1 class="name">Manage The Thumbsons</h1><div class="tag">Your town, the game's content and the game file.</div></div>
<main>
<section id="all">
  <div class="card tall">
    <h2>Your town</h2>
    <p>Your town is backed up by itself before and after each session, and the newest 20 backups are kept. Import a Town takes a town from elsewhere: a .land file, or a zip or folder with one in it.</p>
    <div class="list" id="backups"></div>
    <div class="buttons"><button onclick="post({do:'backup'})">Back Up Now</button><button onclick="post({do:'import'})">Import a Town…</button><span class="small" id="backupNote"></span></div>
  </div>
  <div class="card">
    <h2>The game's content</h2>
    <p id="contentText"></p>
    <p class="small ellipsis" id="contentFolder"></p>
    <label><input type="checkbox" id="downloads" onchange="post({do:'downloads', on:this.checked})">
      <span>Download content the game asks for that isn't here yet</span></label>
    <p class="small" id="downloadsNote"></p>
  </div>
  <div class="card">
    <h2>The game file</h2>
    <p id="setupText"></p>
    <div class="buttons"><button id="check" onclick="check()">Check the Files</button>
      <button onclick="post({do:'setupagain'})">Set Up Again…</button></div>
    <ol class="steps" id="report" hidden></ol>
  </div>
</section>
</main>
<div class="bar">
  <div class="info help">
    <h2>Help</h2>
    <div class="buttons"><button onclick="post({do:'folder'})">Open the Data Folder</button>
      <button onclick="post({do:'log'})">Save a Log for a Bug Report…</button></div>
    <span class="small" id="logNote">The saved log has keys, tokens, device IDs and your home folder's name taken out.</span>
  </div>
  <button class="big" id="done" onclick="post({do:'close'})">Done</button>
</div>
</div>
<script>
paint('manage');
function render(s) {
  const list = $('backups');
  list.replaceChildren();
  for (const b of s.backups) {
    const row = document.createElement('div');
    row.className = 'row';
    const t = document.createElement('span'); t.textContent = when(b.name);
    const z = document.createElement('span'); z.className = 'size'; z.textContent = Math.max(1, Math.round(b.bytes / 1024)) + ' KB';
    const r = document.createElement('button'); r.textContent = 'Restore…';
    r.onclick = () => post({do: 'restore', name: b.name});
    row.append(t, z, r);
    list.appendChild(row);
  }
  if (!s.backups.length) list.textContent = 'No backups yet.';
  $('contentText').textContent = s.content.packages.toLocaleString('en') + ' packages, ' + gb(s.content.bytes);
  $('contentFolder').textContent = 'In ' + s.content.folder;
  $('contentFolder').title = s.content.folder;
  $('downloads').checked = s.content.downloads;
  $('downloadsNote').textContent = s.content.downloads
    ? (s.content.firstSession ? 'On until the game has its content and has saved your town. ' : 'On. ') + 'Changes apply the next time you play.'
    : 'Off: nothing is downloaded. Changes apply the next time you play.';
  $('setupText').textContent = s.setup;
}
function noted(id, text) { $(id).textContent = text; }
function check() { $('check').disabled = true; $('report').hidden = false; $('report').replaceChildren(); post({do: 'check'}); }
function report(lines) {
  $('check').disabled = false;
  for (const l of lines) {
    const li = document.createElement('li');
    li.textContent = l.replace(/^(ok|problem): /, '');
    if (l.startsWith('problem')) li.className = 'problem';
    $('report').appendChild(li);
  }
}
</script>
)HTML";

}  // namespace UiPages
