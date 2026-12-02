# SPDX-License-Identifier: Apache-2.0
"""GroomLab's radial menu in Maya (Alt+S with the GroomLab hotkey set), the standalone app's
(hosts/app/src/marking_menu.cpp) in Python, from engine/ui/marking_menu.json's radialMenu: rings of
pills around the cursor, eight compass points each, as GroomBear's radial menu for Houdini and
RadialZ for ZBrush. radialMenu.style.shape "pie" draws it as circular-menu's donut wedges instead,
a submenu's ring opening outside the one it came from (style(), ring_layout()).

The rings are the radial menu profile's in use (definitions.radial_menu(): the person's own, made in the
Radial Editor of GroomLab > Settings > Radial Menu Settings, else marking_menu.json's, as shipped),
read again each time the menu opens. As shipped: the brushes in groups,
Visibility (Select: lasso the guides to keep, from any group: the rest hide and lock, the selection
not changed; Show All, Invert, Hide/Show Hair, Hide/Show Guides, Groups: the guide groups, one
picked hides or shows it) and Brush Options (the picked brush's: Comb's Stretch; Smooth's All,
Length, Shape, Curve; Tube's Draw Root, Edit Roots, Width, Flatness, Twist, Always Visible).

Every item works on the current groom only (groomlab.active_groom(): the groom picked, selected or
made), its node's name (groomLab1, not groomLab1Shape) shown over the middle: Hide Hair hides that groom's hair, the others' left
as they are.

Alt+S (Radial Menu Settings... sets another shortcut, the size and the profile, and edits it; the mouse wheel over the
open menu sizes it too) pops it around the cursor at once (show()); move toward an item and let S go to pick it
(key_released(), the hotkey's release, or the S release the menu sees itself). A submenu opens
around the cursor once the cursor reaches its pill (or most of the way to it). Let S go without
moving and the menu stays for clicks: a click picks or opens, Esc / Backspace / the right button /
a click in the middle goes back a ring (at the root: closed), a click away closes it.

    import groomlab.ui.radial_menu as rm
    rm.show()                  # around the cursor
    rm.items()                 # the rings as dicts, as they would show now
    rm.run(item)               # what a pick does
"""

import math
import os

from maya import cmds

import groomlab
from groomlab.ui import definitions, messages, qt, theme, widgets
from groomlab.ui.qt import QtCore, QtGui, QtWidgets

POSITIONS = ("N", "NE", "E", "SE", "S", "SW", "W", "NW")
DEAD_ZONE = 18.0
REACH_X, REACH_Y = 100.0, 72.0
PILL_H, ICON, PAD, GAP, CHECK = 28.0, 16.0, 11.0, 7.0, 7.0
OPEN_SHARE = 0.8
MIN_SCALE, MAX_SCALE = 0.75, 2.5
SCALE_VAR = "groomLabRadialMenuScale"  # the size (Radial Menu Settings..., the wheel over the menu)
KEY_VAR = "groomLabRadialMenuKey"      # the shortcut, as "Alt+S" (hotkeys.install binds it)
DEFAULT_KEY = "Alt+S"
MARGIN = 8.0
# The look (radialMenu.style, set in the Radial Editor): "pills", or "pie" (circular-menu's donut
# wedges around a hole, a submenu's ring outside the one it opens from, spanning subSpan percent of
# the circle, or the submenu's own span, centered on the wedge it opens from).
STYLE_DEFAULT = {"shape": "pills", "diameter": 320.0, "hole": 0.32, "gap": 1.5, "ringWidth": 0.8, "subSpan": 100.0,
                 "background": "#323232", "hover": "#449e6a", "text": "#ffffff", "brushColors": False,
                 "emptyWedges": True, "iconAbove": True}
PIE_RING_GAP = 4.0  # between a ring and the one outside it, at size 1
PIE_FAR = 30.0      # a click this far past the outer ring closes the menu

_menu = None


def _direction(position, slots=8):
    a = position * 2.0 * math.pi / slots
    return math.sin(a), -math.cos(a)


SLOTS_MIN, SLOTS_MAX = 4, 16


_profile_menu = None  # the profile in use's radialMenu, read again each time the menu opens


def radial():
    """The radialMenu shown: the profile picked in the Radial Editor (GroomLab > Settings > Radial
    Menu Settings), else the shipped one."""
    global _profile_menu
    if _profile_menu is None:
        _profile_menu = definitions.radial_menu()
    return _profile_menu


def reread():
    """Forget the profile read (the editor saved, or another one was picked): the next look reads it."""
    global _profile_menu
    _profile_menu = None


def root_slots():
    """The root ring's slot count (radialMenu.slots; 8, the compass points, when missing)."""
    try:
        n = int(radial()["slots"])
    except (KeyError, TypeError, ValueError):
        return 8
    return min(max(n, SLOTS_MIN), SLOTS_MAX)


def _slot(position, slots=8):
    """A position's slot in a ring of `slots`: a slot number (0 the top, clockwise), or a compass
    point (in a ring of another count, the slot nearest its direction); -1 none."""
    if isinstance(position, int) and not isinstance(position, bool):
        return position if 0 <= position < slots else -1
    if position in POSITIONS:
        k = POSITIONS.index(position)
        return k if slots == 8 else int(round(k * slots / 8.0)) % slots
    return -1


def style():
    """radialMenu.style over its defaults."""
    out = dict(STYLE_DEFAULT)
    try:
        out.update(radial().get("style") or {})
    except (KeyError, TypeError, AttributeError):
        pass
    return out


def _polar(c, r, deg):
    """The point `r` from `c` at `deg` degrees clockwise from north."""
    a = math.radians(deg)
    return QtCore.QPointF(c.x() + r * math.sin(a), c.y() - r * math.cos(a))


def _angle(c, at):
    """`at`'s direction from `c`, degrees clockwise from north (0..360)."""
    return math.degrees(math.atan2(at.x() - c.x(), -(at.y() - c.y()))) % 360.0


def _offset(deg, center):
    """`deg` from `center`, -180..180."""
    return (deg - center + 180.0) % 360.0 - 180.0


def _wedge(c, r0, r1, a0, a1):
    """A donut wedge from `a0` to `a1` (clockwise, degrees from north) between radii r0 and r1."""
    path = QtGui.QPainterPath()
    sweep = a1 - a0
    path.moveTo(_polar(c, r1, a0))
    path.arcTo(QtCore.QRectF(c.x() - r1, c.y() - r1, 2.0 * r1, 2.0 * r1), 90.0 - a0, -sweep)
    path.lineTo(_polar(c, r0, a1))
    path.arcTo(QtCore.QRectF(c.x() - r0, c.y() - r0, 2.0 * r0, 2.0 * r0), 90.0 - a1, sweep)
    path.closeSubpath()
    return path


def ring_layout(ring, span, center, gap, keep_order=False, slots=8):
    """A ring's wedges, [{"index" (into ring, -1 an empty slot), "a0", "a1", "mid"}]: at a full span
    each of its `slots` its own (8: the compass points); under it the items alone, evenly over span (0..1] of the
    circle centered on `center`, in the clockwise order of their compass points counted from the
    opposite side (`keep_order`: as listed, for the guide groups)."""
    if span >= 0.999:
        taken = {}
        for i, item in enumerate(ring):
            if item["position"] >= 0:
                taken.setdefault(item["position"], i)
        step = 360.0 / slots
        return [{"index": taken.get(slot, -1), "a0": slot * step - step / 2.0 + gap / 2.0,
                 "a1": slot * step + step / 2.0 - gap / 2.0, "mid": slot * step} for slot in range(slots)]
    placed = [i for i, item in enumerate(ring) if item["position"] >= 0]
    if not keep_order:
        placed.sort(key=lambda i: _offset(ring[i]["position"] * 360.0 / slots, center))
    arc = span * 360.0
    seg = arc / max(1, len(placed))
    start = center - arc / 2.0
    return [{"index": i, "a0": start + k * seg + gap / 2.0, "a1": start + (k + 1) * seg - gap / 2.0,
             "mid": start + (k + 0.5) * seg} for k, i in enumerate(placed)]


