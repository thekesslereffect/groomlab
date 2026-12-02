// SPDX-License-Identifier: Apache-2.0
// The Pie look (radialMenu.style.shape "pie"), after yandongCoder's circular-menu: each compass point a
// donut wedge (icon above its label) around a hole; a submenu opens as a ring outside the one it
// came from. A submenu's ring spans a share of the circle (style.subSpan, or the submenu's own
// span, in percent) centered on the direction of the wedge it opens from: at 100% its items sit at
// their compass points; under it they share the arc evenly, in the clockwise order of their compass
// points counted from the opposite side, so an item placed toward the opening direction sits in the
// middle of the arc. The designer saves the look with the menu (radialMenu.style, a submenu's span);
// Maya's radial menu (hosts/maya/scripts/groomlab/ui/radial_menu.py) draws it with this geometry.
"use strict";

const PIE_DEFAULT = {
    shape: "pills", diameter: 320, hole: 0.32, gap: 1.5, ringWidth: 0.8, subSpan: 100,
    background: "#323232", hover: "#449e6a", text: "#ffffff",
    brushColors: false, emptyWedges: true, iconAbove: true,
};
// circular-menu's own defaults (its config.js and demo stylesheet), for the Look panel's reset.
const CIRCULAR_MENU = { diameter: 300, hole: 0.32, gap: 0, ringWidth: 0.8, background: "#323232", hover: "#449e6a", text: "#ffffff", brushColors: false, iconAbove: true };

const styleOf = () => Object.assign({}, PIE_DEFAULT, (S.menu && S.menu.style) || {});
const isPie = () => !!S.menu && styleOf().shape === "pie";
// A submenu's ring share (0..1]: its own span, else the Look's.
const spanOf = (owner) => Math.max(0.1, Math.min(1, ((owner && owner.span) || styleOf().subSpan || 100) / 100));

// ---- Geometry (stage pixels, degrees clockwise from north) -----------------------------------------
function pieGeo() {
    const st = styleOf(), s = S.scale;
    const R = (st.diameter / 2) * s, rIn = st.hole * R, w = (R - rIn) * st.ringWidth, gapPx = 4 * s;
    const band = (k) => {
        if (k === 0) return [rIn, R];
        const a = R + gapPx + (k - 1) * (w + gapPx);
        return [a, a + w];
    };
    const bandAt = (r) => (r < R + gapPx / 2 ? 0 : 1 + Math.floor((r - R - gapPx / 2) / (w + gapPx)));
    return { st, s, R, rIn, w, gapPx, band, bandAt };
}
const polar = (c, r, deg) => { const a = deg * Math.PI / 180; return { x: c.x + r * Math.sin(a), y: c.y - r * Math.cos(a) }; };
const norm = (d) => ((d % 360) + 360) % 360;
const offsetFrom = (deg, center) => norm(deg - center + 180) - 180;  // -180..180
function wedgeD(c, r0, r1, a0, a1) {
    const big = a1 - a0 > 180 ? 1 : 0;
    const p = (r, a) => { const q = polar(c, r, a); return `${q.x.toFixed(2)} ${q.y.toFixed(2)}`; };
    return `M ${p(r1, a0)} A ${r1} ${r1} 0 ${big} 1 ${p(r1, a1)} L ${p(r0, a1)} A ${r0} ${r0} 0 ${big} 0 ${p(r0, a0)} Z`;
}
const angleAt = (c, x, y) => norm(Math.atan2(x - c.x, -(y - c.y)) * 180 / Math.PI);
const svgEl = (tag, attrs) => { const e = document.createElementNS("http://www.w3.org/2000/svg", tag); for (const k in attrs) e.setAttribute(k, attrs[k]); return e; };

