// SPDX-License-Identifier: Apache-2.0
// GroomLab's Radial Editor (GroomLab > Settings > Radial Menu Settings): edits a radial menu profile
// (engine/ui/radial_profiles.py: marking_menu.json's radialMenu, the person's own copy) on a stage
// drawn as the hosts paint the menu: rings of pills, a submenu's ring opening around its own pill,
// or the pie look's wedges (pie.js). Edit arranges the rings (drag a pill to another slot, click it
// to edit it, a dashed slot adds one); Test uses them as GroomLab does (hold the button or S, flick
// toward an item, let go). Served by the host (radial_profiles.EditorServer in Maya, the app's
// radial::EditorServer) or by tools/radial_designer/server.js, which also edits the shipped Default.
"use strict";

// ---- The app's geometry (marking_menu.cpp) -------------------------------------------------------
const P = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"];
const G = { reachX: 100, reachY: 72, h: 28, icon: 16, pad: 11, gap: 7, check: 7, chev: 10, dead: 18, openShare: 0.8 };
const dir = (i) => { const a = i * Math.PI / 4; return { x: Math.sin(a), y: -Math.cos(a) }; };
const posIndex = (name) => P.indexOf(name);
// The root ring's slot count (radialMenu.slots, 4..16; 8 the compass points). Submenus keep 8. A ring
// of 8 names its slots by compass point ("N"); any other count by number, 0 at the top, clockwise.
const SLOTS_MIN = 4, SLOTS_MAX = 16;
const rootSlots = () => Math.max(SLOTS_MIN, Math.min(SLOTS_MAX, (S.menu && S.menu.slots) || 8));
const slotOf = (pos, n = 8) => {
    if (typeof pos === "number") return Number.isInteger(pos) && pos >= 0 && pos < n ? pos : -1;
    const i = P.indexOf(pos);
    return i < 0 ? -1 : n === 8 ? i : Math.round(i * n / 8) % n;
};
const posOf = (slot, n = 8) => (n === 8 ? P[slot] : slot);
const slotName = (slot, n = 8) => (n === 8 ? P[slot] : `#${slot + 1}`);
const dirN = (slot, n = 8) => { const a = slot * 2 * Math.PI / n; return { x: Math.sin(a), y: -Math.cos(a) }; };
const SAMPLE_GROUPS = ["bangs", "fringe", "crown", "sides", "nape"];

const $ = (id) => document.getElementById(id);
const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; };
const clone = (v) => JSON.parse(JSON.stringify(v));
const store = {
    get(k) { try { return localStorage.getItem(k); } catch (e) { return null; } },
    set(k, v) { try { localStorage.setItem(k, v); } catch (e) { /* private window */ } },
    del(k) { try { localStorage.removeItem(k); } catch (e) { /* private window */ } },
};

// ---- State ---------------------------------------------------------------------------------------
const S = {
    cat: null,           // the catalog (server.js catalog())
    menu: null,          // radialMenu as edited
    saved: "",           // radialMenu as last read or saved (JSON)
    files: {},           // where it is read from and written to
    path: [],            // the submenus open in Edit: indices from the root ring
    optTool: "comb",     // Brush Options' ring: the brush whose options show
    sel: null,           // the selected item in the open ring: its index (-1 none)
    mode: "edit",
    scale: Number(store.get("rd.scale")) || 1.5,
    undo: [], redo: [],
    test: null,          // Test's open menu (levels...)
    testTool: "comb", testGroups: new Set(), testChecks: {}, log: [],
};

// ---- The catalog's names -------------------------------------------------------------------------
const toolOf = (id) => S.cat.tools.find((t) => t.id === id);
const actionOf = (id) => S.cat.actions[id];
const colorOf = (cat) => {
    if (cat === "guides") return "#e8e6e1";
    const c = S.cat.colors[cat];
    return c && c.startsWith("#") ? c : "#7e9cb8";
};
function settingLabel(setting) {
    const ch = S.cat.choices[setting];
    if (ch && ch.label) return ch.label;
    const s = S.cat.settings[setting];
    return s ? s.label : setting;
}
function choiceOf(setting, value) {
    const ch = S.cat.choices[setting];
    return ch && (ch.items || []).find((i) => i.value === value);
}
function kindOf(item) {
    if (item.tool !== undefined) return "tool";
    if (item.action !== undefined) return "action";
    if (item.generator !== undefined) return "generator";
    if (item.items !== undefined) return "submenu";
    if (item.setting !== undefined) return "option";
    return "submenu";
}

// What a menu item shows: its label, icon, hover color, and whether it opens a ring or has a state.
function look(item) {
    const k = kindOf(item);
    if (k === "tool") {
        const t = toolOf(item.tool);
        return { label: item.label || (t ? t.label : item.tool || "(pick a brush)"), icon: item.icon || (t && t.icon), color: t ? colorOf(t.category) : null, bad: !t };
    }
    if (k === "action") {
        const a = actionOf(item.action);
        return { label: item.label || (a ? a.label : item.action || "(pick an action)"), icon: item.icon || (a && a.icon), checkable: !!(a && a.checkable) || !!item.offLabel, bad: !a };
    }
    if (k === "option") {
        const ch = item.value ? choiceOf(item.setting, item.value) : null;
        return { label: item.label || (ch ? ch.label : item.value || settingLabel(item.setting)), icon: item.icon, checkable: true, bad: !S.cat.settings[item.setting] && !S.cat.choices[item.setting] };
    }
    return { label: item.label || "(submenu)", icon: item.icon, sub: true };
}

// ---- Rings ---------------------------------------------------------------------------------------
// The ring at a path: {kind: "items", items, owner} | {kind: "options", rows, owner} | {kind: "groups", owner}.
function ringAt(path) {
    let items = S.menu.items, owner = null;
    for (const i of path) {
        owner = items[i];
        if (!owner) return { kind: "items", items: S.menu.items, owner: null, n: rootSlots() };
        if (owner.generator === "brushOptions") return { kind: "options", owner, n: 8 };
        if (owner.generator === "guideGroups") return { kind: "groups", owner, n: 8 };
        owner.items = owner.items || [];
        items = owner.items;
    }
    return { kind: "items", items, owner, n: path.length ? 8 : rootSlots() };
}
const optPositions = () => (S.menu.brushOptions && S.menu.brushOptions.positions) || P.slice();
function optRows(tool) {
    S.menu.brushOptions = S.menu.brushOptions || { positions: P.slice(), tools: {} };
    S.menu.brushOptions.tools = S.menu.brushOptions.tools || {};
    return S.menu.brushOptions.tools[tool] || [];
}
// The open ring's entries at their slots: [{slot (0..7), item, index}].
function slotsOf(ring) {
    if (ring.kind === "items") return ring.items.map((item, index) => ({ slot: slotOf(item.position, ring.n), item, index }));
    if (ring.kind === "options") {
        const pos = optPositions();
        return optRows(S.optTool).slice(0, 8).map((item, index) => ({ slot: posIndex(pos[index]), item, index }));
    }
    return [];
}

// ---- Edits (undoable) ----------------------------------------------------------------------------
function edit(fn) {
    S.undo.push(JSON.stringify(S.menu));
    if (S.undo.length > 200) S.undo.shift();
    S.redo = [];
    fn();
    changed();
}
function changed() {
    store.set(draftKey(), JSON.stringify({ at: Date.now(), menu: S.menu }));
    render();
}
function undo() { if (!S.undo.length) return; S.redo.push(JSON.stringify(S.menu)); S.menu = JSON.parse(S.undo.pop()); fixPath(); changed(); }
function redo() { if (!S.redo.length) return; S.undo.push(JSON.stringify(S.menu)); S.menu = JSON.parse(S.redo.pop()); fixPath(); changed(); }
function fixPath() {
    let items = S.menu.items;
    for (let d = 0; d < S.path.length; ++d) {
        const it = items[S.path[d]];
        if (!it || (it.items === undefined && !it.generator)) { S.path = S.path.slice(0, d); break; }
        if (it.generator) { S.path = S.path.slice(0, d + 1); break; }
        items = it.items;
    }
    S.sel = null;
}
const dirty = () => JSON.stringify(S.menu) !== S.saved;

// Move the entry at `fromSlot` of the open ring to `toSlot` (swapping with what is there).
function moveSlot(fromSlot, toSlot) {
    if (fromSlot === toSlot) return;
    const ring = ringAt(S.path);
    if (ring.kind === "items") {
        const a = ring.items.find((i) => slotOf(i.position, ring.n) === fromSlot), b = ring.items.find((i) => slotOf(i.position, ring.n) === toSlot);
        if (!a) return;
        edit(() => { a.position = posOf(toSlot, ring.n); if (b) b.position = posOf(fromSlot, ring.n); });
        S.sel = ring.items.indexOf(a);
    } else if (ring.kind === "options") {
        const pos = optPositions(), rows = S.menu.brushOptions.tools[S.optTool];
        const from = pos.indexOf(P[fromSlot]), to = pos.indexOf(P[toSlot]);
        if (from < 0 || to < 0 || !rows) return;
        edit(() => {
            const row = rows.splice(from, 1)[0];
            rows.splice(Math.min(to, rows.length), 0, row);
        });
        S.sel = Math.min(to, rows.length - 1);
    }
    render();
}
function removeSel() {
    const ring = ringAt(S.path);
    if (S.sel == null || S.sel < 0) return;
    if (ring.kind === "items") edit(() => ring.items.splice(S.sel, 1));
    else if (ring.kind === "options") edit(() => {
        const rows = S.menu.brushOptions.tools[S.optTool];
        rows.splice(S.sel, 1);
        if (!rows.length) delete S.menu.brushOptions.tools[S.optTool];
    });
    S.sel = null;
    render();
}
// A new entry in the open ring at `slot` from the picker's choice.
function addAt(slot, entry) {
    const ring = ringAt(S.path);
    if (ring.kind === "items") {
        edit(() => ring.items.push(Object.assign({ position: posOf(slot, ring.n) }, entry)));
        // the file lists a ring's items in no fixed order; the new one goes last
        S.sel = ring.items.length - 1;
    } else if (ring.kind === "options") {
        edit(() => {
            const tools = S.menu.brushOptions.tools;
            tools[S.optTool] = tools[S.optTool] || [];
            tools[S.optTool].push(entry);
        });
        S.sel = S.menu.brushOptions.tools[S.optTool].length - 1;
    }
    render();
}
function openRing(index) {
    S.path = S.path.concat(index);
    S.sel = null;
    const ring = ringAt(S.path);
    if (ring.kind === "options" && !toolOf(S.optTool)) S.optTool = "comb";
    render();
}
function back() { if (S.path.length) { S.sel = S.path[S.path.length - 1]; S.path = S.path.slice(0, -1); render(); } }

