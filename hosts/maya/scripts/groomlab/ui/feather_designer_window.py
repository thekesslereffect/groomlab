# SPDX-License-Identifier: Apache-2.0
"""The Feather Designer (GroomLab > Utilities > Feather Designer..., or Feather Designer... on a
Grow Feathers node's actions; issue 178): a feather drawn flat, its barbs growing live inside the
drawing. A plain window over Maya, never modal, on the current groom (groomlab.active_groom), as
the app's (hosts/app/src/feather_designer_window.h) is.

Left, the canvas: the shaft up the middle (root at the bottom), the picked design's barbs as it
grows them on one shaft, and its drawn shape over them. The core says what a press hits and makes
every edit (feather_designer.h, through groomlab_core's feather_shape_hit / feather_shape_edit), so
the canvas edits as the app's does: Outline (drag a handle; click the outline to add one,
right-click a handle to remove it; on a design with no drawn shape a click starts one), Flow (draw
a stroke out from the shaft), Notch (click the outline where the vane steps narrower out to the tip;
drag it along; Notch width under the canvas, or the wheel, sets how long the picked one's step runs,
Notch depth how much narrower), Down
(click or drag the line). Right-click, or Delete over it, removes what is under the pointer (lit).
Mirror, Trace, Clear. Every drag shows its barbs as it goes and is one undo step when released; Esc
puts a drag back. Ctrl+Z and Ctrl+Shift+Z in the window are Maya's Undo and Redo.

Right: the Grow Feathers node, its designs (a Feather Design node each) (+ adds a plain feather, the bin removes one), the
picked design's name and share, and its parts: every design is the same feather (the core's
feather_design_controls), its shaft, vane, down, afterfeather, color, pattern and iridescence each a
block of controls. Start from sets them all from a feather preset, the drawing kept. A slider's drag
shows its barbs as it goes and is one undo step when released.

    from groomlab.ui import feather_designer_window
    feather_designer_window.show()
"""

import json
import math

from groomlab.ui.qt import QtCore, QtGui, QtWidgets

from groomlab.ui import qt, theme, widgets

_window = None

ALONG_BELOW, ALONG_ABOVE = 0.06, 1.12  # canvas room under the root and over the tip (shaft lengths)
REACH_PX = 8.0
TOOLS = ("Outline", "Flow", "Notch", "Down")
HINTS = {
    "Outline": "Drag a handle to shape the vane; click the outline to add a handle, right-click one to remove it. On an "
               "empty canvas, a click starts a feather to shape.",
    "Flow": "Draw a stroke out from the shaft: the barbs near it bend along it. Right-click a flow line to remove it.",
    "Notch": "Click the outline where the vane steps narrower out to the tip (a wingtip feather's notch); drag it along, "
             "Notch width (or the wheel over it) sets how long the step runs, Notch depth how much narrower; "
             "right-click removes it.",
    "Down": "Click or drag where the down ends: the soft fluff from the root up to the line. Right-click it for none.",
}


def _core():
    import groomlab_core
    return groomlab_core


def _api():
    import groomlab
    return groomlab


def _groom():
    return _api().active_groom()


def _srgb(c):
    c = max(c, 0.0)
    v = 12.92 * c if c <= 0.0031308 else 1.055 * c ** (1.0 / 2.4) - 0.055
    return int(round(255.0 * min(max(v, 0.0), 1.0)))


def _shape_dict(text):
    return json.loads(text) if text else {}