// A ring's wedges: [{e (the entry, or null for an empty slot), ghost, a0, a1, mid}] for `entries`
// ({slot...}) with `span` (0..1) centered on `center`. Full: every compass point (the free ones
// empty, or ghosts when `ghosts` holds their slots); partial: the entries alone, evenly, and one
// ghost after them when `ghostEnd`.
function ringLayout(entries, span, center, opts = {}) {
    const gap = styleOf().gap, n = opts.n || 8, step = 360 / n;
    if (span >= 0.999) {
        const by = new Map(entries.map((e) => [e.slot, e]));
        const out = [];
        for (let slot = 0; slot < n; ++slot) {
            const e = by.get(slot) || null;
            out.push({ e, slot, ghost: !e && !!(opts.ghosts && opts.ghosts.has(slot)), a0: slot * step - step / 2 + gap / 2, a1: slot * step + step / 2 - gap / 2, mid: slot * step });
        }
        return out;
    }
    // a generated ring (the guide groups) keeps its own order; the others go by compass point
    const list = entries.filter((e) => e.slot >= 0).slice().sort(opts.keepOrder ? (a, b) => a.index - b.index
        : (a, b) => offsetFrom(a.slot * step, center) - offsetFrom(b.slot * step, center));
    const cells = list.map((e) => ({ e, slot: e.slot, ghost: false }));
    const arc = span * 360, seg = arc / Math.max(1, cells.length), start = center - arc / 2;
    cells.forEach((cell, i) => {
        cell.a0 = start + i * seg + gap / 2;
        cell.a1 = start + (i + 1) * seg - gap / 2;
        cell.mid = start + (i + 0.5) * seg;
    });
    // Edit's "+": just past the arc's clockwise end, so the arc is laid out as GroomLab will draw it
    if (opts.ghostEnd != null) {
        const a0 = cells.length ? start + arc + gap / 2 + 2 : center - 12, w = Math.min(cells.length ? seg : 24, 26);
        cells.push({ e: null, slot: opts.ghostEnd, ghost: true, a0, a1: a0 + w, mid: a0 + w / 2 });
    }
    return cells;
}
// The wedge of a layout at an angle: the one containing it, else (a partial ring) the nearest end
// within a few degrees.
function cellAt(layout, deg) {
    for (const cell of layout) {
        const off = offsetFrom(deg, cell.mid), half = (cell.a1 - cell.a0) / 2 + styleOf().gap / 2;
        if (Math.abs(off) <= half) return cell;
    }
    let best = null, bestOff = 1e9;
    for (const cell of layout) {
        const off = Math.abs(offsetFrom(deg, cell.mid)) - (cell.a1 - cell.a0) / 2;
        if (off < bestOff) { bestOff = off; best = cell; }
    }
    return bestOff <= 12 ? best : null;
}

