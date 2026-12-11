# SPDX-License-Identifier: GPL-3.0-or-later
"""The Feather Designer (GroomLab > Utilities > Feather Designer..., or Feather Designer... on a
Feather Designs node's actions; issue 178): a feather drawn flat, its barbs growing live inside the
drawing. Drawn over the 3D view in the app's look (uikit.py), as the GroomLab window is (window.py),
on the current groom; the app's (hosts/app/src/feather_designer_window.h) and Maya's
(feather_designer_window.py) in Blender.

Left, the canvas: the shaft up the middle (root at the bottom), the picked design's barbs as it
grows them on one shaft, and its drawn shape over them. The core says what a press hits and makes
every edit (feather_designer.h, through the helper's feather_canvas), so the canvas edits as every
host's: Outline (drag a handle; click the outline to add one; on a design with no drawn shape a
click starts one), Flow (draw a stroke out from the shaft), Notch (click the outline; drag it
along, the wheel over it widens it), Down (click or drag the line). A right-click, or Delete over
it, removes what is under the pointer; Esc puts a drag back. Mirror, Trace, Clear. A drag shows its
barbs as it goes and is one undo step when released.

Right: the Feather Designs node, its designs (+ from a feather preset, Remove), the picked
design's name and share.

Input as the GroomLab window's: a gizmo over the window (hover, the press), operators that run only
for a press, its drag or typing, and the wheel."""

import json
import time

import bpy
import gpu
from gpu_extras.batch import batch_for_shader

from . import uikit
from .helper_client import HelperError

TITLE = "Feather Designer"
state = uikit.WindowState()
_draw_handle = [None]
_keymaps = []
_cache = {}
CACHE_SECONDS = 0.1

ALONG_BELOW, ALONG_ABOVE = 0.06, 1.12  # canvas room under the root and over the tip (shaft lengths)
REACH_PX = 8.0
CANVAS_W, CANVAS_H, SIDE_W = 400.0, 520.0, 250.0  # unscaled pixels
PREVIEW_EVERY = 0.05  # seconds between the barbs grown again while a drag runs
TOOLS = (("Outline", "Drag a handle to shape the vane; click the outline to add a handle, right-click one to remove "
                     "it. On an empty canvas, a click starts a feather to shape."),
         ("Flow", "Draw a stroke out from the shaft: the barbs near it bend along it. Right-click a flow line to "
                  "remove it."),
         ("Notch", "Click the outline for a notch, a V gap between the barbs; drag it along, the wheel over it widens "
                   "it, right-click removes it."),
         ("Down", "Click or drag where the down ends: the soft fluff from the root up to the line. Right-click it for "
                  "none."))
HINTS = dict(TOOLS)
EMPTY_PREVIEW = {"lines": [], "kinds": [], "colors": [], "error": ""}
GRAY = (0.117, 0.122, 0.138, 1.0)  # the canvas under colored barbs (the app's 96, 98, 104), linear


def _canvas(op, **args):
    from . import pipeline
    return pipeline.feather_canvas(op, **args)


def _scalp(context=None):
    from .ops import active_groom
    try:
        return active_groom(context or bpy.context)
    except (AttributeError, ReferenceError):
        return None


def _push_undo(label):
    from . import tools
    tools.push_undo_step("Feather Designer: " + label)


# ---- What the window shows (filled from the groom, kept between frames) -------------------------

class Model(object):
    def __init__(self):
        self.key = None          # (the groom, its graph) the designs were read for
        self.scalp = ""
        self.nodes, self.node = [], None
        self.designs, self.selected = [], -1
        self.shaft_length = 1.0  # the node's shafts' (the preview grows on one this long)
        self.tool = "Outline"
        self.preset = "contour"
        self.status = ""
        self.shape = ""
        self.curves = {}         # side -> the outline's curve [(along, out)]
        self.flow_curves = []    # each flow line's smooth curve [(along, out)], as the shape's "flow"
        self.hover = None        # the canvas part under the pointer (the core's hit), lit a size up
        self.notch_points = []   # each notch's place on its outline (along, x)
        self.preview = EMPTY_PREVIEW
        self.batch = None        # the preview's lines, one batch (canvas space)
        self.half_width = 0.5
        self.drag = None         # the hit a canvas drag moves
        self.before = None       # the shape before the press (Esc puts it back)
        self.stroke = None       # a flow stroke being drawn: [(along, x)]
        self.previewed = 0.0
        self.share = None        # a share being scrubbed (set when the press ends)
        self.by_maps = False     # the node picks by the designs' maps: no Share

    def busy(self):
        return self.drag is not None or self.stroke is not None or self.share is not None

    def design(self):
        return self.designs[self.selected] if 0 <= self.selected < len(self.designs) else None


model = Model()


def _graph_key(scalp):
    return (scalp.name, hash(scalp.groomlab.graph_json)) if scalp is not None else None


def refresh(context=None, force=False):
    """The designs read again when the groom or its graph changed (an undo, the Graph Editor); the
    node and design picked stay when they still are."""
    if model.busy():
        return
    scalp = _scalp(context)
    key = _graph_key(scalp)
    if key == model.key and not force:
        return
    model.key = key
    from . import pipeline
    picked = (model.design() or {}).get("name")
    try:
        model.nodes = pipeline.feather_designs_nodes(scalp) if scalp is not None else []
        if model.node not in model.nodes:
            model.node = model.nodes[0] if model.nodes else None
        model.designs = pipeline.feather_designs_in(scalp, model.node) if model.node else []
        model.shaft_length = pipeline.feather_shaft_length(scalp, model.node) if model.node else 1.0
        model.by_maps = bool(model.node) and pipeline.feather_designs_pick_by(scalp, model.node) == "maps"
    except (HelperError, RuntimeError) as e:
        model.nodes, model.node, model.designs = [], None, []
        model.status = str(e)
    names = [d["name"] for d in model.designs]
    model.selected = names.index(picked) if picked in names else (0 if names else -1)
    d = model.design()
    set_shape_shown(d["shape"] if d else "")
    grow()