class FeatherCanvas(QtWidgets.QWidget):
    """The canvas: the preview's barbs under the shape's handles. `edited(text)` while a drag runs,
    `committed(text)` when an edit settles (one undo step)."""

    edited = QtCore.Signal(str)
    committed = QtCore.Signal(str)
    notch_picked = QtCore.Signal(int)

    def __init__(self, parent=None):
        super(FeatherCanvas, self).__init__(parent)
        self.setObjectName("featherCanvas")
        self.setMinimumSize(theme.px(280), theme.px(360))
        self.setMouseTracking(True)
        self.shape = ""
        self.preview = {"lines": [], "kinds": [], "colors": [], "error": ""}
        self.tool = "Outline"
        self.picked_notch = -1  # the notch last pressed or added: the one Notch width sets
        self.editable = False
        self.drag = None  # the hit a drag moves
        self.moved = False
        self.stroke = None  # a flow stroke being drawn: [(along, x)]
        self.hover = None  # the hit under the pointer (lit)
        self.before = ""  # the shape when the press came (Esc puts it back)
        self.half_width = 0.5
        self.setFocusPolicy(QtCore.Qt.ClickFocus)  # (a press: Esc and Delete come here)

    def sizeHint(self):
        return QtCore.QSize(theme.px(460), theme.px(600))

    def busy(self):
        return self.drag is not None or self.stroke is not None

    def set_shape(self, text):
        if self.busy():
            return
        self.shape = text or ""
        if self.picked_notch >= len(_shape_dict(self.shape).get("notches", [])):
            self.pick_notch(-1)
        self._frame()
        self.update()

    def pick_notch(self, notch):
        """The notch Notch width sets (-1 none)."""
        if not -1 <= notch < len(_shape_dict(self.shape).get("notches", [])):
            notch = -1
        if notch != self.picked_notch:
            self.picked_notch = notch
            self.update()
            self.notch_picked.emit(notch)

    def set_notch_width(self, width, done=True):
        """The picked notch's width: shown while a slider drags (`done` False), one undo step when
        it lets go. False: no notch picked."""
        if not self.editable or not 0 <= self.picked_notch < len(_shape_dict(self.shape).get("notches", [])):
            return False
        self._edit("set_notch_width", notch=self.picked_notch, width=float(width))
        self.update()
        (self.committed if done else self.edited).emit(self.shape)
        return True

    def set_notch_depth(self, depth, done=True):
        """The picked notch's depth (how much narrower the vane is past it; 0 none), as
        set_notch_width."""
        if not self.editable or not 0 <= self.picked_notch < len(_shape_dict(self.shape).get("notches", [])):
            return False
        self._edit("set_notch_depth", notch=self.picked_notch, depth=float(depth))
        self.update()
        (self.committed if done else self.edited).emit(self.shape)
        return True

    def set_preview(self, preview):
        self.preview = preview
        if not self.busy():
            self._frame()
        self.update()

    def set_editable(self, on):
        self.editable = bool(on)
        self.update()

    def set_tool(self, tool):
        self.tool = tool
        self.update()

    # -- Canvas space (along, x) to pixels and back

    def _frame(self):
        wide = 0.2
        shape = _shape_dict(self.shape)
        for side in ("left", "right"):
            for p in shape.get(side, []):
                wide = max(wide, p[1])
        for line in self.preview["lines"]:
            for p in line:
                wide = max(wide, min(abs(p[1]), 1.5))
        self.half_width = 1.15 * wide

    def scale(self):
        return max(1.0, min(self.width() / (2.0 * self.half_width), self.height() / (ALONG_ABOVE + ALONG_BELOW)))

    def to_screen(self, p):
        s = self.scale()
        bottom = self.height() / 2.0 + 0.5 * (ALONG_ABOVE - ALONG_BELOW) * s
        return QtCore.QPointF(self.width() / 2.0 + p[1] * s, bottom - p[0] * s)

    def from_screen(self, at):
        s = self.scale()
        bottom = self.height() / 2.0 + 0.5 * (ALONG_ABOVE - ALONG_BELOW) * s
        return ((bottom - at.y()) / s, (at.x() - self.width() / 2.0) / s)

    def reach(self):
        return theme.px(REACH_PX) / self.scale()

    # -- Drawing

    def paintEvent(self, _event):
        t = theme.current()
        p = QtGui.QPainter(self)
        p.setRenderHint(QtGui.QPainter.Antialiasing, True)
        colored = bool(self.preview["colors"])
        p.fillRect(self.rect(), QtGui.QColor(96, 98, 104) if colored else QtGui.QColor(t.token("sunken")))
        barb, down, shaft = (QtGui.QColor(t.token(k)) for k in ("textDim", "textMuted", "text"))
        for i, line in enumerate(self.preview["lines"]):
            kind = self.preview["kinds"][i]
            colors = self.preview["colors"][i] if colored and i < len(self.preview["colors"]) else None
            width = 2.2 if kind == "shaft" else 1.0
            for j in range(1, len(line)):
                if colors and len(colors) == len(line):
                    c = QtGui.QColor(*(_srgb(v) for v in colors[j]))
                else:
                    c = QtGui.QColor(shaft if kind == "shaft" else down if kind == "down" else barb)
                if kind == "down":
                    c.setAlpha(150)
                p.setPen(QtGui.QPen(c, width, QtCore.Qt.SolidLine, QtCore.Qt.RoundCap))
                p.drawLine(self.to_screen(line[j - 1]), self.to_screen(line[j]))
        if not self.preview["lines"]:
            p.setPen(QtGui.QPen(shaft, 2.2, QtCore.Qt.SolidLine, QtCore.Qt.RoundCap))
            p.drawLine(self.to_screen((0.0, 0.0)), self.to_screen((1.0, 0.0)))

        core = _core()
        outline, flow, notch = (QtGui.QColor(t.hex(k)) for k in ("red", "blue", "yellow"))
        shape = _shape_dict(self.shape)
        if shape:
            for side in (-1, 1):
                curve = core.feather_outline(self.shape, side)
                if len(curve) < 2:
                    continue
                path = QtGui.QPainterPath(self.to_screen((curve[0][0], curve[0][1] * side)))
                for q in curve[1:]:
                    path.lineTo(self.to_screen((q[0], q[1] * side)))
                p.setPen(QtGui.QPen(outline, 1.6, QtCore.Qt.DashLine))
                p.setBrush(QtCore.Qt.NoBrush)
                p.drawPath(path)
                own = shape.get("left" if side < 0 else "right", [])
                drawn = len(own) >= 2
                points = own if drawn else shape.get("right" if side < 0 else "left", [])
                p.setPen(QtGui.QPen(outline, 1.4))
                p.setBrush(QtGui.QBrush(outline) if drawn else QtGui.QBrush(QtGui.QColor(t.token("panel"))))
                for k, h in enumerate(points):
                    c = self.to_screen((h[0], h[1] * side))
                    on = self._lit("outline_point", k, side if drawn else -side)
                    r = 6.0 if on else 4.5
                    p.drawEllipse(c, r, r)
            flow_curves = core.feather_flow_curves(self.shape)  # the smooth curves the barbs run along
            for li, line in enumerate(shape.get("flow", [])):
                on = self._lit("flow_point", li)
                sign = -1.0 if line.get("side", 1) < 0 else 1.0
                pts = [self.to_screen((q[0], q[1] * sign)) for q in line.get("points", [])]
                curve = [self.to_screen((q[0], q[1] * sign)) for q in flow_curves[li]] if li < len(flow_curves) else []
                if len(pts) < 2 or len(curve) < 2:
                    continue
                path = QtGui.QPainterPath(curve[0])
                for q in curve[1:]:
                    path.lineTo(q)
                p.setPen(QtGui.QPen(flow, 3.0 if on else 2.0))
                p.setBrush(QtCore.Qt.NoBrush)
                p.drawPath(path)
                p.setBrush(flow)
                for q in pts:
                    p.drawEllipse(q, 5.0 if on else 3.5, 5.0 if on else 3.5)
            for ni, n in enumerate(shape.get("notches", [])):
                on = self._lit("notch", ni) or (self.tool == "Notch" and ni == self.picked_notch)
                side = -1 if n.get("side", 1) < 0 else 1
                # A dot where it sits on the outline, a tick across the outline where its gap starts and ends.
                def on_screen(share, side=side):
                    q = core.feather_outline_point(self.shape, side, min(max(share, 0.0), 1.0))
                    return self.to_screen((q[0], q[1] * side))
                at, width = n.get("at", 0.5), n.get("width", 0.04)
                p.setPen(QtGui.QPen(notch, 2.6 if on else 1.8, QtCore.Qt.SolidLine, QtCore.Qt.RoundCap))
                for edge in (at - 0.5 * width, at + 0.5 * width):
                    e, ahead, behind = on_screen(edge), on_screen(edge + 0.01), on_screen(edge - 0.01)
                    across = QtCore.QPointF(behind.y() - ahead.y(), ahead.x() - behind.x())
                    length = math.hypot(across.x(), across.y())
                    if length > 1e-6:
                        across *= (8.0 if on else 6.0) / length
                        p.drawLine(e - across, e + across)
                p.setPen(QtGui.QPen(QtGui.QColor(t.token("panel")), 1.4))
                p.setBrush(notch)
                r = 6.0 if on else 4.5
                p.drawEllipse(on_screen(at), r, r)
            if shape.get("down", 0.0) > 0.0:
                on = self._lit("down")
                p.setPen(QtGui.QPen(QtGui.QColor(t.token("text" if on else "textSoft")), 2.2 if on else 1.4, QtCore.Qt.DashDotLine))
                p.drawLine(self.to_screen((shape["down"], -self.half_width)), self.to_screen((shape["down"], self.half_width)))
        if self.stroke and len(self.stroke) > 1:
            p.setPen(QtGui.QPen(flow, 2.0, QtCore.Qt.DotLine))
            for a, b in zip(self.stroke, self.stroke[1:]):
                p.drawLine(self.to_screen(a), self.to_screen(b))
        if not shape and self.editable:
            p.setPen(QtGui.QColor(t.token("textMuted")))
            p.drawText(self.rect().adjusted(12, 10, -12, -10), QtCore.Qt.AlignHCenter | QtCore.Qt.AlignTop | QtCore.Qt.TextWordWrap,
                       "Grown from the design's params. Click with Outline to draw its shape, or Trace the barbs.")
        p.end()

    # -- Editing (the core's edits)

    def _lit(self, part, index=-1, side=None):
        """Whether the part is under the pointer, or dragged (drawn a size up)."""
        hit = self.drag if self.drag is not None else self.hover
        if not hit or hit["part"] != part:
            return False
        if index >= 0 and hit["index"] != index:
            return False
        return side is None or hit["side"] == side

    def remove_at(self, at):
        """What is at `at` (canvas space) removed, as a right-click there does: one undo step. False:
        nothing there to remove."""
        if not self.editable or self.busy() or not self.shape:
            return False
        hit = _core().feather_shape_hit(self.shape, at, self.reach())
        part = hit["part"]
        if part == "outline_point":
            _, changed = self._edit("remove_outline_point", side=hit["side"], index=hit["index"])
        elif part == "flow_point":
            _, changed = self._edit("remove_flow_line", line=hit["index"])
        elif part == "notch":
            _, changed = self._edit("remove_notch", notch=hit["index"])
        elif part == "down":
            _, changed = self._edit("set_down", along=0.0)
        else:
            changed = False
        if changed:
            self.hover = None
            self.update()
            self.committed.emit(self.shape)
        return changed

    def cancel_drag(self):
        """A drag going on put back as it was before the press (Esc). False: none going on."""
        if not self.busy():
            return False
        self.drag, self.moved, self.stroke = None, False, None
        self.shape = self.before
        self._frame()
        self.update()
        self.edited.emit(self.shape)  # (the barbs as they were)
        return True

    def keyPressEvent(self, event):
        if event.key() == QtCore.Qt.Key_Escape and self.cancel_drag():
            return
        if event.key() in (QtCore.Qt.Key_Delete, QtCore.Qt.Key_Backspace) and self.underMouse() and \
                self.remove_at(self.from_screen(self.mapFromGlobal(QtGui.QCursor.pos()))):
            return
        super(FeatherCanvas, self).keyPressEvent(event)

    def leaveEvent(self, event):
        if not self.busy() and self.hover is not None:
            self.hover = None
            self.update()
        super(FeatherCanvas, self).leaveEvent(event)

    def _edit(self, op, **args):
        text, made, changed = _core().feather_shape_edit(self.shape, op, **args)
        self.shape = text
        return made, changed

    def mousePressEvent(self, event):
        if not self.editable:
            return
        at = self.from_screen(event.pos())
        if event.button() == QtCore.Qt.RightButton:
            if self.busy():
                self.cancel_drag()  # (a right-click during a drag puts it back, as Esc)
            else:
                self.remove_at(at)
            return
        hit = _core().feather_shape_hit(self.shape, at, self.reach())
        part = hit["part"]
        self.drag, self.moved = None, False
        self.before = self.shape
        if event.button() != QtCore.Qt.LeftButton:
            return
        if not self.shape:
            if self.tool == "Outline":
                self.shape = _core().starter_feather_shape()
                self._frame()
                self.update()
                self.committed.emit(self.shape)
            return
        if part in ("outline_point", "flow_point", "notch", "down"):
            self.drag = hit
            if part == "notch":
                self.pick_notch(hit["index"])
            return
        if part == "outline_span" and self.tool == "Outline":
            left = len(_shape_dict(self.shape).get("left", []))
            index, _ = self._edit("add_outline_point", side=hit["side"], at=at)
            grew_left = len(_shape_dict(self.shape).get("left", [])) > left
            self.drag = {"part": "outline_point", "side": -1 if grew_left else 1, "index": index, "point": -1, "share": 0.0}
            self.moved = True
            self.edited.emit(self.shape)
        elif part == "outline_span" and self.tool == "Notch":
            index, _ = self._edit("add_notch", side=hit["side"], share=hit["share"])
            self.drag = {"part": "notch", "side": -1 if hit["side"] < 0 else 1, "index": index, "point": -1, "share": hit["share"]}
            self.pick_notch(index)
            self.moved = True
            self.edited.emit(self.shape)
        elif part == "none" and self.tool == "Flow":
            self.stroke = [at]
        elif part == "none" and self.tool == "Down":
            self._edit("set_down", along=at[0])
            self.drag = {"part": "down", "side": 0, "index": -1, "point": -1, "share": at[0]}
            self.moved = True
            self.edited.emit(self.shape)
        self.update()

    def mouseMoveEvent(self, event):
        at = self.from_screen(event.pos())
        if self.stroke is not None:
            self.stroke.append(at)
            self.update()
            return
        if self.drag is None:
            if self.editable:
                hover = _core().feather_shape_hit(self.shape, at, self.reach())
                part = hover["part"]
                hover = hover if part != "none" else None
                if hover != self.hover:
                    self.hover = hover
                    self.update()
                self.setCursor(QtCore.Qt.SizeAllCursor if part in ("outline_point", "flow_point", "notch", "down") else
                               QtCore.Qt.PointingHandCursor if part == "outline_span" else QtCore.Qt.CrossCursor)
            return
        d = self.drag
        if d["part"] == "outline_point":
            self._edit("move_outline_point", side=d["side"], index=d["index"], to=at)
        elif d["part"] == "flow_point":
            self._edit("move_flow_point", line=d["index"], point=d["point"], to=at)
        elif d["part"] == "notch":
            self._edit("move_notch", notch=d["index"], share=_core().feather_outline_share(self.shape, d["side"], at))
        elif d["part"] == "down":
            self._edit("set_down", along=at[0])
        self.moved = True
        self.update()
        self.edited.emit(self.shape)

    def mouseReleaseEvent(self, _event):
        if self.stroke is not None:
            stroke, self.stroke = self.stroke, None
            if len(stroke) >= 2:
                _, changed = self._edit("add_flow_line", stroke=stroke)
                if changed:
                    self.update()
                    self.committed.emit(self.shape)
            self.update()
            return
        changed = self.drag is not None and self.moved
        self.drag, self.moved = None, False
        if changed:
            self.committed.emit(self.shape)

    def wheelEvent(self, event):
        hit = _core().feather_shape_hit(self.shape, self.from_screen(event.pos()), self.reach()) if self.editable else None
        if not hit or hit["part"] != "notch" or event.angleDelta().y() == 0:
            event.ignore()
            return
        width = _shape_dict(self.shape)["notches"][hit["index"]].get("width", 0.04)
        self.pick_notch(hit["index"])
        self._edit("set_notch_width", notch=hit["index"], width=width + (0.01 if event.angleDelta().y() > 0 else -0.01))
        self.update()
        self.committed.emit(self.shape)
        event.accept()