def cell_at(layout, deg, gap):
    """The wedge of a layout at `deg`: the one holding it, else the nearest within 12 degrees."""
    for cell in layout:
        if abs(_offset(deg, cell["mid"])) <= (cell["a1"] - cell["a0"]) / 2.0 + gap / 2.0:
            return cell
    best, best_off = None, 1e9
    for cell in layout:
        off = abs(_offset(deg, cell["mid"])) - (cell["a1"] - cell["a0"]) / 2.0
        if off < best_off:
            best, best_off = cell, off
    return best if best_off <= 12.0 else None


def _palette():
    from groomlab.ui import palette
    return palette.current()


def _ctx_exists(ctx):
    return bool(cmds.contextInfo(ctx, exists=True))


# ---------------------------------------------------------------------------
# What the items do, and their state


def current_tool():
    """The GroomLab brush picked: the Groom Tools' tool, else the brush context's mode while it is
    the current tool; "" none."""
    window = _palette()
    if window is not None and getattr(window, "tool", None):
        return window.tool
    ctx = groomlab.BRUSH_CONTEXT
    if _ctx_exists(ctx) and cmds.currentCtx() == ctx:
        return cmds.groomLabBrushCtx(ctx, query=True, mode=True) or ""
    return ""


def tool(mode):
    """A tool started as the Groom Tools' tile (or the hotkeys) starts it."""
    from groomlab.ui import hotkeys
    hotkeys.tool(mode)


def _select(hide):
    """The Select tool, its solo freezing the rest (the Select tool item) or hiding it (Visibility)."""
    tool("select")
    if _ctx_exists(groomlab.SELECT_CONTEXT):
        # (Any group or level: the radial menu's Selects, whatever the Guides panel picks for the brushes.)
        cmds.groomLabSelectCtx(groomlab.SELECT_CONTEXT, edit=True, hideOthers=bool(hide), anyGroup=True)
    if hide:
        messages.say("lasso the guides to keep: every other guide hides (a pick of nothing shows them all)",
                     warning=False)


def _groom():
    groom = groomlab.active_groom()
    if not groom:
        raise ValueError("select a groom first")
    return groom


def _layers(groom):
    try:
        return cmds.groomLabGuides(groom, listAttributes=True) or []
    except RuntimeError:
        return []


def show_all_guides():
    """Every guide and every guide group shown (the Guides panel's eyes on too)."""
    from groomlab import guides
    groom = _groom()
    hidden = "hidden" in _layers(groom)
    groups = guides.hidden_guide_groups(groom)
    if not hidden and not groups:
        messages.say("no guide is hidden", warning=False)
        return
    cmds.undoInfo(openChunk=True, chunkName="show all guides")
    try:
        if groups:
            cmds.setAttr(groom + ".hiddenGuideGroups", "", type="string")
        if hidden:
            cmds.groomLabGuides(groom, removeAttribute="hidden")
    finally:
        cmds.undoInfo(closeChunk=True)
    _refresh_groups_panel()


def invert_hidden():
    cmds.groomLabGuides(_groom(), invertAttribute="hidden")


def _current():
    """The groom the menu works on (the current groom: picked, selected or made), None none."""
    return groomlab.active_groom()


def context():
    """What the menu works on, shown over its middle: the current groom's node (its transform,
    groomLab1 for groomLab1Shape), "" none."""
    groom = _current()
    if not groom:
        return ""
    parent = cmds.listRelatives(groom, parent=True) or []
    return (parent[0] if parent else groom).split("|")[-1]


def hair_shown():
    from groomlab import groom as g
    groom = _current()
    return bool(groom) and g.hair_visible(groom)


def guides_shown():
    from groomlab import groom as g
    groom = _current()
    return bool(groom) and g.guides_visible(groom)


def toggle_hair():
    """The current groom's hair shown or hidden (the others' left as they are)."""
    from groomlab import groom as g
    groom = _groom()
    g.set_hair_visible(groom, not g.hair_visible(groom))


def toggle_guides():
    """The current groom's guides shown or hidden (the others' left as they are)."""
    from groomlab import groom as g
    groom = _groom()
    g.set_guides_visible(groom, not g.guides_visible(groom))


def tubes_always():
    """The current groom's Tubes switch (displayTubes): its tubes drawn with every tool."""
    try:
        return bool(cmds.getAttr(_groom() + ".displayTubes"))
    except (RuntimeError, ValueError):
        return False


def toggle_tubes_always():
    on = not tubes_always()
    window = _palette()
    if window is not None and hasattr(window, "tube_show"):
        window.tube_show.setChecked(on)  # (it sets the groom's)
    else:
        cmds.setAttr(_groom() + ".displayTubes", on)


# The tubes' look (the Tubes panel's chips): the palette's chip, else the brush context's flag.
TUBE_LOOKS = {"shaded": ("tube_shaded", "tubeShaded"), "wireframe": ("tube_wireframe", "tubeWireframe"),
              "colors": ("tube_colors", "tubeColors"), "levelColors": ("tube_level_colors", "tubeLevelColors")}


def tube_look(which):
    chip, flag = TUBE_LOOKS[which]
    window = _palette()
    if window is not None and hasattr(window, chip):
        return getattr(window, chip).isChecked()
    ctx = groomlab.BRUSH_CONTEXT
    try:
        return bool(_ctx_exists(ctx) and cmds.groomLabBrushCtx(ctx, query=True, **{flag: True}))
    except (RuntimeError, TypeError):
        return False


def toggle_tube_look(which):
    chip, flag = TUBE_LOOKS[which]
    on = not tube_look(which)
    window = _palette()
    if window is not None and hasattr(window, chip):
        getattr(window, chip).setChecked(on)  # (the palette tells the brush context: push_tube_display)
        return
    ctx = groomlab.BRUSH_CONTEXT
    groomlab.ensure_plugin()
    if not _ctx_exists(ctx):
        cmds.groomLabBrushCtx(ctx)
    cmds.groomLabBrushCtx(ctx, edit=True, **{flag: on})


def _root_card():
    """The Groom Tools' Roots card's root block, the Roots brush up (the palette opened for it)."""
    from groomlab.ui import palette
    window = palette.current() or palette.show()
    if window.tool != "roots":
        window.activate("roots")
    return window.root_card


def root_mode(which):
    window = _palette()
    if window is None or getattr(window, "tool", None) != "roots":
        return False
    card = window.root_card
    return {"draw": card.draw_root, "edit": card.edit_root, "select": card.select_root}[which].isChecked()


def draw_root():
    card = _root_card()
    if not root_mode("draw"):  # (picking Roots draws a root already)
        card.draw_root.click()


def edit_roots():
    _root_card().edit_root.click()


def select_root():
    """The Roots card's Select root: every root's middle shown, one clicked selects it (again: Draw)."""
    _root_card().select_root.click()


def make_braid(on=True):
    """The Tube brush's Make braid (Unbraid): on the selected tubes, the brush kept."""
    from groomlab.ui import palette
    window = palette.current() or palette.show()
    window.root_card.braid_clicked(on)


# id: (run, state or None). A state makes the item checked (or, with offLabel, its label).
ACTIONS = {
    "visibility.select": (lambda: _select(True), None),
    "visibility.showAll": (show_all_guides, None),
    "visibility.invert": (invert_hidden, None),
    "display.toggleHair": (toggle_hair, hair_shown),
    "display.toggleGuides": (toggle_guides, guides_shown),
    "display.tubesAlways": (toggle_tubes_always, tubes_always),
    "display.tubeShaded": (lambda: toggle_tube_look("shaded"), lambda: tube_look("shaded")),
    "display.tubeWireframe": (lambda: toggle_tube_look("wireframe"), lambda: tube_look("wireframe")),
    "display.tubeColors": (lambda: toggle_tube_look("colors"), lambda: tube_look("colors")),
    "display.tubeLevelColors": (lambda: toggle_tube_look("levelColors"), lambda: tube_look("levelColors")),
    "tube.drawRoot": (draw_root, lambda: root_mode("draw")),
    "tube.editRoot": (edit_roots, lambda: root_mode("edit")),
    "tube.selectRoot": (select_root, lambda: root_mode("select")),
    "tube.makeBraid": (lambda: make_braid(True), None),
    "tube.unbraid": (lambda: make_braid(False), None),
}