def set_shape_shown(text):
    """The canvas's shape (its outlines and notches, from the core) without editing the design."""
    model.shape = text or ""
    model.curves, model.notch_points, model.flow_curves = {}, [], []
    model.hover = None  # (found again as the pointer moves: its part may be gone)
    if not model.shape:
        return
    for side in (-1, 1):
        model.curves[side] = [tuple(p) for p in _canvas("outline", shape=model.shape, side=side)["points"]]
    model.flow_curves = [[tuple(p) for p in c] for c in _canvas("flow_curves", shape=model.shape)["curves"]]
    for n in json.loads(model.shape).get("notches", []):
        side = -1 if n.get("side", 1) < 0 else 1
        at = _canvas("outline_point", shape=model.shape, side=side, share=n.get("at", 0.5))["point"]
        model.notch_points.append((at[0], at[1] * side, side, n.get("width", 0.04)))


def grow():
    """The picked design's barbs on the canvas's shape (one shaft, length 1)."""
    d = model.design()
    model.previewed = time.time()
    if d is None:
        model.preview, model.batch = EMPTY_PREVIEW, None
        _frame()
        return
    try:
        model.preview = _canvas("preview", params=d["params"], shape=model.shape, length=model.shaft_length)
    except HelperError as e:
        model.preview = dict(EMPTY_PREVIEW, error=str(e))
    if model.preview.get("error"):
        model.status = "The design grows nothing to show: %s" % model.preview["error"]
    model.batch = None
    if not model.drag:
        _frame()


def _frame():
    wide = 0.2
    shape = json.loads(model.shape) if model.shape else {}
    for side in ("left", "right"):
        for p in shape.get(side, []):
            wide = max(wide, p[1])
    for line in model.preview["lines"]:
        for p in line:
            wide = max(wide, min(abs(p[1]), 1.5))
    model.half_width = 1.15 * wide


# ---- What the controls do (scripts and tests call them too); False when they cannot -------------

def _run(what, fn):
    try:
        result = fn()
    except (HelperError, RuntimeError, ValueError) as e:
        model.status = "Can't %s: %s" % (what, str(e).strip())
        return None, False
    model.status = ""
    return result, True


def _edit(label, what, fn):
    """A design edit through the pipeline (the helper's graph edit), one Blender undo step."""
    scalp = _scalp()
    if scalp is None or not model.node:
        model.status = "No Feather Designs node (Add > Feathers makes one)"
        return None, False
    result, ok = _run(what, lambda: fn(scalp))
    if ok:
        _push_undo(label)
    refresh(force=True)
    return result, ok


def pick_node(node):
    if node not in model.nodes:
        model.status = "No Feather Designs node %s" % node
        return False
    model.node, model.designs, model.selected = node, [], -1
    refresh(force=True)
    return True


def pick_design(index):
    if not 0 <= index < len(model.designs):
        return False
    model.selected = index
    model.status = ""
    set_shape_shown(model.designs[index]["shape"])
    grow()
    return True


def set_tool(tool):
    model.tool = tool


def set_shape(shape):
    """The picked design's drawn shape (text; '' none: its params shape it)."""
    d = model.design()
    if d is None:
        model.status = "Pick a design to draw"
        return False
    from . import pipeline
    return _edit("Shape", "shape the design",
                 lambda s: pipeline.set_feather_design_shape(s, model.node, d["name"], shape or ""))[1]


def trace():
    d = model.design()
    if d is None:
        return False
    shape = _canvas("trace", params=d["params"], length=model.shaft_length)["shape"]
    if not shape:
        model.status = "The design's params grow no vane barbs to trace"
        return False
    return set_shape(shape)


def clear_shape():
    return set_shape("")


def mirrored():
    return not model.shape or bool(_canvas("mirrored", shape=model.shape)["mirrored"])


def set_mirror(on):
    if not model.shape:
        return False
    return set_shape(_canvas("set_mirrored", shape=model.shape, mirrored=bool(on))["shape"])


def add_design(preset=None):
    from . import pipeline
    preset = preset or model.preset
    made, ok = _edit("Add Design", "add the design", lambda s: pipeline.add_feather_design(s, model.node, preset))
    if ok:
        names = [d["name"] for d in model.designs]
        if made in names:
            pick_design(names.index(made))
        model.status = "Added the design %s" % made
    return ok


def remove_design():
    d = model.design()
    if d is None:
        return False
    from . import pipeline
    index = model.selected
    _, ok = _edit("Remove Design", "remove the design", lambda s: pipeline.remove_feather_design(s, model.node, d["name"]))
    if ok and model.designs:
        pick_design(max(0, min(index - 1, len(model.designs) - 1)))
    return ok


def rename_design(name):
    d = model.design()
    name = (name or "").strip()
    if d is None or not name or name == d["name"]:
        return False
    from . import pipeline
    given, ok = _edit("Rename Design", "rename the design",
                      lambda s: pipeline.rename_feather_design(s, model.node, d["name"], name))
    if ok:
        names = [x["name"] for x in model.designs]
        if given in names:
            pick_design(names.index(given))
    return ok