class FeatherDesignerPanel(QtWidgets.QWidget):
    """The Feather Designer window (see the module)."""

    def __init__(self, parent=None):
        super(FeatherDesignerPanel, self).__init__(parent)
        self.setObjectName("groomLabFeatherDesigner")
        self.groom = None
        self.node = None
        self.designs = []
        self.by_maps = False  # the node picks by the designs' maps: no Share
        self.selected = -1
        self.shaft_length = 1.0
        self._filling = False
        self._stamp = None
        outer = QtWidgets.QHBoxLayout(self)
        pad = theme.px(10)
        outer.setContentsMargins(pad, pad, pad, pad)
        outer.setSpacing(theme.px(10))

        # ---- The canvas (left): its tools over it, what the tool does under it.
        left = QtWidgets.QVBoxLayout()
        left.setSpacing(theme.px(6))
        bar = QtWidgets.QHBoxLayout()
        bar.setSpacing(theme.px(4))
        group = QtWidgets.QButtonGroup(self)
        group.setExclusive(True)
        self.tools = {}
        for tool in TOOLS:
            b = widgets.chip(tool, HINTS[tool], checked=tool == "Outline", name="featherTool" + tool)
            group.addButton(b)
            b.clicked.connect(lambda _=False, k=tool: self.set_tool(k))
            bar.addWidget(b)
            self.tools[tool] = b
        bar.addStretch(1)
        self.mirror = QtWidgets.QCheckBox("Mirror")
        self.mirror.setObjectName("featherMirror")
        self.mirror.setToolTip("One vane drawn for both: the left mirrors the right (off: each drawn on its own, from a copy)")
        self.mirror.toggled.connect(lambda on: None if self._filling else self.set_mirror(on))
        bar.addWidget(self.mirror)
        trace = widgets.chip("Trace", "Draw the shape from the barbs the design's params grow", name="featherTrace")
        trace.clicked.connect(lambda *_: self.trace())
        bar.addWidget(trace)
        clear = widgets.chip("Clear", "No drawn shape: the design's params shape its barbs again", name="featherClear")
        clear.clicked.connect(lambda *_: self.clear_shape())
        bar.addWidget(clear)
        left.addLayout(bar)
        self.canvas = FeatherCanvas()
        self.canvas.edited.connect(self.show_preview)
        self.canvas.committed.connect(self.set_shape)
        left.addWidget(self.canvas, 1)
        # The picked notch's step (the Notch tool): how long it runs along the outline, and how much
        # narrower the vane is past it.
        self.notch_width = widgets.SoftSlider(0.04, 0.0, 0.2, minimum=0.0, maximum=0.5, decimals=3, key=None,
                                              label="Notch width")
        self.notch_width.setObjectName("featherNotchWidth")
        self.notch_width.setToolTip("How long the picked notch's step runs along the outline, a share of its length: 0 a sharp "
                                    "step (click a notch to pick it)")
        self.notch_width.dragged.connect(lambda v: None if self._filling else self.canvas.set_notch_width(v, done=False))
        self.notch_width.committed.connect(lambda v: None if self._filling else self.canvas.set_notch_width(v))
        left.addWidget(self.notch_width)
        self.notch_depth = widgets.SoftSlider(0.4, 0.0, 1.0, minimum=0.0, maximum=1.0, decimals=3, key=None,
                                              label="Notch depth")
        self.notch_depth.setObjectName("featherNotchDepth")
        self.notch_depth.setToolTip("How much narrower the vane is past the picked notch, a share of its barbs' length: 0 none")
        self.notch_depth.dragged.connect(lambda v: None if self._filling else self.canvas.set_notch_depth(v, done=False))
        self.notch_depth.committed.connect(lambda v: None if self._filling else self.canvas.set_notch_depth(v))
        left.addWidget(self.notch_depth)
        self.canvas.notch_picked.connect(lambda *_: self._fill_notch_width())
        self.hint = widgets.small_label(HINTS["Outline"], role="hint", wrap=True)
        self.hint.setObjectName("featherHint")
        left.addWidget(self.hint)
        outer.addLayout(left, 3)

        # ---- The side column (right): the node, its designs, the picked design.
        scroll = QtWidgets.QScrollArea()
        scroll.setObjectName("featherDesignerSide")
        widgets.drag_scroll(scroll)
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QtWidgets.QFrame.NoFrame)
        scroll.setHorizontalScrollBarPolicy(QtCore.Qt.ScrollBarAlwaysOff)
        scroll.setMinimumWidth(theme.px(280))
        scroll.setMaximumWidth(theme.px(360))
        inner = QtWidgets.QWidget()
        scroll.setWidget(inner)
        side = QtWidgets.QVBoxLayout(inner)
        side.setContentsMargins(0, 0, theme.px(4), 0)
        side.setSpacing(theme.px(10))
        title = QtWidgets.QLabel("Feather Designer")
        title.setProperty("role", "title")
        side.addWidget(title)

        node_block = widgets.Block("Grow Feathers")
        self.nodes = QtWidgets.QComboBox()
        self.nodes.setObjectName("featherDesignsNode")
        self.nodes.setToolTip("The Grow Feathers node whose designs are drawn (Add > Feathers makes one)")
        self.nodes.currentIndexChanged.connect(lambda *_: None if self._filling else self.pick_node(self.nodes.currentText()))
        node_block.labeled("Node", self.nodes)
        side.addWidget(node_block)

        designs_block = widgets.Block("Designs", actions=(
            widgets.glyph_button("plus", "Add a plain feather, the next ID: make it your own with its parts below "
                                 "(no feathers yet: grows them on the groom)",
                                 lambda *_: self.add_design()),
            widgets.glyph_button("delete", "Remove this design (its shafts grow none)", lambda *_: self.remove_design())))
        for b, name in zip((designs_block.head.itemAt(i).widget() for i in range(1, 3)),
                           ("featherDesignAdd", "featherDesignRemove")):
            b.setObjectName(name)
        self.list = QtWidgets.QListWidget()
        self.list.setObjectName("featherDesigns")
        self.list.setProperty("role", "rows")
        self.list.currentRowChanged.connect(lambda row: None if self._filling or row < 0 else self.pick_design(row))
        designs_block.add(self.list)
        self.empty = widgets.EmptyState("layers", "No feathers yet",
                                        "Click + to grow feathers on the groom: a Grow Feathers node, a Feather Design node wired into it for each design. They are drawn here.")
        designs_block.add(self.empty)
        self.item = widgets.ItemBox()
        self.item.setObjectName("featherDesignBox")
        self.name = QtWidgets.QLineEdit()
        self.name.setObjectName("featherDesignName")
        self.name.setToolTip("The design's name: its Feather Design node's")
        self.name.editingFinished.connect(self._name_edited)
        name_row, _ = widgets.field_row("Name", self.name)
        self.item.add(name_row)
        self.id_label = widgets.small_label("", role="hint")
        self.id_label.setObjectName("featherDesignId")
        self.id_label.setToolTip("The ID a shaft's featherDesign channel holds to grow this design")
        self.item.add(self.id_label)
        self.share = widgets.SoftSlider(1.0, 0.0, 5.0, minimum=0.0, maximum=1000.0, decimals=2, key=None, label="Share")
        self.share.setObjectName("featherDesignShare")
        self.share.setToolTip("How many of the shafts the node picks for this design grow it, against the others' shares")
        self.share.committed.connect(lambda v: None if self._filling else self.set_share(v))
        self.item.add(self.share)
        paint = widgets.chip("Paint where it grows",
                             "Paint where this design grows on the groom (the node then picks by the designs' maps). The designs are layers in the list's order: the first is the base, everywhere until painted over; painting a design shows it over the ones before it and lowers the ones after. Ctrl paints it away.",
                             name="featherDesignPaint")
        paint.clicked.connect(lambda *_: self.paint_design())
        self.item.add(paint)
        self.start = QtWidgets.QComboBox()
        self.start.setObjectName("featherDesignStartFrom")
        self.start.setToolTip("Set every part of this design from a feather preset (its drawing stays): a start to make it your own")
        self.start.addItem("Pick a feather...")
        self.start.addItems(_api().feather_designs())
        self.start.activated.connect(self._start_picked)
        start_row, _ = widgets.field_row("Start from", self.start)
        self.item.add(start_row)
        designs_block.add(self.item)
        side.addWidget(designs_block)

        # The picked design's parts, a block each (_fill_parts builds them).
        self.parts = QtWidgets.QWidget()
        self.parts.setObjectName("featherDesignParts")
        self.part_column = QtWidgets.QVBoxLayout(self.parts)
        self.part_column.setContentsMargins(0, 0, 0, 0)
        self.part_column.setSpacing(theme.px(10))
        self.part_blocks = {}  # group -> its Block
        self.fields = []  # (control, its widget), in order
        side.addWidget(self.parts)
        self.parts_hint = widgets.small_label(
            "This design is a graph of its own: edit it in the Graph Editor (Start from makes it a feather with parts)",
            role="hint", wrap=True)
        self.parts_hint.setObjectName("featherDesignPartsHint")
        side.addWidget(self.parts_hint)
        self.status = widgets.StatusLabel()
        self.status.setObjectName("featherDesignerStatus")
        side.addWidget(self.status)
        side.addStretch(1)
        outer.addWidget(scroll, 2)
        theme.style(self)
        widgets.guard_wheel(self)
        # The groom's graph changed elsewhere (an undo, the Graph Editor): filled again.
        self._timer = QtCore.QTimer(self)
        self._timer.setInterval(400)
        self._timer.timeout.connect(self._poll)
        self._timer.start()
        # Maya's Undo and Redo with their keys taken while the focus is in the window (Qt widgets
        # would otherwise keep Ctrl+Z from Maya's hotkeys), as the Graph Editor takes them.
        self._shortcuts = []
        for keys, redo in ((("Ctrl+Z",), False), (("Ctrl+Y", "Ctrl+Shift+Z"), True)):
            for key in keys:
                shortcut = qt.QShortcut(QtGui.QKeySequence(key), self)
                shortcut.setContext(QtCore.Qt.WidgetWithChildrenShortcut)
                shortcut.activated.connect(lambda r=redo: self.step_history(r))
                shortcut.activatedAmbiguously.connect(lambda r=redo: self.step_history(r))
                self._shortcuts.append(shortcut)
        self.refresh()

    # ---- Filling

    def step_history(self, redo=False):
        """Maya's undo (redo): the designs follow at once."""
        if self.canvas.busy():
            return False
        from maya import cmds
        try:
            if redo:
                cmds.redo()
            else:
                cmds.undo()
        except RuntimeError:
            return False
        self.refresh()
        return True

    def _poll(self):
        if not self.isVisible() or self.canvas.busy():
            return
        from groomlab.ui import groom_watch
        groom = _groom()
        stamp = (groom, groom_watch.stamp(groom, ["graph"]) if groom else None)
        if stamp != self._stamp:
            self.refresh()

    def refresh(self):
        """Filled again from the current groom: the node and design picked stay when they still are."""
        if self.canvas.busy():
            return
        from groomlab.ui import groom_watch
        self.groom = _groom()
        self._stamp = (self.groom, groom_watch.stamp(self.groom, ["graph"]) if self.groom else None)
        api = _api()
        nodes = api.feather_designs_nodes(self.groom) if self.groom else []
        if self.node not in nodes:
            self.node = nodes[0] if nodes else None
        picked = self.designs[self.selected]["name"] if 0 <= self.selected < len(self.designs) else None
        self.designs = api.feather_designs_in(self.groom, self.node) if self.node else []
        self.by_maps = bool(self.node) and api.feather_designs_pick_by(self.groom, self.node) == "maps"
        self.shaft_length = api.feather_shaft_length(self.groom, self.node) if self.node else 1.0
        self.selected = 0 if self.designs else -1
        self._filling = True
        try:
            self.nodes.clear()
            self.nodes.addItems(nodes)
            if self.node:
                self.nodes.setCurrentIndex(nodes.index(self.node))
            self.list.clear()
            for i, d in enumerate(self.designs):
                self.list.addItem("%d  %s" % (d["id"], d["name"]))
                if d["name"] == picked:
                    self.selected = i
            if self.selected >= 0:
                self.list.setCurrentRow(self.selected)
            rows = max(1, min(len(self.designs), 8))
            self.list.setFixedHeight(rows * max(theme.px(18), self.list.sizeHintForRow(0)) + 2 * self.list.frameWidth() + 4)
        finally:
            self._filling = False
        self.empty.setVisible(not nodes)
        self.list.setVisible(bool(nodes))
        self._fill_design()

    def _fill_design(self):
        any_design = 0 <= self.selected < len(self.designs)
        self.item.setVisible(any_design)
        self.canvas.set_editable(any_design)
        shape = ""
        self._filling = True
        try:
            if any_design:
                d = self.designs[self.selected]
                self.name.setText(d["name"])
                self.item.title.setText(d["name"])
                self.id_label.setText("ID %d: the shafts whose featherDesign is %d grow it" % (d["id"], d["id"]))
                self.share.setValue(d["weight"])
                self.share.setVisible(not self.by_maps)  # (picking by maps reads no shares)
                shape = _api().feather_design_shape(self.groom, self.node, d["name"]) or ""
            self.mirror.setChecked(not shape or _core().feather_shape_mirrored(shape))
            self.mirror.setEnabled(any_design and bool(shape))
        finally:
            self._filling = False
        self.canvas.set_shape(shape)
        self._fill_notch_width()
        if any_design:
            self.show_preview(shape)
        else:
            self.canvas.set_preview({"lines": [], "kinds": [], "colors": [], "error": ""})
        self._fill_parts()

    # ---- The parts

    def _fill_parts(self):
        """The parts' controls from the picked design (built again only when its controls are others:
        every standard design has the same)."""
        params = self.designs[self.selected]["params"] if 0 <= self.selected < len(self.designs) else None
        core = _core()
        standard = bool(params) and core.is_standard_feather_design(params)
        controls = core.feather_design_controls(params, self.shaft_length) if standard else []
        self.parts.setVisible(standard)
        self.parts_hint.setVisible(bool(params) and not standard)
        if not standard:
            return
        if [c["name"] for c in controls] != [c["name"] for c, _ in self.fields]:
            self._build_parts(controls)
        self._filling = True
        try:
            for c, (_, w) in zip(controls, self.fields):
                v = c["value"]
                if isinstance(w, widgets.SoftSlider):
                    if c["soft_min"] is not None and c["soft_max"] is not None and c["soft_max"] > c["soft_min"]:
                        w.setRange(c["soft_min"], c["soft_max"])
                    w.setValue(float(v))
                elif isinstance(w, QtWidgets.QCheckBox):
                    w.setChecked(bool(v))
                elif isinstance(w, QtWidgets.QComboBox):
                    w.setCurrentIndex(max(0, w.findText(v)))
                elif isinstance(w, widgets.ColorSwatch):
                    w.set_color(v)
                elif isinstance(w, widgets.RampEditor):
                    w.setValue(v)
        finally:
            self._filling = False

    def _build_parts(self, controls):
        for block in self.part_blocks.values():
            block.hide()
            block.deleteLater()  # (not now: a control's own signal may be running)
        self.part_blocks, self.fields = {}, []
        for c in controls:
            block = self.part_blocks.get(c["group"])
            if block is None:
                block = widgets.Block(c["group"], name="featherPart" + c["group"])
                block.set_foldable("featherDesigner/" + c["group"])
                self.part_column.addWidget(block)
                self.part_blocks[c["group"]] = block
            name, kind, tip = c["name"], c["kind"], c["description"]
            if kind in ("float", "int"):
                lo = c["soft_min"] if c["soft_min"] is not None else (c["min"] if c["min"] is not None else 0.0)
                hi = c["soft_max"] if c["soft_max"] is not None else (c["max"] if c["max"] is not None else 1.0)
                if hi <= lo:
                    hi = lo + 1.0
                decimals = 0 if kind == "int" else 4 if c["unit"] == "length" else 1 if c["unit"] in ("degrees", "angle") else 2
                w = widgets.SoftSlider(float(c["value"]), lo, hi, integer=kind == "int", minimum=c["min"], maximum=c["max"],
                                       decimals=decimals, key=None, label=c["label"])
                w.dragged.connect(lambda v, n=name, i=kind == "int": None if self._filling else self._preview_part(n, int(round(v)) if i else v))
                w.committed.connect(lambda v, n=name, i=kind == "int": None if self._filling else self.set_part(n, int(round(v)) if i else v))
                block.add(w)
            elif kind == "bool":
                w = QtWidgets.QCheckBox(c["label"])
                w.toggled.connect(lambda on, n=name: None if self._filling else self.set_part(n, bool(on)))
                block.add(w)
            elif kind == "choice":
                w = QtWidgets.QComboBox()
                w.addItems(c["choices"])
                w.activated.connect(lambda _i, n=name, cb=w: None if self._filling else self.set_part(n, cb.currentText()))
                block.labeled(c["label"], w)
            elif kind == "color":
                w = widgets.ColorSwatch(c["value"])
                w.picked.connect(lambda rgb, n=name: None if self._filling else self.set_part(n, list(rgb)))
                block.labeled(c["label"], w)
            elif kind == "ramp":
                # A curve root to tip (Angle along, Curl along...): a drag shows its barbs as it goes.
                block.add(widgets.small_label(c["label"]))
                w = widgets.RampEditor(c["value"])
                w.dragged.connect(lambda v, n=name: None if self._filling else self._preview_part(n, v))
                w.committed.connect(lambda v, n=name: None if self._filling else self.set_part(n, v))
                block.add(w)
            else:
                continue
            w.setObjectName("featherPart_" + name)
            w.setToolTip(tip)
            self.fields.append((c, w))
        widgets.guard_wheel(self.parts)

    def part_control(self, control):
        """The control's widget in the parts (None: none)."""
        return next((w for c, w in self.fields if c["name"] == control), None)

    def _preview_part(self, control, value):
        """A drag's barbs: the design as it would be with `control` at `value`."""
        if not 0 <= self.selected < len(self.designs):
            return
        try:
            params = _core().with_feather_design_value(self.designs[self.selected]["params"], control, value)
        except (RuntimeError, ValueError):
            return  # (a value it refuses: the release says why)
        self.canvas.set_preview(_core().feather_design_preview(params, self.canvas.shape or "", self.shaft_length))

    def show_preview(self, shape):
        if not 0 <= self.selected < len(self.designs):
            return
        preview = _core().feather_design_preview(self.designs[self.selected]["params"], shape or "", self.shaft_length)
        if preview["error"]:
            self.status.setText("The design grows nothing to show: %s" % preview["error"])
        self.canvas.set_preview(preview)

    def set_tool(self, tool):
        self.tools[tool].setChecked(True)
        self.canvas.set_tool(tool)
        self.hint.setText(HINTS[tool])
        self._fill_notch_width()

    def _fill_notch_width(self):
        notches = _shape_dict(self.canvas.shape).get("notches", [])
        shown = self.canvas.tool == "Notch" and 0 <= self.canvas.picked_notch < len(notches)
        self.notch_width.setVisible(shown)
        self.notch_depth.setVisible(shown)
        if shown:
            was, self._filling = self._filling, True
            try:
                self.notch_width.setValue(notches[self.canvas.picked_notch].get("width", 0.04))
                self.notch_depth.setValue(notches[self.canvas.picked_notch].get("depth", 0.4))
            finally:
                self._filling = was

    # ---- What the controls do (scripts and tests call them too); False when they cannot

    def _design(self):
        return self.designs[self.selected]["name"] if 0 <= self.selected < len(self.designs) else None

    def _run(self, what, fn):
        try:
            result = fn()
        except (RuntimeError, ValueError) as e:
            self.status.setText("Can't %s: %s" % (what, str(e).strip()))
            return None, False
        self.status.setText("")
        return result, True

    def pick_node(self, node):
        if self.groom and node not in _api().feather_designs_nodes(self.groom):
            # A Feather Design node: the Grow Feathers node it is wired into, it picked.
            grower = _api().feather_design_grower(self.groom, node)
            if grower and self.pick_node(grower):
                names = [d["name"] for d in self.designs]
                if node in names:
                    self.pick_design(names.index(node))
                return True
        if not self.groom or node not in _api().feather_designs_nodes(self.groom):
            self.status.setText("No Grow Feathers node %s" % node)
            return False
        self.node, self.designs, self.selected = node, [], -1
        self.refresh()
        return True

    def pick_design(self, index):
        if not 0 <= index < len(self.designs):
            return False
        if index != self.selected:
            self.canvas.pick_notch(-1)  # (another design's notches)
        self.selected = index
        if self.list.currentRow() != index:
            self._filling = True
            self.list.setCurrentRow(index)
            self._filling = False
        self.status.setText("")
        self._fill_design()
        return True

    def set_shape(self, shape):
        """The picked design's drawn shape (text; '' none: its params shape it)."""
        design = self._design()
        if not design:
            self.status.setText("Pick a design to draw")
            return False
        _, ok = self._run("shape the design", lambda: _api().set_feather_design_shape(self.groom, self.node, design, shape or ""))
        self.refresh()
        return ok

    def trace(self):
        if not self._design():
            return False
        shape = _core().trace_feather_design(self.designs[self.selected]["params"], length=self.shaft_length)
        if not shape:
            self.status.setText("The design's params grow no vane barbs to trace")
            return False
        return self.set_shape(shape)

    def clear_shape(self):
        return self.set_shape("")

    def set_mirror(self, mirrored):
        if not self.canvas.shape:
            return False
        text, _, _ = _core().feather_shape_edit(self.canvas.shape, "set_mirrored", mirrored=bool(mirrored))
        return self.set_shape(text)

    def add_design(self, preset=None):
        """A design from feather preset `preset` (None: a plain feather), the next ID."""
        if not self.groom:
            self.status.setText("No groom to add feathers to")
            return False
        if not self.node:
            # No feathers yet: Add > Feathers with this design (scattered shafts shaped by the guides,
            # a Grow Feathers node and its Feather Design node, merged with the hair), one undo step.
            design = preset or "plain"
            made, ok = self._run("add feathers", lambda: _api().add_feathers(self.groom, design))
            if not ok:
                return False
            self.refresh()
            self.pick_node(made["designs"][0])
            self.pick_design(0)
            self.status.setText("Added feathers: %s" % design)
            return True
        made, ok = self._run("add the design", lambda: _api().add_feather_design(self.groom, self.node, preset))
        if not ok:
            return False
        self.designs = [{"name": made}]
        self.selected = 0  # (refresh picks it by name)
        self.refresh()
        self.status.setText("Added the design %s" % made)
        return True

    def remove_design(self):
        design = self._design()
        if not design:
            return False
        index = self.selected
        _, ok = self._run("remove the design", lambda: _api().remove_feather_design(self.groom, self.node, design))
        if ok:
            self.designs, self.selected = [], -1
            self.refresh()
            self.pick_design(max(0, min(index - 1, len(self.designs) - 1)))
        return ok

    def rename_design(self, name):
        design = self._design()
        if not design:
            return False
        given, ok = self._run("rename the design", lambda: _api().rename_feather_design(self.groom, self.node, design, name))
        if ok:
            self.designs[self.selected]["name"] = given  # (refresh keeps the pick by name)
        self.refresh()
        return ok

    def _name_edited(self):
        name = self.name.text().strip()
        if not self._filling and self._design() and name and name != self._design():
            self.rename_design(name)

    def paint_design(self):
        """The Paint brush on the picked design's map (every host's Paint on a setting: the node
        picking by maps), where it grows over the designs before it; Ctrl paints it away."""
        design = self._design()
        if not design or not self.groom:
            return False
        # The Grow Feathers node's map<id> for it, a Map node of the map (<design>Map) wired in: seen
        # in the graph, and the node picking by the designs' maps.
        param = self.designs[self.selected]["map_param"]
        name, ok = self._run("paint the design", lambda: _api().paint_param(self.groom, self.node, param, kind="vertices",
                                                                             name=design + "Map", map_node=True))
        if ok:
            # The Groom Tools' Paint tab on the design's map, as the Graph Editor's Paint does: the
            # brush and the list show the map being painted, not the one picked before.
            from groomlab.ui import palette
            palette.show(tab="paint")
            palette.select_map(name)
            self.status.setText("Painting where %s grows: Ctrl paints it away" % design)
        self.refresh()
        return ok

    def set_part(self, control, value):
        """The picked design's control `control` (feather_design_controls' name) set to `value`."""
        design = self._design()
        if not design:
            return False
        _, ok = self._run("set " + control, lambda: _api().set_feather_design_value(self.groom, self.node, design, control, value))
        self.refresh()
        return ok

    def start_from(self, preset):
        """Every part of the picked design set from feather preset `preset`, its drawing kept."""
        design = self._design()
        if not design:
            self.status.setText("Pick a design to start")
            return False
        _, ok = self._run("start from " + preset, lambda: _api().start_feather_design_from(self.groom, self.node, design, preset))
        self.refresh()
        if ok:
            self.status.setText("Started %s from %s: its parts are yours to change" % (design, preset))
        return ok

    def _start_picked(self, index):
        if self._filling or index <= 0:
            return
        preset = self.start.itemText(index)
        self.start.setCurrentIndex(0)
        self.start_from(preset)

    def set_share(self, share):
        design = self._design()
        if not design:
            return False
        _, ok = self._run("set the share", lambda: _api().set_feather_design_weight(self.groom, self.node, design, share))
        self.refresh()
        return ok


def show(node=None):
    """Open (or raise) the Feather Designer on the current groom; `node` picked when given."""
    global _window
    from maya.app.general.mayaMixin import MayaQWidgetBaseMixin

    class MayaFeatherDesignerPanel(MayaQWidgetBaseMixin, FeatherDesignerPanel):
        pass

    if _window is not None and not widgets.alive(_window):
        _window = None
    if _window is None:
        _window = MayaFeatherDesignerPanel()
        _window.setWindowTitle("GroomLab Feather Designer")
        _window.setWindowIcon(widgets.icon("logo"))
        _window.setWindowFlags(_window.windowFlags() | QtCore.Qt.Window)
        _window.resize(theme.px(940), theme.px(680))
        widgets.remember_geometry(_window, "featherDesigner")
        widgets.at_exit(_close_at_exit)
    else:
        _window.refresh()
    if node:
        _window.pick_node(node)
    _window.show()
    _window.raise_()
    return _window


def window():
    """The open Feather Designer, or None."""
    return _window if _window is not None and widgets.alive(_window) and _window.isVisible() else None


def _close_at_exit():
    global _window
    w, _window = _window, None
    if w is not None and widgets.alive(w):
        widgets.dispose(w)
