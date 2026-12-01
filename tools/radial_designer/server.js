// SPDX-License-Identifier: Apache-2.0
// The Radial Editor's dev server: serves the page GroomLab ships (engine/ui/radial_editor, which Maya
// and the app serve themselves from GroomLab > Settings > Radial Menu Settings), the app's icons,
// the catalog the menu can list (the brushes of engine/core/src/brush_catalog.cpp, the actions of
// engine/ui/actions.json, the settings' choices of engine/ui/choices.json) and the profiles (the
// person's radial menus, as engine/ui/radial_profiles.py keeps them). Here, unlike in GroomLab,
// "Default" can be saved: it writes engine/ui/marking_menu.json's radialMenu, formatted as the file
// is written by hand (one line per item), so a save is a small diff, and optionally the Maya
// install's copy (Documents\maya\modules\GroomLab\ui). Every save of it keeps the file before it in
// %LOCALAPPDATA%\GroomLab\radial_designer\backups.
//
//     node tools/radial_designer/server.js [--port 8765] [--no-open]
//
// Only this computer can reach it (127.0.0.1). GROOMLAB_RADIAL_MENUS moves the profiles' folder.

"use strict";
const fs = require("fs");
const http = require("http");
const os = require("os");
const path = require("path");
const { exec } = require("child_process");

const HERE = __dirname;
const ROOT = path.resolve(HERE, "..", "..");
const PAGE = path.join(ROOT, "engine", "ui", "radial_editor");
const MENU_FILE = path.join(ROOT, "engine", "ui", "marking_menu.json");
const ICONS = path.join(ROOT, "hosts", "app", "icons");
const MAYA_MENU = path.join(os.homedir(), "Documents", "maya", "modules", "GroomLab", "ui", "marking_menu.json");
const BACKUPS = path.join(process.env.LOCALAPPDATA || os.tmpdir(), "GroomLab", "radial_designer", "backups");

const args = process.argv.slice(2);
const PORT = Number((args[args.indexOf("--port") + 1] || "").match(/^\d+$/) ? args[args.indexOf("--port") + 1] : 8765);

// ---- The file's own formatting -------------------------------------------------------------------
// A map (an object not in an array) one key per line; an array of objects one element per line; an
// object in an array on one line, but for its arrays of objects (a ring's items), which open below it.
function inline(v) {
    if (Array.isArray(v)) return "[" + v.map(inline).join(", ") + "]";
    if (v && typeof v === "object") return "{" + Object.keys(v).map((k) => JSON.stringify(k) + ": " + inline(v[k])).join(", ") + "}";
    return JSON.stringify(v);
}
const objectArray = (v) => Array.isArray(v) && v.length > 0 && v.every((e) => e && typeof e === "object" && !Array.isArray(e));
function row(o, ind) {
    const keys = Object.keys(o);
    let out = "{";
    keys.forEach((k, i) => {
        if (i) out += ", ";
        out += JSON.stringify(k) + ": ";
        out += objectArray(o[k]) ? list(o[k], ind) : inline(o[k]);
    });
    return out + "}";
}
function list(a, ind) {
    const inner = ind + "  ";
    return "[\n" + a.map((e) => inner + row(e, inner)).join(",\n") + "\n" + ind + "]";
}
function pretty(v, ind) {
    if (objectArray(v)) return list(v, ind);
    // A small map (numbers, words and lists of them only) stays on one line, as overflow's.
    const flat = (o) => Object.values(o).every((x) => !x || typeof x !== "object" || (Array.isArray(x) && x.every((e) => !e || typeof e !== "object")));
    if (v && typeof v === "object" && !Array.isArray(v) && Object.keys(v).length && flat(v) && ind.length > 2) return inline(v);
    if (v && typeof v === "object" && !Array.isArray(v)) {
        const inner = ind + "  ";
        const keys = Object.keys(v);
        if (!keys.length) return "{}";
        return "{\n" + keys.map((k) => inner + JSON.stringify(k) + ": " + pretty(v[k], inner)).join(",\n") + "\n" + ind + "}";
    }
    return inline(v);
}
const formatFile = (doc) => pretty(doc, "") + "\n";

// ---- The catalog ---------------------------------------------------------------------------------
function readJson(file) { return JSON.parse(fs.readFileSync(file, "utf8")); }

