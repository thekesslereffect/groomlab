// SPDX-License-Identifier: Apache-2.0
// Flex gap for older web views. Maya 2023's QtWebEngine is Chromium 83, which ignores `gap` on a
// flex container (Chromium 84 added it), so the editor's rows of buttons would touch. Where `gap`
// doesn't work on flex, this gives each flex item after the first a margin of the container's gap,
// and redoes it when the page changes. Elsewhere it does nothing. (The page also avoids the `inset`
// shorthand, Chromium 87, for the same web view: write top/right/bottom/left.)
"use strict";
(function () {
    const probe = document.createElement("div");
    probe.style.cssText = "display:flex;flex-direction:column;row-gap:1px;position:absolute;visibility:hidden";
    probe.appendChild(document.createElement("div"));
    probe.appendChild(document.createElement("div"));
    document.documentElement.appendChild(probe);
    const works = probe.scrollHeight === 1;
    probe.remove();
    if (works) return;

    const MARK = "flexgapLeft", MARKT = "flexgapTop";
    const px = (v) => parseFloat(v) || 0;
    // Reads every style first, then writes the margins: a write between reads would lay the page
    // out again for each item (seconds for the picker's few hundred rows).
    function apply() {
        const writes = [];
        const want = (item, is, side, mark, value) => {
            // Only a margin this shim set, or none: a stylesheet's own margin (an auto one too) stays.
            if (item.dataset[mark] === undefined && px(is[side]) !== 0) return;
            if (item.dataset[mark] === undefined ? value : item.style[side] !== (value ? value + "px" : "")) writes.push([item, side, mark, value]);
        };
        for (const box of document.body.querySelectorAll("*")) {
            const cs = getComputedStyle(box);
            if (cs.display !== "flex" && cs.display !== "inline-flex") continue;
            const col = cs.flexDirection.startsWith("column"), wrap = cs.flexWrap !== "nowrap";
            const main = px(col ? cs.rowGap : cs.columnGap), cross = px(col ? cs.columnGap : cs.rowGap);
            if (!main && !cross) continue;
            let first = true;
            for (const item of box.children) {
                const is = getComputedStyle(item);
                if (is.display === "none" || is.position === "absolute" || is.position === "fixed") continue;
                want(item, is, col ? "marginTop" : "marginLeft", col ? MARKT : MARK, first ? 0 : main);
                // A wrapped row: a cross gap under each item (the last line's too).
                if (wrap && cross) want(item, is, col ? "marginLeft" : "marginTop", col ? MARK : MARKT, cross);
                first = false;
            }
        }
        for (const [item, side, mark, value] of writes) {
            item.style[side] = value ? value + "px" : "";
            if (value) item.dataset[mark] = ""; else delete item.dataset[mark];
        }
    }
    let queued = false;
    const later = () => {
        if (queued) return;
        queued = true;
        requestAnimationFrame(() => { queued = false; observer.disconnect(); apply(); watch(); });
    };
    const observer = new MutationObserver(later);
    const watch = () => observer.observe(document.body, { childList: true, subtree: true, attributes: true, attributeFilter: ["class", "hidden"] });
    if (document.body) { apply(); watch(); }
    else document.addEventListener("DOMContentLoaded", () => { apply(); watch(); });
})();