// ---- Checks --------------------------------------------------------------------------------------
function checks() {
    const out = [];
    const walk = (items, path, where) => {
        const seen = {}, n = path.length ? 8 : rootSlots();
        items.forEach((item, i) => {
            const p = path.concat(i), name = where + " › " + look(item).label, slot = slotOf(item.position, n);
            if (slot < 0) out.push({ err: true, path, sel: i, text: `${name}: no slot (${n === 8 ? "a compass point" : `0 to ${n - 1}`})` });
            else if (seen[slot] != null) out.push({ err: true, path, sel: i, text: `${where}: two items at ${slotName(slot, n)}` });
            else if (n !== 8 && typeof item.position !== "number") out.push({ path, sel: i, text: `${name}: a compass position in a ring of ${n} slots` });
            if (slot >= 0) seen[slot] = i;
            const k = kindOf(item);
            if (k === "tool" && !toolOf(item.tool)) out.push({ err: true, path, sel: i, text: `${name}: no brush "${item.tool}"` });
            if (k === "action" && !actionOf(item.action)) out.push({ err: true, path, sel: i, text: `${name}: no action "${item.action}"` });
            if ((k === "submenu" || k === "generator") && !item.label) out.push({ path, sel: i, text: `${where}: a submenu without a label` });
            if (k === "submenu" && !(item.items || []).length) out.push({ path, sel: i, text: `${name}: an empty ring` });
            if (k === "generator" && !["brushOptions", "guideGroups"].includes(item.generator)) out.push({ err: true, path, sel: i, text: `${name}: GroomLab has no "${item.generator}" generator` });
            if (k === "submenu") walk(item.items || [], p, name);
        });
    };
    walk(S.menu.items, [], "Root");
    if (isPie()) out.push({ path: [], text: "Look: Pie. Maya draws it; the standalone app still draws pills." });
    if (S.menu.items.length > rootSlots()) out.push({ err: true, path: [], text: `Root: ${S.menu.items.length} items in ${rootSlots()} slots` });
    const bo = S.menu.brushOptions;
    if (bo) {
        const genPath = findGenerator(S.menu.items, "brushOptions", []);
        for (const [tool, rows] of Object.entries(bo.tools || {})) {
            if (!toolOf(tool)) out.push({ err: true, path: genPath, tool, text: `Brush Options: no brush "${tool}"` });
            if (rows.length > 8) out.push({ err: true, path: genPath, tool, text: `Brush Options › ${tool}: ${rows.length} options, only 8 show` });
            rows.forEach((r, i) => {
                if (r.setting !== undefined) {
                    if (!S.cat.settings[r.setting] && !S.cat.choices[r.setting]) out.push({ err: true, path: genPath, tool, sel: i, text: `Brush Options › ${tool}: no setting "${r.setting}"` });
                    else if (!S.cat.wired.includes(r.setting)) out.push({ path: genPath, tool, sel: i, text: `Brush Options › ${tool}: "${r.setting}" needs code in the hosts (only ${S.cat.wired.join(", ")} switch from the menu today)` });
                    if (r.value && !choiceOf(r.setting, r.value)) out.push({ err: true, path: genPath, tool, sel: i, text: `Brush Options › ${tool}: "${r.value}" is not a value of ${r.setting}` });
                } else if (r.action !== undefined && !actionOf(r.action)) out.push({ err: true, path: genPath, tool, sel: i, text: `Brush Options › ${tool}: no action "${r.action}"` });
            });
        }
    }
    return out;
}
function findGenerator(items, gen, path) {
    for (let i = 0; i < items.length; ++i) {
        if (items[i].generator === gen) return path.concat(i);
        if (items[i].items) { const f = findGenerator(items[i].items, gen, path.concat(i)); if (f) return f; }
    }
    return null;
}

// ---- Drawing the pills ---------------------------------------------------------------------------
const measure = (() => {
    const c = document.createElement("canvas").getContext("2d");
    return (text) => { c.font = "500 12px 'Segoe UI', system-ui, sans-serif"; return c.measureText(text).width; };
})();
function pillWidth(lk, hub) {
    let w = measure(lk.label) + 2 * G.pad;
    if (lk.icon) w += G.icon + G.gap;
    if (lk.checkable) w += G.check * 2 + G.gap;
    if (lk.sub && !hub) w += G.chev;
    return Math.ceil(w);
}
// A pill's box around the middle (the menu's own pixels): N and S centered, the east side's starting
// near their anchors, the west side's ending near theirs (layoutLevel).
function pillBox(slot, w, n = 8) {
    const d = dirN(slot, n), ax = d.x * G.reachX, ay = d.y * G.reachY;
    let left = ax - w / 2;
    if (d.x > 0.3) left = ax - 18; else if (d.x < -0.3) left = ax - w + 18;
    return { x: left, y: ay - G.h / 2, w, h: G.h };
}
function iconEl(name) {
    const i = el("span", "ico ico-mask");
    i.style.setProperty("--src", `url("icons/${encodeURIComponent(name)}")`);
    return i;
}
function readableOn(hex) {
    const m = /^#?([0-9a-f]{6})$/i.exec(hex || "");
    if (!m) return "#f3f1ec";
    const n = parseInt(m[1], 16), r = n >> 16, g = (n >> 8) & 255, b = n & 255;
    return 0.299 * r + 0.587 * g + 0.114 * b > 150 ? "#1b1a17" : "#f3f1ec";
}
// A pill element at a box (the menu's pixels from the middle `c`, in stage pixels).
function pillEl(lk, box, c, opts = {}) {
    const s = S.scale, p = el("div", "pill");
    p.style.setProperty("--s", s);
    p.style.left = c.x + box.x * s + "px";
    p.style.top = c.y + box.y * s + "px";
    p.style.width = box.w * s + "px";
    p.style.height = box.h * s + "px";
    if (lk.checkable) p.appendChild(el("span", "chk" + (opts.checked ? " on" : "")));
    if (lk.icon) p.appendChild(iconEl(lk.icon));
    p.appendChild(el("span", "lbl", lk.label));
    if (lk.sub && !opts.hub) p.appendChild(el("span", "chev", "›"));
    if (lk.color) { p.style.setProperty("--fill", lk.color); p.style.setProperty("--ink", readableOn(lk.color)); }
    if (lk.color && !opts.lit) p.querySelectorAll(".ico").forEach((i) => (i.style.color = lk.color));
    if (opts.lit) p.classList.add("lit");
    if (opts.hub) p.classList.add("hub");
    if (opts.off) p.classList.add("off");
    return p;
}
function stageCenter() {
    const r = $("stage").getBoundingClientRect();
    return { x: r.width / 2, y: r.height / 2 + 10 };
}

// ---- Edit mode's stage ---------------------------------------------------------------------------
let drag = null;  // {slot, start, el, float, moved}

function renderEdit() {
    const layer = $("layer"), c = stageCenter(), s = S.scale;
    layer.innerHTML = "";
    layer.className = "stage-layer edit";
    const ring = ringAt(S.path);
    const badSel = new Set(checks().filter((w) => sameArr(w.path, S.path) && (ring.kind !== "options" || w.tool === S.optTool)).map((w) => w.sel));

    // The middle: the submenu's own pill as the hub (click: back), else the root's dot and context.
    if (S.path.length) {
        const owner = ring.owner, lk = look(owner), w = pillWidth(lk, true);
        const hub = pillEl(lk, { x: -w / 2, y: -G.h / 2, w, h: G.h }, c, { hub: true });
        hub.title = "Back to the ring it opens from (Esc)";
        hub.onclick = back;
        layer.appendChild(hub);
    } else {
        const d = el("div", "dot");
        Object.assign(d.style, { left: c.x - 5 * s + "px", top: c.y - 5 * s + "px", width: 10 * s + "px", height: 10 * s + "px" });
        layer.appendChild(d);
        const ctx = el("div", "ctx", "groomShape1");
        Object.assign(ctx.style, { left: c.x + "px", top: c.y - (G.reachY + (taken0() ? 0 : 30)) * s + "px", fontSize: 12 * s + "px" });
        ctx.title = "Over the root's N the menu shows the groom it works on: an item at N covers it";
        layer.appendChild(ctx);
    }

    if (ring.kind === "groups") {
        SAMPLE_GROUPS.slice(0, 8).forEach((g, i) => {
            const lk = { label: g }, w = pillWidth(lk);
            const slotOrder = [0, 1, 2, 3, 4, 5, 6, 7];
            const p = pillEl(lk, pillBox(slotOrder[i], w, 8), c, { off: true });
            p.title = "Made from the groom's guide groups when the menu opens (sample names)";
            layer.appendChild(p);
        });
        return;
    }

    const slots = slotsOf(ring), taken = new Map(slots.map((e) => [e.slot, e]));
    const nextOpt = ring.kind === "options" ? posIndex(optPositions()[optRows(S.optTool).length]) : -1;
    for (let slot = 0; slot < ring.n; ++slot) {
        const e = taken.get(slot);
        const lab = el("div", "slot-label", slotName(slot, ring.n));
        const d = dirN(slot, ring.n);
        Object.assign(lab.style, { left: c.x + d.x * (G.reachX + 62) * s * 0.0 + d.x * 46 * s + "px", top: c.y + d.y * 40 * s + "px" });
        layer.appendChild(lab);
        if (!e) {
            if (ring.kind === "options" && slot !== nextOpt) continue;
            const lk = { label: "+" }, w = 44, p = pillEl(lk, pillBox(slot, w, ring.n), c);
            p.classList.add("ghost");
            p.dataset.slot = slot;
            p.title = ring.kind === "options" ? "Add an option (the next in the fill order)" : `Add an item at ${slotName(slot, ring.n)}`;
            p.onclick = () => openPicker(ring.kind === "options" ? "option" : "add", { slot });
            layer.appendChild(p);
            continue;
        }
        const lk = look(e.item), w = pillWidth(lk);
        const checked = lk.checkable && !!S.testChecks[checkKey(e.item)];
        const p = pillEl(lk, pillBox(slot, w, ring.n), c, { lit: S.sel === e.index, checked });
        p.dataset.slot = slot;
        if (S.sel === e.index) p.classList.add("sel");
        if (badSel.has(e.index)) p.classList.add("bad");
        p.title = (e.item.tip || "") + (lk.sub ? "\nDouble-click: open its ring" : "") + "\nDrag: move it to another slot";
        p.addEventListener("pointerdown", (ev) => startDrag(ev, slot, e.index, p));
        layer.appendChild(p);
    }
}
const taken0 = () => { const r = ringAt(S.path); return r.kind !== "items" || r.items.some((i) => slotOf(i.position, r.n) === 0); };
const sameArr = (a, b) => a && b && a.length === b.length && a.every((v, i) => v === b[i]);
// A second click on the same thing soon after the first: a double-click. (Each click redraws the stage
// and the tree, so the browser's own dblclick never sees two clicks on one element.)
let lastClick = { key: null, at: 0 };
function clickTwice(key) {
    const now = performance.now(), twice = lastClick.key === key && now - lastClick.at < 450;
    lastClick = twice ? { key: null, at: 0 } : { key, at: now };
    return twice;
}
// The open ring's item `index` opens a ring of its own.
function opensRing(index) {
    const ring = ringAt(S.path);
    return ring.kind === "items" && !!ring.items[index] && !!look(ring.items[index]).sub;
}
// A click on the open ring's item: selects it; the second of a double-click opens its ring.
function clickItem(index) {
    if (clickTwice(`ring:${S.path.join(".")}:${index}`) && opensRing(index)) { openRing(index); return; }
    S.sel = index;
    render();
}