def set_share(share):
    d = model.design()
    if d is None:
        return False
    from . import pipeline
    return _edit("Share", "set the share",
                 lambda s: pipeline.set_feather_design_weight(s, model.node, d["name"], max(0.0, float(share))))[1]


def paint_design():
    """The Paint tool on the picked design's map (every host's Paint on a setting: the node picking
    by maps), where it grows over the designs before it; Ctrl paints it away."""
    d = model.design()
    scalp = _scalp()
    if d is None or scalp is None or not model.node:
        return False
    import bpy
    from . import tools
    _, ok = _run("paint the design", lambda: tools.map_for_param(scalp, model.node, d["name"] + "Map", kind="vertices"))
    if ok:
        _push_undo("Paint Design")
        tools.pick(bpy.context, "paint")
        model.status = "Painting where %s grows: Ctrl paints it away" % d["name"]
    refresh(force=True)
    return ok


def settle():
    """What a press in the side column left to set when it ended (a share scrubbed)."""
    if model.share is not None:
        share, model.share = model.share, None
        d = model.design()
        if d is not None and abs(share - d["weight"]) > 1e-9:
            set_share(share)


# ---- The side column's values as the widgets take them --------------------------------------------

class _Value(object):
    """A number or a text the uikit fields edit (uikit.Prop's part they use) that is not an RNA
    property: get and set callables."""

    def __init__(self, label, kind, get, set_, tooltip="", span=(0.0, 1.0)):
        self.label, self.kind, self._get, self._set, self.tooltip, self._span = label, kind, get, set_, tooltip, span
        self.length_unit = False

    def get(self):
        return self._get()

    def set(self, value):
        self._set(value)

    def span(self):
        return self._span

    def text(self, value=None):
        value = self.get() if value is None else value
        return str(value) if self.kind == "STRING" else "%.2f" % value

    def edit_text(self):
        value = self.get()
        return str(value) if self.kind == "STRING" else (("%.4f" % value).rstrip("0").rstrip(".") or "0")

    def parse(self, text):
        return text if self.kind == "STRING" else uikit.evaluate(text, self.get())


def _share_value():
    def get():
        if model.share is not None:
            return model.share
        return (model.design() or {}).get("weight", 1.0)

    def set_(v):
        model.share = max(0.0, float(v))
    return _Value("Share", "FLOAT", get, set_, "How many of the shafts the node picks for this design grow it, against "
                  "the others' shares", (0.0, 5.0))


def _name_value():
    return _Value("Name", "STRING", lambda: (model.design() or {}).get("name", ""), rename_design,
                  "The design's name (its nodes inside the Feather Designs node are named after it)")


# ---- The canvas -----------------------------------------------------------------------------------

def _line_shader():
    return gpu.shader.from_builtin("POLYLINE_SMOOTH_COLOR")


def _preview_batch(t):
    """The preview's lines as one batch of segments in canvas space (x across, along up)."""
    if model.batch is not None:
        return model.batch
    pv = model.preview
    colored = bool(pv.get("colors"))
    pos, col = [], []
    for i, line in enumerate(pv["lines"]):
        kind = pv["kinds"][i] if i < len(pv["kinds"]) else "barb"
        if kind == "shaft":
            continue  # (drawn on its own, wider)
        colors = pv["colors"][i] if colored and i < len(pv["colors"]) and len(pv["colors"][i]) == len(line) else None
        base = t.textMuted if kind == "down" else t.textDim
        alpha = 0.6 if kind == "down" else 1.0
        for j in range(1, len(line)):
            for k in (j - 1, j):
                pos.append((line[k][1], line[k][0], 0.0))
                c = colors[k] if colors else base
                col.append((c[0], c[1], c[2], alpha))
    model.batch = batch_for_shader(_line_shader(), "LINES", {"pos": pos, "color": col}) if pos else False
    return model.batch


