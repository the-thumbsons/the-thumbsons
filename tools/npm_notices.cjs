// Lists every npm package under a node_modules folder with its version, declared license and license files.
//
//   node tools/npm_notices.cjs SERVER/node_modules OUT.txt
//
// Used for the save server's packages when the app carries them. Reads package.json and LICENSE/COPYING/NOTICE
// files only; nothing in node_modules is loaded or run.
"use strict";
const fs = require("node:fs");
const path = require("node:path");

const [, , root, out] = process.argv;
if (!root || !out) {
    console.error("usage: node npm_notices.cjs NODE_MODULES OUT.txt");
    process.exit(2);
}

const packages = new Map(); // "name@version" -> { name, version, license, files: [[file, text]] }

function licenseOf(pkg) {
    if (typeof pkg.license === "string") return pkg.license;
    if (pkg.license && pkg.license.type) return pkg.license.type;
    if (Array.isArray(pkg.licenses)) return pkg.licenses.map((l) => l.type || l).join(" OR ");
    return "not declared";
}

function visitPackage(dir) {
    let pkg;
    try {
        pkg = JSON.parse(fs.readFileSync(path.join(dir, "package.json"), "utf8"));
    } catch {
        return;
    }
    if (!pkg.name || !pkg.version) return;
    const key = `${pkg.name}@${pkg.version}`;
    if (!packages.has(key)) {
        const files = fs
            .readdirSync(dir)
            .filter((f) => /^(licen[cs]e|copying|notice)/i.test(f) && fs.statSync(path.join(dir, f)).isFile())
            .sort()
            .map((f) => [f, fs.readFileSync(path.join(dir, f), "utf8").trim()]);
        packages.set(key, { name: pkg.name, version: pkg.version, license: licenseOf(pkg), files });
    }
    walk(path.join(dir, "node_modules"));
}

function walk(nodeModules) {
    let entries;
    try {
        entries = fs.readdirSync(nodeModules, { withFileTypes: true });
    } catch {
        return;
    }
    for (const e of entries) {
        if (!e.isDirectory() || e.name.startsWith(".")) continue;
        const p = path.join(nodeModules, e.name);
        if (e.name.startsWith("@")) {
            for (const s of fs.readdirSync(p, { withFileTypes: true }))
                if (s.isDirectory()) visitPackage(path.join(p, s.name));
        } else {
            visitPackage(p);
        }
    }
}

walk(root);
const list = [...packages.values()].sort((a, b) => a.name.localeCompare(b.name) || a.version.localeCompare(b.version));
let text = `npm packages used by the save server (${list.length}), with their declared licenses and license files.\n`;
const counts = {};
for (const p of list) counts[p.license] = (counts[p.license] || 0) + 1;
text += Object.entries(counts)
    .sort((a, b) => b[1] - a[1])
    .map(([l, n]) => `  ${l}: ${n}`)
    .join("\n") + "\n";
for (const p of list) {
    text += `\n${"=".repeat(100)}\n${p.name} ${p.version} (${p.license})\n${"=".repeat(100)}\n`;
    if (!p.files.length) text += "(no license file in the package; see its declared license above)\n";
    for (const [f, body] of p.files) text += `\n--- ${f}\n\n${body}\n`;
}
fs.mkdirSync(path.dirname(out), { recursive: true });
fs.writeFileSync(out, text);
console.log(`${list.length} packages -> ${out}`);