function slotAt(x, y, n = 8) {
    // The slot under the stage point: a pill under it, else the direction (past the dead zone).
    const c = stageCenter(), dx = x - c.x, dy = y - c.y, len = Math.hypot(dx, dy);
    if (len < G.dead * S.scale) return -1;
    let best = -1, bestDot = -2;
    for (let i = 0; i < n; ++i) {
        const d = dirN(i, n), dot = (dx * d.x + dy * d.y) / len;
        if (dot > bestDot) { bestDot = dot; best = i; }
    }
    return best;
}
function startDrag(ev, slot, index, pill) {
    if (ev.button !== 0) return;
    ev.preventDefault();
    $("stage").focus();
    const r = $("stage").getBoundingClientRect();
    drag = { slot, index, pill, start: { x: ev.clientX, y: ev.clientY }, moved: false, rect: r, over: -1 };
    pill.setPointerCapture(ev.pointerId);
    pill.onpointermove = (e) => {
        const dx = e.clientX - drag.start.x, dy = e.clientY - drag.start.y;
        if (!drag.moved && Math.hypot(dx, dy) < 5) return;
        if (!drag.moved) {
            drag.moved = true;
            drag.float = pill.cloneNode(true);
            drag.float.classList.add("float");
            drag.float.classList.remove("sel");
            $("layer").appendChild(drag.float);
            pill.classList.add("dragging");
            drag.ox = parseFloat(pill.style.left); drag.oy = parseFloat(pill.style.top);
        }
        drag.float.style.left = drag.ox + dx + "px";
        drag.float.style.top = drag.oy + dy + "px";
        const over = slotAt(e.clientX - r.left, e.clientY - r.top, ringAt(S.path).n);
        if (over !== drag.over) {
            document.querySelectorAll(".pill.drop").forEach((p) => p.classList.remove("drop"));
            drag.over = over;
            const t = document.querySelector(`.pill[data-slot="${over}"]:not(.float)`);
            if (t && over !== slot) t.classList.add("drop");
        }
    };
    pill.onpointerup = (e) => {
        pill.onpointermove = pill.onpointerup = null;
        const d = drag;
        drag = null;
        if (!d.moved) { clickItem(index); return; }
        const over = slotAt(e.clientX - r.left, e.clientY - r.top, ringAt(S.path).n);
        if (over >= 0 && over !== slot) moveSlot(slot, over); else render();
    };
}

// ---- Test mode: the menu as GroomLab runs it -----------------------------------------------------
const checkKey = (item) => item.setting !== undefined ? `${item.setting}=${item.value || ""}` : item.action || item.tool || item.label;

// The test ring's entries: {label..., kind, item, slot, children}.
function testEntries(path) {
    const ring = ringAt(path);
    if (ring.kind === "items") return ring.items.map((item, index) => ({ item, index, slot: slotOf(item.position, ring.n), lk: look(item), leaf: !look(item).sub }));
    if (ring.kind === "options") {
        const pos = optPositions(), rows = optRows(S.testTool);
        if (!rows.length) return [{ item: {}, index: 0, slot: posIndex(pos[0]), lk: { label: "No options" }, leaf: true, off: true }];
        return rows.slice(0, 8).map((item, index) => ({ item, index, slot: posIndex(pos[index]), lk: look(item), leaf: true }));
    }
    const groups = SAMPLE_GROUPS.slice(0, 8);
    return groups.map((g, index) => ({ item: { group: g }, index, slot: index, lk: { label: g, checkable: true }, leaf: true, group: g }));
}
function layoutTest(level) {
    const s = S.scale;
    level.entries = testEntries(level.path);
    level.n = ringAt(level.path).n;
    level.boxes = level.entries.map((e) => {
        const b = pillBox(e.slot, pillWidth(e.lk), level.n);
        return { x: level.c.x + b.x * s, y: level.c.y + b.y * s, w: b.w * s, h: b.h * s, b };
    });
}
function testPopup(at, how) {
    const level = { path: [], c: at, opened: -1 };
    layoutTest(level);
    S.test = { levels: [level], hovered: -1, held: how === "button", key: how === "key", cursor: at, press: at, moved: false };
    renderTest();
}
function testLevel() { return S.test.levels[S.test.levels.length - 1]; }
function testItemAt(at) {
    if (isPie()) return pieItemAt(at);
    const lv = testLevel();
    for (let i = 0; i < lv.boxes.length; ++i) {
        const b = lv.boxes[i];
        if (at.x >= b.x && at.x <= b.x + b.w && at.y >= b.y && at.y <= b.y + b.h) return i;
    }
    const dx = at.x - lv.c.x, dy = at.y - lv.c.y, len = Math.hypot(dx, dy);
    if (len < G.dead * S.scale) return -1;
    let best = -1, bestDot = Math.cos(Math.PI / (lv.n || 8)) - 1e-6;
    lv.entries.forEach((e, i) => {
        const d = dirN(e.slot, lv.n || 8), dot = (dx * d.x + dy * d.y) / len;
        if (dot > bestDot) { bestDot = dot; best = i; }
    });
    return best;
}
function testOpen(index) {
    if (isPie()) return pieOpen(index);
    const lv = testLevel(), b = lv.boxes[index];
    lv.opened = index;
    const level = { path: lv.path.concat(lv.entries[index].index), c: { x: b.x + b.w / 2, y: b.y + b.h / 2 }, opened: -1 };
    layoutTest(level);
    S.test.levels.push(level);
    S.test.hovered = -1;
}
function testBack() {
    if (!S.test) return;
    if (S.test.levels.length <= 1) { S.test = null; renderTest(); return; }
    S.test.levels.pop();
    testLevel().opened = -1;
    S.test.hovered = -1;
    renderTest();
}
function testTrack(at) {
    if (isPie()) return pieTrack(at);
    const T = S.test;
    T.cursor = at;
    if (Math.hypot(at.x - T.press.x, at.y - T.press.y) > G.dead * S.scale) T.moved = true;
    // Back into the middle of the ring this one came from: that ring again.
    if (T.levels.length > 1) {
        const from = T.levels[T.levels.length - 2];
        if (Math.hypot(at.x - from.c.x, at.y - from.c.y) < G.dead * S.scale && Math.hypot(at.x - testLevel().c.x, at.y - testLevel().c.y) > G.dead * S.scale) {
            T.levels.pop(); testLevel().opened = -1;
        }
    }
    T.hovered = testItemAt(at);
    const lv = testLevel();
    if (T.hovered >= 0 && !lv.entries[T.hovered].leaf) {
        const b = lv.boxes[T.hovered];
        const inside = at.x >= b.x && at.x <= b.x + b.w && at.y >= b.y && at.y <= b.y + b.h;
        const pc = { x: b.x + b.w / 2, y: b.y + b.h / 2 };
        const toPill = Math.hypot(pc.x - lv.c.x, pc.y - lv.c.y);
        const along = ((at.x - lv.c.x) * (pc.x - lv.c.x) + (at.y - lv.c.y) * (pc.y - lv.c.y)) / (toPill || 1);
        if (inside || ((T.held || T.key) && along >= G.openShare * toPill)) testOpen(T.hovered);
    }
    renderTest();
}
function testPick(index) {
    const e = testLevel().entries[index];
    if (!e || e.off) return;
    if (!e.leaf) { testOpen(index); renderTest(); return; }
    let what;
    if (e.group) {
        if (S.testGroups.has(e.group)) S.testGroups.delete(e.group); else S.testGroups.add(e.group);
        what = `guide group "${e.group}" (picked as a working group)`;
    } else {
        const k = kindOf(e.item);
        if (k === "tool") what = `brush ${e.item.tool}`;
        else if (k === "action") what = `action ${e.item.action}`;
        else what = `option ${e.item.setting}${e.item.value ? " = " + e.item.value : ""}`;
        if (k === "tool" && toolOf(e.item.tool)) S.testTool = e.item.tool;
        if (e.lk.checkable) {
            const key = checkKey(e.item);
            if (e.item.value) Object.keys(S.testChecks).filter((x) => x.startsWith(e.item.setting + "=")).forEach((x) => delete S.testChecks[x]);
            S.testChecks[key] = e.item.value ? true : !S.testChecks[key];
        }
    }
    S.log.unshift({ label: e.lk.label, what, at: new Date().toLocaleTimeString() });
    S.log = S.log.slice(0, 12);
    toast(`Picked ${e.lk.label}: ${what}`);
    S.test = null;
    render();
}
function testRelease(at) {
    const T = S.test;
    if (!T) return;
    const wasHeld = T.held || T.key;
    T.held = false; T.key = false;
    if (wasHeld && T.moved) {
        const i = testItemAt(at);
        if (i >= 0 && testLevel().entries[i].leaf) { testPick(i); return; }
    }
    renderTest();  // stays open for clicks
}
function testClick(at) {
    if (isPie()) return pieClick(at);
    const T = S.test;
    const i = testItemAt(at), lv = testLevel();
    const inMiddle = Math.hypot(at.x - lv.c.x, at.y - lv.c.y) < G.dead * S.scale;
    const onPill = i >= 0 && (() => { const b = lv.boxes[i]; return at.x >= b.x && at.x <= b.x + b.w && at.y >= b.y && at.y <= b.y + b.h; })();
    if (inMiddle) return testBack();
    if (onPill || i >= 0) return testPick(i);
    T && (S.test = null);
    renderTest();
}