# The brush options: a setting's switch, or one of its values.
def option_value(setting):
    window = _palette()
    ctx = groomlab.BRUSH_CONTEXT
    if setting == "stretch":
        if window is not None and hasattr(window, "stretch"):
            return window.stretch.isChecked()
        return bool(_ctx_exists(ctx) and cmds.groomLabBrushCtx(ctx, query=True, stretch=True))
    if setting == "stretchAddsPoints":
        if window is not None and hasattr(window, "stretch_points"):
            return window.stretch_points.isChecked()
        return bool(cmds.groomLabBrushCtx(ctx, query=True, stretchAddsPoints=True)) if _ctx_exists(ctx) else True
    if setting == "tubeChannel":
        if window is not None and hasattr(window, "tube_channel_name"):
            return window.tube_channel_name()
        return cmds.groomLabBrushCtx(ctx, query=True, tubeChannel=True) if _ctx_exists(ctx) else "width"
    if setting == "smoothMode":
        return cmds.groomLabBrushCtx(ctx, query=True, smoothMode=True) if _ctx_exists(ctx) else "curve"
    return None


def set_option(setting, value):
    window = _palette()
    ctx = groomlab.BRUSH_CONTEXT
    if setting == "stretch":
        on = not option_value("stretch")
        if window is not None and hasattr(window, "stretch"):
            window.stretch.setChecked(on)  # (it tells the tool)
        elif _ctx_exists(ctx):
            cmds.groomLabBrushCtx(ctx, edit=True, stretch=on)
    elif setting == "stretchAddsPoints":
        on = not option_value("stretchAddsPoints")
        if window is not None and hasattr(window, "stretch_points"):
            window.stretch_points.setChecked(on)  # (it tells the tool)
        elif _ctx_exists(ctx):
            cmds.groomLabBrushCtx(ctx, edit=True, stretchAddsPoints=on)
    elif setting == "tubeChannel":
        buttons = getattr(window, "tube_channel_buttons", {}) if window is not None else {}
        if value in buttons:
            buttons[value].setChecked(True)
            window.push(tubeChannel=value)
        elif _ctx_exists(ctx):
            cmds.groomLabBrushCtx(ctx, edit=True, tubeChannel=value)
    elif setting == "smoothMode" and _ctx_exists(ctx):
        cmds.groomLabBrushCtx(ctx, edit=True, smoothMode=value)
    if value:
        messages.say(definitions.choice_label(setting, value, value), warning=False)
    else:
        messages.say("%s %s" % (setting_label(setting), "on" if option_value(setting) else "off"), warning=False)


def setting_label(setting):
    """A brush setting's name as the brush panel shows it ("stretchAddsPoints": "Add points")."""
    import groomlab_core
    for entry in groomlab_core.brush_settings():
        if entry["id"] == setting:
            return entry["label"]
    return setting[:1].upper() + setting[1:]


# ---------------------------------------------------------------------------
# The rings


def _brush(tool_id):
    import groomlab_core
    for entry in groomlab_core.brush_catalog():
        if entry["id"] == tool_id:
            return entry
    return None


def _category_color(category):
    key = {"Create": "create", "Shape": "shape", "Trim": "trim", "Paint": "paint"}.get(category)
    t = theme.current()
    return t.qcolor("icons." + key) if key else QtGui.QColor("#FFFFFF")


def _item(kind, item_id, label, position, **more):
    out = {"kind": kind, "id": item_id, "value": "", "label": label, "tip": "", "icon": "", "color": None,
           "position": POSITIONS.index(position) if position in POSITIONS else -1, "checkable": False,
           "checked": False, "enabled": True, "items": []}
    out.update(more)
    return out


def _action_item(action_id, entry, position):
    action = definitions.action(action_id) or {}
    run_state = ACTIONS.get(action_id)
    if run_state is None:
        return None
    item = _item("action", action_id, entry.get("label", action.get("label", action_id)), position,
                 tip=action.get("tip", ""), icon=entry.get("icon", action.get("icon", "")))
    state = run_state[1]
    if state is not None:
        try:
            on = bool(state())
        except (RuntimeError, ValueError):
            on = False
        if "offLabel" in entry:  # the label says the state: Hide Hair while it shows
            if not on:
                item["label"] = entry["offLabel"]
        else:
            item["checkable"], item["checked"] = True, on
    return item


def _brush_options(submenu):
    current = current_tool()
    brush = _brush(current)
    name = brush["label"] if brush else "the brush"
    options = radial().get("brushOptions") or definitions.get("radialMenu/brushOptions")
    positions = options["positions"]
    k = 0
    for row in options["tools"].get(current, []):
        if k >= len(positions):
            break
        position = positions[k]
        if "action" in row:
            item = _action_item(row["action"], row, position)
        else:
            setting, value = row["setting"], row.get("value", "")
            now = option_value(setting)
            if now is None:
                continue
            if value:
                choice = definitions.choice(setting, value) or {}
                item = _item("option", setting, row.get("label", choice.get("label", value)), position, value=value,
                             tip=choice.get("tip", ""), checkable=True, checked=now == value)
            else:
                item = _item("option", setting, row.get("label", setting_label(setting)), position, checkable=True,
                             checked=bool(now))
        if item is None:
            continue
        k += 1
        submenu["items"].append(item)
    if not submenu["items"]:
        submenu["enabled"] = False
        submenu["tip"] = "%s has no options here (pick Comb, Smooth or Tube)" % name
    else:
        submenu["tip"] = "%s's options" % name


def _guide_groups(submenu):
    """Visibility > Groups: the current groom's guide groups (parents before children), each picked
    to hide or show it, drawn in its color; past eight, the eighth place a More ring."""
    groom = _current()
    if not groom:
        submenu["tip"] = "select a groom first"
        return
    from groomlab import guides
    try:
        groups = guides.list_guide_groups(groom)
        hidden = set(guides.hidden_guide_groups(groom))
        own = guides.guide_group_colors(groom)
    except (RuntimeError, ValueError):
        groups = []
    if not groups:
        submenu["tip"] = "%s has no guide groups yet" % context()
        return
    rows = []
    for group in groups:
        name = group["name"]
        shown = name not in hidden
        color = own.get(name) or group.get("color")
        rows.append(_item("option", "guideGroup", name, "", value=name, checkable=True, checked=shown,
                          tip=("Work with %s: the groups not picked hide (picked again: it hides)" if shown else "Show %s too") % name,
                          color=QtGui.QColor(color) if color else None))

    def fill(into, start):
        left = len(rows) - start
        here = 7 if left > 8 else left
        for k in range(here):
            row = dict(rows[start + k])
            row["position"] = k
            into["items"].append(row)
        if left > 8:
            more = _item("submenu", "guideGroups.more", "More", "NW", tip="The other %d groups" % (left - 7),
                         keep_order=True)
            fill(more, start + 7)
            into["items"].append(more)

    fill(submenu, 0)


def _refresh_groups_panel():
    """The Guides panel's eyes as the groom's hidden groups now are."""
    window = _palette()
    tab = getattr(window, "guides_tab", None) if window is not None else None
    if tab is not None:
        QtCore.QTimer.singleShot(0, tab.refresh)


def pick_group(name):
    """Visibility > Groups: the groups worked with (the core's pick_working_group): picked while every
    group shows, a group shows alone and the others hide; a hidden one joins those shown; a shown one
    hides; the last one shown shows them all again. The Guides panel's eyes follow."""
    import groomlab_core
    from groomlab import guides
    groom = _groom()
    names = [g["name"] for g in guides.list_guide_groups(groom)]
    hidden = groomlab_core.pick_working_group(guides.hidden_guide_groups(groom), names, name)
    cmds.setAttr(groom + ".hiddenGuideGroups", " ".join(hidden), type="string")
    _refresh_groups_panel()
    shown = [n for n in names if n not in hidden]
    messages.say("every guide group shown" if len(shown) == len(names) else "guide groups shown: " + ", ".join(shown),
                 warning=False)


def show_group(name, visible):
    """A guide group of the current groom shown or hidden (the Guides panel's eye)."""
    from groomlab import guides
    guides.show_guide_group(_groom(), name, visible)
    _refresh_groups_panel()
    messages.say("%s %s" % (name, "shown" if visible else "hidden"), warning=False)