class FeatherCanvas(uikit.Widget):
    """The canvas: the preview's barbs under the shape's handles."""

    cursor = "CROSSHAIR"

    def __init__(self, wid, rect):
        super().__init__(wid, rect)
        self.tooltip = ""

    # Canvas space (along, x) to region pixels and back
    def scale(self):
        x, y, w, h = self.rect
        return max(1.0, min(w / (2.0 * model.half_width), h / (ALONG_ABOVE + ALONG_BELOW)))

    def origin(self):
        x, y, w, h = self.rect
        s = self.scale()
        return x + w * 0.5, y + h * 0.5 - 0.5 * (ALONG_ABOVE - ALONG_BELOW) * s

    def to_screen(self, p):
        ox, oy = self.origin()
        s = self.scale()
        return ox + p[1] * s, oy + p[0] * s

    def from_screen(self, sx, sy):
        ox, oy = self.origin()
        s = self.scale()
        return [(sy - oy) / s, (sx - ox) / s]

    def reach(self, win):
        return REACH_PX * win.scale / self.scale()

    def hit(self, win, sx, sy):
        return _canvas("hit", shape=model.shape, at=self.from_screen(sx, sy), reach=self.reach(win))

    def editable(self):
        return model.design() is not None

    # Drawing
    def draw(self, p, win):
        t, s = p.theme, p.scale
        x, y, w, h = self.rect
        colored = bool(model.preview.get("colors"))
        p.rect(self.rect, GRAY if colored else t.sunken, t.radius * s)
        gpu.state.scissor_set(int(x), int(y), int(w), int(h))
        batch = _preview_batch(t)
        if batch:
            ox, oy = self.origin()
            k = self.scale()
            shader = _line_shader()
            gpu.matrix.push()
            try:
                gpu.matrix.translate((ox, oy))
                gpu.matrix.scale((k, k))
                shader.bind()
                shader.uniform_float("viewportSize", gpu.state.viewport_get()[2:])
                shader.uniform_float("lineWidth", 1.0 * s)
                batch.draw(shader)
            finally:
                gpu.matrix.pop()
        p.lines([self.to_screen((0.0, 0.0)), self.to_screen((1.0, 0.0))], t.text, 2.2)
        shape = json.loads(model.shape) if model.shape else {}
        if shape:
            red, blue, yellow = t.error, t.accent, t.warning
            for side, curve in model.curves.items():
                if len(curve) < 2:
                    continue
                _dashed(p, [self.to_screen((q[0], q[1] * side)) for q in curve], red, 1.6, 6 * s, 4 * s)
                own = shape.get("left" if side < 0 else "right", [])
                drawn = len(own) >= 2
                for k, q in enumerate(own if drawn else shape.get("right" if side < 0 else "left", [])):
                    cx, cy = self.to_screen((q[0], q[1] * side))
                    # (the handle under the pointer, or dragged, a size up; a mirrored image's with its own)
                    r = (6 if self.lit("outline_point", k, side if drawn else -side) else 4) * s
                    p.rect((cx - r, cy - r, 2 * r, 2 * r), red if drawn else t.panel, 1 * s, red, 1.4 * s)
            for li, line in enumerate(shape.get("flow", [])):
                sign = -1.0 if line.get("side", 1) < 0 else 1.0
                pts = [self.to_screen((q[0], q[1] * sign)) for q in line.get("points", [])]
                curve = model.flow_curves[li] if li < len(model.flow_curves) else []
                if len(pts) < 2 or len(curve) < 2:
                    continue
                on = self.lit("flow_point", li)
                p.lines([self.to_screen((q[0], q[1] * sign)) for q in curve], blue, 3.0 if on else 2.0)  # the smooth curve
                for cx, cy in pts:
                    r = (5.0 if on else 3.5) * s
                    p.rect((cx - r, cy - r, 2 * r, 2 * r), blue, r)
            k = self.scale()
            for ni, (along, xx, side, width) in enumerate(model.notch_points):
                cx, cy = self.to_screen((along, xx))
                half = max(5.0 * s, width * k * 0.5)
                p.lines([(cx + side * 7 * s, cy + half), (cx - side * 3 * s, cy), (cx + side * 7 * s, cy - half)], yellow,
                        3.4 if self.lit("notch", ni) else 2.2)
            if shape.get("down", 0.0) > 0.0:
                a = shape["down"]
                on = self.lit("down", -1) or self.lit("down", 0)
                _dashed(p, [self.to_screen((a, -model.half_width)), self.to_screen((a, model.half_width))],
                        t.text if on else t.textSoft, 2.2 if on else 1.4, 8 * s, 3 * s)
        if model.stroke and len(model.stroke) > 1:
            _dashed(p, [self.to_screen(q) for q in model.stroke], t.accent, 2.0, 2 * s, 3 * s)
        if not shape and self.editable():
            p.text("Grown from the design's params. Click with Outline to draw its shape, or Trace the barbs.",
                   (x + 10 * s, y + h - 30 * s, w - 20 * s, 20 * s), t.textMuted, t.small_size, "center")
        elif not self.editable():
            p.text("No design to draw: Add > Feathers grows a Feather Designs node", (x + 10 * s, y + h * 0.5, w - 20 * s,
                   20 * s), t.textMuted, t.small_size, "center")

    def hovered(self, win, sx, sy):
        """The part under the pointer (lit a size up, as the app's and Maya's canvases light it):
        True when it changed."""
        hit = None
        if model.shape and model.drag is None and model.stroke is None and self.editable():
            hit = self.hit(win, sx, sy)
            if hit["part"] in ("none", "outline_span"):
                hit = None
        key = None if hit is None else (hit["part"], hit["side"], hit["index"])
        old = None if model.hover is None else (model.hover["part"], model.hover["side"], model.hover["index"])
        model.hover = hit
        return key != old

    def lit(self, part, index, side=None):
        """Whether the dragged part, else the hovered one, is `part` `index` (on `side`, given)."""
        h = model.drag if model.drag is not None else model.hover
        if not h or h["part"] != part or h["index"] != index:
            return False
        return side is None or h["side"] == side

    # Editing (the core's)
    def _apply(self, op, **args):
        r = _canvas(op, shape=model.shape, **args)
        set_shape_shown(r["shape"])
        return r.get("made", -1), r.get("changed", True)

    def press(self, win, context, event):
        if not self.editable():
            return None
        sx, sy = event.mouse_region_x, event.mouse_region_y
        at = self.from_screen(sx, sy)
        model.before = model.shape
        if not model.shape:
            if model.tool == "Outline":
                set_shape(_canvas("starter")["shape"])
            return None
        hit = self.hit(win, sx, sy)
        part = hit["part"]
        if part in ("outline_point", "flow_point", "notch", "down"):
            model.drag = dict(hit, moved=False)
        elif part == "outline_span" and model.tool == "Outline":
            left = len(json.loads(model.shape).get("left", []))
            index, _ = self._apply("add_outline_point", side=hit["side"], at=at)
            grew_left = len(json.loads(model.shape).get("left", [])) > left
            model.drag = {"part": "outline_point", "side": -1 if grew_left else 1, "index": index, "point": -1, "moved": True}
        elif part == "outline_span" and model.tool == "Notch":
            index, _ = self._apply("add_notch", side=hit["side"], share=hit["share"])
            model.drag = {"part": "notch", "side": -1 if hit["side"] < 0 else 1, "index": index, "point": -1, "moved": True}
        elif part == "none" and model.tool == "Flow":
            model.stroke = [at]
        elif part == "none" and model.tool == "Down":
            self._apply("set_down", along=at[0])
            model.drag = {"part": "down", "side": 0, "index": -1, "point": -1, "moved": True}
        else:
            return None
        if model.drag is not None and model.drag["moved"]:
            grow()
        return _CanvasDrag(self)

    def remove_at(self, win, sx, sy):
        """What is under the pointer removed (a right-click, Delete): one undo step. False: nothing."""
        if not self.editable() or not model.shape:
            return False
        hit = self.hit(win, sx, sy)
        part = hit["part"]
        if part == "outline_point":
            r = _canvas("remove_outline_point", shape=model.shape, side=hit["side"], index=hit["index"])
            if not r["changed"]:
                model.status = "An outline keeps three handles at least"
                return False
        elif part == "flow_point":
            r = _canvas("remove_flow_line", shape=model.shape, line=hit["index"])
        elif part == "notch":
            r = _canvas("remove_notch", shape=model.shape, notch=hit["index"])
        elif part == "down":
            r = _canvas("set_down", shape=model.shape, along=0.0)
        else:
            return False
        return set_shape(r["shape"])

    def right_press(self, win, context, event):
        self.remove_at(win, event.mouse_region_x, event.mouse_region_y)

    def wheel(self, win, sx, sy, delta):
        """The wheel over a notch widens it (up) or narrows it: True when it did."""
        if not self.editable() or not model.shape:
            return False
        hit = self.hit(win, sx, sy)
        if hit["part"] != "notch":
            return False
        width = json.loads(model.shape)["notches"][hit["index"]].get("width", 0.04)
        r = _canvas("set_notch_width", shape=model.shape, notch=hit["index"], width=width + (0.01 if delta < 0 else -0.01))
        return set_shape(r["shape"])