function renderTest() {
    const layer = $("layer"), s = S.scale;
    layer.innerHTML = "";
    layer.className = "stage-layer";
    $("hint").innerHTML = S.test ? "Flick toward an item and let go · click the middle or Esc: back a ring · click away: close"
        : "Hold the left button (or hold <kbd>S</kbd>) anywhere here, flick toward an item, let go. Let go without moving: it stays open for clicks.";
    if (!S.test) { renderTools(); return; }
    if (isPie()) return renderPieTest();
    const T = S.test, lv = testLevel();
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    svg.setAttribute("class", "lines");
    const line = (a, b, dash, alpha) => {
        const l = document.createElementNS(svg.namespaceURI, "line");
        Object.entries({ x1: a.x, y1: a.y, x2: b.x, y2: b.y, stroke: `rgba(243,241,236,${alpha})`, "stroke-width": 1.5 * s, "stroke-linecap": "round" }).forEach(([k, v]) => l.setAttribute(k, v));
        if (dash) l.setAttribute("stroke-dasharray", `${4 * s} ${4 * s}`);
        svg.appendChild(l);
    };
    for (let i = 0; i + 1 < T.levels.length; ++i) {
        line(T.levels[i].c, T.levels[i + 1].c, true, 0.17);
        const d = el("div", "dot");
        Object.assign(d.style, { left: T.levels[i].c.x - 4 * s + "px", top: T.levels[i].c.y - 4 * s + "px", width: 8 * s + "px", height: 8 * s + "px", opacity: 0.5 });
        layer.appendChild(d);
    }
    const dx = T.cursor.x - lv.c.x, dy = T.cursor.y - lv.c.y, len = Math.hypot(dx, dy);
    if (len >= G.dead * s) line({ x: lv.c.x + dx * (6 * s / len), y: lv.c.y + dy * (6 * s / len) }, T.cursor, false, 0.2);
    layer.appendChild(svg);
    if (T.levels.length > 1) {
        const from = T.levels[T.levels.length - 2], owner = from.entries[from.opened].lk, w = pillWidth(owner, true);
        layer.appendChild(pillEl(owner, { x: -w / 2, y: -G.h / 2, w, h: G.h }, lv.c, { hub: true }));
    } else {
        const d = el("div", "dot");
        Object.assign(d.style, { left: lv.c.x - 5 * s + "px", top: lv.c.y - 5 * s + "px", width: 10 * s + "px", height: 10 * s + "px" });
        layer.appendChild(d);
        const ctx = el("div", "ctx", "groomShape1");
        Object.assign(ctx.style, { left: lv.c.x + "px", top: lv.c.y - G.reachY * s + "px", fontSize: 12 * s + "px" });
        layer.appendChild(ctx);
    }
    lv.entries.forEach((e, i) => {
        const checked = e.group ? (S.testGroups.size === 0 || S.testGroups.has(e.group)) : !!S.testChecks[checkKey(e.item)];
        layer.appendChild(pillEl(e.lk, lv.boxes[i].b, lv.c, { lit: i === T.hovered && !e.off, checked, off: e.off }));
    });
}

// ---- Panels --------------------------------------------------------------------------------------
function render() {
    $("stage").classList.toggle("testing", S.mode === "test");
    document.querySelectorAll("#modeSeg button").forEach((b) => b.classList.toggle("on", b.dataset.mode === S.mode));
    $("zoom").value = S.scale;
    $("zoomVal").textContent = Math.round(S.scale * 100) + "%";
    $("undoBtn").disabled = !S.undo.length;
    $("redoBtn").disabled = !S.redo.length;
    const st = $("status");
    st.textContent = dirty() ? "Unsaved changes" : "Saved";
    st.classList.toggle("dirty", dirty());
    renderProfiles();
    renderCrumbs();
    renderTree();
    renderWarns();
    if (S.mode === "edit") {
        $("hint").innerHTML = isPie()
            ? "Drag a wedge to another slot · click to edit · double-click a submenu to open its ring outside · the hole goes back · <kbd>Del</kbd> removes"
            : "Drag a pill to another slot · click to edit · double-click a submenu to open its ring · <kbd>Del</kbd> removes · <kbd>Esc</kbd> back";
        isPie() ? renderPieEdit() : renderEdit();
    } else renderTest();
    renderTools();
    renderInspector();
}

function renderCrumbs() {
    const c = $("crumbs");
    c.innerHTML = "";
    if (S.mode !== "edit") return;
    const a0 = el("a", S.path.length ? "" : "here", "Root");
    a0.onclick = () => { S.path = []; S.sel = null; render(); };
    c.appendChild(a0);
    let items = S.menu.items;
    S.path.forEach((i, d) => {
        const it = items[i];
        c.appendChild(el("span", null, "›"));
        const a = el("a", d === S.path.length - 1 ? "here" : "", look(it).label);
        a.onclick = () => { S.path = S.path.slice(0, d + 1); S.sel = null; render(); };
        c.appendChild(a);
        items = it.items || [];
    });
}

function renderTree() {
    const tree = $("tree");
    tree.innerHTML = "";
    const node = (label, opts) => {
        const n = el("div", "node" + (opts.ring ? " ring" : "") + (opts.sel ? " sel" : ""));
        n.appendChild(el("span", "pos", opts.pos || ""));
        if (opts.icon) { const i = iconEl(opts.icon); if (opts.color) i.style.color = opts.color; n.appendChild(i); }
        n.appendChild(el("span", "lbl", label));
        if (opts.tag) n.appendChild(el("span", "tag", opts.tag));
        if (opts.click) n.onclick = opts.click;
        return n;
    };
    const byCompass = (list, n) => list.map((item, index) => ({ item, index })).sort((a, b) => slotOf(a.item.position, n) - slotOf(b.item.position, n));
    const walk = (items, path, parent) => {
        const n = path.length ? 8 : rootSlots();
        for (const { item, index } of byCompass(items, n)) {
            const lk = look(item), k = kindOf(item);
            const here = sameArr(path, S.path) && S.sel === index;
            parent.appendChild(node(lk.label, {
                pos: slotOf(item.position, n) >= 0 ? slotName(slotOf(item.position, n), n) : String(item.position), icon: lk.icon, color: lk.color, sel: here,
                tag: k === "generator" ? item.generator : k === "submenu" ? `${(item.items || []).length}` : k,
                click: () => {
                    S.mode = "edit";
                    // double-click a submenu in the tree: its ring opens
                    if (clickTwice(`tree:${path.join(".")}:${index}`) && (k === "submenu" || k === "generator")) { S.path = path.concat(index); S.sel = null; render(); return; }
                    S.path = path.slice(); S.sel = index; render();
                },
            }));
            if (k === "submenu" || item.generator === "brushOptions") {
                const kids = el("div", "kids");
                parent.appendChild(kids);
                if (k === "submenu") walk(item.items || [], path.concat(index), kids);
                else {
                    const tools = Object.keys((S.menu.brushOptions || {}).tools || {});
                    tools.forEach((t) => {
                        const tl = toolOf(t);
                        kids.appendChild(node(tl ? tl.label : t, {
                            icon: tl && tl.icon, color: tl && colorOf(tl.category), tag: `${S.menu.brushOptions.tools[t].length}`,
                            sel: sameArr(path.concat(index), S.path) && S.optTool === t,
                            click: () => { S.mode = "edit"; S.path = path.concat(index); S.optTool = t; S.sel = null; render(); },
                        }));
                    });
                }
            }
        }
    };
    tree.appendChild(node("Root ring", { ring: true, sel: !S.path.length && S.sel == null, click: () => { S.mode = "edit"; S.path = []; S.sel = null; render(); } }));
    const kids = el("div", "kids");
    tree.appendChild(kids);
    walk(S.menu.items, [], kids);
}

function renderWarns() {
    const list = checks(), box = $("warns"), count = $("warnCount");
    box.innerHTML = "";
    count.textContent = list.length;
    count.classList.toggle("bad", list.length > 0);
    if (!list.length) { box.appendChild(el("div", "warn ok", "Everything resolves: every brush, action and setting exists.")); return; }
    for (const w of list) {
        const d = el("div", "warn" + (w.err ? " err" : ""), w.text);
        d.onclick = () => {
            S.mode = "edit";
            if (w.path) S.path = w.path.slice();
            if (w.tool) S.optTool = w.tool;
            S.sel = w.sel != null ? w.sel : null;
            render();
        };
        box.appendChild(d);
    }
}