def _ring(entries, slots=8):
    out = []
    for entry in entries:
        position = entry.get("position", "")
        if "tool" in entry:
            brush = _brush(entry["tool"])
            if brush is None:
                continue
            item = _item("tool", entry["tool"], entry.get("label", brush["label"]), position, tip=brush.get("hint", ""),
                         icon=brush.get("icon", entry["tool"]), color=_category_color(brush.get("category")))
        elif "action" in entry:
            item = _action_item(entry["action"], entry, position)
        else:
            item = _item("submenu", entry.get("generator", entry.get("label", "")), entry.get("label", ""), position,
                         tip=entry.get("tip", ""), icon=entry.get("icon", ""), span=entry.get("span"))
            if entry.get("generator") == "brushOptions":
                _brush_options(item)
            elif entry.get("generator") == "guideGroups":
                item["keep_order"] = True
                _guide_groups(item)
            else:
                item["items"] = _ring(entry.get("items", []))
            if not item["items"]:
                item["enabled"] = False
        if item is not None:
            item["position"] = _slot(position, slots)
            out.append(item)
    return out


def items():
    """The root ring as it would show now: dicts with kind ("tool", "action", "option", "submenu"),
    id, value, label, tip, icon, color, position (its slot: 0 the top, clockwise; a ring of 8, 0 N ...
    7 NW), checkable, checked, enabled and items (a submenu's ring, of 8). The root ring has
    root_slots() slots."""
    return _ring(radial()["items"], root_slots())


def run(item):
    """What picking an item does: a tool started, an action run, an option set."""
    try:
        if item["kind"] == "tool":
            if item["id"] == "select":
                _select(False)
            else:
                tool(item["id"])
        elif item["kind"] == "action":
            ACTIONS[item["id"]][0]()
        elif item["kind"] == "option" and item["id"] == "guideGroup":
            pick_group(item["value"])
        elif item["kind"] == "option":
            set_option(item["id"], item["value"])
    except (RuntimeError, ValueError) as e:
        messages.say(messages.plain(e))


# ---------------------------------------------------------------------------
# The widget