function catalog() {
    const cpp = fs.readFileSync(path.join(ROOT, "engine", "core", "src", "brush_catalog.cpp"), "utf8");
    const tools = [];
    for (const m of cpp.matchAll(/\{"(\w+)", "([^"]+)", C::(\w+), \d+, "(\w+)"/g)) {
        tools.push({ id: m[1], label: m[2], category: m[3].toLowerCase(), icon: m[4] });
    }
    const settings = {};
    for (const m of cpp.matchAll(/(?:number|flag)\(\{"(\w+)", "([^"]+)", "((?:[^"\\]|\\.)*)"/g)) settings[m[1]] = { label: m[2], tip: m[3] };
    for (const m of cpp.matchAll(/^\s*\{"(\w+)", "([^"]+)", "((?:[^"\\]|\\.)*)"/gm)) if (!settings[m[1]] && !tools.find((t) => t.id === m[1])) settings[m[1]] = { label: m[2], tip: m[3] };
    const ui = path.join(ROOT, "engine", "ui");
    const actions = readJson(path.join(ui, "actions.json")).actions;
    const choices = readJson(path.join(ui, "choices.json")).choices;
    // The settings the hosts can switch from the menu today (Maya's radial_menu.py option_value).
    let wired = [];
    try {
        const py = fs.readFileSync(path.join(ROOT, "hosts", "maya", "scripts", "groomlab", "ui", "radial_menu.py"), "utf8");
        const fn = py.slice(py.indexOf("def option_value"), py.indexOf("def set_option"));
        wired = [...fn.matchAll(/setting == "(\w+)"/g)].map((m) => m[1]);
    } catch (e) { /* none known */ }
    const icons = fs.readdirSync(ICONS).filter((f) => f.endsWith(".svg")).map((f) => f.slice(0, -4))
        .map((n) => n.replace(/^groomLab_/, "")).filter((n) => n !== "app_icon").sort();
    let colors = {};
    try { colors = readJson(path.join(ROOT, "engine", "assets", "themes", "studio.json")).icons || {}; } catch (e) { /* default */ }
    return { tools, settings, actions, choices, wired, icons, colors, dev: true, maya: fs.existsSync(MAYA_MENU) ? MAYA_MENU : "" };
}

// ---- The menu ------------------------------------------------------------------------------------
function backup(file, tag) {
    if (!fs.existsSync(file)) return;
    fs.mkdirSync(BACKUPS, { recursive: true });
    const stamp = new Date().toISOString().replace(/[:.]/g, "-");
    fs.copyFileSync(file, path.join(BACKUPS, `${tag}.marking_menu.${stamp}.json`));
}
function writeRadial(file, radialMenu, tag) {
    const doc = readJson(file);
    doc.radialMenu = radialMenu;
    backup(file, tag);
    fs.writeFileSync(file, formatFile(doc), "utf8");
}

// ---- The profiles (engine/ui/radial_profiles.py's store, the same files) -------------------------
const DEFAULT = "Default";
function profileFolder() {
    if (process.env.GROOMLAB_RADIAL_MENUS) return process.env.GROOMLAB_RADIAL_MENUS;
    const base = process.platform === "win32" ? (process.env.APPDATA || os.homedir())
        : process.platform === "darwin" ? path.join(os.homedir(), "Library", "Application Support")
        : (process.env.XDG_CONFIG_HOME || path.join(os.homedir(), ".config"));
    return path.join(base, "GroomLab", "radial_menus");
}
function nameProblem(name) {
    name = (name || "").trim();
    if (!name) return "Give the profile a name";
    if (name.length > 48) return "Keep the name under 48 characters";
    if (/[\\/:*?"<>|\x00-\x1f]/.test(name) || name.startsWith(".") || name.endsWith(".")) return 'A name can\'t hold \\ / : * ? " < > | or start or end with a dot';
    if (["default", "active"].includes(name.toLowerCase())) return `"${name}" is taken by GroomLab`;
    return "";
}
const profilePath = (n) => path.join(profileFolder(), n + ".json");
function names() {
    let files = [];
    try { files = fs.readdirSync(profileFolder()); } catch (e) { return []; }
    return files.filter((f) => /\.json$/i.test(f) && f.toLowerCase() !== "active.json" && !nameProblem(f.slice(0, -5)))
        .map((f) => f.slice(0, -5)).sort((a, b) => a.toLowerCase().localeCompare(b.toLowerCase()));
}
const findName = (n) => names().find((x) => x.toLowerCase() === (n || "").trim().toLowerCase()) || null;
const profiles = () => [{ name: DEFAULT, builtin: true }, ...names().map((n) => ({ name: n, builtin: false }))];
const isDefault = (n) => (n || "").trim().toLowerCase() === DEFAULT.toLowerCase();
const validMenu = (m) => m && typeof m === "object" && Array.isArray(m.items);
const menuOf = (d) => (d && validMenu(d.radialMenu) ? d.radialMenu : validMenu(d) ? d : null);
function writeJson(file, data) {
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file + ".tmp", JSON.stringify(data, null, 2) + "\n", "utf8");
    fs.renameSync(file + ".tmp", file);
}
function activeName() {
    try { return findName(readJson(path.join(profileFolder(), "active.json")).active) || DEFAULT; } catch (e) { return DEFAULT; }
}
function setActive(n) {
    const found = isDefault(n) ? DEFAULT : findName(n);
    if (!found) throw new Error("No radial menu profile named " + n);
    writeJson(path.join(profileFolder(), "active.json"), { active: found });
}
function loadProfile(n) {
    if (isDefault(n)) return readJson(MENU_FILE).radialMenu;
    const found = findName(n);
    if (!found) throw new Error("No radial menu profile named " + n);
    const m = menuOf(readJson(profilePath(found)));
    if (!m) throw new Error(profilePath(found) + " is not a radial menu profile");
    return m;
}
function saveProfile(n, menu, create) {
    if (!validMenu(menu)) throw new Error("Not a radial menu (it has no items)");
    let found = findName(n);
    if (!found || create) {
        const p = nameProblem(n) || (found ? `A profile named "${found}" is here already` : "");
        if (p) throw new Error(p);
        found = n.trim();
    }
    writeJson(profilePath(found), { groomlabRadialProfile: 1, name: found, radialMenu: menu });
    return found;
}
function freeName(n) {
    let base = (n || "").trim().slice(0, 44) || "Profile";
    if (nameProblem(base)) base = "Profile";
    let out = base, k = 2;
    while (findName(out)) out = `${base} ${k++}`;
    return out;
}
function profileOp(b) {
    if (b.op === "activate") setActive(b.name);
    else if (b.op === "rename") {
        const found = findName(b.name);
        if (!found) throw new Error("No radial menu profile named " + b.name);
        const to = (b.to || "").trim(), taken = findName(to);
        const p = nameProblem(to) || (taken && taken !== found ? `A profile named "${taken}" is here already` : "");
        if (p) throw new Error(p);
        const wasActive = activeName() === found, menu = loadProfile(found);
        writeJson(profilePath(to), { groomlabRadialProfile: 1, name: to, radialMenu: menu });
        if (to !== found) fs.rmSync(profilePath(found), { force: true });
        if (wasActive) setActive(to);
    } else if (b.op === "delete") {
        const found = findName(b.name);
        if (!found) throw new Error("No radial menu profile named " + b.name);
        const wasActive = activeName() === found;
        fs.rmSync(profilePath(found));
        if (wasActive) setActive(DEFAULT);
    } else if (b.op === "import") {
        let d;
        try { d = JSON.parse(b.text || ""); } catch (e) { throw new Error("Not JSON: " + e.message); }
        const menu = menuOf(d);
        if (!menu) throw new Error("No radial menu in it (no radialMenu with items)");
        const name = (d && typeof d.name === "string" && d.name.trim()) || b.fallback || "Imported";
        return { profile: saveProfile(freeName(name), menu, true), active: activeName(), profiles: profiles() };
    } else throw new Error("No such operation: " + b.op);
    return { active: activeName(), profiles: profiles() };
}

// ---- HTTP ----------------------------------------------------------------------------------------
const TYPES = { ".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8", ".css": "text/css; charset=utf-8", ".svg": "image/svg+xml" };
function send(res, code, body, type) {
    res.writeHead(code, { "Content-Type": type || "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(typeof body === "string" || Buffer.isBuffer(body) ? body : JSON.stringify(body));
}
function body(req) {
    return new Promise((resolve, reject) => {
        let data = "";
        req.on("data", (c) => { data += c; if (data.length > 5e6) reject(new Error("too big")); });
        req.on("end", () => { try { resolve(JSON.parse(data || "{}")); } catch (e) { reject(e); } });
    });
}

const server = http.createServer(async (req, res) => {
    try {
        const url = new URL(req.url, "http://localhost");
        const p = decodeURIComponent(url.pathname);
        if (p === "/api/catalog") return send(res, 200, catalog());
        if (p === "/api/profiles" && req.method === "GET") return send(res, 200, { profiles: profiles(), active: activeName(), folder: profileFolder() });
        if (p === "/api/menu" && req.method === "GET") {
            const want = url.searchParams.get("profile") || activeName();
            try {
                const found = isDefault(want) ? null : findName(want);
                return send(res, 200, { profile: found || DEFAULT, builtin: !found, radialMenu: loadProfile(want) });
            } catch (e) { return send(res, 404, { error: e.message }); }
        }
        if (p === "/api/menu" && req.method === "POST") {
            const b = await body(req);
            if (!validMenu(b.radialMenu)) return send(res, 400, { error: "no radialMenu.items" });
            if (isDefault(b.profile)) {
                // The dev server's own: Default is the shipped file.
                writeRadial(MENU_FILE, b.radialMenu, "repo");
                const wrote = [MENU_FILE];
                if (b.maya && fs.existsSync(MAYA_MENU)) { writeRadial(MAYA_MENU, b.radialMenu, "maya"); wrote.push(MAYA_MENU); }
                return send(res, 200, { profile: DEFAULT, wrote, backups: BACKUPS, active: activeName(), profiles: profiles() });
            }
            try {
                const saved = saveProfile(b.profile || "", b.radialMenu, !!b.create);
                if (b.activate) setActive(saved);
                return send(res, 200, { profile: saved, active: activeName(), profiles: profiles() });
            } catch (e) { return send(res, 400, { error: e.message }); }
        }
        if (p === "/api/profiles" && req.method === "POST") {
            try { return send(res, 200, profileOp(await body(req))); } catch (e) { return send(res, 400, { error: e.message }); }
        }
        if (p.startsWith("/icons/")) {
            const name = path.basename(p.slice(7)).replace(/\.svg$/, "");
            for (const f of [name + ".svg", "groomLab_" + name + ".svg"]) {
                const file = path.join(ICONS, f);
                if (fs.existsSync(file)) return send(res, 200, fs.readFileSync(file), TYPES[".svg"]);
            }
            return send(res, 404, { error: "no icon " + name });
        }
        const file = path.join(PAGE, p === "/" ? "index.html" : path.normalize(p).replace(/^([\\/])+/, ""));
        if (!file.startsWith(PAGE) || !fs.existsSync(file) || fs.statSync(file).isDirectory()) return send(res, 404, { error: "not found" });
        return send(res, 200, fs.readFileSync(file), TYPES[path.extname(file)] || "application/octet-stream");
    } catch (e) {
        return send(res, 500, { error: String(e && e.message || e) });
    }
});

if (args.includes("--check-format")) {
    // The file written back as read: the same bytes (the formatter keeps the hand-written layout).
    const text = fs.readFileSync(MENU_FILE, "utf8").replace(/\r\n/g, "\n");
    const again = formatFile(JSON.parse(text));
    if (again === text) { console.log("format: identical"); process.exit(0); }
    const a = text.split("\n"), b = again.split("\n");
    for (let i = 0; i < Math.max(a.length, b.length); ++i) if (a[i] !== b[i]) { console.log("line", i + 1, "\n-", a[i], "\n+", b[i]); break; }
    process.exit(1);
}

server.on("error", (e) => {
    // Already running (a second launch): open the page it serves.
    if (e.code !== "EADDRINUSE") throw e;
    const url = `http://127.0.0.1:${PORT}/`;
    console.log(`Already running: ${url}`);
    if (!args.includes("--no-open")) exec(process.platform === "win32" ? `start "" "${url}"` : `open "${url}"`);
    setTimeout(() => process.exit(0), 300);
});
server.listen(PORT, "127.0.0.1", () => {
    const url = `http://127.0.0.1:${PORT}/`;
    console.log(`GroomLab Radial Editor (dev): ${url}`);
    console.log(`  profiles: ${profileFolder()}`);
    console.log(`  menu: ${MENU_FILE}`);
    console.log(`  maya: ${fs.existsSync(MAYA_MENU) ? MAYA_MENU : "(no Maya install found)"}`);
    if (!args.includes("--no-open")) exec(process.platform === "win32" ? `start "" "${url}"` : `open "${url}"`);
});