function renderTools() {
    const bar = $("stageTools");
    bar.innerHTML = "";
    if (S.mode === "test") {
        bar.appendChild(el("span", null, "Current brush"));
        const sel = el("select");
        S.cat.tools.forEach((t) => { const o = el("option", null, t.label); o.value = t.id; sel.appendChild(o); });
        sel.value = S.testTool;
        sel.style.width = "auto";
        sel.onchange = () => { S.testTool = sel.value; };
        sel.title = "Brush Options lists this brush's options (picking a brush in the menu sets it too)";
        bar.appendChild(sel);
        const lastPick = S.log[0];
        if (lastPick) bar.appendChild(el("span", null, `· Last: ${lastPick.label} (${lastPick.what})`));
        return;
    }
    const ring = ringAt(S.path);
    if (ring.kind === "options") {
        bar.appendChild(el("span", null, "Options of"));
        const rows = (S.menu.brushOptions || {}).tools || {};
        S.cat.tools.forEach((t) => {
            const b = el("button", "chip" + (t.id === S.optTool ? " on" : "") + (rows[t.id] ? " has" : ""));
            b.appendChild(iconEl(t.icon)).style.cssText = `width:13px;height:13px;color:${colorOf(t.category)}`;
            b.appendChild(document.createTextNode(t.label + (rows[t.id] ? ` ${rows[t.id].length}` : "")));
            b.title = rows[t.id] ? `${rows[t.id].length} options` : "No options yet: the ring shows 'No options' for it";
            b.onclick = () => { S.optTool = t.id; S.sel = null; render(); };
            bar.appendChild(b);
        });
    } else if (ring.kind === "groups") {
        bar.appendChild(el("span", null, "Guide Groups: GroomLab fills this ring with the groom's guide groups when it opens."));
    } else {
        const where = S.path.length ? `${look(ring.owner).label}'s ring` : "The root ring";
        bar.appendChild(el("span", null, `${where} · ${ring.items.length} of ${ring.n} slots`));
        if (!S.path.length) slotButtons(bar);
    }
}

// ---- Inspector -----------------------------------------------------------------------------------
function field(label, control, hint) {
    const f = el("div", "field");
    const l = el("label", null, label);
    f.appendChild(l);
    f.appendChild(control);
    if (hint) f.appendChild(el("div", "hint", hint));
    return f;
}
function textInput(value, placeholder, onchange, area) {
    const i = el(area ? "textarea" : "input");
    i.value = value || "";
    i.placeholder = placeholder || "";
    i.onchange = () => onchange(i.value);
    return i;
}
function pickButton(icon, color, text, small, onclick) {
    const b = el("button", "pickbtn");
    if (icon) { const i = iconEl(icon); if (color) i.style.color = color; b.appendChild(i); }
    b.appendChild(el("span", null, text));
    if (small) b.appendChild(el("small", null, small));
    b.onclick = onclick;
    return b;
}
const setOrDelete = (obj, key, value) => { if (value === "" || value == null) delete obj[key]; else obj[key] = value; };

function renderInspector() {
    const box = $("insp"), head = $("inspHead");
    box.innerHTML = "";
    if (S.mode === "test") {
        head.textContent = "Test";
        box.appendChild(el("div", "note", "Works as in GroomLab: Alt+S opens the root ring around the cursor; here, hold the left button or S over the stage. A submenu opens once the cursor is over its pill or most of the way to it; moving back into the middle of the ring it came from goes back."));
        const log = el("div", "log");
        if (!S.log.length) log.appendChild(el("div", null, "Nothing picked yet."));
        S.log.forEach((l) => { const d = el("div"); d.innerHTML = `<b></b> · <span></span>`; d.querySelector("b").textContent = l.label; d.querySelector("span").textContent = `${l.what} · ${l.at}`; log.appendChild(d); });
        box.appendChild(field("Picked", log));
        return;
    }
    const ring = ringAt(S.path);
    if (ring.kind === "groups") { head.textContent = "Guide Groups"; box.appendChild(el("div", "note", "Generated: the current groom's guide groups, picked to choose the groups worked with (past eight, the eighth is a More ring). Its pill's label, icon and tip are edited on the ring it opens from.")); return; }
    if (S.sel == null || S.sel < 0) return renderRingInfo(box, head, ring);
    if (ring.kind === "options") return renderOption(box, head, ring);
    const item = ring.items[S.sel];
    if (!item) { S.sel = null; return renderRingInfo(box, head, ring); }
    const k = kindOf(item), lk = look(item);
    const itemSlot = slotOf(item.position, ring.n);
    head.textContent = `Item · ${itemSlot >= 0 ? slotName(itemSlot, ring.n) : item.position}`;

    const kinds = el("div", "seg");
    [["tool", "Brush"], ["action", "Action"], ["submenu", "Submenu"], ["generator", "Generated"]].forEach(([id, name]) => {
        const b = el("button", k === id ? "on" : "", name);
        b.onclick = () => { if (k !== id) setKind(item, id); };
        kinds.appendChild(b);
    });
    box.appendChild(field("Kind", kinds));

    if (k === "tool") {
        const t = toolOf(item.tool);
        box.appendChild(field("Brush", pickButton(t && t.icon, t && colorOf(t.category), t ? t.label : "Pick a brush…", item.tool, () => openPicker("tool", { index: S.sel }))));
    } else if (k === "action") {
        const a = actionOf(item.action);
        box.appendChild(field("Action", pickButton(a && a.icon, null, a ? a.label : "Pick an action…", item.action, () => openPicker("action", { index: S.sel })),
            a && a.tip ? a.tip : null));
    } else if (k === "generator") {
        const sel = el("select");
        [["brushOptions", "Brush Options: the picked brush's options"], ["guideGroups", "Guide Groups: the groom's guide groups"]].forEach(([v, n]) => { const o = el("option", null, n); o.value = v; sel.appendChild(o); });
        sel.value = item.generator;
        sel.onchange = () => edit(() => { item.generator = sel.value; });
        box.appendChild(field("Makes its ring from", sel));
    }

    box.appendChild(field("Label", textInput(item.label, k === "tool" || k === "action" ? lk.label : "", (v) => edit(() => setOrDelete(item, "label", v.trim()))),
        k === "tool" || k === "action" ? "Empty: the brush's or action's own name" : null));
    if (k === "action") box.appendChild(field("Label while off", textInput(item.offLabel, "(same label)", (v) => edit(() => setOrDelete(item, "offLabel", v.trim()))), "A switch: the label shows while it is on, this while it is off"));
    const iconName = item.icon || "";
    box.appendChild(field("Icon", pickButton(lk.icon, lk.color, iconName ? iconName : (lk.icon ? `${lk.icon} (its own)` : "None"), "", () => openPicker("icon", { index: S.sel }))));
    const defTip = k === "action" && actionOf(item.action) ? actionOf(item.action).tip : "";
    box.appendChild(field("Tip", textInput(item.tip, defTip || "Shown when the cursor rests on it", (v) => edit(() => setOrDelete(item, "tip", v.trim())), true)));
    if (isPie() && (k === "submenu" || k === "generator")) spanField(box, item);
    box.appendChild(field("Position", ring.n === 8
        ? compass(P[itemSlot], new Set(ring.items.map((i) => P[slotOf(i.position, 8)])), (p) => moveSlot(itemSlot, posIndex(p)))
        : slotPicker(ring.n, itemSlot, new Set(ring.items.map((i) => slotOf(i.position, ring.n))), (to) => moveSlot(itemSlot, to)), "A taken slot swaps the two"));

    const acts = el("div", "actions");
    if (k === "submenu" || k === "generator") { const o = el("button", "primary", "Open its ring ›"); o.onclick = () => openRing(S.sel); acts.appendChild(o); }
    const dup = el("button", null, "Duplicate");
    const freeSlot = [...Array(ring.n).keys()].find((sl) => !ring.items.some((i) => slotOf(i.position, ring.n) === sl));
    dup.disabled = freeSlot == null;
    dup.title = freeSlot != null ? `Copy it to ${slotName(freeSlot, ring.n)}` : "The ring is full";
    dup.onclick = () => { edit(() => ring.items.push(Object.assign(clone(item), { position: posOf(freeSlot, ring.n) }))); S.sel = ring.items.length - 1; render(); };
    acts.appendChild(dup);
    const del = el("button", "danger", "Delete");
    del.onclick = removeSel;
    acts.appendChild(del);
    box.appendChild(acts);
}

function compass(current, taken, onpick) {
    const g = el("div", "compass");
    ["NW", "N", "NE", "W", "", "E", "SW", "S", "SE"].forEach((p) => {
        const b = el("button", p ? (p === current ? "here" : taken.has(p) ? "taken" : "") : "mid", p || "·");
        if (p) { b.title = p === current ? "Here" : taken.has(p) ? `Swap with the item at ${p}` : `Move to ${p}`; b.onclick = () => { if (p !== current) onpick(p); }; }
        g.appendChild(b);
    });
    return g;
}

// A ring of numbered slots' position picker: its slots around a circle, 0 at the top.
function slotPicker(n, current, taken, onpick) {
    const g = el("div", "slotpick");
    for (let sl = 0; sl < n; ++sl) {
        const d = dirN(sl, n);
        const b = el("button", sl === current ? "here" : taken.has(sl) ? "taken" : "", String(sl + 1));
        Object.assign(b.style, { left: `calc(50% + ${(d.x * 42).toFixed(1)}% - 13px)`, top: `calc(50% + ${(d.y * 42).toFixed(1)}% - 11px)` });
        b.title = sl === current ? "Here" : taken.has(sl) ? `Swap with the item at #${sl + 1}` : `Move to #${sl + 1}`;
        b.onclick = () => { if (sl !== current) onpick(sl); };
        g.appendChild(b);
    }
    return g;
}
// The root ring's slot count changed: each item keeps its direction as near as the new slots allow
// (clockwise from the top, a taken slot passing it to the nearest free one).
function setRootSlots(n) {
    n = Math.max(SLOTS_MIN, Math.min(SLOTS_MAX, n));
    const old = rootSlots();
    if (n === old) return;
    if (S.menu.items.length > n) { toast(`The root ring has ${S.menu.items.length} items: delete one to go under that`); return; }
    edit(() => {
        const taken = new Set();
        const order = S.menu.items.map((item) => ({ item, slot: slotOf(item.position, old) }))
            .sort((a, b) => (a.slot < 0 ? 99 : a.slot) - (b.slot < 0 ? 99 : b.slot));
        for (const o of order) {
            const want = o.slot < 0 ? 0 : Math.round(o.slot * n / old) % n;
            let pick = want;
            for (let k = 0; k < n; ++k) {
                const a = (want + k) % n, b = (want - k + n) % n;
                if (!taken.has(a)) { pick = a; break; }
                if (!taken.has(b)) { pick = b; break; }
            }
            taken.add(pick);
            o.item.position = posOf(pick, n);
        }
        if (n === 8) delete S.menu.slots; else S.menu.slots = n;
    });
}
function slotButtons(bar) {
    const n = rootSlots();
    const less = el("button", "chip", "− slot");
    less.title = n <= Math.max(SLOTS_MIN, S.menu.items.length) ? "No fewer: delete an item first" : `${n - 1} slots`;
    less.disabled = n <= Math.max(SLOTS_MIN, S.menu.items.length);
    less.onclick = () => setRootSlots(n - 1);
    const more = el("button", "chip", "+ slot");
    more.disabled = n >= SLOTS_MAX;
    more.title = n >= SLOTS_MAX ? `At most ${SLOTS_MAX}` : `${n + 1} slots`;
    more.onclick = () => setRootSlots(n + 1);
    bar.appendChild(less);
    bar.appendChild(more);
    if (n !== 8) {
        const reset = el("button", "chip", "8 (compass)");
        reset.title = "Back to the eight compass points";
        reset.onclick = () => setRootSlots(8);
        bar.appendChild(reset);
    }
}