// ---- One ring ---------------------------------------------------------------------------------------
// opts: {k, dim, lit (entry), opened (entry), sel (entry), bad (Set of entries), drop (entry),
// onDown(entry, ev, path) (a click selects; a double-click opens a ring: clickItem), onGhost(slot)}.
function drawPieRing(svg, layer, c, layout, opts) {
    const g = pieGeo(), st = g.st, [r0, r1] = g.band(opts.k), s = g.s;
    const faint = opts.dim ? 0.42 : opts.preview ? 0.6 : 1;
    const group = svgEl("g", { opacity: faint });
    if (opts.preview) group.style.pointerEvents = "none";
    group.dataset.ring = opts.k;
    svg.appendChild(group);
    for (const cell of layout) {
        const e = cell.e;
        if (!e && !cell.ghost && !st.emptyWedges) continue;
        const lit = e && (e === opts.lit || e === opts.opened || e === opts.sel);
        let fill = st.background;
        if (lit) fill = st.brushColors && e.lk.color ? e.lk.color : st.hover;
        const path = svgEl("path", { d: wedgeD(c, r0, r1, cell.a0, cell.a1), fill: e ? fill : (cell.ghost ? "rgba(255,255,255,0.04)" : st.background) });
        if (!e) path.setAttribute("opacity", cell.ghost ? 1 : 0.35);
        if (cell.ghost) Object.assign(path.style, { stroke: "rgba(255,255,255,0.45)", strokeDasharray: `${4 * s} ${3 * s}`, strokeWidth: 1 * s });
        if (e && e.off) path.setAttribute("opacity", 0.5);
        if (e && e === opts.sel) Object.assign(path.style, { stroke: "#f3f1ec", strokeWidth: 2 * s });
        else if (e && opts.bad && opts.bad.has(e)) Object.assign(path.style, { stroke: "#d8a657", strokeWidth: 2 * s });
        if (e && e === opts.drop) Object.assign(path.style, { stroke: "#7e9cb8", strokeWidth: 3 * s });
        path.dataset.slot = cell.slot;
        group.appendChild(path);
        if (e && opts.onDown) { path.style.cursor = "grab"; path.addEventListener("pointerdown", (ev) => opts.onDown(e, ev, path)); }
        if (cell.ghost && opts.onGhost) { path.style.cursor = "pointer"; path.addEventListener("click", () => opts.onGhost(cell.slot)); }
        if (e && e.lk.tip) path.appendChild(svgEl("title", {})).textContent = e.lk.tip;

        // the submenu's mark: a small arrow at the wedge's outer edge
        if (e && e.lk.sub) {
            const rr = r1 - 4 * s, d = (3.5 * s / (rr - 6 * s)) * 180 / Math.PI;
            const a = polar(c, rr, cell.mid), b1 = polar(c, rr - 6 * s, cell.mid - d), b2 = polar(c, rr - 6 * s, cell.mid + d);
            group.appendChild(svgEl("path", { d: `M ${a.x} ${a.y} L ${b1.x} ${b1.y} L ${b2.x} ${b2.y} Z`, fill: lit ? readableOn(fill) : st.text, opacity: 0.75, "pointer-events": "none" }));
        }

        // the icon and label, at the middle of the wedge
        const rm = (r0 + r1) / 2, mid = polar(c, rm, cell.mid);
        const chord = 2 * rm * Math.sin(Math.min(Math.PI / 2, ((cell.a1 - cell.a0) * Math.PI / 180) / 2));
        const box = el("div", "wedge-text" + (st.iconAbove ? "" : " row"));
        Object.assign(box.style, { left: mid.x + "px", top: mid.y + "px", maxWidth: Math.max(34, Math.min(chord, (r1 - r0) * 1.7)) + "px", fontSize: 12 * s + "px",
            color: e ? (lit ? (st.brushColors && e.lk.color ? readableOn(e.lk.color) : readableOn(st.hover)) : st.text) : "rgba(255,255,255,0.55)",
            opacity: faint < 1 ? faint : (e && e.off ? 0.5 : 1) });
        if (cell.ghost) box.textContent = "+";
        else if (e) {
            if (e.lk.icon) {
                const ic = iconEl(e.lk.icon);
                ic.style.width = ic.style.height = 20 * s + "px";
                if (!lit && e.lk.color && !st.brushColors) ic.style.color = e.lk.color;
                box.appendChild(ic);
            }
            const line = el("div", "wl");
            if (e.lk.checkable) line.appendChild(el("span", "wchk" + (e.checked ? " on" : "")));
            line.appendChild(el("span", null, e.lk.label));
            box.appendChild(line);
        } else continue;
        layer.appendChild(box);
    }
}
function drawHole(svg, layer, c, text, onclick) {
    const g = pieGeo();
    const hole = svgEl("circle", { cx: c.x, cy: c.y, r: Math.max(4, g.rIn - g.gapPx), fill: "rgba(0,0,0,0.18)", stroke: "rgba(255,255,255,0.12)", "stroke-width": 1 });
    if (onclick) { hole.style.cursor = "pointer"; hole.addEventListener("click", onclick); hole.appendChild(svgEl("title", {})).textContent = "Back a ring"; }
    svg.appendChild(hole);
    if (text) {
        const t = el("div", "ctx", text);
        Object.assign(t.style, { left: c.x + "px", top: c.y + "px", fontSize: 11 * g.s + "px", maxWidth: 2 * g.rIn - 8 + "px", overflow: "hidden", textOverflow: "ellipsis", pointerEvents: "none" });
        layer.appendChild(t);
    }
}
function newSvg(layer) {
    const svg = svgEl("svg", { class: "lines pie" });
    svg.style.pointerEvents = "auto";
    layer.appendChild(svg);
    return svg;
}