class RadialMenu(QtWidgets.QWidget):
    """A frameless see-through window over the screen the cursor is on, the rings painted on it."""

    def __init__(self, parent=None):
        flags = QtCore.Qt.FramelessWindowHint | QtCore.Qt.Tool | QtCore.Qt.NoDropShadowWindowHint
        super(RadialMenu, self).__init__(parent, flags)
        self.setObjectName("groomLabRadialMenu")
        self.setAttribute(QtCore.Qt.WA_TranslucentBackground)
        self.setMouseTracking(True)
        self.setFocusPolicy(QtCore.Qt.StrongFocus)
        self.root = []
        self.context = ""
        self.levels = []  # [{"path": [...], "center": QPointF, "rects": [QRectF], "opened": -1}]
        self.cursor = QtCore.QPointF()
        self.press_at = QtCore.QPointF()
        self.hovered = -1
        self.key_held = False
        self.moved = False
        self.scale = scale()
        self.key = Qt_key(shortcut())
        self.style = style()
        self.root_slots = 8
        self.left_hole = False  # (the pie: the cursor has been out of the hole)

    # -- the pie look -----------------------------------------------------------------

    def pie(self):
        return self.style.get("shape") == "pie"

    def pie_radii(self):
        """(outer radius, hole radius, an outer ring's width, the gap between rings) at the menu's size."""
        st, s = self.style, self.scale
        outer = float(st["diameter"]) / 2.0 * s
        hole = float(st["hole"]) * outer
        return outer, hole, (outer - hole) * float(st["ringWidth"]), PIE_RING_GAP * s

    def band(self, k):
        """Ring k's (inner, outer) radii: 0 the root, around the hole; the others outside it."""
        outer, hole, width, gap = self.pie_radii()
        if k == 0:
            return hole, outer
        a = outer + gap + (k - 1) * (width + gap)
        return a, a + width

    def band_at(self, r):
        outer, _hole, width, gap = self.pie_radii()
        return 0 if r < outer + gap / 2.0 else 1 + int((r - outer - gap / 2.0) // (width + gap))

    def pie_chain(self):
        """Each open ring's wedges (ring_layout): a submenu's centered on the wedge it opens from."""
        gap = float(self.style["gap"])
        out = []
        for k, level in enumerate(self.levels):
            center, span, keep = 0.0, 1.0, False
            if k > 0:
                prev = self.levels[k - 1]
                owner = self.items_of(prev)[prev["opened"]]
                cell = next((c for c in out[k - 1] if c["index"] == prev["opened"]), None)
                center = cell["mid"] if cell else 0.0
                span = max(0.1, min(1.0, float(owner.get("span") or self.style["subSpan"] or 100.0) / 100.0))
                keep = bool(owner.get("keep_order"))
            out.append(ring_layout(self.items_of(level), span, center, gap, keep, self.slots_of(level)))
        return out

    def pie_item_at(self, at, chain=None):
        """The open ring's item under `at`; -1 in the hole or over a ring inside it."""
        c = self.levels[0]["center"]
        r = math.hypot(at.x() - c.x(), at.y() - c.y())
        if r < self.pie_radii()[1] or self.band_at(r) < len(self.levels) - 1:
            return -1
        chain = chain or self.pie_chain()
        cell = cell_at(chain[-1], _angle(c, at), float(self.style["gap"]))
        return cell["index"] if cell else -1

    def pie_hover(self, at):
        """The pie: the hole goes back to the root ring; onto a ring inside the open one, its wedge
        there keeps its ring open (another wedge: back to that ring); a submenu's ring opens as
        soon as its wedge is under the cursor."""
        self.cursor = at
        c = self.levels[0]["center"]
        r = math.hypot(at.x() - c.x(), at.y() - c.y())
        if r < self.pie_radii()[1]:
            if self.left_hole and len(self.levels) > 1:
                del self.levels[1:]
                self.levels[0]["opened"] = -1
            self.hovered = -1
            self.update()
            return
        self.left_hole = True
        chain = self.pie_chain()
        k = min(self.band_at(r), len(self.levels) - 1)
        if k < len(self.levels) - 1:
            cell = cell_at(chain[k], _angle(c, at), float(self.style["gap"]))
            if not (cell and cell["index"] >= 0 and cell["index"] == self.levels[k]["opened"]):
                del self.levels[k + 1:]
                self.levels[k]["opened"] = -1
                chain = chain[:k + 1]
        self.hovered = self.pie_item_at(at, chain)
        if self.hovered >= 0:
            item = self.ring()[self.hovered]
            if item["kind"] == "submenu" and item["enabled"] and item["items"]:
                self.open(self.hovered)
        self.update()

    def pie_click(self, at):
        c = self.levels[0]["center"]
        r = math.hypot(at.x() - c.x(), at.y() - c.y())
        if r < self.pie_radii()[1]:
            self.back()
            return
        if r > self.band(len(self.levels) - 1)[1] + PIE_FAR * self.scale:
            self.dismiss()
            return
        self.pie_hover(at)
        if self.hovered >= 0:
            item = self.ring()[self.hovered]
            if item["kind"] != "submenu" and item["enabled"]:
                self.pick(self.hovered)

    # -- the rings --------------------------------------------------------------------

    def dead(self):
        """The dead zone at the menu's size."""
        return DEAD_ZONE * self.scale

    def set_scale(self, value):
        self.scale = min(max(float(value), MIN_SCALE), MAX_SCALE)
        for level in self.levels:
            self.layout_level(level)
        self.update()

    def slots_of(self, level):
        """A ring's slot count: the root's root_slots(), a submenu's 8."""
        return self.root_slots if not level["path"] else 8

    def items_of(self, level):
        ring = self.root
        for i in level["path"]:
            ring = ring[i]["items"]
        return ring

    def ring(self):
        return self.items_of(self.levels[-1]) if self.levels else []

    def center(self):
        return self.levels[-1]["center"] if self.levels else QtCore.QPointF()

    def _font(self):
        font = theme.font(12)
        font.setWeight(QtGui.QFont.Medium)
        return font

    def pill_width(self, item):
        w = QtGui.QFontMetricsF(self._font()).horizontalAdvance(item["label"]) + 2.0 * PAD
        if item["icon"]:
            w += ICON + GAP
        if item["checkable"]:
            w += CHECK * 2.0 + GAP
        if item["kind"] == "submenu":
            w += 10.0
        return math.ceil(w)

    def layout_level(self, level):
        if self.pie():
            # every ring shares the root's center: kept on the screen with one ring outside it
            level["rects"] = []
            if level is not self.levels[0]:
                level["center"] = self.levels[0]["center"]
                return
            outer, _hole, width, gap = self.pie_radii()
            reach = outer + gap + width
            area = QtCore.QRectF(self.rect()).adjusted(MARGIN, MARGIN, -MARGIN, -MARGIN)
            if area.width() < 2.0 * reach or area.height() < 2.0 * reach:
                reach = outer
            if area.width() > 2.0 * reach and area.height() > 2.0 * reach:
                c = level["center"]
                level["center"] = QtCore.QPointF(min(max(c.x(), area.left() + reach), area.right() - reach),
                                                 min(max(c.y(), area.top() + reach), area.bottom() - reach))
            return
        ring = self.items_of(level)
        n = self.slots_of(level)
        rects = []
        bounds = QtCore.QRectF(-self.dead(), -self.dead(), 2 * self.dead(), 2 * self.dead())
        for item in ring:
            if item["position"] < 0:
                rects.append(QtCore.QRectF())
                continue
            dx, dy = _direction(item["position"], n)
            ax, ay = dx * REACH_X, dy * REACH_Y
            w = self.pill_width(item)
            left = ax - w / 2.0
            if dx > 0.3:
                left = ax - 18.0
            elif dx < -0.3:
                left = ax - w + 18.0
            s = self.scale
            r = QtCore.QRectF(left * s, (ay - PILL_H / 2.0) * s, w * s, PILL_H * s)
            rects.append(r)
            bounds = bounds.united(r)
        area = QtCore.QRectF(self.rect()).adjusted(MARGIN, MARGIN, -MARGIN, -MARGIN)
        c = level["center"]
        if area.width() > bounds.width() and area.height() > bounds.height():
            c = QtCore.QPointF(min(max(c.x(), area.left() - bounds.left()), area.right() - bounds.right()),
                               min(max(c.y(), area.top() - bounds.top()), area.bottom() - bounds.bottom()))
            level["center"] = c
        level["rects"] = [r.translated(c) if r.isValid() else r for r in rects]

    def item_rect(self, index):
        rects = self.levels[-1]["rects"] if self.levels else []
        return rects[index] if 0 <= index < len(rects) else QtCore.QRectF()

    def item_at(self, at):
        if not self.levels:
            return -1
        if self.pie():
            return self.pie_item_at(at)
        level = self.levels[-1]
        for i, r in enumerate(level["rects"]):
            if r.isValid() and r.contains(at):
                return i
        d = at - level["center"]
        length = math.hypot(d.x(), d.y())
        if length < self.dead():
            return -1
        n = self.slots_of(level)
        best, best_dot = -1, math.cos(math.pi / n) - 1e-6
        for i, item in enumerate(self.items_of(level)):
            if item["position"] < 0:
                continue
            dx, dy = _direction(item["position"], n)
            dot = (d.x() * dx + d.y() * dy) / length
            if dot > best_dot:
                best, best_dot = i, dot
        return best

    def index_of(self, key):
        for i, item in enumerate(self.ring()):
            if item["id"] == key or (item["kind"] == "submenu" and item["label"] == key):
                return i
        return -1

    # -- showing ----------------------------------------------------------------------

    def popup(self, global_pos, key_held=True):
        """Shown around `global_pos` (screen coordinates) over the screen it is on, the items as
        they are now; `key_held`: the hotkey is down (letting it go picks)."""
        reread()  # (the profile in use: the editor, or another host, may have changed it)
        self.root = items()
        self.context = context()  # the groom it works on, over the middle
        self.scale = scale()
        self.key = Qt_key(shortcut())
        self.style = style()
        self.root_slots = root_slots()
        self.left_hole = False
        app = QtWidgets.QApplication.instance()
        screen = app.screenAt(global_pos) if hasattr(app, "screenAt") else None
        geometry = screen.geometry() if screen else app.desktop().screenGeometry(global_pos)
        self.setGeometry(geometry)
        at = QtCore.QPointF(self.mapFromGlobal(global_pos))
        self.cursor = self.press_at = at
        self.key_held = key_held
        self.moved = False
        self.hovered = -1
        self.levels = [{"path": [], "center": at, "rects": [], "opened": -1}]
        self.layout_level(self.levels[0])
        self.show()
        self.raise_()
        self.activateWindow()
        self.setFocus(QtCore.Qt.PopupFocusReason)
        self.grabKeyboard()
        self.hover(at)

    def dismiss(self):
        if not self.isVisible():
            return
        self.key_held = False
        self.hovered = -1
        self.releaseKeyboard()
        self.hide()

    def open(self, index, at=None):
        ring = self.ring()
        if not 0 <= index < len(ring):
            return
        item = ring[index]
        if item["kind"] != "submenu" or not item["enabled"] or not item["items"]:
            return
        level = self.levels[-1]
        level["opened"] = index
        if self.pie():
            at = self.levels[0]["center"]
        nxt = {"path": level["path"] + [index], "center": at if at is not None else self.item_rect(index).center(),
               "rects": [], "opened": -1}
        self.levels.append(nxt)
        self.layout_level(nxt)
        self.hovered = -1
        self.update()

    def back(self):
        if len(self.levels) <= 1:
            self.dismiss()
            return
        self.levels.pop()
        self.levels[-1]["opened"] = -1
        self.hovered = -1
        self.update()

    def hover(self, at):
        if self.pie():
            self.pie_hover(at)
            return
        self.cursor = at
        if len(self.levels) > 1:
            c = self.levels[-2]["center"]
            if math.hypot(at.x() - c.x(), at.y() - c.y()) < self.dead():
                self.back()
                self.cursor = at
        self.hovered = self.item_at(at)
        if self.hovered >= 0:
            item = self.ring()[self.hovered]
            r = self.item_rect(self.hovered)
            c = self.center()
            far = math.hypot(at.x() - c.x(), at.y() - c.y()) >= OPEN_SHARE * math.hypot(r.center().x() - c.x(),
                                                                                         r.center().y() - c.y())
            reached = r.contains(at) or (self.key_held and far)
            if item["kind"] == "submenu" and item["enabled"] and item["items"] and reached:
                self.open(self.hovered, at)
                self.hovered = self.item_at(at)
        self.update()

    def pick(self, index):
        item = self.ring()[index]
        self.dismiss()
        # (after the menu is gone: a tool's own window or message shows over Maya)
        QtCore.QTimer.singleShot(0, lambda: run(item))

    def key_released(self):
        """The hotkey let go: what the cursor moved onto is picked (a submenu stays open), else the
        menu stays for clicks."""
        if not self.key_held:
            return
        self.key_held = False
        if not self.moved or self.hovered < 0:
            return
        item = self.ring()[self.hovered]
        if item["kind"] != "submenu" and item["enabled"]:
            self.pick(self.hovered)

    # -- events -----------------------------------------------------------------------

    def mouseMoveEvent(self, event):
        at = QtCore.QPointF(event.position() if hasattr(event, "position") else event.pos())
        if math.hypot(at.x() - self.press_at.x(), at.y() - self.press_at.y()) >= self.dead():
            self.moved = True
        self.hover(at)

    def mousePressEvent(self, event):
        at = QtCore.QPointF(event.position() if hasattr(event, "position") else event.pos())
        if event.button() == QtCore.Qt.RightButton:
            self.back()
            return
        if event.button() != QtCore.Qt.LeftButton:
            self.dismiss()
            return
        if self.pie():
            self.pie_click(at)
            return
        index = self.item_at(at)
        if index >= 0:
            item = self.ring()[index]
            if item["kind"] == "submenu":
                self.open(index, at)
            elif item["enabled"]:
                self.pick(index)
            return
        c = self.center()
        if math.hypot(at.x() - c.x(), at.y() - c.y()) < self.dead() * 2.0:
            self.back()
        else:
            self.dismiss()

    def keyPressEvent(self, event):
        if event.key() in (QtCore.Qt.Key_Escape, QtCore.Qt.Key_Backspace):
            self.back()
            return
        if event.key() == self.key and not event.isAutoRepeat() and not self.key_held:
            self.dismiss()  # the shortcut again: closed
            return
        event.accept()

    def wheelEvent(self, event):
        """Up: bigger, down: smaller, a tenth a notch (kept for next time)."""
        notches = int(event.angleDelta().y() / 120)
        if notches:
            self.set_scale(round((self.scale + 0.1 * notches) * 10.0) / 10.0)
            set_scale(self.scale)
        event.accept()

    def keyReleaseEvent(self, event):
        if event.key() == self.key and not event.isAutoRepeat():
            self.key_released()
        event.accept()

    # -- painting ---------------------------------------------------------------------

    def paint_pie(self):
        """The pie: each open ring's wedges (icon above the label), the hole saying what it works on."""
        st, s = self.style, self.scale
        c = self.levels[0]["center"]
        _outer, hole, _width, gap = self.pie_radii()
        background, hover_fill, ink = (QtGui.QColor(st["background"]), QtGui.QColor(st["hover"]),
                                       QtGui.QColor(st["text"]))
        icon_above = bool(st["iconAbove"])
        p = QtGui.QPainter(self)
        p.setRenderHint(QtGui.QPainter.Antialiasing)
        p.fillRect(self.rect(), QtGui.QColor(0, 0, 0, 1))  # (see paintEvent)
        font = self._font()
        p.setFont(font)
        fm = QtGui.QFontMetricsF(font)

        def readable(fill):
            lum = 0.2126 * fill.redF() + 0.7152 * fill.greenF() + 0.0722 * fill.blueF()
            return QtGui.QColor("#101010") if lum > 0.55 else QtGui.QColor("#FFFFFF")

        last = len(self.levels) - 1
        for k, (level, layout) in enumerate(zip(self.levels, self.pie_chain())):
            r0, r1 = self.band(k)
            ring = self.items_of(level)
            for cell in layout:
                i = cell["index"]
                item = ring[i] if i >= 0 else None
                if item is None and not st["emptyWedges"]:
                    continue
                path = _wedge(c, r0, r1, cell["a0"], cell["a1"])
                p.setPen(QtCore.Qt.NoPen)
                if item is None:
                    empty = QtGui.QColor(background)
                    empty.setAlphaF(0.35)
                    p.fillPath(path, empty)
                    continue
                lit = item["enabled"] and (i == level["opened"] or (k == last and i == self.hovered))
                fill = background
                if lit:
                    fill = item["color"] if st["brushColors"] and item["color"] is not None else hover_fill
                p.setOpacity(1.0 if item["enabled"] else 0.5)
                p.fillPath(path, fill)
                text = readable(fill) if lit else QtGui.QColor(ink)
                if item["kind"] == "submenu":  # a small arrow at the outer edge
                    rr = r1 - 4.0 * s
                    d = math.degrees(3.5 * s / max(1.0, rr - 6.0 * s))
                    arrow = QtGui.QColor(text)
                    arrow.setAlphaF(0.75)
                    p.setBrush(arrow)
                    p.drawPolygon(QtGui.QPolygonF([_polar(c, rr, cell["mid"]), _polar(c, rr - 6.0 * s, cell["mid"] - d),
                                                   _polar(c, rr - 6.0 * s, cell["mid"] + d)]))
                # the icon and label, at the middle of the wedge (drawn at size 1, scaled)
                rm = (r0 + r1) / 2.0
                chord = 2.0 * rm * math.sin(min(math.pi / 2.0, math.radians(cell["a1"] - cell["a0"]) / 2.0))
                room = max(34.0, min(chord, (r1 - r0) * 1.7)) / s
                check = CHECK * 2.0 + 3.0 if item["checkable"] else 0.0
                icon = widgets.icon(item["icon"]) if item["icon"] else None
                if icon is not None and icon.isNull():
                    icon = None
                size = 20.0 if icon_above else 16.0
                label = fm.elidedText(item["label"], QtCore.Qt.ElideRight,
                                      max(8.0, room - check - (0.0 if icon_above or icon is None else size + 4.0)))
                line_w = check + fm.horizontalAdvance(label)
                p.save()
                p.translate(_polar(c, rm, cell["mid"]))
                p.scale(s, s)
                if icon is not None and icon_above:
                    top = -(size + 2.0 + fm.height()) / 2.0
                    icon.paint(p, QtCore.QRect(int(round(-size / 2.0)), int(round(top)), int(size), int(size)))
                    y = top + size + 2.0
                    x = -line_w / 2.0
                else:
                    y = -fm.height() / 2.0
                    x = -(line_w + (size + 4.0 if icon is not None else 0.0)) / 2.0
                    if icon is not None:
                        icon.paint(p, QtCore.QRect(int(round(x)), int(round(-size / 2.0)), int(size), int(size)))
                        x += size + 4.0
                if item["checkable"]:
                    mark = QtGui.QColor(text)
                    p.setPen(QtGui.QPen(mark, 1.3))
                    p.setBrush(QtGui.QBrush(mark) if item["checked"] else QtGui.QBrush(QtCore.Qt.NoBrush))
                    p.drawEllipse(QtCore.QPointF(x + CHECK - 1.0, y + fm.height() / 2.0), CHECK - 3.0, CHECK - 3.0)
                    x += check
                p.setPen(text)
                p.drawText(QtCore.QRectF(x, y, line_w - check + 2.0, fm.height()),
                           QtCore.Qt.AlignVCenter | QtCore.Qt.AlignLeft, label)
                p.restore()
                p.setOpacity(1.0)

        # the hole: the groom it works on (a submenu open: the way back)
        p.setPen(QtGui.QPen(QtGui.QColor(255, 255, 255, 40), 1.0))
        p.setBrush(QtGui.QColor(0, 0, 0, 120))
        r = max(4.0, hole - gap)
        p.drawEllipse(c, r, r)
        say = self.context if len(self.levels) == 1 else "‹ back"
        if say:
            small = theme.font(11 * s)
            small.setItalic(len(self.levels) == 1)
            p.setFont(small)
            p.setPen(QtGui.QColor(255, 255, 255, 200))
            text = QtGui.QFontMetricsF(small).elidedText(say, QtCore.Qt.ElideRight, max(8.0, 2.0 * r - 8.0))
            p.drawText(QtCore.QRectF(c.x() - r, c.y() - r, 2.0 * r, 2.0 * r), QtCore.Qt.AlignCenter, text)
        p.end()

    def paintEvent(self, _event):
        if not self.levels:
            return
        if self.pie():
            self.paint_pie()
            return
        t = theme.current()
        p = QtGui.QPainter(self)
        p.setRenderHint(QtGui.QPainter.Antialiasing)
        # (an all but clear fill: a see-through window gets no mouse where it is fully clear)
        p.fillRect(self.rect(), QtGui.QColor(0, 0, 0, 1))
        p.setFont(self._font())
        panel = t.qcolor(t.token("card"))
        edge = t.qcolor(t.token("cardRule"))
        accent = t.qcolor(t.color("ui.accent"))
        text_color = t.qcolor(t.color("ui.text"))
        guide = QtGui.QColor(text_color)
        guide.setAlphaF(0.55)

        def readable(fill):
            lum = 0.2126 * fill.redF() + 0.7152 * fill.greenF() + 0.0722 * fill.blueF()
            return QtGui.QColor("#101010") if lum > 0.55 else QtGui.QColor("#FFFFFF")

        s = self.scale

        def draw_pill(item, box, lit, hub):
            # (drawn at the designed size, scaled into its box)
            p.save()
            p.translate(box.topLeft())
            p.scale(s, s)
            r = QtCore.QRectF(0.0, 0.0, box.width() / s, box.height() / s)
            fill = accent if hub or item["color"] is None else item["color"]
            ink = readable(fill) if lit or hub else QtGui.QColor(text_color)
            if not item["enabled"]:
                ink.setAlphaF(0.4)
            p.setPen(QtCore.Qt.NoPen)
            p.setBrush(QtGui.QColor(0, 0, 0, 90))
            p.drawRoundedRect(r.translated(0.0, 2.0), 7.0, 7.0)
            p.setBrush(fill if lit or hub else panel)
            p.setPen(QtGui.QPen(fill if lit or hub else edge, 1.0))
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 7.0, 7.0)
            x = r.left() + PAD
            if item["checkable"]:
                mark = ink if lit or hub else accent
                p.setPen(QtGui.QPen(mark, 1.4))
                p.setBrush(QtGui.QBrush(mark) if item["checked"] else QtGui.QBrush(QtCore.Qt.NoBrush))
                p.drawEllipse(QtCore.QPointF(x + CHECK, r.center().y()), CHECK - 2.0, CHECK - 2.0)
                x += CHECK * 2.0 + GAP
            if item["icon"]:
                icon = widgets.icon(item["icon"])
                if not icon.isNull():
                    icon.paint(p, QtCore.QRect(int(x), int(r.center().y() - ICON / 2.0), int(ICON), int(ICON)))
                x += ICON + GAP
            chevron = item["kind"] == "submenu" and not hub
            right = r.right() - PAD + 2.0 - (10.0 if chevron else 0.0)
            p.setPen(ink)
            p.drawText(QtCore.QRectF(x, r.top(), right - x, r.height()), QtCore.Qt.AlignVCenter | QtCore.Qt.AlignLeft,
                       item["label"])
            if chevron:
                cx, cy = r.right() - PAD + 1.0, r.center().y()
                p.setPen(QtGui.QPen(ink, 1.4, QtCore.Qt.SolidLine, QtCore.Qt.RoundCap, QtCore.Qt.RoundJoin))
                p.setBrush(QtCore.Qt.NoBrush)
                p.drawPolyline(QtGui.QPolygonF([QtCore.QPointF(cx - 3.0, cy - 3.5), QtCore.QPointF(cx + 0.5, cy),
                                                QtCore.QPointF(cx - 3.0, cy + 3.5)]))
            p.restore()

        # The trail of the rings left behind.
        for a, b in zip(self.levels, self.levels[1:]):
            trail = QtGui.QColor(guide)
            trail.setAlphaF(0.3)
            p.setPen(QtGui.QPen(trail, 1.5 * s, QtCore.Qt.DashLine, QtCore.Qt.RoundCap))
            p.drawLine(a["center"], b["center"])
            p.setPen(QtGui.QPen(trail, 1.5 * s))
            p.setBrush(QtCore.Qt.NoBrush)
            p.drawEllipse(a["center"], 4.0 * s, 4.0 * s)
        level = self.levels[-1]
        c = level["center"]
        d = self.cursor - c
        length = math.hypot(d.x(), d.y())
        if length >= self.dead():
            line = QtGui.QColor(guide)
            line.setAlphaF(0.35)
            p.setPen(QtGui.QPen(line, 1.5 * s, QtCore.Qt.SolidLine, QtCore.Qt.RoundCap))
            p.drawLine(c + d * (6.0 * s / length), self.cursor)
        if len(self.levels) > 1:
            src = self.levels[-2]
            sub = self.items_of(src)[src["opened"]]
            w, h = (self.pill_width(sub) - 10.0) * s, PILL_H * s
            draw_pill(sub, QtCore.QRectF(c.x() - w / 2.0, c.y() - h / 2.0, w, h), False, True)
        else:
            p.setPen(QtGui.QPen(guide, 1.5 * s))
            p.setBrush(QtCore.Qt.NoBrush)
            p.drawEllipse(c, 5.0 * s, 5.0 * s)
            if self.context:  # what it works on, over the middle (the root ring keeps N free)
                p.save()
                p.translate(c)
                p.scale(s, s)
                font = QtGui.QFont(self._font())
                font.setItalic(True)
                p.setFont(font)
                p.setPen(guide)
                p.drawText(QtCore.QRectF(-160.0, -REACH_Y - PILL_H / 2.0, 320.0, PILL_H), QtCore.Qt.AlignCenter,
                           self.context)
                p.restore()
        for i, item in enumerate(self.items_of(level)):
            r = level["rects"][i]
            if r.isValid():
                draw_pill(item, r, i == self.hovered and item["enabled"], False)
        p.end()