function setKind(item, kind) {
    edit(() => {
        const keep = { position: item.position };
        if (item.label && (kind === "submenu" || kind === "generator")) keep.label = item.label;
        if (item.icon) keep.icon = item.icon;
        if (item.tip) keep.tip = item.tip;
        for (const key of Object.keys(item)) delete item[key];
        Object.assign(item, { position: keep.position });
        if (kind === "tool") item.tool = "";
        if (kind === "action") item.action = "";
        if (kind === "submenu" || kind === "generator") item.label = keep.label || "New";
        if (keep.icon) item.icon = keep.icon;
        if (keep.tip) item.tip = keep.tip;
        if (kind === "submenu") item.items = [];
        if (kind === "generator") item.generator = "brushOptions";
    });
    if (kind === "tool") openPicker("tool", { index: S.sel });
    if (kind === "action") openPicker("action", { index: S.sel });
}

function renderRingInfo(box, head, ring) {
    if (ring.kind === "options") {
        const t = toolOf(S.optTool);
        head.textContent = `Brush Options · ${t ? t.label : S.optTool}`;
        box.appendChild(el("div", "note", "This ring is made when the menu opens, from the picked brush: its rows fill the slots in the fill order below. Pick a brush over the stage, then add its options with the dashed slot."));
        const order = el("div", "order");
        const pos = optPositions(), used = optRows(S.optTool).length;
        pos.forEach((p, i) => {
            const b = el("button", i < used ? "used" : "", `${i + 1}·${p}`);
            b.title = "Click: move this slot earlier in the fill order (every brush's)";
            b.onclick = () => { if (i > 0) edit(() => { const a = S.menu.brushOptions.positions; [a[i - 1], a[i]] = [a[i], a[i - 1]]; }); };
            order.appendChild(b);
        });
        box.appendChild(field("Fill order", order, "The first option goes to the first slot, and so on. Click a slot to move it earlier."));
        return;
    }
    if (!S.path.length) {
        head.textContent = "Root ring · Look";
        lookPanel(box);
        const sc = el("div", "row");
        const sn = el("input"); Object.assign(sn, { type: "number", min: SLOTS_MIN, max: SLOTS_MAX, step: 1, value: rootSlots() });
        sn.style.width = "70px";
        sn.onchange = () => { setRootSlots(Math.round(Number(sn.value) || 8)); };
        sc.appendChild(sn);
        box.insertBefore(field("Slots", sc, `How many items the root ring holds (${SLOTS_MIN} to ${SLOTS_MAX}), evenly around it from the top. 8: the compass points. The submenus keep 8.`), box.firstChild);
        box.appendChild(el("div", "note", "Alt+S opens this ring around the cursor. Its top slot is free in GroomLab today: the groom's name shows there."));
        box.appendChild(field("About (the file's notes)", textInput(S.menu.about, "", (v) => edit(() => setOrDelete(S.menu, "about", v)), true)));
        return;
    }
    head.textContent = `${look(ring.owner).label}'s ring`;
    box.appendChild(el("div", "note", "Click a pill to edit it, or a dashed slot to add one. The middle pill goes back."));
}

function renderOption(box, head, ring) {
    const rows = optRows(S.optTool), row = rows[S.sel];
    if (!row) { S.sel = null; return renderRingInfo(box, head, ring); }
    head.textContent = `Option · ${optPositions()[S.sel]}`;
    const isSetting = row.setting !== undefined;
    const kinds = el("div", "seg");
    [["setting", "Setting"], ["action", "Action"]].forEach(([id, name]) => {
        const b = el("button", (isSetting ? "setting" : "action") === id ? "on" : "", name);
        b.onclick = () => { if ((isSetting ? "setting" : "action") !== id) edit(() => { for (const key of Object.keys(row)) delete row[key]; if (id === "setting") row.setting = S.cat.wired[0] || "stretch"; else row.action = ""; }); if (id === "action") openPicker("optAction", { index: S.sel }); };
        kinds.appendChild(b);
    });
    box.appendChild(field("Kind", kinds));
    if (isSetting) {
        const sel = el("select");
        const names = [...new Set([...Object.keys(S.cat.choices), ...Object.keys(S.cat.settings)])].sort((a, b) => (S.cat.wired.includes(b) - S.cat.wired.includes(a)) || a.localeCompare(b));
        names.forEach((n) => { const o = el("option", null, `${settingLabel(n)} (${n})${S.cat.wired.includes(n) ? "" : " · needs code"}`); o.value = n; sel.appendChild(o); });
        sel.value = row.setting;
        sel.onchange = () => edit(() => { row.setting = sel.value; delete row.value; });
        box.appendChild(field("Setting", sel, S.cat.wired.includes(row.setting) ? "GroomLab switches this one from the menu today." : "GroomLab can't switch this one from the menu yet: it needs a few lines in the hosts."));
        const ch = S.cat.choices[row.setting];
        const vs = el("select");
        const o0 = el("option", null, ch ? "(pick a value)" : "On / off switch"); o0.value = ""; vs.appendChild(o0);
        (ch ? ch.items : []).forEach((it) => { const o = el("option", null, it.label); o.value = it.value; vs.appendChild(o); });
        vs.value = row.value || "";
        vs.onchange = () => edit(() => setOrDelete(row, "value", vs.value));
        box.appendChild(field("Value", vs, ch ? "One of its values: the pill picks it (drawn with a dot when it's the current one)" : "A switch: the pill turns it on and off"));
    } else {
        const a = actionOf(row.action);
        box.appendChild(field("Action", pickButton(a && a.icon, null, a ? a.label : "Pick an action…", row.action, () => openPicker("optAction", { index: S.sel }))));
    }
    box.appendChild(field("Label", textInput(row.label, look(row).label, (v) => edit(() => setOrDelete(row, "label", v.trim())))));
    const acts = el("div", "actions");
    const up = el("button", null, "‹ Earlier"); up.disabled = S.sel === 0;
    up.onclick = () => { edit(() => { [rows[S.sel - 1], rows[S.sel]] = [rows[S.sel], rows[S.sel - 1]]; }); S.sel -= 1; render(); };
    const dn = el("button", null, "Later ›"); dn.disabled = S.sel >= rows.length - 1;
    dn.onclick = () => { edit(() => { [rows[S.sel + 1], rows[S.sel]] = [rows[S.sel], rows[S.sel + 1]]; }); S.sel += 1; render(); };
    const del = el("button", "danger", "Delete"); del.onclick = removeSel;
    [up, dn, del].forEach((b) => acts.appendChild(b));
    box.appendChild(acts);
}