// ---- The chain of rings (Edit: the root to the ring open; Test: the levels open) ---------------------
// Each: {path, owner, entries, span, center, layout}; a ring's center is the middle of the wedge it
// opens from in the ring before it.
function chainOf(paths, entriesFor, ghostsFor) {
    const out = [];
    paths.forEach((path, k) => {
        const ring = ringAt(path), owner = path.length ? ring.owner : null;
        const entries = entriesFor(path, ring, k);
        let center = 0, span = 1;
        if (k > 0) {
            const prev = out[k - 1], idx = path[path.length - 1];
            const cell = prev.layout.find((x) => x.e && x.e.index === idx);
            center = cell ? cell.mid : 0;
            span = spanOf(owner);
        }
        const opts = Object.assign({ keepOrder: ring.kind === "groups", n: ring.n || 8 }, ghostsFor ? ghostsFor(path, ring, entries, k, span, center) : {});
        const layout = ringLayout(entries, span, center, opts);
        out.push({ path, ring, owner, entries, span, center, layout });
    });
    return out;
}
function editEntries(path, ring) {
    if (ring.kind === "groups") return SAMPLE_GROUPS.slice(0, 8).map((gname, i) => ({ slot: i, index: i, lk: { label: gname, checkable: true }, checked: true, off: true }));
    const list = ring.kind === "options"
        ? (() => { const pos = optPositions(); return optRows(S.optTool).slice(0, 8).map((item, index) => ({ slot: posIndex(pos[index]), item, index })); })()
        : slotsOf(ring);
    return list.map((x) => ({ slot: x.slot, item: x.item, index: x.index, lk: look(x.item), checked: !!S.testChecks[checkKey(x.item)] }));
}
// The free compass point a new item takes in a partial ring: the first free one, clockwise, after
// the last item's (so it lands at the arc's clockwise end).
function freeSlotAfter(entries, center) {
    const taken = new Set(entries.map((e) => e.slot));
    const free = [...Array(8).keys()].filter((i) => !taken.has(i));
    if (!free.length) return null;
    const last = entries.length ? Math.max(...entries.map((e) => offsetFrom(e.slot * 45, center))) : -999;
    const after = free.filter((i) => offsetFrom(i * 45, center) > last).sort((a, b) => offsetFrom(a * 45, center) - offsetFrom(b * 45, center));
    return after.length ? after[0] : free.sort((a, b) => offsetFrom(b * 45, center) - offsetFrom(a * 45, center))[0];
}

// ---- Edit ---------------------------------------------------------------------------------------------
let pieDrag = null;
function renderPieEdit() {
    const layer = $("layer"), c = stageCenter();
    layer.innerHTML = "";
    layer.className = "stage-layer edit";
    const svg = newSvg(layer);
    const paths = [];
    for (let d = 0; d <= S.path.length; ++d) paths.push(S.path.slice(0, d));
    const last = paths.length - 1;
    const chain = chainOf(paths, (path, ring) => editEntries(path, ring), (path, ring, entries, k, span, center) => {
        if (k !== last || ring.kind === "groups") return {};
        if (ring.kind === "options") {
            const nx = posIndex(optPositions()[optRows(S.optTool).length]);
            return span >= 0.999 ? { ghosts: new Set(nx >= 0 ? [nx] : []) } : (nx >= 0 ? { ghostEnd: nx } : {});
        }
        if (span >= 0.999) { const t = new Set(entries.map((e) => e.slot)); return { ghosts: new Set([...Array(ring.n || 8).keys()].filter((i) => !t.has(i))) }; }
        const f = freeSlotAfter(entries, center);
        return f == null ? {} : { ghostEnd: f };
    });
    chain.forEach((lv, k) => {
        if (k < last) {
            // a ring it opens from, dimmed, its wedge lit; a click on another wedge goes there
            const openedIdx = paths[k + 1][paths[k + 1].length - 1];
            const opened = lv.entries.find((e) => e.index === openedIdx);
            drawPieRing(svg, layer, c, lv.layout, { k, dim: true, opened, onDown: (e, ev) => {
                ev.preventDefault();
                if (lv.ring.kind !== "items") return;
                if (e.lk.sub) { S.path = lv.path.concat(e.index); S.sel = null; } else { S.path = lv.path; S.sel = e.index; }
                render();
            } });
            return;
        }
        const ring = lv.ring;
        const bad = new Set(checks().filter((w) => sameArr(w.path, S.path) && (ring.kind !== "options" || w.tool === S.optTool) && w.sel != null)
            .map((w) => lv.entries.find((x) => x.index === w.sel)).filter(Boolean));
        const sel = lv.entries.find((e) => e.index === S.sel);
        const drop = pieDrag && pieDrag.over ? pieDrag.over : null;
        drawPieRing(svg, layer, c, lv.layout, ring.kind === "groups" ? { k } : {
            k, sel, bad, drop,
            onDown: (e, ev, path) => startWedgeDrag(ev, e, path, c, lv),
            onGhost: (slot) => openPicker(ring.kind === "options" ? "option" : "add", { slot }),
        });
    });
    drawHole(svg, layer, c, S.path.length ? "‹ back" : "groomShape1", S.path.length ? back : null);

    // The preview: the ring a selected submenu opens (or, on the root with nothing selected, the
    // Look's preview submenu), faint, outside, as its span and ring width make it.
    const prev = previewPath();
    if (prev) {
        const ch = chainOf(paths.concat([prev]), (path, ring) => editEntries(path, ring));
        drawPieRing(svg, layer, c, ch[ch.length - 1].layout, { k: ch.length - 1, preview: true });
    }
}
// The ring the preview shows: the selected item's, when it opens one; on the root with nothing
// selected, the Look's preview submenu (S.previewSub; null: the first by compass point, -1: none).
function previewPath() {
    if (S.sel != null && opensRing(S.sel)) return S.path.concat(S.sel);
    if (S.path.length || S.sel != null || S.previewSub === -1) return null;
    const i = rootPreviewIndex();
    return i >= 0 ? [i] : null;
}
function rootSubmenus() {
    return S.menu.items.map((item, i) => ({ item, i })).filter((x) => look(x.item).sub)
        .sort((a, b) => slotOf(a.item.position, rootSlots()) - slotOf(b.item.position, rootSlots()));
}
function rootPreviewIndex() {
    const subs = rootSubmenus();
    const chosen = subs.find((x) => x.i === S.previewSub);
    return chosen ? chosen.i : (subs.length ? subs[0].i : -1);
}