# ---------------------------------------------------------------------------
# The person's settings: the size and the shortcut (optionVars, every Maya session)


def scale():
    """The menu's size: 1 as designed, up to MAX_SCALE."""
    if cmds.optionVar(exists=SCALE_VAR):
        return min(max(float(cmds.optionVar(query=SCALE_VAR)), MIN_SCALE), MAX_SCALE)
    return 1.0


def set_scale(value):
    value = min(max(float(value), MIN_SCALE), MAX_SCALE)
    cmds.optionVar(floatValue=(SCALE_VAR, value))
    if _menu is not None:
        try:
            _menu.set_scale(value)
        except RuntimeError:
            pass
    return value


def shortcut():
    """The shortcut as text ("Alt+S")."""
    return (cmds.optionVar(query=KEY_VAR) if cmds.optionVar(exists=KEY_VAR) else "") or DEFAULT_KEY


def Qt_key(text):
    """The key of a shortcut's text, its modifiers aside (S of Alt+S), as Qt names it."""
    seq = QtGui.QKeySequence(text)
    if seq.isEmpty():
        return QtCore.Qt.Key_S
    k = seq[0]
    if hasattr(k, "key"):  # (Qt 6: a QKeyCombination)
        return k.key()
    return int(k) & ~int(QtCore.Qt.KeyboardModifierMask)