// ---- The picker ----------------------------------------------------------------------------------
let picker = null;  // {mode, ctx, tab, focus}
function openPicker(mode, ctx) {
    picker = { mode, ctx, tab: mode === "add" ? "tool" : mode, focus: 0 };
    $("picker").hidden = false;
    $("pickSearch").value = "";
    renderPicker();
    setTimeout(() => $("pickSearch").focus(), 0);
}
function closePicker() { picker = null; $("picker").hidden = true; render(); }
function renderPicker() {
    const tabs = $("pickTabs"), list = $("pickList"), q = $("pickSearch").value.trim().toLowerCase();
    tabs.innerHTML = "";
    const tabNames = picker.mode === "add" ? [["tool", "Brushes"], ["action", "Actions"], ["more", "Submenus"]]
        : picker.mode === "option" ? [["option", "Settings"], ["optAction", "Actions"]] : [];
    tabNames.forEach(([id, name]) => {
        const b = el("button", picker.tab === id ? "on" : "", name);
        b.onclick = () => { picker.tab = id; picker.focus = 0; renderPicker(); };
        tabs.appendChild(b);
    });
    tabs.hidden = !tabNames.length;
    list.innerHTML = "";
    list.className = "pick-list";
    const rows = [];
    const ring = ringAt(S.path);
    const usedHere = new Set(ring.kind === "items" ? ring.items.map((i) => i.tool || i.action).filter(Boolean) : []);
    const match = (...s) => !q || s.some((x) => x && String(x).toLowerCase().includes(q));
    const add = (group, opts) => rows.push(Object.assign({ group }, opts));
    const tab = picker.tab;
    if (tab === "icon") {
        list.className = "pick-list icons-grid";
        const none = el("div", "icon-cell", "Its own icon");
        none.onclick = () => choose({ icon: "" });
        list.appendChild(none);
        S.cat.icons.filter((n) => match(n)).forEach((n) => {
            const c = el("div", "icon-cell");
            c.appendChild(iconEl(n));
            c.appendChild(el("span", null, n));
            c.onclick = () => choose({ icon: n });
            list.appendChild(c);
        });
        return;
    }
    if (tab === "tool") {
        const cats = ["create", "shape", "trim", "paint", "guides"];
        S.cat.tools.slice().sort((a, b) => cats.indexOf(a.category) - cats.indexOf(b.category)).forEach((t) => {
            if (match(t.id, t.label, t.category)) add(t.category, { icon: t.icon, color: colorOf(t.category), title: t.label, sub: "", id: t.id, used: usedHere.has(t.id), value: { tool: t.id } });
        });
    } else if (tab === "action" || tab === "optAction") {
        Object.entries(S.cat.actions).forEach(([id, a]) => {
            if (a.hosts && !a.hosts.includes("app") && !a.hosts.includes("maya")) return;
            const group = id.split(".")[0];
            if (match(id, a.label, a.tip)) add(group, { icon: a.icon, title: a.label || id, sub: a.tip || "", id, used: usedHere.has(id), value: { action: id } });
        });
    } else if (tab === "more") {
        add("submenu", { icon: "ui_chevron_right", title: "Submenu", sub: "A ring of its own: add its items after", id: "items", value: { label: "New", items: [] } });
        add("generated", { icon: "ui_sliders", title: "Brush Options", sub: "The picked brush's options, made when the menu opens", id: "brushOptions", value: { label: "Brush Options", icon: "ui_sliders", generator: "brushOptions" } });
        add("generated", { icon: "ui_groups", title: "Guide Groups", sub: "The groom's guide groups, picked as working groups", id: "guideGroups", value: { label: "Groups", icon: "ui_groups", generator: "guideGroups" } });
    } else if (tab === "option") {
        const names = [...new Set([...Object.keys(S.cat.choices), ...Object.keys(S.cat.settings)])];
        names.sort((a, b) => (S.cat.wired.includes(b) - S.cat.wired.includes(a)) || a.localeCompare(b)).forEach((n) => {
            const ch = S.cat.choices[n], wired = S.cat.wired.includes(n), group = wired ? "works from the menu today" : "needs code in the hosts";
            if (ch) ch.items.forEach((it) => { if (match(n, it.label, it.value, settingLabel(n))) add(group, { title: `${settingLabel(n)}: ${it.label}`, sub: it.tip || "", id: `${n}=${it.value}`, value: { setting: n, value: it.value } }); });
            else if (match(n, settingLabel(n))) add(group, { title: `${settingLabel(n)} (switch)`, sub: (S.cat.settings[n] || {}).tip || "", id: n, value: { setting: n } });
        });
    }
    let group = null;
    picker.rows = rows;
    picker.focus = Math.min(picker.focus, Math.max(0, rows.length - 1));
    rows.forEach((r, i) => {
        if (r.group !== group) { group = r.group; list.appendChild(el("div", "pick-group", group)); }
        const d = el("div", "pick" + (i === picker.focus ? " focus" : "") + (r.used ? " used" : ""));
        if (r.icon) { const ic = iconEl(r.icon); if (r.color) ic.style.color = r.color; d.appendChild(ic); } else d.appendChild(el("span", "ico"));
        const t = el("div", "t");
        t.appendChild(el("b", null, r.title));
        if (r.sub) t.appendChild(el("span", null, r.sub));
        d.appendChild(t);
        d.appendChild(el("small", null, (r.used ? "in this ring · " : "") + r.id));
        d.onclick = () => choose(r.value);
        list.appendChild(d);
    });
    if (!rows.length) list.appendChild(el("div", "pick-group", "Nothing matches"));
    const f = list.querySelector(".pick.focus");
    if (f) f.scrollIntoView({ block: "nearest" });
}
function choose(value) {
    const { mode, ctx } = picker, ring = ringAt(S.path);
    if (mode === "add" || mode === "option") { picker = null; $("picker").hidden = true; addAt(ctx.slot, value); return; }
    if (mode === "icon") {
        const target = ring.kind === "options" ? optRows(S.optTool)[ctx.index] : ring.items[ctx.index];
        edit(() => setOrDelete(target, "icon", value.icon));
    } else if (mode === "tool") edit(() => { ring.items[ctx.index].tool = value.tool; });
    else if (mode === "action") edit(() => { ring.items[ctx.index].action = value.action; });
    else if (mode === "optAction") edit(() => { const r = optRows(S.optTool)[ctx.index]; for (const k of Object.keys(r)) delete r[k]; r.action = value.action; });
    closePicker();
}

// ---- Profiles: load and save --------------------------------------------------------------------
// A profile is one radial menu of the person's own (engine/ui/radial_profiles.py: a file in their
// GroomLab folder); "Default" is GroomLab's, read-only but in the designer's dev server (server.js).
async function api(path, opts) {
    const r = await fetch(path, opts);
    const j = await r.json();
    if (!r.ok) throw new Error(j.error || r.statusText);
    return j;
}
const post = (path, b) => api(path, { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(b) });
const draftKey = () => "rd.draft." + S.profile;
const readOnly = () => S.builtin && !S.cat.dev;