function startWedgeDrag(ev, e, path, c, lv) {
    if (ev.button !== 0) return;
    ev.preventDefault();
    $("stage").focus();
    const r = $("stage").getBoundingClientRect();
    pieDrag = { from: e, start: { x: ev.clientX, y: ev.clientY }, moved: false, over: null };
    path.setPointerCapture(ev.pointerId);
    let chip = null;
    // the slot a drop lands on: the wedge under it (a full ring: an empty compass point too)
    const target = (x, y) => {
        const deg = angleAt(c, x - r.left, y - r.top), cell = cellAt(lv.layout, deg);
        if (cell && cell.e) return { e: cell.e, slot: cell.e.slot };
        if (lv.span >= 0.999) { const n = lv.ring.n || 8, slot = Math.round(deg / (360 / n)) % n; return { e: null, slot }; }
        return null;
    };
    path.onpointermove = (m) => {
        const dx = m.clientX - pieDrag.start.x, dy = m.clientY - pieDrag.start.y;
        if (!pieDrag.moved && Math.hypot(dx, dy) < 5) return;
        pieDrag.moved = true;
        if (!chip) { chip = el("div", "drag-chip", e.lk.label); document.body.appendChild(chip); }
        chip.style.left = m.clientX + 12 + "px";
        chip.style.top = m.clientY + 8 + "px";
        const t = target(m.clientX, m.clientY);
        const groupEl = path.parentNode;
        groupEl.querySelectorAll("path").forEach((p) => p.classList.toggle("drop-wedge", !!t && t.slot !== e.slot && Number(p.dataset.slot) === t.slot));
    };
    path.onpointerup = (u) => {
        path.onpointermove = path.onpointerup = null;
        if (chip) chip.remove();
        const d = pieDrag;
        pieDrag = null;
        if (!d.moved) { clickItem(e.index); return; }
        const t = target(u.clientX, u.clientY);
        if (t && t.slot !== e.slot) moveSlot(e.slot, t.slot); else render();
    };
}