def _dashed(p, points, color, width, dash, gap):
    """A dashed polyline (the outlines', the down line's)."""
    run, on, seg = 0.0, True, [points[0]] if points else []
    for a, b in zip(points, points[1:]):
        ax, ay = a
        dx, dy = b[0] - ax, b[1] - ay
        length = (dx * dx + dy * dy) ** 0.5
        done = 0.0
        while length - done > 1e-6:
            left = (dash if on else gap) - run
            step = min(left, length - done)
            done += step
            run += step
            q = (ax + dx * done / length, ay + dy * done / length)
            if on:
                seg.append(q)
            if run >= (dash if on else gap) - 1e-6:
                if on and len(seg) > 1:
                    p.lines(seg, color, width)
                on, run, seg = not on, 0.0, [q]
    if on and len(seg) > 1:
        p.lines(seg, color, width)


class _CanvasDrag(uikit.Interaction):
    """A handle, notch or the down line dragged, or a flow stroke drawn, until the release: one
    undo step. Esc or a right-click puts the shape back."""

    def __init__(self, canvas):
        self.canvas = canvas

    def event(self, win, context, event):
        c = self.canvas
        if event.type == "MOUSEMOVE":
            at = c.from_screen(event.mouse_region_x, event.mouse_region_y)
            if model.stroke is not None:
                model.stroke.append(at)
                return "RUNNING"
            d = model.drag
            if d["part"] == "outline_point":
                c._apply("move_outline_point", side=d["side"], index=d["index"], to=at)
            elif d["part"] == "flow_point":
                c._apply("move_flow_point", line=d["index"], point=d["point"], to=at)
            elif d["part"] == "notch":
                share = _canvas("outline_share", shape=model.shape, side=d["side"], at=at)["share"]
                c._apply("move_notch", notch=d["index"], share=share)
            elif d["part"] == "down":
                c._apply("set_down", along=at[0])
            d["moved"] = True
            if time.time() - model.previewed > PREVIEW_EVERY:  # (each is an evaluation of the design)
                grow()
            return "RUNNING"
        if event.type == "LEFTMOUSE" and event.value == "RELEASE":
            stroke, drag = model.stroke, model.drag
            model.stroke, model.drag = None, None
            if stroke is not None:
                if len(stroke) >= 2:
                    r = _canvas("add_flow_line", shape=model.shape, stroke=stroke)
                    if r["changed"]:
                        set_shape(r["shape"])
                return "FINISHED"
            if drag is not None and drag["moved"]:
                set_shape(model.shape)
            return "FINISHED"
        if event.type in ("ESC", "RIGHTMOUSE") and event.value == "PRESS":
            model.stroke, model.drag = None, None
            set_shape_shown(model.before)
            grow()
            return "CANCELLED"
        return "RUNNING"

    def draw(self, p, win):
        pass


# ---- The window ---------------------------------------------------------------------------------

class FeatherWindow(uikit.Window):
    width = CANVAS_W + SIDE_W + 30


def _presets():
    from . import pipeline
    try:
        return pipeline.feather_designs()
    except Exception:  # noqa: BLE001 - no presets listed: Add from shows none
        return []