async function load(fromFile, profile) {
    const [cat, ps] = await Promise.all([S.cat ? Promise.resolve(S.cat) : api("api/catalog"), api("api/profiles")]);
    S.cat = cat;
    S.profiles = ps.profiles; S.active = ps.active;
    const want = profile || S.profile || store.get("rd.profile") || ps.active;
    let m;
    try { m = await api("api/menu?profile=" + encodeURIComponent(want)); }
    catch (e) { m = await api("api/menu?profile=" + encodeURIComponent(ps.active)); }
    S.profile = m.profile; S.builtin = m.builtin;
    store.set("rd.profile", S.profile);
    S.menu = m.radialMenu;
    S.saved = JSON.stringify(m.radialMenu);
    S.undo = []; S.redo = []; S.path = []; S.sel = null; S.test = null;
    $("mayaWrap").hidden = !cat.dev;
    $("mayaChk").disabled = !cat.maya;
    $("mayaWrap").title = cat.maya ? `Also write ${cat.maya} (restart Maya to see it)` : "No Maya install of GroomLab found";
    $("mayaChk").checked = !!cat.maya && store.get("rd.maya") !== "0";
    $("draftBanner").hidden = true;
    if (!fromFile) offerDraft();
    render();
}
function renderProfiles() {
    const sel = $("profileSel");
    sel.textContent = "";
    for (const p of S.profiles || []) {
        const o = el("option", null, (p.name === S.active ? "● " : "\u2003") + p.name + (p.builtin ? " (GroomLab's)" : ""));
        o.value = p.name;
        sel.appendChild(o);
    }
    sel.value = S.profile;
    const inUse = S.profile === S.active;
    $("useBtn").hidden = inUse;
    $("inUse").hidden = !inUse;
    $("renameBtn").disabled = $("deleteBtn").disabled = !!S.builtin;
    $("saveBtn").textContent = readOnly() ? "Save as…" : "Save";
    $("saveBtn").title = readOnly() ? "Default is GroomLab's own menu: save your changes as a new profile (Ctrl+S)" : "Save this profile (Ctrl+S)";
}
function offerDraft() {
    let d = null;
    try { d = JSON.parse(store.get(draftKey()) || "null"); } catch (e) { d = null; }
    if (!d || !d.menu || JSON.stringify(d.menu) === S.saved) return;
    $("draftText").textContent = `Unsaved changes to ${S.profile} from ${new Date(d.at).toLocaleString()} are still here.`;
    $("draftBanner").hidden = false;
    $("draftRestore").onclick = () => { S.undo.push(JSON.stringify(S.menu)); S.menu = d.menu; $("draftBanner").hidden = true; render(); };
    $("draftDiscard").onclick = () => { store.del(draftKey()); $("draftBanner").hidden = true; render(); };
}
function problemsOk() {
    const errs = checks().filter((w) => w.err);
    return !errs.length || confirm(`${errs.length} problem(s) would make GroomLab skip or misread items:\n\n${errs.slice(0, 6).map((e) => "• " + e.text).join("\n")}\n\nSave anyway?`);
}
function took(r) { if (r.profiles) S.profiles = r.profiles; if (r.active) S.active = r.active; }
async function save() {
    if (!problemsOk()) return;
    if (readOnly()) return saveAs(S.profile === S.active);
    try {
        const r = await post("api/menu", { profile: S.profile, radialMenu: S.menu, maya: $("mayaChk").checked });
        took(r);
        S.saved = JSON.stringify(S.menu);
        store.del(draftKey());
        toast(r.wrote ? `Saved: ${r.wrote.map((f) => f.split(/[\\/]/).slice(-3).join("/")).join(" and ")}` : S.profile === S.active ? `Saved ${S.profile}: GroomLab shows it now` : `Saved ${S.profile}`);
        render();
    } catch (e) { toast("Not saved: " + e.message); }
}
// The menu being edited as a new profile (`use`: and shown in GroomLab).
async function saveAs(use, title) {
    const name = await ask({ title: title || "Save as a new profile", text: "Default is GroomLab's own menu. Your changes go into a profile of your own:", value: freeName(S.profile === "Default" ? "My radial menu" : S.profile + " copy"), ok: "Save" });
    if (name == null) return;
    try {
        const was = draftKey();
        const r = await post("api/menu", { profile: name, radialMenu: S.menu, create: true, activate: !!use });
        took(r);
        store.del(was);
        S.profile = r.profile; S.builtin = false; S.saved = JSON.stringify(S.menu);
        store.set("rd.profile", S.profile);
        toast(use ? `Saved ${S.profile}: GroomLab shows it now` : `Saved ${S.profile}`);
        render();
    } catch (e) { toast("Not saved: " + e.message); }
}
function freeName(base) {
    const taken = new Set((S.profiles || []).map((p) => p.name.toLowerCase()));
    let n = base, k = 2;
    while (taken.has(n.toLowerCase())) n = `${base} ${k++}`;
    return n;
}
async function leaveOk() { return !dirty() || confirm(`Drop the unsaved changes to ${S.profile}?`); }
async function openProfile(name) {
    if (name === S.profile) return;
    if (!(await leaveOk())) { renderProfiles(); return; }
    store.del(draftKey());
    await load(false, name);
}
async function useProfile() {
    if (dirty() && !readOnly()) { if (!confirm(`Save the changes to ${S.profile} and show it in GroomLab?`)) return; await save(); if (dirty()) return; }
    if (dirty() && readOnly()) return saveAs(true);
    try { took(await post("api/profiles", { op: "activate", name: S.profile })); toast(`GroomLab shows ${S.profile} now`); render(); }
    catch (e) { toast(e.message); }
}
async function newProfile(from) {
    if (!(await leaveOk())) return;
    const name = await ask({ title: from ? "Duplicate profile" : "New profile", text: from ? `A copy of ${S.profile}${dirty() ? " with its unsaved changes" : ""}:` : "Starts from GroomLab's Default menu:", value: freeName(from ? S.profile + " copy" : "My radial menu"), ok: from ? "Duplicate" : "Create" });
    if (name == null) return;
    try {
        const menu = from ? S.menu : (await api("api/menu?profile=Default")).radialMenu;
        const r = await post("api/menu", { profile: name, radialMenu: menu, create: true });
        took(r);
        store.del(draftKey());
        await load(true, r.profile);
        toast(`Made ${r.profile}`);
    } catch (e) { toast(e.message); }
}
async function renameProfile() {
    if (S.builtin) return;
    const name = await ask({ title: "Rename profile", text: `A new name for ${S.profile}:`, value: S.profile, ok: "Rename" });
    if (name == null || name === S.profile) return;
    try {
        const draft = store.get(draftKey());
        took(await post("api/profiles", { op: "rename", name: S.profile, to: name }));
        store.del(draftKey());
        S.profile = name.trim();
        if (draft) store.set(draftKey(), draft);
        store.set("rd.profile", S.profile);
        render();
    } catch (e) { toast(e.message); }
}
async function deleteProfile() {
    if (S.builtin) return;
    const name = await ask({ title: "Delete profile", text: `Delete ${S.profile}? Its file goes, and this can't be undone (export it first to keep a copy).${S.profile === S.active ? " GroomLab shows Default again." : ""}`, ok: "Delete", danger: true, noInput: true });
    if (name == null) return;
    try {
        took(await post("api/profiles", { op: "delete", name: S.profile }));
        store.del(draftKey());
        S.saved = JSON.stringify(S.menu);
        await load(true, S.active);
        toast("Deleted");
    } catch (e) { toast(e.message); }
}
function exportJson() {
    const doc = { groomlabRadialProfile: 1, name: S.profile, radialMenu: S.menu };
    const blob = new Blob([JSON.stringify(doc, null, 2) + "\n"], { type: "application/json" });
    const a = el("a");
    a.href = URL.createObjectURL(blob);
    a.download = S.profile.replace(/[\\/:*?"<>|]/g, "_") + ".radialmenu.json";
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(a.href), 4000);
}
function importJson(file) {
    const r = new FileReader();
    r.onload = async () => {
        if (!(await leaveOk())) return;
        try {
            const out = await post("api/profiles", { op: "import", text: r.result, fallback: file.name.replace(/(\.radialmenu)?\.json$/i, "") || "Imported" });
            took(out);
            store.del(draftKey());
            await load(true, out.profile);
            toast(`Imported as ${out.profile}`);
        } catch (e) { toast("Not imported: " + e.message); }
    };
    r.readAsText(file);
}
// A small dialog in the page (QtWebEngine's prompt() is plain): resolves the text typed (or "" with
// noInput), null when cancelled.
function ask({ title, text, value = "", ok = "OK", danger = false, noInput = false }) {
    return new Promise((resolve) => {
        const wrap = el("div", "dialog"), card = el("div", "dialog-card");
        card.appendChild(el("h3", null, title));
        if (text) card.appendChild(el("p", null, text));
        const input = el("input");
        input.value = value;
        if (!noInput) card.appendChild(input);
        const err = el("div", "err");
        if (!noInput) card.appendChild(err);
        const row = el("div", "row"), cancel = el("button", null, "Cancel"), go = el("button", danger ? "danger" : "primary", ok);
        row.append(cancel, go);
        card.appendChild(row);
        wrap.appendChild(card);
        document.body.appendChild(wrap);
        const done = (v) => { wrap.remove(); document.removeEventListener("keydown", key, true); resolve(v); };
        const problem = () => {
            const n = input.value.trim();
            if (!n) return "Give it a name";
            if (n.length > 48) return "Keep it under 48 characters";
            if (/[\\/:*?"<>|]/.test(n) || n.startsWith(".") || n.endsWith(".")) return 'A name can\'t hold \\ / : * ? " < > |';
            if (["default", "active"].includes(n.toLowerCase())) return `"${n}" is taken by GroomLab`;
            if (n.toLowerCase() !== (S.profile || "").toLowerCase() && (S.profiles || []).some((p) => p.name.toLowerCase() === n.toLowerCase())) return "A profile has that name already";
            return "";
        };
        const submit = () => { if (noInput) return done(""); const p = problem(); if (p) { err.textContent = p; return; } done(input.value.trim()); };
        const key = (e) => { if (e.key === "Escape") { e.stopPropagation(); done(null); } if (e.key === "Enter") { e.stopPropagation(); e.preventDefault(); submit(); } };
        document.addEventListener("keydown", key, true);
        cancel.onclick = () => done(null);
        go.onclick = submit;
        input.oninput = () => (err.textContent = "");
        wrap.onclick = (e) => { if (e.target === wrap) done(null); };
        setTimeout(() => (noInput ? go : input).focus(), 0);
        if (!noInput) input.select();
    });
}
let toastTimer = 0;
function toast(text) {
    const t = $("toast");
    t.textContent = text;
    t.hidden = false;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => (t.hidden = true), 3200);
}

// ---- Wiring --------------------------------------------------------------------------------------
function stagePoint(ev) { const r = $("stage").getBoundingClientRect(); return { x: ev.clientX - r.left, y: ev.clientY - r.top }; }
let lastStagePoint = null, sDown = false;

function setMode(m) { S.mode = m; S.test = null; render(); }
document.querySelectorAll("#modeSeg button").forEach((b) => (b.onclick = () => setMode(b.dataset.mode)));
$("lookBtn").onclick = () => { S.mode = "edit"; S.test = null; S.path = []; S.sel = null; render(); };
$("undoBtn").onclick = undo;
$("redoBtn").onclick = redo;
$("saveBtn").onclick = save;
$("mayaChk").onchange = () => store.set("rd.maya", $("mayaChk").checked ? "1" : "0");
document.addEventListener("click", () => ($("morePop").hidden = true));
$("reloadBtn").onclick = () => { if (!dirty() || confirm(`Drop the unsaved changes to ${S.profile}?`)) { store.del(draftKey()); load(true, S.profile); } };
$("profileSel").onchange = (e) => openProfile(e.target.value);
$("useBtn").onclick = useProfile;
$("profileBtn").onclick = (e) => { e.stopPropagation(); $("morePop").hidden = !$("morePop").hidden; };
$("newBtn").onclick = () => newProfile(false);
$("dupBtn").onclick = () => newProfile(true);
$("renameBtn").onclick = renameProfile;
$("deleteBtn").onclick = deleteProfile;
$("exportBtn").onclick = exportJson;
$("importBtn").onclick = () => $("importFile").click();
$("importFile").onchange = (e) => { if (e.target.files[0]) importJson(e.target.files[0]); e.target.value = ""; };
$("zoom").oninput = () => { S.scale = Number($("zoom").value); store.set("rd.scale", S.scale); render(); };
$("pickClose").onclick = closePicker;
$("picker").onclick = (e) => { if (e.target === $("picker")) closePicker(); };
$("pickSearch").oninput = () => { picker.focus = 0; renderPicker(); };
$("pickSearch").onkeydown = (e) => {
    if (!picker || !picker.rows) return;
    if (e.key === "ArrowDown") { picker.focus = Math.min(picker.rows.length - 1, picker.focus + 1); renderPicker(); e.preventDefault(); }
    if (e.key === "ArrowUp") { picker.focus = Math.max(0, picker.focus - 1); renderPicker(); e.preventDefault(); }
    if (e.key === "Enter" && picker.rows[picker.focus]) choose(picker.rows[picker.focus].value);
};

const stage = $("stage");
stage.addEventListener("pointerdown", (ev) => {
    if (S.mode !== "test") {
        if (ev.target === stage || ev.target.id === "layer" || ev.target.tagName === "svg") { S.sel = null; render(); }
        return;
    }
    const at = stagePoint(ev);
    if (ev.button === 2) { testBack(); return; }
    if (ev.button !== 0) return;
    if (S.test) { testClick(at); return; }
    stage.setPointerCapture(ev.pointerId);
    testPopup(at, "button");
});
stage.addEventListener("pointermove", (ev) => {
    lastStagePoint = stagePoint(ev);
    if (S.mode === "test" && S.test) testTrack(lastStagePoint);
});
stage.addEventListener("pointerup", (ev) => { if (S.mode === "test" && S.test && S.test.held) testRelease(stagePoint(ev)); });
stage.addEventListener("pointerleave", () => { lastStagePoint = null; });
stage.addEventListener("contextmenu", (e) => e.preventDefault());

document.addEventListener("keydown", (e) => {
    const typing = /INPUT|TEXTAREA|SELECT/.test(document.activeElement.tagName);
    if (!$("picker").hidden) { if (e.key === "Escape") closePicker(); return; }
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "s") { e.preventDefault(); save(); return; }
    if (typing) return;
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "z") { e.preventDefault(); e.shiftKey ? redo() : undo(); return; }
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "y") { e.preventDefault(); redo(); return; }
    if (S.mode === "test") {
        if (e.key.toLowerCase() === "s" && !e.repeat && !sDown && lastStagePoint && !S.test) { sDown = true; testPopup(lastStagePoint, "key"); }
        if (e.key === "Escape") testBack();
        if (e.key.toLowerCase() === "e") setMode("edit");
        return;
    }
    if (e.key === "Escape") { if (S.sel != null) { S.sel = null; render(); } else back(); }
    if ((e.key === "Delete" || e.key === "Backspace") && S.sel != null) { e.preventDefault(); removeSel(); }
    if (e.key === "Enter" && S.sel != null) { const ring = ringAt(S.path); if (ring.kind === "items" && look(ring.items[S.sel]).sub) openRing(S.sel); }
    if (e.key.toLowerCase() === "t") setMode("test");
});
document.addEventListener("keyup", (e) => {
    if (e.key.toLowerCase() === "s" && sDown) { sDown = false; if (S.mode === "test" && S.test && S.test.key) testRelease(lastStagePoint || S.test.cursor); }
});
window.addEventListener("resize", () => { if (S.menu) render(); });
window.addEventListener("beforeunload", (e) => { if (S.menu && dirty()) { e.preventDefault(); e.returnValue = ""; } });

load(false).catch((e) => { document.body.innerHTML = `<div style="padding:40px;font-family:sans-serif;color:#eee">Could not reach GroomLab's Radial Editor: ${e.message}.<br><br>Open it again from GroomLab &gt; Settings &gt; Radial Menu Settings.</div>`; });