// ---- Test ---------------------------------------------------------------------------------------------
// Test's levels keep {path, entries, opened}; the chain lays them out.
const testChain = () => chainOf(S.test.levels.map((l) => l.path), (path, ring, k) => S.test.levels[k].entries);
function pieItemAt(at) {
    const T = S.test, g = pieGeo(), c = T.levels[0].c;
    const r = Math.hypot(at.x - c.x, at.y - c.y);
    if (r < g.rIn) return -1;
    // over a ring inside the open one (the submenu's own wedge): nothing of the open ring
    if (g.bandAt(r) < T.levels.length - 1) return -1;
    const chain = testChain(), lv = chain[chain.length - 1];
    const cell = cellAt(lv.layout, angleAt(c, at.x, at.y));
    return cell && cell.e ? testLevel().entries.indexOf(cell.e) : -1;
}
function pieOpen(index) {
    const lv = testLevel();
    lv.opened = index;
    const path = lv.path.concat(lv.entries[index].index);
    S.test.levels.push({ path, c: lv.c, opened: -1, entries: testEntries(path) });
    S.test.hovered = -1;
}
function pieTrack(at) {
    const T = S.test, g = pieGeo(), c = T.levels[0].c;
    T.cursor = at;
    const r = Math.hypot(at.x - c.x, at.y - c.y);
    if (r > g.rIn) T.moved = true;
    if (r < g.rIn) {
        // the hole: back to the root ring
        if (T.moved && T.levels.length > 1) { T.levels.length = 1; T.levels[0].opened = -1; }
        T.hovered = -1;
        renderPieTest();
        return;
    }
    const k = Math.min(g.bandAt(r), T.levels.length - 1);
    if (k < T.levels.length - 1) {
        // back onto a ring inside: its wedge under the cursor (a sibling's ring opens instead)
        const chain = testChain(), cell = cellAt(chain[k].layout, angleAt(c, at.x, at.y));
        const keep = cell && cell.e && T.levels[k].entries.indexOf(cell.e) === T.levels[k].opened;
        if (!keep) { T.levels.length = k + 1; T.levels[k].opened = -1; }
    }
    T.hovered = pieItemAt(at);
    const lv = testLevel(), e = lv.entries[T.hovered];
    if (e && !e.leaf && !e.off) pieOpen(T.hovered);  // a submenu's ring opens outside as soon as its wedge is under the cursor
    renderPieTest();
}
function pieClick(at) {
    const T = S.test, g = pieGeo(), c = T.levels[0].c;
    const r = Math.hypot(at.x - c.x, at.y - c.y);
    if (r < g.rIn) return testBack();
    if (r > g.band(T.levels.length - 1)[1] + 30 * g.s) { S.test = null; renderTest(); return; }
    pieTrack(at);
    const i = S.test && S.test.hovered;
    if (S.test && i >= 0 && testLevel().entries[i].leaf) testPick(i);
}
function renderPieTest() {
    const layer = $("layer"), T = S.test;
    layer.innerHTML = "";
    layer.className = "stage-layer";
    if (!T) return;
    const svg = newSvg(layer), c = T.levels[0].c;
    svg.style.pointerEvents = "none";
    T.levels.forEach((lv) => lv.entries.forEach((e) => {
        e.checked = e.group ? (S.testGroups.size === 0 || S.testGroups.has(e.group)) : !!(e.item && S.testChecks[checkKey(e.item)]);
    }));
    testChain().forEach((lv, k) => {
        const level = T.levels[k], active = k === T.levels.length - 1;
        drawPieRing(svg, layer, c, lv.layout, {
            k, opened: level.opened >= 0 ? level.entries[level.opened] : null,
            lit: active && T.hovered >= 0 ? level.entries[T.hovered] : null,
        });
    });
    drawHole(svg, layer, c, T.levels.length > 1 ? "‹ back" : "groomShape1", null);
}

// ---- The Look panel -----------------------------------------------------------------------------------
// A live slider: renders as it moves, one undo step when let go.
function liveSlider(box, label, value, min, max, step, fmt, set, hint) {
    let before = null;
    const row = el("div", "row");
    const r = el("input"); Object.assign(r, { type: "range", min, max, step, value });
    const v = el("span", "fit", fmt(value));
    v.style.minWidth = "46px"; v.style.textAlign = "right"; v.style.color = "var(--dim)";
    r.oninput = () => {
        if (before == null) { before = JSON.stringify(S.menu); S.undo.push(before); S.redo = []; }
        v.textContent = fmt(Number(r.value));
        set(Number(r.value));
        store.set(draftKey(), JSON.stringify({ at: Date.now(), menu: S.menu }));
        if (S.mode === "edit") (isPie() ? renderPieEdit : renderEdit)();
    };
    r.onchange = () => { before = null; render(); };
    row.appendChild(r); row.appendChild(v);
    box.appendChild(field(label, row, hint));
    return r;
}
const setStyle = (key, value) => { S.menu.style = Object.assign({}, S.menu.style || {}, { [key]: value }); };