def content(layout, context):
    """The canvas on the left with its tools over it and the hint under it; the node, its designs and
    the picked design on the right."""
    refresh(context)
    win, s = layout.win, layout.s
    t = win.theme
    row = t.row * s
    gap = 6 * s
    x0, top = layout.x, layout.y
    cw = CANVAS_W * s
    sw = layout.w - cw - 10 * s
    # The tools' row over the canvas.
    tool = uikit.Choice("Tool", [(k, k, HINTS[k]) for k, _ in TOOLS], lambda: model.tool, set_tool)
    bx = x0
    track_w = 4 * 54 * s
    layout.add(uikit.Backdrop("track:tools", (bx, top - row, track_w, row), "track"))
    pad = t.size("segTrack", "padding", 2) * s
    seg_w = (track_w - 2 * pad) / 4
    for i, (k, _) in enumerate(TOOLS):
        layout.add(uikit.Segment("tool:" + k, (bx + pad + i * seg_w, top - row + pad, seg_w, row - 2 * pad), tool, k, k,
                                 tooltip=HINTS[k], tracked=True))
    bx += track_w + gap
    editable = model.design() is not None
    mirror = uikit.Choice("Mirror", [], mirrored, set_mirror,
                          tooltip="One vane drawn for both: the left mirrors the right (off: each drawn on its own, "
                                  "from a copy)")
    mb = uikit.ToggleButton("featherMirror", (bx, top - row, 60 * s, row), mirror, "Mirror")
    mb.disabled = not (editable and model.shape)
    layout.add(mb)
    bx += 60 * s + gap
    for ident, text, fn, tip in (("featherTrace", "Trace", trace, "Draw the shape from the barbs the design's params grow"),
                                 ("featherClear", "Clear", clear_shape,
                                  "No drawn shape: the design's params shape its barbs again")):
        b = uikit.Button(ident, (bx, top - row, 52 * s, row), text, lambda ctx, fn=fn: fn(), tooltip=tip)
        b.small = True
        b.disabled = not editable or (ident == "featherClear" and not model.shape)
        layout.add(b)
        bx += 52 * s + gap
    canvas_top = top - row - gap
    ch = CANVAS_H * s
    layout.add(FeatherCanvas("featherCanvas", (x0, canvas_top - ch, cw, ch)))
    hint_y = canvas_top - ch - gap
    import textwrap
    lines = textwrap.wrap(HINTS[model.tool], max(20, int(cw / (6.0 * s))))
    for i, line in enumerate(lines):
        layout.add(uikit.Label("hint:%d" % i, (x0, hint_y - (i + 1) * 16 * s, cw, 16 * s), line, style="hint"))
    left_bottom = hint_y - len(lines) * 16 * s

    # The side column.
    sx = x0 + cw + 10 * s
    y = top

    def take(h):
        nonlocal y
        r = (sx, y - h, sw, h)
        y -= h + gap
        return r

    layout.add(uikit.Label("title:node", take(row * 0.8), "Feather Designs", style="title"))
    nodes = uikit.Choice("Node", [(n, n, "") for n in model.nodes], lambda: model.node or "", pick_node,
                         tooltip="The Feather Designs node whose designs are drawn (Add > Feathers makes one)",
                         placeholder="No Feather Designs node")
    dd = uikit.Dropdown("featherDesignsNode", take(row), nodes)
    dd.disabled = not model.nodes
    layout.add(dd)
    layout.add(uikit.Label("title:designs", take(row * 0.8), "Designs", style="title"))
    if not model.nodes:
        for i, line in enumerate(textwrap.wrap("Add > Feathers grows feathers from a Feather Designs node: its designs "
                                               "are drawn here.", max(20, int(sw / (6.0 * s))))):
            layout.add(uikit.Label("empty:%d" % i, take(14 * s), line, style="hint"))
    for i, d in enumerate(model.designs):
        r = take(row)
        layout.add(uikit.ListRow("design:%d" % i, r, i == model.selected, lambda ctx, i=i: pick_design(i)))
        layout.add(uikit.Label("designName:%d" % i, (r[0] + 8 * s, r[1], r[2] - 16 * s, r[3]),
                               "%d  %s" % (d["id"], d["name"]), bright=True))
    presets = _presets()
    if model.preset not in presets and presets:
        model.preset = presets[0]
    pick = uikit.Choice("Add from", [(p, p, "") for p in presets], lambda: model.preset,
                        lambda v: setattr(model, "preset", v), tooltip="The feather preset a design added starts from")
    r = take(row)
    pd = uikit.Dropdown("featherDesignPreset", (r[0], r[1], r[2] - 2 * (row + gap), r[3]), pick)
    pd.disabled = not model.nodes
    layout.add(pd)
    add = uikit.Button("featherDesignAdd", (r[0] + r[2] - 2 * row - gap, r[1], row, row), "", lambda ctx: add_design(),
                       icon="ui_plus", tooltip="Add a design from the feather preset picked: the next ID")
    add.disabled = not model.nodes
    layout.add(add)
    rm = uikit.Button("featherDesignRemove", (r[0] + r[2] - row, r[1], row, row), "", lambda ctx: remove_design(),
                      icon="ui_glyph_delete", tooltip="Remove this design (its shafts grow none)")
    rm.disabled = not editable
    layout.add(rm)
    d = model.design()
    if d is not None:
        layout.add(uikit.Label("title:design", take(row * 0.8), d["name"], style="title"))
        layout.add(uikit.TextField("featherDesignName", take(row), _name_value()))
        for i, line in enumerate(textwrap.wrap("ID %d: the shafts whose featherDesign is %d grow it" % (d["id"], d["id"]),
                                               max(20, int(sw / (6.0 * s))))):
            layout.add(uikit.Label("featherDesignId:%d" % i, take(14 * s), line, style="hint"))
        if not model.by_maps:  # (picking by maps reads no shares)
            layout.add(uikit.Slider("featherDesignShare", take(row), _share_value()))
        layout.add(uikit.Button("featherDesignPaint", take(row), "Paint where it grows", lambda ctx: paint_design(),
                                tooltip="Paint where this design grows on the groom (the node then picks by the designs' "
                                        "maps). The designs are layers in the list's order: the first is the base, "
                                        "everywhere until painted over; painting a design shows it over the ones before "
                                        "it and lowers the ones after. Ctrl paints it away."))
    if model.status:
        for i, line in enumerate(textwrap.wrap(model.status, max(20, int(sw / (6.0 * s))))[:4]):
            lab = uikit.Label("status:%d" % i, take(14 * s), line)
            lab.alert = True
            layout.add(lab)
    layout.y = min(left_bottom, y)