def set_shortcut(text):
    """The shortcut changed: kept, and bound in the GroomLab hotkey set (made if missing), the old
    key given back what Maya's set binds to it. Returns the shortcut as kept."""
    from groomlab.ui import hotkeys
    seq = QtGui.QKeySequence(text or DEFAULT_KEY)
    text = seq.toString(QtGui.QKeySequence.PortableText) if not seq.isEmpty() else DEFAULT_KEY
    hotkeys.bind_radial(text, previous=shortcut())
    cmds.optionVar(stringValue=(KEY_VAR, text))
    return text


# ---- The Radial Editor ---------------------------------------------------------------------------
# engine/ui/radial_editor (the page) served by radial_profiles.EditorServer on 127.0.0.1, shown in the
# settings window (Qt WebEngine), or in the web browser when Maya's Qt has no web engine.
_server = None


def _app_icons():
    """The app's icons (hosts/app/icons, installed beside the page as ui/icons): every icon a menu
    item can name, the Maya module's icons being only the tools'."""
    for folder in (os.path.join(definitions.folder(), "icons"),
                   os.path.normpath(os.path.join(definitions.folder(), os.pardir, os.pardir, "hosts", "app", "icons"))):
        if os.path.isdir(folder):
            return folder
    return ""


def editor_catalog():
    """What the editor lists (server.js's catalog()): the tools, the settings' names, the actions,
    the choices, the settings the menu can switch (option_value's), the icons, the tools' colors."""
    import inspect
    import re
    import groomlab_core
    doc = definitions.document()
    t = theme.current()
    tools = [{"id": b["id"], "label": b["label"], "category": str(b["category"]).lower(), "icon": b["icon"]}
             for b in groomlab_core.brush_catalog()]
    settings = {s["id"]: {"label": s["label"], "tip": s.get("hint", "")} for s in groomlab_core.brush_settings()}
    wired = re.findall(r'setting == "(\w+)"', inspect.getsource(option_value))
    folder = _app_icons()
    names = set()
    if folder:
        names.update(n[:-4].replace("groomLab_", "", 1) for n in os.listdir(folder) if n.endswith(".svg"))
    names.update(n[:-4].replace("groomLab_", "", 1) for n in os.listdir(widgets.ICON_DIR) if n.endswith(".svg"))
    names.discard("app_icon")
    colors = {}
    for key in ("create", "shape", "trim", "paint"):
        try:
            colors[key] = t.hex(t.get("icons." + key))
        except Exception:
            pass
    return {"tools": tools, "settings": settings, "actions": doc["actions"], "choices": doc["choices"],
            "wired": wired, "icons": sorted(names), "colors": colors}


def _editor_icons(names):
    """name -> SVG text for the page: the Maya module's, in the theme's colors, else the app's."""
    out = {}
    folder = _app_icons()
    for name in names:
        svg = widgets.icon_svg(name)
        if svg is None and folder:
            for file in (name + ".svg", "groomLab_" + name + ".svg"):
                path = os.path.join(folder, file)
                if os.path.isfile(path):
                    with open(path, encoding="utf-8") as f:
                        svg = f.read()
                    break
        if svg is not None:
            out[name] = svg
    return out


