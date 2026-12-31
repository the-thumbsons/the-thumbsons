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
.gear.mods{right:150px}
.notice{position:absolute;right:44px;top:104px;width:336px;padding:16px 20px 18px;background:rgba(12,16,28,.92);-webkit-backdrop-filter:blur(18px) saturate(1.4);backdrop-filter:blur(18px) saturate(1.4);border:1px solid var(--line);border-radius:16px;box-shadow:0 18px 50px rgba(0,0,0,.32)}
.notice h2{font-size:17px}
.notice ul{margin:8px 0 0;padding-left:18px;color:var(--muted);font-size:12.5px}
.notice li{margin:3px 0}
.notice .buttons{margin-top:12px}
button.go{background:var(--go);border-color:transparent;font-weight:600;padding:6px 18px}
button.go:hover{background:var(--go-hi)}
.updates{position:absolute;right:40px;top:52px;width:430px;text-align:right;font-size:12.5px;color:var(--muted)}
.updates .buttons{justify-content:flex-end;margin-top:0}
.updates label{justify-content:flex-end;margin-top:7px}
.row small{display:block;color:var(--faint);font-size:11.5px}
.mods main{position:absolute;left:40px;right:40px;top:134px;bottom:112px}
.mods #all{display:grid;grid-template-columns:1.25fr 1fr;grid-template-rows:auto 1fr;gap:14px;height:100%}
.mods .card.tall{grid-row:span 2}
.seg{display:flex;gap:6px;margin:8px 0 4px}
.seg button.on,.seasons button.on{background:var(--go);border-color:transparent}
.seasons{display:grid;grid-template-columns:1fr 1fr;gap:6px;margin-top:8px}
.seasons .season{display:flex;gap:4px}
.seasons .season button{flex:1;text-align:left;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.seasons select{flex:0 0 64px;font:inherit;font-size:12px;border-radius:8px;background:rgba(255,255,255,.1);color:#fff;border:1px solid rgba(255,255,255,.18)}
.today{margin-top:6px;padding:8px 10px;border-radius:10px;background:rgba(0,0,0,.26);font-size:12.5px}
.today b{font-weight:600}
input.find{width:100%;margin-top:8px;font:inherit;padding:6px 10px;border-radius:8px;border:1px solid rgba(255,255,255,.18);background:rgba(0,0,0,.25);color:#fff}
.fields{display:grid;grid-template-columns:70px 1fr;gap:8px 10px;align-items:center;margin-top:8px}
.fields span{color:var(--faint)}
.fields input{font:inherit;padding:5px 9px;border-radius:8px;border:1px solid rgba(255,255,255,.18);background:rgba(0,0,0,.25);color:#fff;width:100%}
.queued{color:var(--ok)}
.row.other{margin-top:8px;border-top:0;font-size:12.5px}
.who.lang{margin-top:10px;color:inherit;font-size:13px}
.mods #all{grid-template-rows:1fr auto}
.buttons.junk{flex-wrap:nowrap;margin-top:7px;padding-top:8px;border-top:1px solid var(--line)}
.buttons.junk button{flex:none}
.fields.two{grid-template-columns:52px 1fr 34px 1fr}
.who{display:flex;align-items:center;gap:8px;margin-top:4px;font-size:12px;color:var(--faint)}
.who select,.currencies select{font:inherit;font-size:12px;border-radius:8px;background:rgba(255,255,255,.1);color:#fff;border:1px solid rgba(255,255,255,.18)}
.currencies{flex:1;min-height:0;overflow:auto;margin-top:10px}
.currencies .fields{grid-template-columns:1fr 104px;gap:5px 10px;margin-top:4px}
.row.off{opacity:.5}
.pane{display:flex;flex-direction:column;flex:1;min-height:0}
.pane[hidden],.seasons[hidden],.list[hidden]{display:none}
.tabs button.view{box-shadow:inset 0 -2px 0 #fff}
.coming{margin-top:6px;font-size:12px;color:var(--faint);line-height:1.45}
.switches{display:grid;grid-template-columns:repeat(3,1fr);gap:8px 10px;margin-top:8px;font-size:12.5px}
.switches label,label.check{display:flex;gap:6px;align-items:center}
.switches label{margin-top:0}
h2.head{display:flex;align-items:center;justify-content:space-between;gap:8px}
h2.head .who{margin:0;font-weight:400}
label.check{margin-top:8px;font-size:12px;color:var(--faint)}
input[type=date]{font:inherit;padding:5px 9px;border-radius:8px;border:1px solid rgba(255,255,255,.18);background:rgba(0,0,0,.25);color:#fff;color-scheme:dark}
button.big.long{font-size:15px;letter-spacing:1px}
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

// What a backup made for an update was for ("2026-12-31_18-20-05_1.2.0-to-1.2.1"), or "".
function updateOf(name) {
  const m = /_([\d.]+)-to-([\d.]+?)(-\d+)?$/.exec(name.slice(19));
  if (!m) return '';
  const a = m[1].split('.'), b = m[2].split('.');
  let up = 0;
  for (let i = 0; i < 3 && !up; i++) up = (+b[i] || 0) - (+a[i] || 0);
  return up < 0 ? 'Before going back to ' + m[2] : 'Before updating to ' + m[2];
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
<button class="gear mods" id="mods" onclick="if (stage === 'welcome') post({do: 'mods'})" hidden><svg viewBox="0 0 24 24" width="14" height="14" fill="currentColor" aria-hidden="true"><path d="M3 6h11v2H3zm0 5h7v2H3zm0 5h11v2H3zm14-11h2v4h2v2h-2v4h-2v-4h-2V9h2z"/></svg>Mods</button>
<button class="gear" id="settings" onclick="if (stage !== 'working' && stage !== 'updating') post({do: 'settings'})"><svg viewBox="0 0 24 24" width="14" height="14" fill="currentColor" aria-hidden="true"><path fill-rule="evenodd" d="M10.5 2h3l.5 3 2 .9 2.5-1.8 2.1 2.1-1.8 2.5.9 2 3 .5v3l-3 .5-.9 2 1.8 2.5-2.1 2.1-2.5-1.8-2 .9-.5 3h-3l-.5-3-2-.9-2.5 1.8-2.1-2.1 1.8-2.5-.9-2-3-.5v-3l3-.5.9-2-1.8-2.5 2.1-2.1 2.5 1.8 2-.9zM12 8.6a3.4 3.4 0 1 0 0 6.8a3.4 3.4 0 1 0 0-6.8z"/></svg>Settings</button>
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
    <div><span>Event</span><b id="eventNow">—</b></div>
    <div><span>Last backup</span><b id="lastBackup"></b></div>
    <div><span>Game</span><b id="gameSize"></b><button id="deleteGame" onclick="post({do:'deletegame'})">Delete…</button></div>
  </div>
  <label id="welcomeDownloads" hidden><input type="checkbox" id="downloads2" checked><span>Download the game's content (about 3 GB)</span></label>
</section>
</main>
<aside class="notice" id="notice" hidden>
  <h2 id="noticeTitle"></h2>
  <p id="noticeText"></p>
  <ul id="noticeList"></ul>
  <div class="buttons"><button class="go" id="update" onclick="post({do: 'update'})">Update</button>
    <button id="cancelUpdate" onclick="this.disabled = true; post({do: 'cancelupdate'})">Cancel</button>
    <button id="downloadPage" onclick="post({do: 'downloadpage'})">Open the Download Page</button>
    <button id="closeNotice" onclick="closeNotice()">OK</button></div>
</aside>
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
function mainButton() { if (stage === 'ready' || stage === 'welcome') play(); else if (stage !== 'working' && stage !== 'updating') post({do: 'choose'}); }
function hover(on) { $('zone').classList.toggle('over', on); $('drop').classList.toggle('on', on && stage !== 'working' && stage !== 'updating'); }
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
  $('welcomeLine').textContent = b ? 'Your town is on this Mac, backed up before and after every session.'
      : 'Press Play to go to your town. It\'s kept on this Mac, and backed up before and after every session.';
  $('gameSize').textContent = gb(s.gameFile.bytes);
  $('welcomeDownloads').hidden = c.packages > 0 || c.downloads;
  $('mods').hidden = false;
  if (s.event) $('eventNow').textContent = s.event;
  show('welcome');
  bar('Ready', 'done', 'Play', true);
}
// After Settings closes: what's true now, if Welcome back is showing.
function refresh(s) { if (stage === 'welcome') welcome(s); }
// After a town was dropped and imported.
function imported(s) { refresh(s); $('welcomeLine').textContent = 'Town imported. ' + (s.backups.length ? 'Your town as it was is in the backups.' : 'Press Play to go to it.'); }
// After Delete: the page a new player sees.
function fresh() {
  stage = 'start';
  $('mods').hidden = true;
  show('start');
  bar('Not installed', '', 'Install', true);
}
// New versions (updater.h). The card says when one is out, how the update goes, and what came of it.
let offered = null, before = null;
function notice(title, text, list, buttons) {
  $('noticeTitle').textContent = title;
  $('noticeText').textContent = text;
  $('noticeText').hidden = !text;
  $('noticeList').replaceChildren(...list.map((t) => { const li = document.createElement('li'); li.textContent = t; return li; }));
  $('noticeList').hidden = !list.length;
  for (const id of ['update', 'cancelUpdate', 'downloadPage', 'closeNotice']) $(id).hidden = !buttons.includes(id);
  $('update').textContent = 'Update';
  $('cancelUpdate').disabled = false;
  $('notice').hidden = false;
}
function offer(r) {
  offered = r;
  if (stage === 'updating' || (!$('notice').hidden && !$('closeNotice').hidden)) return;  // it has something else to say first
  if (r.fits) notice(r.version + ' is out', 'Your town is backed up first, and stays as it is.', r.notes, ['update']);
  else notice(r.version + ' is out', 'It needs macOS ' + r.minMacOS + ' or later, so this Mac stays on the version you have.', [], ['closeNotice']);
}
function closeNotice() { $('notice').hidden = true; const r = offered; if (r && r.fits) offer(r); }
function progress(step, fraction, canCancel) {
  if (stage !== 'updating') {
    before = {stage, status: $('status').textContent, track: $('track').className, label: $('main').textContent, enabled: !$('main').disabled};
    stage = 'updating';
    notice('Updating The Thumbsons', '', [], ['cancelUpdate']);
  }
  const known = fraction >= 0;
  bar(step + (known ? ' (' + Math.round(100 * fraction) + '%)' : '…'), known ? '' : 'busy', before.label, false);
  $('track').firstElementChild.style.width = known ? 100 * fraction + '%' : '';
  $('noticeText').textContent = canCancel ? 'You can cancel. Your town isn\'t touched.' : 'Almost done. The Thumbsons opens again by itself.';
  $('noticeText').hidden = false;
  $('cancelUpdate').hidden = !canCancel;
}
function notUpdated(o) {
  if (before) {
    stage = before.stage;
    $('track').firstElementChild.style.width = '';
    bar(before.status, before.track.replace('track ', ''), before.label, before.enabled);
    before = null;
  }
  if (o.cancelled) { $('notice').hidden = true; if (offered) offer(offered); return; }
  if (o.opened) notice(o.version + ' is ready, but macOS wants you to put it in', 'It\'s open in Finder. Quit The Thumbsons, drag the new one to your Applications folder and choose Replace. Your town is backed up, and isn\'t in the app.', [], ['closeNotice']);
  else {
    notice(o.back ? 'You still have this version' : o.version + ' wasn\'t installed', o.why + ' You still have the version you had, and your town is as it was.', [],
      o.back ? ['closeNotice'] : ['update', 'downloadPage', 'closeNotice']);
    $('update').textContent = 'Try Again';
  }
}
function news(n) {
  const town = n.same ? 'Your town is just as you left it.' : 'Your town was backed up first: see Settings.';
  if (n.kind === 'updated') notice('Updated to ' + n.version, town, [], ['closeNotice']);
  else if (n.kind === 'back') notice('Back to ' + n.version, town, [], ['closeNotice']);
  else notice(n.version + ' didn\'t open on this Mac', 'So The Thumbsons put ' + n.from + ' back. ' + town, [], ['downloadPage', 'closeNotice']);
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
<div class="updates" id="updates" hidden>
  <div class="buttons"><span id="versionText"></span><button id="checkNow" onclick="this.disabled = true; $('versionText').textContent = 'Checking…'; post({do: 'checkupdate'})">Check Now</button><button id="goBack" onclick="post({do: 'goback'})"></button></div>
  <label><input type="checkbox" id="updateChecks" onchange="post({do: 'updatechecks', on: this.checked})"><span>Look for new versions when The Thumbsons opens</span></label>
</div>
<main>
<section id="all">
  <div class="card tall">
    <h2>Your town</h2>
    <p>Your town is backed up by itself before and after each session, and the newest 20 backups are kept, plus one from before every update. Import a Town takes a town from elsewhere: its file, or a zip, 7z or folder with it.</p>
    <div class="row other" id="other" hidden><span id="otherText"></span><button onclick="post({do:'switch'})">Switch to It…</button></div>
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
    <div class="who lang">Game language <select id="language" onchange="post({do:'language', code:this.value})"></select></div>
    <p class="small" id="languageNote">The game's own translations, from the next time you play. A new one downloads about 40 MB first.</p>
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
    if (updateOf(b.name)) { const u = document.createElement('small'); u.textContent = updateOf(b.name); t.append(u); }
    const z = document.createElement('span'); z.className = 'size'; z.textContent = Math.max(1, Math.round(b.bytes / 1024)) + ' KB';
    const r = document.createElement('button'); r.textContent = 'Restore…';
    r.onclick = () => post({do: 'restore', name: b.name});
    row.append(t, z, r);
    list.appendChild(row);
  }
  if (!s.backups.length) list.textContent = 'No backups yet.';
  const o = s.otherTown;
  $('other').hidden = !o;
  if (o) $('otherText').textContent = 'Another town is kept here, one the game doesn\'t open: level ' + o.level + ', ' +
    o.buildings.toLocaleString('en') + ' buildings' + (o.savedOn ? ', saved ' + o.savedOn : '') + '.';
  $('contentText').textContent = s.content.packages.toLocaleString('en') + ' packages, ' + gb(s.content.bytes);
  $('contentFolder').textContent = 'In ' + s.content.folder;
  $('contentFolder').title = s.content.folder;
  $('downloads').checked = s.content.downloads;
  $('downloadsNote').textContent = s.content.downloads
    ? (s.content.firstSession ? 'On until the game has its content and has saved your town. ' : 'On. ') + 'Changes apply the next time you play.'
    : 'Off: nothing is downloaded. Changes apply the next time you play.';
  const option = (value, text) => { const x = document.createElement('option'); x.value = value; x.textContent = text; return x; };
  $('language').replaceChildren(option('auto', 'Same as this Mac (' + s.language.macs + ')'), ...s.language.all.map((l) => option(l.code, l.name)));
  $('language').value = s.language.choice;
  $('setupText').textContent = s.setup;
  const u = s.updates;
  $('updates').hidden = !u.version;
  $('versionText').textContent = 'Version ' + u.version;
  $('checkNow').hidden = $('goBack').hidden = !u.here;
  $('goBack').hidden ||= !u.previous;
  $('goBack').textContent = 'Go Back to ' + u.previous + '…';
  $('updateChecks').checked = u.checks;
}
function checked(text) { $('versionText').textContent = text; $('checkNow').disabled = false; }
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

// Mods: which event the game plays, and changes to the town (donuts, money, level, time). From the launcher they
// happen at once; over the game they're gathered, and Apply and Restart quits, applies them and opens the game again.
const char* const kModsBody = R"HTML(
<div class="page manage mods">
<div id="art"></div><div class="shade"></div>
<div class="brand"><h1 class="name">Mods</h1><div class="tag">Events by the calendar, and your town your way.</div></div>
<main>
<section id="all">
  <div class="card tall">
    <h2>Events</h2>
    <div class="seg tabs"><button id="t-auto" onclick="tab('auto')">Automatic</button><button id="t-pick" onclick="tab('pick')">Pick</button><button id="t-date" onclick="tab('date')">Date</button><button id="t-off" onclick="tab('off')">Off</button></div>
    <div class="today" id="today">…</div>
    <div class="pane" id="p-auto">
      <div class="coming" id="coming"></div>
      <p class="small">Today's date in an earlier year, holidays first. Each holiday plays its newest year, then a year older every time it comes. These take part:</p>
      <div class="switches" id="switches"></div>
      <div class="buttons"><button id="useAuto" onclick="pick('auto')">Use Automatic</button></div>
    </div>
    <div class="pane" id="p-pick" hidden>
      <input class="find" id="find" placeholder="All events: type to find one" oninput="findEvents()">
      <div class="seasons" id="seasons"></div>
      <div class="list" id="found" hidden></div>
      <label class="check"><input type="checkbox" id="repeat" onchange="repeatChanged()"> Repeat: when the event ends, its first day comes again</label>
    </div>
    <div class="pane" id="p-date" hidden>
      <p class="small">The game's clock starts on this day and runs from there; whatever event the game had on is on. Up to 25 Sep 2024, when EA's farewell began.</p>
      <div class="buttons"><input type="date" id="date" min="2014-01-01" max="2024-09-25"><button onclick="chooseDate()">Start there</button></div>
    </div>
    <div class="pane" id="p-off" hidden>
      <p class="small">The game runs on today's real date, with no event: they're all over.</p>
      <div class="buttons"><button id="useOff" onclick="pick('off')">Turn events off</button></div>
    </div>
  </div>
  <div class="card">
    <h2 class="head">Your town <span class="who" id="who" hidden>Player <select id="player" onchange="choosePlayer()"></select></span></h2>
    <div class="fields two">
      <span>Donuts</span><input id="donuts" type="number" min="0" max="1000000" step="1">
      <span>Money</span><input id="money" type="number" min="0" max="2000000000" step="1">
      <span>Level</span><input id="level" type="number" min="1" max="939" step="1">
      <span>XP</span><input id="xp" type="number" min="0" max="2000000000" step="1">
    </div>
    <div class="currencies" id="currencies"></div>
    <div class="buttons"><button onclick="setTown()">Set</button><span class="small" id="townNote"></span></div>
    <div class="buttons junk"><button id="junk" onclick="clearJunk()" title="Every barrel, weed and broken TV, all at once. It gives no cash or XP. The side quests that ask you to clean some up can't be finished without any.">Clear all junk</button><span class="small" id="junkNote"></span></div>
  </div>
  <div class="card">
    <h2 class="head">Time <button onclick="skip(168)" title="A week ahead: every build, job and wait is done">Finish everything now</button></h2>
    <p class="small">Building and waiting move along; the date and events stay.</p>
    <div class="buttons"><button onclick="skip(1)">Skip 1 hour</button><button onclick="skip(8)">8 hours</button><button onclick="skip(24)">24 hours</button></div>
  </div>
</section>
</main>
<div class="bar">
  <div class="info">
    <div class="status" id="status">Ready</div>
    <div class="buttons"><button id="undo" onclick="undo()" hidden>Undo</button><span class="small" id="note"></span></div>
  </div>
  <button class="big" id="done" onclick="done()">Done</button>
</div>
</div>
<script>
paint('manage');
let S = {}, queue = {}, who = '', view = '';
const FINISH = 168;
const player = () => (S.players || []).find((p) => p.id === who) || (S.players || [])[0];
const fmt = (n) => Number(n).toLocaleString('en');
const day = (ms) => new Date(ms).toLocaleDateString('en', {month: 'short', day: 'numeric'});
const tabOf = (mode) => ({pinned: 'pick', date: 'date', off: 'off'})[mode] || 'auto';
const longDay = (ms) => new Date(ms).toLocaleDateString('en-GB', {day: 'numeric', month: 'short', year: 'numeric', timeZone: 'UTC'});
function render(s) {
  S = s;
  const ev = s.events || {mode: 'auto'};
  if (!view) view = tabOf(ev.mode);
  const t = s.today;
  $('today').innerHTML = '';
  const b = document.createElement('b');
  b.textContent = t && t.event ? t.event.name : 'No event';
  $('today').append({pinned: 'Pinned: ', off: 'Off: ', date: 'Date: '}[ev.mode] || 'Today: ', b);
  if (t && t.event) $('today').append(' · until ' + day(t.pinnedEnds || t.event.endsAt) + (ev.mode === 'pinned' ? (t.repeat ? ', then again' : ', then Automatic') : ''));
  if (t && ev.mode === 'date') $('today').append(' · the game\'s date ' + longDay(t.gameNow));
  if (t && t.note) $('today').append(' · ' + t.note);
  const next = ((t && t.upcoming) || []).slice(1, 5);
  $('coming').textContent = next.length ? 'Then: ' + next.map((u) => (u.event ? u.event.name : 'no event') + ' from ' + day(u.at)).join(' · ') : '';
  switches();
  $('repeat').checked = queue.repeat !== undefined ? queue.repeat : !!ev.repeat;
  if (!$('date').value) $('date').value = ev.date || (t ? new Date(Math.min(Math.max(t.gameNow, Date.parse('2014-01-01')), Date.parse('2024-09-25'))).toISOString().slice(0, 10) : '');
  modeButtons();
  seasons();
  findEvents();
  const ps = s.players || [];
  if (!ps.some((p) => p.id === who)) who = ps.length ? ps[0].id : '';
  $('who').hidden = ps.length < 2;
  $('player').replaceChildren(...ps.map((p) => { const o = document.createElement('option'); o.value = p.id; o.textContent = p.id + ' · level ' + fmt(p.level); return o; }));
  $('player').value = who;
  showTown();
  $('undo').hidden = !s.undo || !!queue.undo;
  $('undo').textContent = 'Undo ' + (s.undo || '');
  $('done').textContent = s.inGame ? 'Back to Game' : 'Done';
  showQueue();
}
// Over the game, a value waiting for the restart shows as it will be.
function showTown() {
  const p = player(), q = (S.inGame && queue.mods) || {};
  $('donuts').placeholder = p && p.donuts == null ? 'none yet' : '';
  for (const k of ['donuts', 'money', 'level', 'xp']) $(k).value = p ? q[k] ?? p[k] ?? '' : '';
  for (const k of ['donuts', 'money', 'level', 'xp']) $(k).disabled = !p;
  $('townNote').textContent = p ? '' : 'Play once first: there\'s no town yet.';
  // Over the game, changes wait for one player: the choice stays until they're made.
  $('player').disabled = S.inGame && !!queue.player;
  currencies();
  // The junk: how much there is, or why it can't go yet.
  const n = (p && p.junk) || 0, waiting = S.inGame && !!queue.clear;
  $('junk').disabled = !n || p.tutorial || waiting;
  $('junk').textContent = 'Clear all junk' + (n ? ' (' + fmt(n) + ')' : '');
  $('junkNote').textContent = !p ? '' : !n ? 'There\'s none in your town.'
    : p.tutorial ? 'The tutorial still needs it: finish that first.'
    : 'A few side quests need some.';
}
function clearJunk() {
  const p = player();
  if (!p) return;
  if (!S.inGame) return post({do: 'clear', player: p.id});
  queue.clear = true;
  queue.player = p.id;
  showTown(); showQueue();
}
function choosePlayer() { who = $('player').value; showTown(); }
// The event on at the next start: the currencies of it the town has (the game makes them when the event starts).
function currencies() {
  const box = $('currencies'), p = player(), t = S.today, q = (S.inGame && queue.mods && queue.mods.currency) || {};
  box.replaceChildren();
  const e = t && t.event && ((S.calendar && S.calendar.events) || []).find((x) => x.id === t.event.id);
  if (!p || !e || !(e.currencies || []).length) return;
  const have = e.currencies.filter((c) => (p.currency || {})[c.type] !== undefined);
  const head = document.createElement('div'); head.className = 'small';
  head.textContent = have.length ? e.name + ': event currencies' : e.name + '\'s currencies show here once you\'ve played it.';
  box.append(head);
  if (!have.length) return;
  const grid = document.createElement('div'); grid.className = 'fields';
  for (const c of have) {
    const l = document.createElement('span'); l.textContent = c.label;
    const i = document.createElement('input'); i.type = 'number'; i.min = 0; i.max = 99999; i.step = 1;
    i.dataset.type = c.type; i.value = q[c.type] ?? p.currency[c.type];
    grid.append(l, i);
  }
  box.append(grid);
}
function tab(name) { view = name; modeButtons(); }
// Automatic's switches: the seasons, and story events.
function switches() {
  const box = $('switches'), ev = S.events || {}, off = new Set(ev.seasonsOff || []);
  box.replaceChildren();
  const rows = ((S.calendar && S.calendar.seasons) || []).map((x) => [x.key, x.label]).concat([['story', 'Story events']]);
  for (const [key, label] of rows) {
    const q = (queue.seasons || {})[key];
    const on = q !== undefined ? q : key === 'story' ? ev.story !== false : !off.has(key);
    const l = document.createElement('label');
    const c = document.createElement('input'); c.type = 'checkbox'; c.checked = on; c.dataset.key = key;
    c.onchange = () => season(key, c.checked);
    l.append(c, label);
    box.append(l);
  }
}
function season(key, on) {
  if (!S.inGame) return post({do: 'season', name: key, on});
  queue.seasons = Object.assign(queue.seasons || {}, {[key]: on});
  showQueue();
}
function repeatChanged() {
  const on = $('repeat').checked;
  if ((S.events || {}).mode !== 'pinned' && !(queue.event && queue.event.startsWith('pin:'))) return;  // for the next pick
  if (queue.event && queue.event.startsWith('pin:')) { queue.event = queue.event.replace(/:repeat$/, '') + (on ? ':repeat' : ''); return showQueue(); }
  if (!S.inGame) return post({do: 'event', choice: on ? 'repeat:on' : 'repeat:off'});
  queue.repeat = on;
  showQueue();
}
function chooseDate() {
  const v = $('date').value;
  if (!/^\d{4}-\d{2}-\d{2}$/.test(v)) return result('Choose a day from 1 Jan 2014 to 25 Sep 2024 first.', false);
  pick('date:' + v);
}
function seasons() {
  const all = (S.calendar && S.calendar.events) || [], box = $('seasons');
  box.replaceChildren();
  for (const se of (S.calendar && S.calendar.seasons) || []) {
    const years = all.filter((e) => e.season === se.key && !e.hidden && e.packaged !== false).sort((a, b) => b.start - a.start);
    if (!years.length) continue;
    const row = document.createElement('div'); row.className = 'season';
    const btn = document.createElement('button');
    const sel = document.createElement('select');
    for (const e of years) { const o = document.createElement('option'); o.value = e.id; o.textContent = e.year; sel.appendChild(o); }
    // The one chosen (or, over the game, waiting for the restart) lights up.
    const chosen = queue.event ? queue.event.replace(/^pin:/, '').replace(/:repeat$/, '') : S.events && S.events.mode === 'pinned' && S.events.pinned;
    const on = years.find((e) => e.id === chosen);
    if (on) sel.value = on.id;
    btn.textContent = se.label;
    btn.title = 'Play this season\'s event from the year beside it';
    btn.classList.toggle('on', !!on);
    btn.onclick = () => pick(sel.value);
    row.append(btn, sel); box.appendChild(row);
  }
}
// Typing finds any event: the results take the seasons' place until the box is empty again.
function findEvents() {
  const q = $('find').value.trim().toLowerCase(), list = $('found');
  list.replaceChildren();
  list.hidden = !q;
  $('seasons').hidden = !!q;
  if (!q) return;
  const all = ((S.calendar && S.calendar.events) || []).filter((e) => (e.name + ' ' + e.year).toLowerCase().includes(q));
  for (const e of all.slice(0, 40)) {
    const row = document.createElement('div'); row.className = 'row' + (e.packaged === false ? ' off' : '');
    const t = document.createElement('span'); t.textContent = e.name + (e.name.endsWith(String(e.year)) ? '' : ' (' + e.year + ')');
    const z = document.createElement('span'); z.className = 'size'; z.textContent = e.packaged === false ? 'not in this game version' : day(e.start * 1000);
    row.append(t, z);
    if (e.packaged !== false) { const go = document.createElement('button'); go.textContent = 'Play'; go.onclick = () => pick(e.id); row.append(go); }
    list.appendChild(row);
  }
  if (!all.length) list.textContent = 'No event by that name.';
}
// "auto", "off", "date:YYYY-MM-DD", or an event's id (pinned, repeating if Repeat is ticked).
function pick(choice) {
  if (choice !== 'auto' && choice !== 'off' && !choice.startsWith('date:') && !choice.startsWith('pin:'))
    choice = 'pin:' + choice + ($('repeat').checked ? ':repeat' : '');
  if (!S.inGame) return post({do: 'event', choice});
  queue.event = choice;
  delete queue.repeat;
  modeButtons();
  seasons();
  showQueue();
}
const modeOf = (choice) => choice === 'auto' || choice === 'off' ? choice : choice.startsWith('date:') ? 'date' : 'pinned';
function modeButtons() {
  const mode = queue.event ? modeOf(queue.event) : (S.events || {}).mode || 'auto';
  for (const k of ['auto', 'pick', 'date', 'off']) {
    $('t-' + k).classList.toggle('on', tabOf(mode) === k);
    $('t-' + k).classList.toggle('view', view === k);
    $('p-' + k).hidden = view !== k;
  }
  $('useAuto').hidden = mode === 'auto';
  $('useOff').hidden = mode === 'off';
}
function setTown() {
  const p = player();
  if (!p) return;
  // Everything in the boxes that isn't as the town has it. Numbers past the limits stop here: over the game they'd be
  // refused only once it has quit.
  const m = {}, note = (text) => { $('townNote').textContent = text; };
  for (const i of ['donuts', 'money', 'level', 'xp'].map($).concat([...document.querySelectorAll('#currencies input')])) {
    const type = i.dataset.type, v = i.value.trim(), n = Math.round(Number(v));
    if (v === '' || n === (type ? p.currency[type] : p[i.id])) continue;
    if (!(n >= Number(i.min) && n <= Number(i.max)))
      return note((type ? 'An event currency' : {donuts: 'Donuts', money: 'Money', level: 'Level', xp: 'XP'}[i.id]) +
        (i.id === 'donuts' ? ' go' : ' goes') + ' from ' + fmt(i.min) + ' to ' + fmt(i.max) + '.');
    if (type) (m.currency = m.currency || {})[type] = n; else m[i.id] = n;
  }
  const any = Object.keys(m).length > 0;
  if (!any && !(S.inGame && queue.mods)) return note('Nothing changed.');
  note('');
  if (!S.inGame) return post({do: 'apply', mods: m, player: p.id});
  if (any) queue.mods = m; else delete queue.mods;
  if (any || queue.skip || queue.clear) queue.player = p.id; else delete queue.player;
  showTown(); showQueue();
}
function skip(h) {
  const p = player();
  if (!p) return result('Play once first: there\'s no town yet.', false);
  if (!S.inGame) return post({do: 'skip', hours: h, player: p.id});
  queue.skip = Math.min(720, (queue.skip || 0) + h);
  queue.player = p.id;
  showTown(); showQueue();
}
function undo() {
  if (!S.inGame) return post({do: 'undo'});
  queue.undo = true;
  $('undo').hidden = true;
  showQueue();
}
const named = {donuts: 'donuts', money: 'money', level: 'level', xp: 'XP'};
function showQueue() {
  if (!S.inGame) return;
  const parts = [];
  if (queue.event) {
    const id = queue.event.replace(/^pin:/, '').replace(/:repeat$/, '');
    parts.push(queue.event === 'auto' ? 'events Automatic' : queue.event === 'off' ? 'events off'
      : queue.event.startsWith('date:') ? 'the game\'s date ' + longDay(Date.parse(queue.event.slice(5)))
      : 'event ' + (((S.calendar.events || []).find((e) => e.id === id) || {}).name || id) + (queue.event.endsWith(':repeat') ? ', repeating' : ''));
  }
  if (queue.repeat !== undefined) parts.push('repeat ' + (queue.repeat ? 'on' : 'off'));
  const sw = Object.entries(queue.seasons || {});
  const label = (k) => k === 'story' ? 'story events' : ((S.calendar.seasons || []).find((x) => x.key === k) || {label: k}).label;
  if (sw.some(([, on]) => !on)) parts.push('Automatic leaves out ' + sw.filter(([, on]) => !on).map(([k]) => label(k)).join(', '));
  if (sw.some(([, on]) => on)) parts.push('Automatic chooses ' + sw.filter(([, on]) => on).map(([k]) => label(k)).join(', '));
  if (queue.mods) parts.push(Object.entries(queue.mods).map(([k, v]) => k === 'currency' ? 'event currencies' : named[k] + ' ' + fmt(v)).join(', '));
  if (queue.clear) parts.push('clear all junk');
  if (queue.skip) parts.push(queue.skip === FINISH ? 'finish everything' : 'skip ' + queue.skip + ' h');
  if (queue.undo) parts.unshift('undo ' + S.undo);
  $('note').className = parts.length ? 'small queued' : 'small';
  $('note').textContent = parts.length ? 'On restart: ' + parts.join(' · ') : 'Changes apply when the game restarts.';
  $('done').textContent = parts.length ? 'Apply and Restart' : 'Back to Game';
  $('done').classList.toggle('long', parts.length > 0);
}
function done() {
  if (S.inGame && (queue.event || queue.mods || queue.clear || queue.skip || queue.undo || queue.repeat !== undefined || queue.seasons)) post({do: 'restart', queue});
  else post({do: 'close'});
}
function result(text, ok) { $('status').textContent = text; $('status').className = 'status' + (ok ? '' : ' problem'); }
</script>
)HTML";

}  // namespace UiPages