def canvas_of(win):
    return next((w for w in win.widgets if isinstance(w, FeatherCanvas)), None)


def _window(context, region=None, reuse=False):
    region = region or context.region
    key = region.as_pointer()
    if reuse:
        hit = _cache.get(key)
        if hit is not None and time.time() - hit[0] < CACHE_SECONDS and state.interaction is None:
            return hit[1]
    win = FeatherWindow(state, context, region, TITLE, "logo", content)
    _cache[key] = (time.time(), win)
    return win


def _shows_here(context):
    area = context.area
    return state.shown and area is not None and area.type == "VIEW_3D" and area.as_pointer() == state.area


def _draw():
    context = bpy.context
    if not state.shown:
        return
    if state.area and not any(a.as_pointer() == state.area for a in context.screen.areas):
        if context.area is not None and context.area.type == "VIEW_3D":
            state.area = context.area.as_pointer()
    if not _shows_here(context):
        return
    try:
        _window(context).draw()
    except Exception as e:  # a draw callback that raises is called again every redraw: say it once
        if getattr(_draw, "_last", None) != str(e):
            _draw._last = str(e)
            import traceback
            print("GroomLab Feather Designer:", e)
            traceback.print_exc()


def over(context, event):
    """Whether the event's pointer is over the Feather Designer, or a press in it still goes on (the
    GroomLab brush passes such events on: window.over)."""
    if not state.shown:
        return False
    if state.interaction is not None:
        return True
    window = context.window
    if window is None:
        return False
    for area in window.screen.areas:
        if area.as_pointer() != state.area:
            continue
        for region in area.regions:
            if region.type == "WINDOW" and uikit.contains((region.x, region.y, region.width, region.height),
                                                          event.mouse_x, event.mouse_y):
                with context.temp_override(window=window, area=area, region=region):
                    rect = _window(bpy.context, region, reuse=True).rect
                return uikit.contains(rect, event.mouse_x - region.x, event.mouse_y - region.y)
    return False


def _redraw():
    for window in bpy.context.window_manager.windows:
        for area in window.screen.areas:
            if area.type == "VIEW_3D":
                area.tag_redraw()


def show(context=None, node=""):
    """Open the Feather Designer over the 3D view (the context's, else the largest); `node` picked."""
    context = context or bpy.context
    state.shown = True
    if context.area is not None and context.area.type == "VIEW_3D":
        state.area = context.area.as_pointer()
    else:
        views = [a for a in context.screen.areas if a.type == "VIEW_3D"] if context.screen else []
        state.area = max(views, key=lambda a: a.width * a.height).as_pointer() if views else 0
    refresh(context, force=True)
    if node:
        pick_node(node)
    _redraw()


def close():
    uikit.close(state)


# ---- Input ------------------------------------------------------------------------------------------

class GROOMLAB_GT_feather_designer(bpy.types.Gizmo):
    """The Feather Designer as one gizmo: test_select is the hit test (and the hover); a press starts
    groomlab.feather_designer_interact."""
    bl_idname = "GROOMLAB_GT_feather_designer"

    def draw(self, context):
        pass

    def test_select(self, context, location):
        x, y = location
        try:
            win = _window(context, reuse=True)
        except Exception:  # noqa: BLE001
            return -1
        inside = uikit.contains(win.rect, x, y)
        widget = win.widget_at(x, y) if inside else None
        hover = widget.id if widget is not None else None
        if hover != state.hover:
            state.hover_since = time.time()
            context.region.tag_redraw()
        # The canvas part under the pointer, lit a size up (none off the canvas).
        canvas = widget if isinstance(widget, FeatherCanvas) else None
        moved = (x, y) != state.mouse
        if canvas is not None and moved and canvas.hovered(win, x, y):
            context.region.tag_redraw()
        elif canvas is None and model.hover is not None:
            model.hover = None
            context.region.tag_redraw()
        state.hover, state.mouse = hover, (x, y)
        return 0 if inside else -1

    def setup(self):
        self.target_set_operator("groomlab.feather_designer_interact")


class GROOMLAB_GGT_feather_designer(bpy.types.GizmoGroup):
    bl_idname = "GROOMLAB_GGT_feather_designer"
    bl_label = "GroomLab Feather Designer"
    bl_space_type = "VIEW_3D"
    bl_region_type = "WINDOW"
    bl_options = {"PERSISTENT", "SCALE"}

    @classmethod
    def poll(cls, context):
        return _shows_here(context)

    @classmethod
    def setup_keymap(cls, keyconfig):
        km = keyconfig.keymaps.new(name="GroomLab Feather Designer", space_type="VIEW_3D", region_type="WINDOW")
        km.keymap_items.new("gizmogroup.gizmo_tweak", "LEFTMOUSE", "PRESS", any=True)
        km.keymap_items.new("groomlab.feather_designer_remove", "RIGHTMOUSE", "PRESS", any=True)
        for key in ("DEL", "BACK_SPACE", "X"):
            km.keymap_items.new("groomlab.feather_designer_remove", key, "PRESS")
        for key, delta in (("WHEELUPMOUSE", -1), ("WHEELDOWNMOUSE", 1)):
            km.keymap_items.new("groomlab.feather_designer_wheel", key, "PRESS", any=True).properties.delta = delta
        return km

    def setup(self, context):
        gz = self.gizmos.new(GROOMLAB_GT_feather_designer.bl_idname)
        gz.use_tooltip = False