class _Changed(QtCore.QObject):
    """The editor saved or picked a profile (on the server's thread): told on Maya's."""
    changed = QtCore.Signal()


_changed = None


def editor_server():
    """The Radial Editor's server (started the first time, kept for the session)."""
    global _server, _changed
    if _server is None:
        catalog = editor_catalog()
        icons = _editor_icons(catalog["icons"])
        _changed = _Changed()
        _changed.changed.connect(reread)
        _server = definitions.radial_profiles().EditorServer(
            catalog, icons.get, definitions.get("radialMenu"), changed=_changed.changed.emit, host="maya").start()
    return _server


class SettingsWindow(QtWidgets.QDialog):
    """GroomLab > Settings > Radial Menu Settings...: the shortcut, the size and the profile in use,
    and the Radial Editor, where a person makes their own radial menus (profiles)."""

    def __init__(self, parent=None):
        super(SettingsWindow, self).__init__(parent)
        self.setObjectName("groomLabRadialMenuSettings")
        self.setWindowTitle("Radial Menu Settings")
        self.setWindowFlags(self.windowFlags() | QtCore.Qt.WindowMaximizeButtonHint | QtCore.Qt.WindowMinimizeButtonHint)
        self.keys = QtWidgets.QKeySequenceEdit(QtGui.QKeySequence(shortcut()), self)
        if hasattr(self.keys, "setMaximumSequenceLength"):
            self.keys.setMaximumSequenceLength(1)
        self.keys.setToolTip("Click and press the keys that open the radial menu (Alt+S to start with). Hold them, "
                             "move onto an item and let go of the key to pick it. Bound in the GroomLab hotkey set")
        self.keys.setMaximumWidth(140)
        self.keys.editingFinished.connect(self._keys_done)
        self.note = QtWidgets.QLabel(self)
        self.note.setWordWrap(True)
        self.size = QtWidgets.QSpinBox(self)
        self.size.setRange(int(MIN_SCALE * 100), int(MAX_SCALE * 100))
        self.size.setSingleStep(10)
        self.size.setSuffix(" %")
        self.size.setValue(int(round(scale() * 100)))
        self.size.setToolTip("How big the radial menu draws: its pills, text and reach (the mouse wheel over the open "
                             "menu sizes it too)")
        self.size.valueChanged.connect(lambda percent: set_scale(percent / 100.0))
        self.profile = QtWidgets.QComboBox(self)
        self.profile.setObjectName("radialProfile")
        self.profile.setMinimumWidth(180)
        self.profile.setToolTip("The radial menu GroomLab shows: Default (GroomLab's), or one of your own made below")
        self.profile.activated.connect(self._profile_picked)
        defaults = QtWidgets.QPushButton("Restore Defaults", self)
        defaults.setToolTip("Alt+S and 100 %")
        defaults.clicked.connect(self._defaults)
        browser = QtWidgets.QPushButton("Open in Browser", self)
        browser.setToolTip("The Radial Editor in your web browser (the same profiles)")
        browser.clicked.connect(self._open_browser)

        top = QtWidgets.QHBoxLayout()
        for text, widget in (("Shortcut", self.keys), ("Size", self.size), ("Profile", self.profile)):
            top.addWidget(QtWidgets.QLabel(text, self))
            top.addWidget(widget)
            top.addSpacing(10)
        top.addStretch(1)
        top.addWidget(defaults)
        top.addWidget(browser)
        layout = QtWidgets.QVBoxLayout(self)
        layout.addLayout(top)
        layout.addWidget(self.note)
        self.view = self._editor()
        layout.addWidget(self.view, 1)
        self._say("")
        self._fill_profiles()
        if _changed is not None:
            _changed.changed.connect(self._fill_profiles)
        self.resize(1440, 900)

    def showEvent(self, event):
        self._fill_profiles()  # (the browser, or another host, may have picked another)
        super(SettingsWindow, self).showEvent(event)

    def _editor(self):
        """The page in a web view, or (no web engine) a note and the browser button's way."""
        server = editor_server()
        web = qt.QtWebEngine()
        if web is None:
            label = QtWidgets.QLabel("Maya's Qt has no web engine here: Open in Browser shows the Radial Editor.", self)
            label.setAlignment(QtCore.Qt.AlignCenter)
            return label
        widgets_mod, core = web
        view = widgets_mod.QWebEngineView(self)
        view.setObjectName("radialEditor")
        # Its own profile kept on disk: the page's unsaved drafts and its zoom stay between sessions.
        self._web_profile = core.QWebEngineProfile("GroomLabRadialEditor", view)
        page = (core.QWebEnginePage if hasattr(core, "QWebEnginePage") else widgets_mod.QWebEnginePage)(self._web_profile, view)
        view.setPage(page)
        self._web_profile.downloadRequested.connect(self._download)
        view.setUrl(QtCore.QUrl(server.url))
        view.setMinimumSize(900, 560)
        return view

    def _download(self, item):
        """Export profile...: where to write it."""
        name = item.downloadFileName() if hasattr(item, "downloadFileName") else os.path.basename(item.path())
        path, _ = QtWidgets.QFileDialog.getSaveFileName(self, "Export Radial Menu Profile", os.path.join(
            os.path.expanduser("~"), name), "Radial menu profile (*.radialmenu.json *.json)")
        if not path:
            item.cancel()
            return
        if hasattr(item, "setDownloadDirectory"):
            item.setDownloadDirectory(os.path.dirname(path))
            item.setDownloadFileName(os.path.basename(path))
        else:
            item.setPath(path)
        item.accept()
        self._say("Exported to %s" % path)

    def _open_browser(self):
        QtGui.QDesktopServices.openUrl(QtCore.QUrl(editor_server().url))

    def _fill_profiles(self):
        rp = definitions.radial_profiles()
        active = rp.active()
        self.profile.blockSignals(True)
        self.profile.clear()
        for p in rp.profiles():
            self.profile.addItem(p["name"] + (" (GroomLab's)" if p["builtin"] else ""), p["name"])
        self.profile.setCurrentIndex(max(0, self.profile.findData(active)))
        self.profile.blockSignals(False)

    def _profile_picked(self, index):
        name = self.profile.itemData(index)
        try:
            definitions.radial_profiles().set_active(name)
        except (KeyError, OSError) as e:
            self._say(messages.plain(e))
        reread()
        self._fill_profiles()
        self._say("The radial menu shows %s" % name)

    def _say(self, text):
        self.note.setText(text)
        self.note.setVisible(bool(text))

    def _keys_done(self):
        seq = self.keys.keySequence()
        try:
            text = set_shortcut(seq.toString(QtGui.QKeySequence.PortableText) if not seq.isEmpty() else DEFAULT_KEY)
        except (RuntimeError, ValueError) as e:
            self._say(messages.plain(e))
            return
        self.keys.setKeySequence(QtGui.QKeySequence(text))
        self._say("%s opens the radial menu (the GroomLab hotkey set is on)" % text)

    def _defaults(self):
        self.keys.setKeySequence(QtGui.QKeySequence(DEFAULT_KEY))
        self._keys_done()
        self.size.setValue(100)


_settings = None


def show_settings():
    """GroomLab > Settings > Radial Menu Settings...: one window, raised when open."""
    global _settings
    try:
        if _settings is not None:  # (kept when closed: the editor stays loaded)
            _settings.show()
            _settings.raise_()
            _settings.activateWindow()
            return _settings
    except RuntimeError:
        pass
    _settings = SettingsWindow(widgets._maya_main_window())
    _settings.show()
    return _settings


def menu():
    """The radial menu's widget (made the first time)."""
    global _menu
    try:
        if _menu is not None:
            _menu.isVisible()  # (raises when Maya deleted it)
            return _menu
    except RuntimeError:
        pass
    _menu = RadialMenu(widgets._maya_main_window())
    return _menu


def show():
    """Alt+S: the menu around the cursor (shown: closed)."""
    m = menu()
    if m.isVisible():
        if not m.key_held:  # (a key repeat while S is held leaves it)
            m.dismiss()
        return
    m.popup(QtGui.QCursor.pos(), True)


def key_released():
    """The hotkey's release (when Maya sees it rather than the menu)."""
    if _menu is not None and _menu.isVisible():
        _menu.key_released()