function lookPanel(box) {
    const st = styleOf();
    const setNow = (key, value) => edit(() => setStyle(key, value));

    const seg = el("div", "seg");
    [["pills", "Pills"], ["pie", "Pie"]].forEach(([v, n]) => {
        const b = el("button", st.shape === v ? "on" : "", n);
        b.onclick = () => setNow("shape", v);
        seg.appendChild(b);
    });
    box.appendChild(field("Look", seg, st.shape === "pie" ? "Wedges around a hole. Submenus open as a ring outside." : "GroomLab's look today: pills at the compass points."));
    if (st.shape !== "pie") return;

    liveSlider(box, "Diameter", st.diameter, 160, 600, 10, (x) => `${x}px`, (x) => setStyle("diameter", x));
    liveSlider(box, "Hole", st.hole, 0.1, 0.7, 0.01, (x) => `${Math.round(x * 100)}%`, (x) => setStyle("hole", x));
    liveSlider(box, "Gap between wedges", st.gap, 0, 6, 0.5, (x) => `${x}°`, (x) => setStyle("gap", x));
    liveSlider(box, "Submenu span", st.subSpan, 10, 100, 5, (x) => `${x}%`, (x) => setStyle("subSpan", x),
        "How much of the circle a submenu's ring takes, centered on the wedge it opens from. A submenu can set its own.");
    liveSlider(box, "Submenu ring width", st.ringWidth, 0.4, 1.5, 0.05, (x) => `${Math.round(x * 100)}%`, (x) => setStyle("ringWidth", x));

    // which submenu's ring the stage previews while nothing is selected
    const pv = el("select");
    rootSubmenus().forEach((x) => { const o = el("option", null, `${look(x.item).label} (${slotName(slotOf(x.item.position, rootSlots()), rootSlots())})`); o.value = x.i; pv.appendChild(o); });
    const none = el("option", null, "None"); none.value = "-1"; pv.appendChild(none);
    pv.value = String(S.previewSub === -1 ? -1 : rootPreviewIndex());
    pv.onchange = () => { S.previewSub = Number(pv.value); if (S.mode === "edit") renderPieEdit(); };
    box.appendChild(field("Preview", pv, "The submenu ring the stage shows, faint, while you set the span and ring width. Selecting a submenu previews its own."));

    const colors = el("div", "row");
    let before = null;
    [["background", "Wedge"], ["hover", "Hover"], ["text", "Text"]].forEach(([key, name]) => {
        const wrap = el("label", "swatch");
        const i = el("input"); i.type = "color"; i.value = st[key];
        i.oninput = () => { if (before == null) { before = JSON.stringify(S.menu); S.undo.push(before); S.redo = []; } setStyle(key, i.value); if (S.mode === "edit") renderPieEdit(); };
        i.onchange = () => { before = null; render(); };
        wrap.appendChild(i); wrap.appendChild(el("span", null, name));
        colors.appendChild(wrap);
    });
    box.appendChild(field("Colors", colors));

    const toggle = (key, text) => {
        const l = el("label", "check");
        const i = el("input"); i.type = "checkbox"; i.checked = !!st[key];
        i.onchange = () => setNow(key, i.checked);
        l.appendChild(i); l.appendChild(document.createTextNode(text));
        return l;
    };
    const t = el("div", "toggles");
    t.appendChild(toggle("brushColors", "Hover takes the brush's color"));
    t.appendChild(toggle("iconAbove", "Icon above the label"));
    t.appendChild(toggle("emptyWedges", "Draw empty wedges"));
    box.appendChild(field("Options", t));

    const reset = el("button", null, "Plain dark look");
    reset.title = "Back to the plain look: 300px, a 32% hole, no gap, #323232 wedges, a green hover";
    reset.onclick = () => edit(() => { S.menu.style = Object.assign({}, S.menu.style || {}, CIRCULAR_MENU, { shape: "pie" }); });
    const acts = el("div", "actions"); acts.appendChild(reset);
    box.appendChild(acts);
    box.appendChild(el("div", "note warnish", "Maya draws this look; the standalone app still draws pills."));
}

// A submenu's own span (the inspector of a submenu or generated ring, in the Pie look).
function spanField(box, item) {
    const own = item.span != null;
    const row = el("div", "toggles");
    const l = el("label", "check");
    const cb = el("input"); cb.type = "checkbox"; cb.checked = own;
    cb.onchange = () => edit(() => { if (cb.checked) item.span = styleOf().subSpan; else delete item.span; });
    l.appendChild(cb); l.appendChild(document.createTextNode(`Its own span (else the Look's ${styleOf().subSpan}%)`));
    row.appendChild(l);
    box.appendChild(field("Ring span", row));
    if (own) liveSlider(box, "Span", item.span, 10, 100, 5, (x) => `${x}%`, (x) => { item.span = x; }, "Centered on this wedge's direction.");
}