_RESULTS = {"RUNNING": {"RUNNING_MODAL"}, "FINISHED": {"FINISHED"}, "CANCELLED": {"CANCELLED"},
            "FINISHED_PASS": {"FINISHED", "PASS_THROUGH"}, "CANCELLED_PASS": {"CANCELLED", "PASS_THROUGH"}}


class GROOMLAB_OT_feather_designer_interact(bpy.types.Operator):
    """A press in the Feather Designer: the canvas's edits, a button, a field, a menu, the title's drag"""
    bl_idname = "groomlab.feather_designer_interact"
    bl_label = "Feather Designer"
    bl_options = {"INTERNAL"}  # (the edits push their own undo steps)

    @classmethod
    def poll(cls, context):
        return _shows_here(context)

    def invoke(self, context, event):
        win = _window(context)
        x, y = event.mouse_region_x, event.mouse_region_y
        widget = win.widget_at(x, y)
        if widget is None:
            return {"FINISHED"} if uikit.contains(win.rect, x, y) else {"PASS_THROUGH"}
        state.hover_since = time.time() + 3600.0
        if widget.disabled:
            return {"FINISHED"}
        interaction = widget.press(win, context, event)
        _redraw()
        if interaction is None:
            settle()
            return {"FINISHED"}
        state.interaction = interaction
        context.window_manager.modal_handler_add(self)
        return {"RUNNING_MODAL"}

    def modal(self, context, event):
        interaction = state.interaction
        if interaction is None:
            return {"CANCELLED"}
        win = _window(context)
        state.mouse = (event.mouse_region_x, event.mouse_region_y)
        result = interaction.event(win, context, event)
        if win.interaction is not interaction:  # a slider's click became typing
            state.interaction = win.interaction
            result = "RUNNING"
        if result != "RUNNING":
            state.interaction = None
            if result.startswith("CANCELLED"):
                model.share = None
            settle()
        _redraw()
        return _RESULTS[result]

    def cancel(self, context):
        state.interaction = None
        model.drag = model.stroke = model.share = None


class GROOMLAB_OT_feather_designer_remove(bpy.types.Operator):
    """Remove what is under the pointer on the Feather Designer's canvas (a handle, a flow line, a
    notch, the down line)"""
    bl_idname = "groomlab.feather_designer_remove"
    bl_label = "Remove from Feather"
    bl_options = {"INTERNAL"}

    @classmethod
    def poll(cls, context):
        return _shows_here(context)

    def invoke(self, context, event):
        win = _window(context)
        x, y = event.mouse_region_x, event.mouse_region_y
        if not uikit.contains(win.rect, x, y):
            return {"PASS_THROUGH"}
        canvas = canvas_of(win)
        if canvas is not None and uikit.contains(canvas.rect, x, y) and state.interaction is None:
            canvas.remove_at(win, x, y)
            _redraw()
        return {"FINISHED"}


class GROOMLAB_OT_feather_designer_wheel(bpy.types.Operator):
    """The wheel over the Feather Designer: a notch widened or narrowed"""
    bl_idname = "groomlab.feather_designer_wheel"
    bl_label = "Feather Designer Wheel"
    bl_options = {"INTERNAL"}

    delta: bpy.props.IntProperty()

    @classmethod
    def poll(cls, context):
        return _shows_here(context)

    def invoke(self, context, event):
        win = _window(context, reuse=True)
        x, y = event.mouse_region_x, event.mouse_region_y
        if not uikit.contains(win.rect, x, y):
            return {"PASS_THROUGH"}
        canvas = canvas_of(win)
        if canvas is not None and uikit.contains(canvas.rect, x, y):
            canvas.wheel(win, x, y, self.delta)
            _redraw()
        return {"FINISHED"}


class GROOMLAB_OT_feather_designer(bpy.types.Operator):
    """Draw the feathers of a Feather Designs node: each design's vane outlines, flow lines, notches and
    down, its barbs growing inside the drawing as you go"""
    bl_idname = "groomlab.feather_designer"
    bl_label = "Feather Designer..."
    bl_options = {"REGISTER"}

    node: bpy.props.StringProperty(name="Node", description="The Feather Designs node to draw ('' the first)")

    def execute(self, context):
        show(context, self.node)
        return {"FINISHED"}


CLASSES = (GROOMLAB_GT_feather_designer, GROOMLAB_GGT_feather_designer, GROOMLAB_OT_feather_designer_interact,
           GROOMLAB_OT_feather_designer_remove, GROOMLAB_OT_feather_designer_wheel, GROOMLAB_OT_feather_designer)


@bpy.app.handlers.persistent
def _on_load_post(*args):
    _cache.clear()
    model.__init__()
    state.shown = False


def register():
    bpy.app.handlers.load_post.append(_on_load_post)
    for c in CLASSES:
        bpy.utils.register_class(c)
    _draw_handle[0] = bpy.types.SpaceView3D.draw_handler_add(_draw, (), "WINDOW", "POST_PIXEL")


def unregister():
    if _on_load_post in bpy.app.handlers.load_post:
        bpy.app.handlers.load_post.remove(_on_load_post)
    if _draw_handle[0] is not None:
        bpy.types.SpaceView3D.draw_handler_remove(_draw_handle[0], "WINDOW")
        _draw_handle[0] = None
    for c in reversed(CLASSES):
        bpy.utils.unregister_class(c)
    state.shown = False
    _cache.clear()
    model.__init__()
