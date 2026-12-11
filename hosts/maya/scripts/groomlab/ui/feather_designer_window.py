# SPDX-License-Identifier: Apache-2.0
"""The Feather Designer (GroomLab > Utilities > Feather Designer..., or Feather Designer... on a
Feather Designs node's actions; issue 178): a feather drawn flat, its barbs growing live inside the
drawing. A plain window over Maya, never modal, on the current groom (groomlab.active_groom), as
the app's (hosts/app/src/feather_designer_window.h) is.

Left, the canvas: the shaft up the middle (root at the bottom), the picked design's barbs as it
grows them on one shaft, and its drawn shape over them. The core says what a press hits and makes
every edit (feather_designer.h, through groomlab_core's feather_shape_hit / feather_shape_edit), so
the canvas edits as the app's does: Outline (drag a handle; click the outline to add one,
right-click a handle to remove it; on a design with no drawn shape a click starts one), Flow (draw
a stroke out from the shaft), Notch (click the outline; drag it along, the wheel widens it), Down
(click or drag the line). Right-click, or Delete over it, removes what is under the pointer (lit).
Mirror, Trace, Clear. Every drag shows its barbs as it goes and is one undo step when released; Esc
puts a drag back. Ctrl+Z and Ctrl+Shift+Z in the window are Maya's Undo and Redo.

Right: the Feather Designs node, its designs (+ from a feather preset, the bin removes one), the
picked design's name and share.

    from groomlab.ui import feather_designer_window
    feather_designer_window.show()
"""

import json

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
    "Notch": "Click the outline for a notch, a V gap between the barbs; drag it along, the wheel over it widens it, "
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

    def __init__(self, parent=None):
        super(FeatherCanvas, self).__init__(parent)
        self.setObjectName("featherCanvas")
        self.setMinimumSize(theme.px(280), theme.px(360))
        self.setMouseTracking(True)
        self.shape = ""
        self.preview = {"lines": [], "kinds": [], "colors": [], "error": ""}
        self.tool = "Outline"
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
        self._frame()
        self.update()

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
                    r = 6.0 if on else 4.0
                    p.drawRect(QtCore.QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r))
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
                on = self._lit("notch", ni)
                side = -1 if n.get("side", 1) < 0 else 1
                at = core.feather_outline_point(self.shape, side, n.get("at", 0.5))
                c = self.to_screen((at[0], at[1] * side))
                w = max(5.0, n.get("width", 0.04) * self.scale() * 0.5)
                v = QtGui.QPainterPath(c + QtCore.QPointF(side * 7.0, -w))
                v.lineTo(c - QtCore.QPointF(side * 3.0, 0.0))
                v.lineTo(c + QtCore.QPointF(side * 7.0, w))
                p.setPen(QtGui.QPen(notch, 3.4 if on else 2.2, QtCore.Qt.SolidLine, QtCore.Qt.RoundCap, QtCore.Qt.RoundJoin))
                p.setBrush(QtCore.Qt.NoBrush)
                p.drawPath(v)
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

        node_block = widgets.Block("Feather Designs")
        self.nodes = QtWidgets.QComboBox()
        self.nodes.setObjectName("featherDesignsNode")
        self.nodes.setToolTip("The Feather Designs node whose designs are drawn (Add > Feathers makes one)")
        self.nodes.currentIndexChanged.connect(lambda *_: None if self._filling else self.pick_node(self.nodes.currentText()))
        node_block.labeled("Node", self.nodes)
        side.addWidget(node_block)

        designs_block = widgets.Block("Designs", actions=(
            widgets.glyph_button("plus", "Add a design from the feather preset picked under the list: the next ID",
                                 lambda *_: self.add_design(self.presets.currentText())),
            widgets.glyph_button("delete", "Remove this design (its shafts grow none)", lambda *_: self.remove_design())))
        for b, name in zip((designs_block.head.itemAt(i).widget() for i in range(1, 3)),
                           ("featherDesignAdd", "featherDesignRemove")):
            b.setObjectName(name)
        self.list = QtWidgets.QListWidget()
        self.list.setObjectName("featherDesigns")
        self.list.setProperty("role", "rows")
        self.list.currentRowChanged.connect(lambda row: None if self._filling or row < 0 else self.pick_design(row))
        designs_block.add(self.list)
        self.empty = widgets.EmptyState("layers", "No Feather Designs node",
                                        "Add > Feathers grows feathers from a Feather Designs node: its designs are drawn here.")
        designs_block.add(self.empty)
        self.presets = QtWidgets.QComboBox()
        self.presets.setObjectName("featherDesignPreset")
        self.presets.addItems(_api().feather_designs())
        self.presets.setToolTip("The feather preset a design added starts from")
        designs_block.labeled("Add from", self.presets)
        self.item = widgets.ItemBox()
        self.item.setObjectName("featherDesignBox")
        self.name = QtWidgets.QLineEdit()
        self.name.setObjectName("featherDesignName")
        self.name.setToolTip("The design's name (its nodes inside the Feather Designs node are named after it)")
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
        designs_block.add(self.item)
        side.addWidget(designs_block)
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
        if any_design:
            self.show_preview(shape)
        else:
            self.canvas.set_preview({"lines": [], "kinds": [], "colors": [], "error": ""})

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
        if not self.groom or node not in _api().feather_designs_nodes(self.groom):
            self.status.setText("No Feather Designs node %s" % node)
            return False
        self.node, self.designs, self.selected = node, [], -1
        self.refresh()
        return True

    def pick_design(self, index):
        if not 0 <= index < len(self.designs):
            return False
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

    def add_design(self, preset):
        if not self.groom or not self.node:
            self.status.setText("No Feather Designs node to add to (Add > Feathers makes one)")
            return False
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
        _, ok = self._run("paint the design", lambda: _api().paint_param(self.groom, self.node, design + "Map", kind="vertices"))
        if ok:
            self.status.setText("Painting where %s grows: Ctrl paints it away" % design)
        self.refresh()
        return ok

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
