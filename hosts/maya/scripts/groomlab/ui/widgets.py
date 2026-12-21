# SPDX-License-Identifier: Apache-2.0
"""Shared widgets for GroomLab's panels (Qt: groomlab.ui.qt).

SoftSlider: a number as a fill field (its label inside, filled by where the
value is in a soft range; drag to scrub, click to type). The range is guessed
from the value (0-1 for fractions, a round number above larger values); typing
a value outside it stretches the range to reach it, and the right-click menu
fits or resets it. Ranges set there are remembered per key (for example
"Clump.strength") across Maya sessions.

icon(name): a GroomLab icon, in the theme's colors (see ICON_GROUPS).
theme_menu(parent): the Theme menu (pick, make, reload, open the folder).
"""

import json
import math
import os

from groomlab.ui import qt
from groomlab.ui.qt import QtCore, QtGui, QtWidgets

ICON_DIR = os.path.normpath(os.path.join(os.path.dirname(__file__), os.pardir, os.pardir, os.pardir, "icons"))
RANGES_VAR = "groomLabSoftRanges"
_ranges = None  # key -> [lo, hi], loaded from the optionVar on first use
FOLDED_VAR = "groomLabFoldedBlocks"
_folded = None  # the folded blocks' keys (Block.set_foldable), loaded from the optionVar on first use


def folded_blocks():
    """The keys of the tool-card blocks folded away (Block.set_foldable), this session or an
    earlier one (an optionVar in Maya's prefs)."""
    global _folded
    if _folded is None:
        _folded = set()
        try:
            from maya import cmds
            if cmds.optionVar(exists=FOLDED_VAR):
                _folded = set(json.loads(cmds.optionVar(query=FOLDED_VAR)) or [])
        except Exception:
            _folded = set()
    return _folded


def _save_folded():
    try:
        from maya import cmds
        cmds.optionVar(stringValue=(FOLDED_VAR, json.dumps(sorted(folded_blocks()))))
    except Exception:
        pass


# Icons are drawn with placeholder colors (tools/make_icons.py) that the theme
# replaces: each tool group has its color (theme "icons": {group: color}), a
# darker shade and a lighter tint of it; "ink" is hair and neutral parts.
ICON_GROUPS = {
    "create": ("place", "draw", "roots", "clone", "part", "flow"),
    "shape": ("comb", "slide", "smooth", "lift", "twist", "attract", "shape"),  # "shape": the Tube brush
    "trim": ("cut", "length", "lengths", "erase"),
    "paint": ("paint", "freeze", "invert", "unfreeze", "select"),  # the guide tools share one color
}
FREEZE_ICONS = ("freeze", "invert", "unfreeze")  # their own color when the theme has icons.freeze
PLACEHOLDERS = {"main": "#3D7EFF", "shade": "#1F4FB3", "tint": "#A8C7FF", "ink": "#F2F2F5", "shine": "#FFFFFF",
                "red": "#FF4D50", "yellow": "#FFC53E", "blue": "#2F7BF7", "emerald": "#2ECC90"}
_svg_cache = {}


# ---------------------------------------------------------------------------
# Small screens: a window opens within the screen it is on (QScreen.availableGeometry: a 1366x768
# laptop, or 1920x1080 with Maya's UI at 125-150%, has less room than GroomLab's defaults ask).

def available_geometry(widget=None):
    """(x, y, width, height) of the usable area of the screen `widget` is on, else Maya's main
    window's, else the primary screen's; None without a screen."""
    screen = None
    for w in (widget, _maya_main_window()):
        if w is None:
            continue
        try:
            screen = w.screen() if hasattr(w, "screen") else None
        except RuntimeError:
            screen = None
        if screen is None and hasattr(QtGui.QGuiApplication, "screenAt"):
            try:
                screen = QtGui.QGuiApplication.screenAt(w.mapToGlobal(w.rect().center()))
            except RuntimeError:
                screen = None
        if screen is not None:
            break
    if screen is None:
        screen = QtGui.QGuiApplication.primaryScreen()
    if screen is None:
        return None
    g = screen.availableGeometry()
    return (g.x(), g.y(), g.width(), g.height())


def _maya_main_window():
    try:
        from maya import OpenMayaUI
        pointer = OpenMayaUI.MQtUtil.mainWindow()
        return qt.wrap_instance(pointer, QtWidgets.QWidget) if pointer else None
    except Exception:  # standalone, a stand-in Maya, no Qt binding for the pointer
        return None


def fit_size(width, height, available, share=0.9, minimum=(480, 320)):
    """(width, height) no larger than `share` of `available` ((x, y, w, h), None: as asked) and
    no smaller than `minimum` unless the screen itself is."""
    if not available:
        return int(width), int(height)
    room_w, room_h = available[2], available[3]
    w = min(int(width), int(room_w * share))
    h = min(int(height), int(room_h * share))
    return min(max(w, minimum[0]), room_w), min(max(h, minimum[1]), room_h)


def fit_to_screen(widget, width, height, share=0.9):
    """Resize `widget` to (width, height) fitted to its screen (fit_size); returns the size."""
    size = fit_size(width, height, available_geometry(widget), share)
    widget.resize(*size)
    return size


def crowds_screen(size, available, share=(0.72, 0.62)):
    """Whether a floating window of `size` would cover so much of the screen (more than `share` of
    its width or height) that the viewport behind it could not be seen: better docked then."""
    if not available:
        return False
    return size[0] > available[2] * share[0] or size[1] > available[3] * share[1]


def alive(widget):
    """False once Qt has deleted the widget under its Python wrapper (a dock closed without
    closeEvent, a workspace change): callbacks and scriptJobs check it before touching the widget."""
    return qt.shiboken.isValid(widget)


def scroll_when_laid_out(bar, value, still=None, follow_ms=0):
    """Scroll bar `bar` to `value` once what was just shown is laid out: its range only grows to
    `value` when Qt lays the new widgets out, after this event. `still()` false (the content gone or
    changed again meanwhile) stops it. Moved meanwhile by anything but the user (the focus passed on
    down the panel): back. Followed until the range reaches `value`, the user scrolls, or
    the next event (`follow_ms`: kept there that long, for content that fills in over a few events,
    unless the user scrolls); after that
    the user's own scrolling and later growth are theirs. Returns pending(): `value` while it is
    still being followed, else None (where the bar is meant to be, not where it is on the way)."""
    following = [True]

    def pending():
        return value if following[0] else None

    if value <= 0 and not follow_ms:
        bar.setValue(bar.minimum())  # (the top: there whatever is laid out)
        following[0] = False
        return pending

    def done(*_):
        if not following[0]:
            return
        following[0] = False
        for signal, slot in ((bar.rangeChanged, apply), (bar.valueChanged, apply), (bar.actionTriggered, done)):
            try:
                signal.disconnect(slot)
            except (RuntimeError, TypeError):
                pass

    def apply(*_):
        if not following[0]:
            return
        if not alive(bar) or (still is not None and not still()):
            done()
            return
        bar.setValue(min(value, bar.maximum()))
        if bar.maximum() >= value and not follow_ms:
            done()  # (followed a while: kept there through the card's later layouts too)

    def run():
        try:
            apply()
            done()
        except RuntimeError:  # (the panel went away meanwhile)
            pass

    bar.rangeChanged.connect(apply)
    # Moved by anything but the user (the focus passed on to a field further down, a layout): back
    # (issue #47's snap); the user's own scrolling (wheel, drag, keys: an action) is theirs.
    bar.valueChanged.connect(apply)
    bar.actionTriggered.connect(done)
    apply()
    QtCore.QTimer.singleShot(follow_ms, run)
    return pending


class busy(object):
    """While a window's long action runs (Generate, Transfer, Bake Maps...): its buttons disabled, the
    wait cursor, and `text` in its status label, repainted before the work starts. Everything back
    after, whatever happens.

        with widgets.busy([self.generate_button], self.message, "Generating the guides..."):
            ...
    """

    def __init__(self, buttons=(), label=None, text=None):
        self.buttons = [b for b in buttons if b is not None]
        self.label, self.text = label, text
        self.was = []

    def __enter__(self):
        self.was = [b.isEnabled() for b in self.buttons]
        for b in self.buttons:
            b.setEnabled(False)
        if self.label is not None and self.text:
            self.label.setText(self.text)
            self.label.repaint()
        QtWidgets.QApplication.setOverrideCursor(QtCore.Qt.WaitCursor)
        # Paint the disabled buttons and the text now: the work holds the event loop.
        QtWidgets.QApplication.processEvents(QtCore.QEventLoop.ExcludeUserInputEvents)
        return self

    def __exit__(self, *_exc):
        QtWidgets.QApplication.restoreOverrideCursor()
        for b, on in zip(self.buttons, self.was):
            if alive(b):
                b.setEnabled(on)
        return False


def repolish(widget):
    """Apply the theme's style sheet to `widget` again: after a dynamic property its rules select
    on changed (role, done). Setting the style sheet again is Qt's way to have it recomputed.

    Not widget.style().unpolish/polish: under a style sheet, style() is Qt's own QStyleSheetStyle,
    and PySide keeps its wrapper alive from the widget's (a "__style__" reference). shiboken's
    exit-time cleanup, which walks every wrapper still alive when Maya quits, frees that style
    wrapper's C++ pointers when it reaches it first and then crashes reading them again through
    the widget's reference."""
    widget.setStyleSheet(widget.styleSheet())


def shrinkable(root):
    """Let the fields under `root` shrink with a narrow panel instead of pushing it wider than its
    view (where the right side would be cut off): spin boxes (their width otherwise fits the
    largest number of their range), sliders, drop-downs (their longest entry) and ramps get small
    minimum widths; a field of a fixed width keeps it."""
    def free(w):
        return w.minimumWidth() != w.maximumWidth()  # not setFixedWidth'd
    for box in root.findChildren(QtWidgets.QAbstractSpinBox):
        if free(box):
            box.setMinimumWidth(theme_px(44))
            box.setSizePolicy(QtWidgets.QSizePolicy.Expanding, box.sizePolicy().verticalPolicy())
    for slider in root.findChildren(QtWidgets.QSlider):
        if free(slider):
            slider.setMinimumWidth(theme_px(36))
    for combo in root.findChildren(QtWidgets.QComboBox):
        if free(combo):
            combo.setSizeAdjustPolicy(QtWidgets.QComboBox.AdjustToMinimumContentsLengthWithIcon)
            combo.setMinimumContentsLength(min(combo.minimumContentsLength() or 6, 6))
            combo.setSizePolicy(QtWidgets.QSizePolicy.Expanding, combo.sizePolicy().verticalPolicy())
    for line in root.findChildren(QtWidgets.QLineEdit):
        if free(line) and not isinstance(line.parentWidget(), (QtWidgets.QAbstractSpinBox, QtWidgets.QComboBox)):
            line.setMinimumWidth(theme_px(48))
    for ramp in root.findChildren(RampEditor):
        if free(ramp):
            ramp.setMinimumWidth(theme_px(140))


def theme_px(value):
    from groomlab.ui import theme
    return theme.px(value)


# -- The wheel scrolls the panel ----------------------------------------------------------------
#
# Qt's own number fields, drop-downs and sliders take the wheel whenever the pointer is over them,
# and take the focus from it too (Qt.WheelFocus): scrolling a panel past one changed its value.
# Under guard_wheel only a field that has the focus (clicked, or tabbed to) takes the wheel; any
# other passes it on to the panel, which scrolls. The app's ValueSlider and SoftSlider here do the
# same on their own.

WHEEL_GUARDED = (QtWidgets.QAbstractSpinBox, QtWidgets.QComboBox, QtWidgets.QAbstractSlider)


class _WheelGuard(QtCore.QObject):
    """The event filter guard_wheel puts on each field: a wheel over a field without the focus is
    ignored there, and Qt hands it on to the parents (the scroll area)."""

    def eventFilter(self, obj, event):
        if event.type() == QtCore.QEvent.Wheel and not obj.hasFocus():
            event.ignore()
            return True
        return False


def wheel_guarded(widget):
    """True when `widget` is a field guard_wheel covers (a scroll bar is not: it scrolls)."""
    return isinstance(widget, WHEEL_GUARDED) and not isinstance(widget, QtWidgets.QScrollBar)


def guard_wheel(root):
    """The fields under `root` (and root itself) take the wheel only while they have the focus; it
    scrolls the panel otherwise. Call again after adding fields; a field already guarded is skipped.
    The filter belongs to `root` (one per root), so it goes with root's widgets."""
    guard = getattr(root, "_wheel_guard", None)
    if guard is None:
        guard = root._wheel_guard = _WheelGuard(root)
    for widget in [root] + root.findChildren(QtWidgets.QWidget):
        if not wheel_guarded(widget) or widget.property("groomlabWheelGuard"):
            continue
        if widget.focusPolicy() == QtCore.Qt.WheelFocus:
            widget.setFocusPolicy(QtCore.Qt.StrongFocus)  # the wheel alone gives no focus
        widget.installEventFilter(guard)
        widget.setProperty("groomlabWheelGuard", True)


# -- Alt + middle drag scrolls ------------------------------------------------------------------
#
# As in Maya's Attribute Editor (issue #160): holding Alt and the middle button anywhere over a
# panel's scrolling area (the tools window, the graph's params, a list in them) drags it, the
# content following the pointer up and down, over its fields too. Each panel drag_scroll marks has
# a filter of its own on its widgets (and on those added to it later); a panel not marked (the
# graph's canvas, Maya's own) keeps Alt + middle for itself.
#
# Never a filter on the application: PySide hands Python every object an event goes to, Qt's own
# among them (its animation timers, the main thread's objects), and marks each one it wraps with a
# property holding Python. Qt deletes some of those in its static cleanup as Maya's process exits,
# with Python already gone: an access violation in shiboken on every quit after a session that
# opened a GroomLab panel (PySide 6, Maya 2025 on).


def _drag_scroll_area(widget):
    """The scrolling area an Alt + middle drag at `widget` moves: the nearest one round it that can
    scroll up and down, inside a panel drag_scroll marked (a list in the panel scrolls itself while
    it can); None outside them.

    Only the marked panels are looked through (Qt's isAncestorOf), never `widget`'s own parents: a
    parentWidget() walk up from one of Maya's widgets in an event filter left PySide2 wrappers of it
    dead (the viewport's, held by the photo view's 2D gestures)."""
    _drag_areas[:] = [a for a in _drag_areas if alive(a)]
    for marked in _drag_areas:
        if not marked.isAncestorOf(widget):  # (true of the panel itself too)
            continue
        area = None
        for w in [marked] + marked.findChildren(QtWidgets.QAbstractScrollArea):
            if isinstance(w, QtWidgets.QGraphicsView) or not w.isAncestorOf(widget):
                continue
            bar = w.verticalScrollBar()
            if bar is not None and bar.maximum() > bar.minimum() and (area is None or area.isAncestorOf(w)):
                area = w  # the nearest round `widget`
        return area
    return None


_drag_areas = []  # the panels drag_scroll marked (deleted ones dropped as found)


_HOVER_EVENTS = (QtCore.QEvent.Enter, QtCore.QEvent.Leave, QtCore.QEvent.HoverEnter, QtCore.QEvent.HoverMove,
                 QtCore.QEvent.HoverLeave)


def _unhover(widget, stop):
    """`widget` and its parents up to `stop` shown as the pointer left them (their hover look: a
    field, drop-down or slider under an Alt + middle drag is not being used): a leave event each
    (a widget's own hover flag) and Qt's under-the-mouse state cleared (the theme's :hover)."""
    w = widget
    while w is not None:
        if w.testAttribute(QtCore.Qt.WA_UnderMouse):
            w.setAttribute(QtCore.Qt.WA_UnderMouse, False)
            QtWidgets.QApplication.sendEvent(w, QtCore.QEvent(QtCore.QEvent.Leave))
            if w.testAttribute(QtCore.Qt.WA_Hover):
                try:
                    zero = QtCore.QPointF(-1, -1)
                    hover = QtGui.QHoverEvent(QtCore.QEvent.HoverLeave, zero, zero, zero)
                except TypeError:  # PySide2: (type, pos, oldPos)
                    hover = QtGui.QHoverEvent(QtCore.QEvent.HoverLeave, QtCore.QPoint(-1, -1), QtCore.QPoint(-1, -1))
                QtWidgets.QApplication.sendEvent(w, hover)
            w.update()
        if w is stop:
            break
        w = w.parentWidget()


class _DragScroll(QtCore.QObject):
    """The filter drag_scroll puts on a marked panel's widgets: a press of the middle button with Alt
    on one starts a drag (the press goes no further: no field under it takes it, and none stays
    highlighted as if in use, nor lights up as the drag passes it), the moves scroll it, the release
    ends it (Qt then gives the hover to whatever is under the pointer). A widget added to the panel
    later gets the filter once Qt has polished it (made whole: its wrapper is of its own class)."""

    def __init__(self, panel):
        super(_DragScroll, self).__init__(panel)
        self.setObjectName("groomlabDragScroll")
        self.area = None  # the area being dragged
        self.start_y = 0
        self.start_value = 0

    def watch(self, root):
        """The filter on `root` and every widget under it (again on one already watched: no-op)."""
        for widget in [root] + root.findChildren(QtWidgets.QWidget):
            widget.installEventFilter(self)

    def eventFilter(self, obj, event):
        kind = event.type()
        if kind == QtCore.QEvent.ChildPolished:
            child = event.child()
            if isinstance(child, QtWidgets.QWidget):
                self.watch(child)
            return False
        if kind == QtCore.QEvent.MouseButtonPress:
            if (self.area is None and event.button() == QtCore.Qt.MiddleButton
                    and qt.to_int(event.modifiers()) & qt.to_int(QtCore.Qt.AltModifier)
                    and isinstance(obj, QtWidgets.QWidget)):
                area = _drag_scroll_area(obj)
                if area is not None:
                    _unhover(obj, area)  # before the drag starts: its own leave events pass
                    self.area = area
                    self.start_y = qt.event_global_pos(event).y()
                    self.start_value = area.verticalScrollBar().value()
                    QtWidgets.QApplication.setOverrideCursor(QtCore.Qt.ClosedHandCursor)
                    return True
            return False
        if self.area is None:
            return False
        if kind in _HOVER_EVENTS:
            return True
        if kind == QtCore.QEvent.MouseMove:
            # (Not held any more: a release that went elsewhere, the window left mid-drag.)
            if not alive(self.area) or not qt.to_int(event.buttons()) & qt.to_int(QtCore.Qt.MiddleButton):
                self.stop()
                return False
            bar = self.area.verticalScrollBar()
            bar.setValue(self.start_value - (qt.event_global_pos(event).y() - self.start_y))
            return True
        if kind == QtCore.QEvent.MouseButtonRelease and event.button() == QtCore.Qt.MiddleButton:
            self.stop()
            return True
        if kind == QtCore.QEvent.MouseButtonDblClick:
            return True
        if kind == QtCore.QEvent.WindowDeactivate:
            self.stop()
        return False

    def stop(self):
        if self.area is not None:
            self.area = None
            QtWidgets.QApplication.restoreOverrideCursor()


def drag_scroll(area):
    """Alt + middle drag scrolls `area` (a QAbstractScrollArea: a panel's scrolling column) and the
    lists in it: its filter (one, going with it) on its widgets, now and as more are added."""
    area.setProperty("groomlabDragScroll", True)
    if not any(a is area for a in _drag_areas):
        _drag_areas.append(area)
    drag = getattr(area, "_drag_scroll", None)
    if drag is None or not alive(drag):
        drag = area._drag_scroll = _DragScroll(area)
    drag.watch(area)


# -- Maya quitting -------------------------------------------------------------------------------
#
# Maya does not delete its docks' widgets when it quits, nor finalize Python: the panels' wrappers
# are all still alive when the process exits, and shiboken's own static cleanup then walks them,
# their children and the objects they reference, with Qt and Python half gone. Each panel
# registers a step (at_exit) that stops its callbacks, timers and scriptJobs and deletes its
# widgets while Maya is still whole (kMayaExiting), so nothing of GroomLab's is left for that walk
# and nothing of it fires while Maya shuts down.

_exit_steps = []
_exit_callback = [None]


def at_exit(step):
    """Run `step` (no arguments) once when Maya quits; registering the same step again is a no-op."""
    if step not in _exit_steps:
        _exit_steps.append(step)
    if _exit_callback[0] is None:
        try:
            from maya.api import OpenMaya as om
            _exit_callback[0] = om.MSceneMessage.addCallback(om.MSceneMessage.kMayaExiting, run_exit_steps)
        except (ImportError, RuntimeError):  # outside Maya
            pass


def run_exit_steps(*_):
    """The steps at_exit registered, each once (a failing one does not stop the others: nothing may
    raise into Maya while it quits)."""
    steps = list(_exit_steps)
    del _exit_steps[:]
    for step in steps:
        try:
            step()
        except Exception:
            pass


GEOMETRY_VAR = "groomLabGeometry_"  # + a window's key: its geometry (Qt's saveGeometry, base64)


class _GeometryKeeper(QtCore.QObject):
    """Writes its window's geometry to an optionVar soon after it moves or resizes, and as it hides:
    in the prefs whenever Maya quits, with the window open or not."""

    def __init__(self, window, var):
        super(_GeometryKeeper, self).__init__(window)
        self.window, self.var = window, var
        self.timer = QtCore.QTimer(self)
        self.timer.setSingleShot(True)
        self.timer.setInterval(500)
        self.timer.timeout.connect(self.keep)

    def eventFilter(self, obj, event):
        if obj is self.window:
            if event.type() in (QtCore.QEvent.Move, QtCore.QEvent.Resize) and obj.isVisible():
                self.timer.start()
            elif event.type() in (QtCore.QEvent.Hide, QtCore.QEvent.Close):
                self.keep()
        return False

    def keep(self):
        from maya import cmds
        if alive(self.window) and self.window.isVisible():
            data = bytes(self.window.saveGeometry().toBase64()).decode("ascii")
            cmds.optionVar(stringValue=(self.var, data))


def remember_geometry(window, key):
    """A standalone window (not a dock) opens where it was last: its place, size and monitor, from
    this session or an earlier one (an update's too: an optionVar in Maya's prefs). Call before its
    first show."""
    from maya import cmds
    var = GEOMETRY_VAR + key
    if cmds.optionVar(exists=var):
        window.restoreGeometry(QtCore.QByteArray.fromBase64(cmds.optionVar(query=var).encode("ascii")))
    window.installEventFilter(_GeometryKeeper(window, var))


def into_dock(panel, ui_script, restoring=False):
    """Put a dockable panel (MayaQWidgetDockableMixin, named) in the dock (workspace control
    `<name>WorkspaceControl`) Maya has for it, where it was: floating on another monitor, docked or
    tabbed, its size. Maya rebuilds a dock with a `ui_script` (Python) as it restores its workspace
    after a restart (an update's too): `restoring` is that call, the dock Maya's current parent;
    otherwise the dock still there (its panel gone at_exit, or from before a reload of the module).
    False when there is none: show(dockable=True, uiScript=...) makes one."""
    from maya import cmds
    from maya.app.general import mayaMixin
    import maya.OpenMayaUI as omui
    control = panel.objectName() + "WorkspaceControl"
    if restoring:
        parent = omui.MQtUtil.getCurrentParent()
    else:
        parent = omui.MQtUtil.findControl(control) if cmds.workspaceControl(control, exists=True) else None
    if not parent:
        return False
    dock = qt.wrap_instance(parent, QtWidgets.QWidget)
    for old in dock.findChildren(QtWidgets.QWidget, panel.objectName()):  # a reload's: its panel goes
        if old is not panel:
            dispose(old)
    omui.MQtUtil.addWidgetToMayaLayout(int(qt.shiboken.getCppPointer(panel)[0]), int(parent))
    mayaMixin.mixinWorkspaceControls[control] = panel
    cmds.workspaceControl(control, edit=True, uiScript=ui_script)
    return True


def _fixed_width(cell):
    """Whether a splitter's `cell` holds only workspace controls Maya keeps at a fixed width (the
    ToolBox)."""
    from maya import cmds
    names = [w.objectName() for w in [cell] + cell.findChildren(QtWidgets.QWidget)]
    controls = [n for n in names if n and cmds.workspaceControl(n, exists=True)]
    return bool(controls) and all(cmds.workspaceControl(n, query=True, widthProperty=True) == "fixed" for n in controls)


def stuck_width(control):
    """Whether a docked workspace `control` cannot change its width: in a row (a horizontal
    splitter) whose only cells beside it are fixed-width ones, as left of the ToolBox, where Maya
    puts a panel dragged onto the left edge past the ToolBox. Each handle beside it would resize the
    fixed one, so neither moves. (The wrappers of its parents go as this returns, and PySide then
    invalidates `control`'s, Maya's widget: wrap it again to use it after.)"""
    cell, x = control, control.parentWidget()
    while x is not None:
        if isinstance(x, QtWidgets.QSplitter) and x.orientation() == QtCore.Qt.Horizontal and x.count() > 1:
            i = x.indexOf(cell)
            return all(_fixed_width(x.widget(j)) for j in (i - 1, i + 1) if 0 <= j < x.count())
        cell, x = x, x.parentWidget()
    return False


def _workspace_control(name):
    """The workspace control `name`'s widget, wrapped now (None when there is none)."""
    from maya import cmds
    import maya.OpenMayaUI as omui
    pointer = omui.MQtUtil.findControl(name) if cmds.workspaceControl(name, exists=True) else None
    return qt.wrap_instance(pointer, QtWidgets.QWidget) if pointer else None


class _DockWidthKeeper(QtCore.QObject):
    """Moves its panel's dock to the main window's left dock area (the same place, next to the
    ToolBox, but with a width handle) when it is docked where its width is stuck (stuck_width).
    It belongs to the panel and keeps only the dock's name: a wrapper of Maya's widget does not
    stay valid (see stuck_width)."""

    def __init__(self, panel, name):
        super(_DockWidthKeeper, self).__init__(panel)
        self.name, self.watched = name, None
        self.timer = QtCore.QTimer(self)
        self.timer.setSingleShot(True)
        self.timer.setInterval(300)  # after Maya's drop has settled
        self.timer.timeout.connect(self.check)

    def watch(self):
        """Watch the dock (a new one after Maya restores its workspace) for being docked again, and
        check where it is now (a workspace saved that way)."""
        control = _workspace_control(self.name)
        if control is None:
            return
        pointer = qt.shiboken.getCppPointer(control)[0]
        if pointer != self.watched:
            control.installEventFilter(self)
            self.watched = pointer
        self.timer.start()

    def eventFilter(self, obj, event):
        if event.type() in (QtCore.QEvent.Show, QtCore.QEvent.ParentChange):  # docked again: Maya shows it in its new place
            self.timer.start()
        return False

    def check(self):
        from maya import cmds
        control = _workspace_control(self.name)
        if control is not None and not cmds.workspaceControl(self.name, query=True, floating=True) and stuck_width(control):
            cmds.workspaceControl(self.name, edit=True, dockToMainWindow=("left", False))


def keep_dock_resizable(panel):
    """Keep a docked panel's (MayaQWidgetDockableMixin, named) width adjustable wherever it is
    docked (see _DockWidthKeeper)."""
    keeper = panel.findChild(_DockWidthKeeper)
    if keeper is None:
        keeper = _DockWidthKeeper(panel, panel.objectName() + "WorkspaceControl")
    keeper.watch()


def dispose(widget):
    """Delete `widget` (and its children) now, not on a later event loop turn: when Maya quits
    there is none. Its Python wrapper stays, invalid (alive() False); its dock stays, as Maya saves
    it (into_dock when the panel is made again)."""
    if widget is not None and alive(widget):
        qt.shiboken.delete(widget)


def _mix(a, b, f):
    """Hex color a blended toward b by f (0-1)."""
    ca, cb = QtGui.QColor(a), QtGui.QColor(b)
    return QtGui.QColor(int(round(ca.red() + (cb.red() - ca.red()) * f)),
                        int(round(ca.green() + (cb.green() - ca.green()) * f)),
                        int(round(ca.blue() + (cb.blue() - ca.blue()) * f))).name().upper()


def icon_colors(name, t=None):
    """{placeholder role: hex} for an icon in the theme (a checked tool keeps them: its tile is marked
    by the selection fill and an accent border, not by recoloring the icon)."""
    from groomlab.ui import theme
    t = t or theme.current()
    group = next((g for g, names in ICON_GROUPS.items() if name in names), "app")
    main = t.hex(t.get("icons." + group, "accent"))
    if name in FREEZE_ICONS and t.get("icons.freeze"):
        main = t.hex(t.get("icons.freeze"))
    colors = {"main": main, "shade": _mix(main, "#000000", 0.38), "tint": _mix(main, "#FFFFFF", 0.5),
              "ink": t.hex(t.get("icons.ink", "white")), "shine": "#FFFFFF"}
    for name_ in ("red", "yellow", "blue", "emerald"):
        colors[name_] = t.hex(name_)
    return colors


def icon_svg(name, t=None, overrides=None):
    """The icon's SVG text in the theme's colors; None if there is no such icon."""
    path = os.path.join(ICON_DIR, "groomLab_%s.svg" % name)
    if path not in _svg_cache:
        if not os.path.exists(path):
            return None
        with open(path, encoding="utf-8") as f:
            _svg_cache[path] = f.read()
    svg = _svg_cache[path]
    colors = icon_colors(name, t)
    colors.update(overrides or {})
    for role, placeholder in PLACEHOLDERS.items():
        svg = svg.replace(placeholder, "\0%s\0" % role)  # two passes: a color may equal another placeholder
    for role, color in colors.items():
        svg = svg.replace("\0%s\0" % role, color)
    return svg


def _pixmap(svg, size):
    renderer = qt.QtSvg().QSvgRenderer(QtCore.QByteArray(svg.encode("utf-8")))
    image = QtGui.QImage(size, size, QtGui.QImage.Format_ARGB32_Premultiplied)
    image.fill(QtCore.Qt.transparent)
    painter = QtGui.QPainter(image)
    renderer.render(painter)
    painter.end()
    return QtGui.QPixmap.fromImage(image)


_icon_cache = {}  # (svg text, size) -> QIcon: rendered once per theme colors


def icon(name, size=64):
    """QIcon for "comb", "place", ... in the active theme's colors (the same checked or not); empty if missing."""
    svg = icon_svg(name)
    if svg is None:
        return QtGui.QIcon()
    key = (svg, size)
    result = _icon_cache.get(key)
    if result is None:
        result = QtGui.QIcon()
        result.addPixmap(_pixmap(svg, size), QtGui.QIcon.Normal, QtGui.QIcon.Off)
        _icon_cache[key] = result
    return result


# Small line glyphs for header buttons, drawn in the theme's text color (24x24 viewBox).
GLYPHS = {
    # The Graph Editor's bar: the wire styles and the Align buttons (the app's ui_wire_*, ui_align_*).
    "wire_smooth": '<circle cx="4" cy="6" r="2" fill="{c}"/><circle cx="20" cy="18" r="2" fill="{c}"/>'
                   '<path d="M6 6 C13 6 11 18 18 18" fill="none" stroke="{c}" stroke-width="2" stroke-linecap="round"/>',
    "wire_square": '<circle cx="4" cy="6" r="2" fill="{c}"/><circle cx="20" cy="18" r="2" fill="{c}"/>'
                   '<path d="M6 6 H12 V18 H18" fill="none" stroke="{c}" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>',
    "wire_rounded": '<circle cx="4" cy="6" r="2" fill="{c}"/><circle cx="20" cy="18" r="2" fill="{c}"/>'
                    '<path d="M6 6 H8.5 A3.5 3.5 0 0 1 12 9.5 V14.5 A3.5 3.5 0 0 0 15.5 18 H18" fill="none" stroke="{c}" '
                    'stroke-width="2" stroke-linecap="round"/>',
    "align_left": '<path d="M4 3 V21" stroke="{c}" stroke-width="2" stroke-linecap="round"/>'
                  '<rect x="7" y="6" width="9" height="4" rx="1" fill="{c}"/><rect x="7" y="14" width="13" height="4" rx="1" fill="{c}"/>',
    "align_centerX": '<path d="M12 3 V21" stroke="{c}" stroke-width="2" stroke-linecap="round"/>'
                     '<rect x="7" y="6" width="10" height="4" rx="1" fill="{c}"/><rect x="4.5" y="14" width="15" height="4" rx="1" fill="{c}"/>',
    "align_right": '<path d="M20 3 V21" stroke="{c}" stroke-width="2" stroke-linecap="round"/>'
                   '<rect x="8" y="6" width="9" height="4" rx="1" fill="{c}"/><rect x="4" y="14" width="13" height="4" rx="1" fill="{c}"/>',
    "align_top": '<path d="M3 4 H21" stroke="{c}" stroke-width="2" stroke-linecap="round"/>'
                 '<rect x="6" y="7" width="4" height="9" rx="1" fill="{c}"/><rect x="14" y="7" width="4" height="13" rx="1" fill="{c}"/>',
    "align_centerY": '<path d="M3 12 H21" stroke="{c}" stroke-width="2" stroke-linecap="round"/>'
                     '<rect x="6" y="7" width="4" height="10" rx="1" fill="{c}"/><rect x="14" y="4.5" width="4" height="15" rx="1" fill="{c}"/>',
    "align_bottom": '<path d="M3 20 H21" stroke="{c}" stroke-width="2" stroke-linecap="round"/>'
                    '<rect x="6" y="8" width="4" height="9" rx="1" fill="{c}"/><rect x="14" y="4" width="4" height="13" rx="1" fill="{c}"/>',
    "align_distributeY": '<path d="M4 4 H20 M4 20 H20" stroke="{c}" stroke-width="2" stroke-linecap="round"/>'
                         '<rect x="6" y="10" width="12" height="4" rx="1" fill="{c}"/>',
    "align_distributeX": '<path d="M4 4 V20 M20 4 V20" stroke="{c}" stroke-width="2" stroke-linecap="round"/>'
                         '<rect x="10" y="6" width="4" height="12" rx="1" fill="{c}"/>',
    "eye": '<path d="M2.5 12 C5 6.8 8.3 5 12 5 C15.7 5 19 6.8 21.5 12 C19 17.2 15.7 19 12 19 C8.3 19 5 17.2 2.5 12 Z" '
           'fill="none" stroke="{c}" stroke-width="1.8" stroke-linejoin="round"/>'
           '<circle cx="12" cy="12" r="3.2" fill="{c}"/>',
    "eyeOff": '<path d="M2.5 12 C5 6.8 8.3 5 12 5 C15.7 5 19 6.8 21.5 12 C19 17.2 15.7 19 12 19 C8.3 19 5 17.2 2.5 12 Z" '
              'fill="none" stroke="{c}" stroke-width="1.8" stroke-linejoin="round" opacity="0.5"/>'
              '<path d="M4 20 L20 4" stroke="{c}" stroke-width="1.8" stroke-linecap="round"/>',
    # A tube (a cylinder): a tube hierarchy level's row, its tubes kept in view (tubeOff: not).
    "tube": '<g fill="none" stroke="{c}" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">'
            '<ellipse cx="12" cy="6.5" rx="6" ry="2.6"/><path d="M6 6.5 V17.5 A6 2.6 0 0 0 18 17.5 V6.5"/></g>',
    "tubeOff": '<g opacity="0.45" fill="none" stroke="{c}" stroke-width="1.8" stroke-linecap="round" '
               'stroke-linejoin="round"><ellipse cx="12" cy="6.5" rx="6" ry="2.6"/>'
               '<path d="M6 6.5 V17.5 A6 2.6 0 0 0 18 17.5 V6.5"/></g>',
    # Guides: three strands from their roots (the guides' eye), and struck through when hidden.
    # The guides (the mock's: a curve between two points; lucide "spline", ISC).
    "guides": '<g fill="none" stroke="{c}" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">'
              '<path d="M5 17A12 12 0 0 1 17 5"/><circle cx="19" cy="5" r="2"/><circle cx="5" cy="19" r="2"/></g>',
    "guidesOff": '<g opacity="0.5" fill="none" stroke="{c}" stroke-width="2.2" stroke-linecap="round" '
                 'stroke-linejoin="round"><path d="M5 17A12 12 0 0 1 17 5"/><circle cx="19" cy="5" r="2"/><circle cx="5" cy="19" r="2"/></g>'
                 '<path d="M4 20 L20 4" stroke="{c}" stroke-width="2" stroke-linecap="round"/>',
    # A push pin (Maya's pinned panels): standing up when pinned, leaning (outlined) when not.
    "pin": '<g transform="rotate(40 12 12)"><path d="M9 4 H15 M10.5 4 V10 L7.5 14 H16.5 L13.5 10 V4 M12 14 V20.5" '
           'fill="none" stroke="{c}" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/></g>',
    "pinned": '<path d="M10.5 4 H13.5 V10 L16.5 14 H7.5 L10.5 10 Z" fill="{c}"/><path d="M9 4 H15 M12 14 V20.5" '
              'fill="none" stroke="{c}" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/>',
    "more": '<circle cx="5.5" cy="12" r="1.9" fill="{c}"/><circle cx="12" cy="12" r="1.9" fill="{c}"/>'
            '<circle cx="18.5" cy="12" r="1.9" fill="{c}"/>',
    "rename": '<path d="M5 19 L5.8 15.4 L15.6 5.6 A1.6 1.6 0 0 1 17.9 5.6 L18.4 6.1 A1.6 1.6 0 0 1 18.4 8.4 '
              'L8.6 18.2 Z" fill="none" stroke="{c}" stroke-width="1.8" stroke-linejoin="round"/>'
              '<path d="M13.8 7.4 L16.6 10.2" stroke="{c}" stroke-width="1.8"/>',
    "select": '<path d="M5 9 V5 H9 M15 5 H19 V9 M19 15 V19 H15 M9 19 H5 V15" fill="none" stroke="{c}" '
              'stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/><circle cx="12" cy="12" r="2.6" fill="{c}"/>',
    "delete": '<path d="M5 7 H19 M10 4.5 H14 M7 7 L8 19 H16 L17 7" fill="none" stroke="{c}" stroke-width="1.8" '
              'stroke-linecap="round" stroke-linejoin="round"/><path d="M10.5 10.5 V15.5 M13.5 10.5 V15.5" '
              'stroke="{c}" stroke-width="1.6" stroke-linecap="round"/>',
    "up": '<path d="M12 19 V5 M6 11 L12 5 L18 11" fill="none" stroke="{c}" stroke-width="1.9" '
          'stroke-linecap="round" stroke-linejoin="round"/>',
    "down": '<path d="M12 5 V19 M6 13 L12 19 L18 13" fill="none" stroke="{c}" stroke-width="1.9" '
            'stroke-linecap="round" stroke-linejoin="round"/>',
    "convert": '<path d="M4 8.5 H18 M14.5 5 L18 8.5 L14.5 12 M20 15.5 H6 M9.5 12 L6 15.5 L9.5 19" fill="none" '
               'stroke="{c}" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/>',
    "solo": '<circle cx="12" cy="12" r="7.5" fill="none" stroke="{c}" stroke-width="1.8"/>'
            '<circle cx="12" cy="12" r="3.2" fill="{c}"/>',
    "eyedropper": '<path d="M15.2 3.8 A2.4 2.4 0 0 1 18.6 3.8 L20.2 5.4 A2.4 2.4 0 0 1 20.2 8.8 L18 11 L13 6 Z" '
                  'fill="{c}"/><path d="M11.6 7.2 L16.8 12.4" stroke="{c}" stroke-width="1.8" stroke-linecap="round"/>'
                  '<path d="M13.4 9.8 L6.2 17 L5 19 L7 17.8 L14.2 10.6" fill="none" stroke="{c}" stroke-width="1.8" '
                  'stroke-linejoin="round"/>',
    # The Groom Tools' lists and cards: add, import, key, help, duplicate, curves.
    "plus": '<path d="M12 5 V19 M5 12 H19" fill="none" stroke="{c}" stroke-width="1.9" stroke-linecap="round"/>',
    # The Simple panel's row icons (research/ui-redesign/SIMPLE.md): segments, settings sliders,
    # info, lock, in front / behind, the weight, search.
    "segments": '<path d="M12 3.5 V20.5" fill="none" stroke="{c}" stroke-width="1.8" stroke-linecap="round"/>'
                '<circle cx="12" cy="7.5" r="2" fill="{c}"/><circle cx="12" cy="16.5" r="2" fill="{c}"/>',
    "sliders": '<path d="M4 7 H20 M4 17 H20" fill="none" stroke="{c}" stroke-width="1.8" stroke-linecap="round"/>'
               '<circle cx="9" cy="7" r="2.4" fill="{c}"/><circle cx="15" cy="17" r="2.4" fill="{c}"/>',
    "info": '<circle cx="12" cy="12" r="8.2" fill="none" stroke="{c}" stroke-width="1.8"/>'
            '<path d="M12 11 V16.5" fill="none" stroke="{c}" stroke-width="1.9" stroke-linecap="round"/>'
            '<circle cx="12" cy="7.8" r="1.2" fill="{c}"/>',
    "lock": '<rect x="5.5" y="10.5" width="13" height="9" rx="2" fill="none" stroke="{c}" stroke-width="1.8"/>'
            '<path d="M8.5 10.5 V8 A3.5 3.5 0 0 1 15.5 8 V10.5" fill="none" stroke="{c}" stroke-width="1.8"/>',
    "lockOpen": '<rect x="5.5" y="10.5" width="13" height="9" rx="2" fill="none" stroke="{c}" stroke-width="1.8"/>'
                '<path d="M8.5 10.5 V8 A3.5 3.5 0 0 1 15.3 6.8" fill="none" stroke="{c}" stroke-width="1.8" '
                'stroke-linecap="round"/>',
    "front": '<rect x="4" y="4" width="10" height="10" rx="1.5" fill="none" stroke="{c}" stroke-width="1.6" '
             'stroke-dasharray="2 2"/><rect x="10" y="10" width="10" height="10" rx="1.5" fill="{c}"/>',
    "behind": '<rect x="10" y="10" width="10" height="10" rx="1.5" fill="none" stroke="{c}" stroke-width="1.6" '
              'stroke-dasharray="2 2"/><rect x="4" y="4" width="10" height="10" rx="1.5" fill="{c}"/>',
    "weight": '<circle cx="12" cy="12" r="8" fill="none" stroke="{c}" stroke-width="1.8"/>'
              '<path d="M12 4 A8 8 0 0 1 12 20 Z" fill="{c}"/>',
    "search": '<circle cx="10.5" cy="10.5" r="6" fill="none" stroke="{c}" stroke-width="1.9"/>'
              '<path d="M15 15 L20 20" fill="none" stroke="{c}" stroke-width="1.9" stroke-linecap="round"/>',
    "import": '<rect x="3.5" y="6" width="13" height="13" rx="2" fill="none" stroke="{c}" stroke-width="1.7"/>'
              '<path d="M3.8 16 L8.2 11.8 L12.5 16" fill="none" stroke="{c}" stroke-width="1.7" stroke-linejoin="round"/>'
              '<path d="M18.5 3 V9.5 M15.25 6.25 H21.75" fill="none" stroke="{c}" stroke-width="1.8" stroke-linecap="round"/>',
    "key": '<path d="M12 4.5 L19.5 12 L12 19.5 L4.5 12 Z" fill="none" stroke="{c}" stroke-width="1.8" '
           'stroke-linejoin="round"/>',
    "keyed": '<path d="M12 4.5 L19.5 12 L12 19.5 L4.5 12 Z" fill="{c}" stroke="{c}" stroke-width="1.8" '
             'stroke-linejoin="round"/>',
    "help": '<circle cx="12" cy="12" r="8.6" fill="none" stroke="{c}" stroke-width="1.7"/>'
            '<path d="M9.6 9.6 A2.5 2.5 0 1 1 13.2 11.9 C12.4 12.3 12 12.8 12 13.8" fill="none" stroke="{c}" '
            'stroke-width="1.7" stroke-linecap="round"/><circle cx="12" cy="16.7" r="1.1" fill="{c}"/>',
    "duplicate": '<rect x="8" y="8" width="11.5" height="11.5" rx="2" fill="none" stroke="{c}" stroke-width="1.7"/>'
                 '<path d="M15.5 5.2 V5 A1.5 1.5 0 0 0 14 3.5 H6 A1.5 1.5 0 0 0 4.5 5 V14 A1.5 1.5 0 0 0 6 15.5 H6.2" '
                 'fill="none" stroke="{c}" stroke-width="1.7" stroke-linecap="round"/>',
    "curves": '<path d="M4 19 C8 19 7 5 12 5 C17 5 16 19 20 19" fill="none" stroke="{c}" stroke-width="1.8" '
              'stroke-linecap="round"/><circle cx="4" cy="19" r="1.8" fill="{c}"/><circle cx="20" cy="19" r="1.8" '
              'fill="{c}"/>',
    # The app's line icons (hosts/app/icons/ui_*.svg): the Groom Tools' page rail and empty states.
    "tools": '<g fill="none" stroke="{c}" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">'
             '<rect x="4" y="4" width="6.5" height="6.5" rx="1.6" fill="{c}"/><rect x="13.5" y="4" width="6.5" height="6.5" '
             'rx="1.6"/><rect x="4" y="13.5" width="6.5" height="6.5" rx="1.6"/><rect x="13.5" y="13.5" width="6.5" '
             'height="6.5" rx="1.6"/></g>',
    "layers": '<g fill="none" stroke="{c}" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">'
              '<path d="m12 3 9 5-9 5-9-5z"/><path d="m3 13 9 5 9-5"/></g>',
    "camera": '<g fill="none" stroke="{c}" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">'
              '<path d="M3 8.5A2 2 0 0 1 5 6.5h2.5L9 4h6l1.5 2.5H19a2 2 0 0 1 2 2V18a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/>'
              '<circle cx="12" cy="13" r="3.6"/></g>',
    "imagePlus": '<g fill="none" stroke="{c}" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">'
                 '<path d="M20 13v5a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2h7"/><path d="M4 16l4.5-4.5 5 5"/>'
                 '<path d="M13.5 14.5l2-2 4.5 4.5"/><path d="M18 3v6M15 6h6"/></g>',
    "spline": '<g fill="none" stroke="{c}" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">'
              '<path d="M5 19c2-9 12-5 14-14"/><circle cx="5" cy="19" r="1.6"/><circle cx="19" cy="5" r="1.6"/></g>',
    # The Graph Editor (the mock's: three linked boxes; lucide "network", ISC).
    "graphLine": '<g fill="none" stroke="{c}" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">'
                 '<rect x="16" y="16" width="6" height="6" rx="1"/><rect x="2" y="16" width="6" height="6" rx="1"/>'
                 '<rect x="9" y="2" width="6" height="6" rx="1"/><path d="M5 16v-3a1 1 0 0 1 1-1h12a1 1 0 0 1 1 1v3"/>'
                 '<path d="M12 12V8"/></g>',
    "chevronDown": '<path d="M6 9 12 15 18 9" fill="none" stroke="{c}" stroke-width="2.4" stroke-linecap="round" '
                   'stroke-linejoin="round"/>',
    "chevronRight": '<path d="M9 6 15 12 9 18" fill="none" stroke="{c}" stroke-width="2.4" stroke-linecap="round" '
                    'stroke-linejoin="round"/>',
}


def _svg_pixmap(name, color, size):
    """A glyph (GLYPHS) or a GroomLab icon as a size x size pixmap, its shapes in `color`."""
    if name in GLYPHS:
        svg = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">%s</svg>' % GLYPHS[name].replace("{c}", color))
        return _pixmap(svg, size)
    svg = icon_svg(name)
    if svg is None:
        pixmap = QtGui.QPixmap(size, size)
        pixmap.fill(QtCore.Qt.transparent)
        return pixmap
    # The icon's shapes as a mask: the color fills them where the icon is opaque (the app's tintedIcon).
    image = _pixmap(svg, size).toImage()
    painter = QtGui.QPainter(image)
    painter.setCompositionMode(QtGui.QPainter.CompositionMode_SourceIn)
    painter.fillRect(image.rect(), QtGui.QColor(color))
    painter.end()
    return QtGui.QPixmap.fromImage(image)


_tint_cache = {}


def tinted_pixmap(name, color, size):
    """A glyph (GLYPHS) or a GroomLab icon in one color (the app's tintedIcon), cached."""
    key = (name, color, size)
    pixmap = _tint_cache.get(key)
    if pixmap is None:
        pixmap = _tint_cache[key] = _svg_pixmap(name, color, size)
    return pixmap


def tinted_icon(name, rest, on=None, hover=None, disabled=None, size=48):
    """A QIcon of one glyph or icon in one tone per state: `rest` (Normal Off), `on` (checked),
    `hover` (Active Off), `disabled` (the app's tool tiles and rail buttons)."""
    icon = QtGui.QIcon()
    icon.addPixmap(tinted_pixmap(name, rest, size), QtGui.QIcon.Normal, QtGui.QIcon.Off)
    if hover:
        icon.addPixmap(tinted_pixmap(name, hover, size), QtGui.QIcon.Active, QtGui.QIcon.Off)
    if on:
        icon.addPixmap(tinted_pixmap(name, on, size), QtGui.QIcon.Normal, QtGui.QIcon.On)
        icon.addPixmap(tinted_pixmap(name, on, size), QtGui.QIcon.Active, QtGui.QIcon.On)
    if disabled:
        icon.addPixmap(tinted_pixmap(name, disabled, size), QtGui.QIcon.Disabled, QtGui.QIcon.Off)
        icon.addPixmap(tinted_pixmap(name, disabled, size), QtGui.QIcon.Disabled, QtGui.QIcon.On)
    return icon


def tool_icon(name, t=None, size=48):
    """Two-tone tool artwork, retaining its compound paths in every state."""
    from groomlab.ui import theme
    t = t or theme.current()
    svg = icon_svg(name, t)
    if svg is None:
        return QtGui.QIcon()
    on_svg = svg if t.get("ui.toolOn") == "category" else icon_svg(
        name, t, {"main": t.token("accentInk"), "ink": t.token("accentInk")})
    disabled_svg = icon_svg(name, t, {"main": t.token("textMuted"), "ink": t.token("textMuted")})
    key = (svg, on_svg, disabled_svg, size)
    if key in _icon_cache:
        return _icon_cache[key]
    normal = _pixmap(svg, size)
    on = _pixmap(on_svg, size)
    disabled = _pixmap(disabled_svg, size)
    result = QtGui.QIcon()
    result.addPixmap(normal, QtGui.QIcon.Normal, QtGui.QIcon.Off)
    result.addPixmap(on, QtGui.QIcon.Normal, QtGui.QIcon.On)
    result.addPixmap(on, QtGui.QIcon.Active, QtGui.QIcon.On)
    result.addPixmap(disabled, QtGui.QIcon.Disabled, QtGui.QIcon.Off)
    result.addPixmap(disabled, QtGui.QIcon.Disabled, QtGui.QIcon.On)
    _icon_cache[key] = result
    return result


class EditorPicker(QtWidgets.QWidget):
    """The current editor and its dropdown. In Groom Tools, click the icon to reopen it."""

    requested = QtCore.Signal(bool)

    def __init__(self, launcher=False):
        super().__init__()
        from groomlab.ui import definitions, theme
        spec = definitions.get("graph/modifierStack")
        box = QtWidgets.QHBoxLayout(self)
        box.setContentsMargins(0, 0, 0, 0)
        box.setSpacing(0)
        self.button = glyph_button("graphLine")
        self.button.setIconSize(QtCore.QSize(theme.px(20), theme.px(20)))
        self.button.setFixedSize(theme.px(26), theme.px(26))
        box.addWidget(self.button)
        self.arrow = glyph_button("chevronDown", spec["choose"])
        self.menu = QtWidgets.QMenu(self.arrow)
        self.arrow.setMenu(self.menu)
        self.arrow.setPopupMode(QtWidgets.QToolButton.InstantPopup)
        self.arrow.setAccessibleName(spec["choose"])
        self.arrow.setFixedWidth(theme.px(14))
        self.arrow.setIconSize(QtCore.QSize(theme.px(10), theme.px(10)))
        self.arrow.setStyleSheet("QToolButton::menu-indicator { image: none; width: 0px; }")
        box.addWidget(self.arrow)
        # Keep the active view on the picker itself. Maya may clear a menu
        # when docking a toolbar, which deletes actions owned by the menu.
        self.group = qt.QActionGroup(self)
        self.graph_action = qt.QAction(definitions.action("graph.open")["label"], self)
        self.stack_action = qt.QAction(spec["title"], self)
        for action in (self.graph_action, self.stack_action):
            action.setCheckable(True)
            self.group.addAction(action)
            self.menu.addAction(action)
        self.graph_action.setChecked(True)
        self.stack_action.toggled.connect(self.sync)
        self.group.triggered.connect(lambda action: self.requested.emit(action == self.stack_action))
        if launcher:
            self.button.clicked.connect(lambda: self.requested.emit(self.stack_action.isChecked()))
        else:
            self.button.setMenu(self.menu)
            self.button.setPopupMode(QtWidgets.QToolButton.InstantPopup)
            self.button.setStyleSheet(self.arrow.styleSheet())
        self.sync()

    def set_stack(self, on):
        (self.stack_action if on else self.graph_action).setChecked(True)

    def sync(self):
        self.graph_action.setIcon(glyph("graphLine"))
        self.stack_action.setIcon(glyph("layers"))
        on = self.stack_action.isChecked()
        action = self.stack_action if on else self.graph_action
        self.button.glyph = "layers" if on else "graphLine"
        self.button.setIcon(action.icon())
        self.button.setAccessibleName(action.text())
        self.button.setToolTip(action.text())


def glyph_button(name, tip="", slot=None, checkable=False, menu=None):
    """A small borderless button showing a line glyph (GLYPHS; it follows the theme's text color):
    the Groom Tools' header and list actions. `slot` runs on a click; `menu` opens instead."""
    from groomlab.ui import theme
    b = QtWidgets.QToolButton()
    b.setIcon(glyph(name))
    b.glyph = name
    b.setIconSize(QtCore.QSize(theme.px(16), theme.px(16)))
    b.setFixedSize(theme.px(24), theme.px(24))
    b.setAutoRaise(True)
    b.setCheckable(checkable)
    b.setProperty("role", "glyph")
    b.setToolTip(tip)
    if menu is not None:
        b.setMenu(menu)
        b.setPopupMode(QtWidgets.QToolButton.InstantPopup)
    elif slot is not None:
        b.clicked.connect(lambda _=False: slot())
    return b


def chip(text, tip="", checked=None, name=None):
    """A chip: a small rounded button (QToolButton[role="chip"]); toggles when `checked` is given
    (its state), else a plain action."""
    b = QtWidgets.QToolButton()
    b.setText(text)
    b.setToolTip(tip)
    b.setProperty("role", "chip")
    if name:
        b.setObjectName(name)
    if checked is not None:
        b.setCheckable(True)
        b.setChecked(bool(checked))
    return b


def switch(text, tip="", checked=False, name=None, label_width=None):
    """A toggle as a switch row (the app's switchRow): a field row with the name inside at its
    left and the switch at its end. Returns the check box; its row is `.row` (show and hide that)."""
    box = QtWidgets.QCheckBox()
    box.setToolTip(tip)
    box.setChecked(bool(checked))
    if name:
        box.setObjectName(name)
    row, label = field_row(text, box, label_width=label_width)
    label.setToolTip(tip)
    if name:
        row.setObjectName(name + "Row")
    box.row = row
    return box


class FlowLayout(QtWidgets.QLayout):
    """The chips' rows (the app's FlowLayout): an even grid, as many equal columns (at most
    `max_columns`, 3 unless said) as the widest item allows, each item a column wide, so rows line
    up; the last row's items share its whole width (no hole at its end) unless `last_row_stretch`
    is off (a segmented track keeps its column grid, its few segments on one row)."""

    def __init__(self, parent=None, spacing=None, max_columns=3, last_row_stretch=True, natural=False):
        super(FlowLayout, self).__init__(parent)
        from groomlab.ui import theme
        self._items = []
        self._gap = theme.px(4) if spacing is None else spacing
        self.max_columns = max(1, max_columns)
        self.last_row_stretch = last_row_stretch
        self.natural = natural  # (pills: each at its own width, left to right, wrapping; no grid)
        self.setContentsMargins(0, 0, 0, 0)

    def addItem(self, item):
        self._items.append(item)

    def count(self):
        return len(self._items)

    def itemAt(self, index):
        return self._items[index] if 0 <= index < len(self._items) else None

    def takeAt(self, index):
        return self._items.pop(index) if 0 <= index < len(self._items) else None

    def hasHeightForWidth(self):
        return True

    def heightForWidth(self, width):
        return self._arrange(QtCore.QRect(0, 0, width, 0), move=False)

    def setGeometry(self, rect):
        super(FlowLayout, self).setGeometry(rect)
        self._arrange(rect, move=True)

    def sizeHint(self):
        return self.minimumSize()

    def minimumSize(self):
        size = QtCore.QSize()
        for item in self._items:
            if not item.isEmpty():
                size = size.expandedTo(item.minimumSize())
        m = self.contentsMargins()
        return size + QtCore.QSize(m.left() + m.right(), m.top() + m.bottom())

    @staticmethod
    def _least(shown, widest):
        """The narrowest a segment may be: its widest label's text with a little room each side
        (items without text: most of the widest one's width)."""
        from groomlab.ui import theme
        least = 0
        for item in shown:
            w = item.widget()
            text = w.text() if w is not None and hasattr(w, "text") else ""
            if not text:
                return widest * 85 // 100
            font = QtGui.QFont(w.font())
            font.setBold(True)  # (the chosen segment's label is bold)
            least = max(least, int(QtGui.QFontMetricsF(font).horizontalAdvance(text)) + 1 + theme.px(6))
        return min(least, widest)

    def _arrange(self, rect, move):
        m = self.contentsMargins()
        area = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom())
        shown = [item for item in self._items if not item.isEmpty()]
        if not shown:
            return 0
        gap = self._gap
        if self.natural:
            x, y, line = area.x(), area.y(), 0
            for item in shown:
                hint = item.sizeHint()
                width = min(hint.width(), area.width())
                if x > area.x() and x + width > area.right() + 1:
                    x, y, line = area.x(), y + line + gap, 0
                if move:
                    item.setGeometry(QtCore.QRect(QtCore.QPoint(x, y), QtCore.QSize(width, hint.height())))
                x += width + gap
                line = max(line, hint.height())
            return y + line - rect.y() + m.bottom()
        widest = max(item.sizeHint().width() for item in shown)
        n = len(shown)
        columns = max(1, min((area.width() + gap) // max(1, widest + gap), min(self.max_columns, n)))
        # A track's segments on one row when each is still as wide as its widest word (their padding
        # gives way first).
        if not self.last_row_stretch and n <= self.max_columns and (area.width() - (n - 1) * gap) // n >= self._least(shown, widest):
            columns = n
        span = (area.width() - (columns - 1) * gap) // columns
        column = max(widest, span) if self.last_row_stretch else span
        last_row = (n - 1) // columns
        last_count = n - last_row * columns
        last_column = max(widest, (area.width() - (last_count - 1) * gap) // max(1, last_count))
        y, line = area.y(), 0
        for i, item in enumerate(shown):
            c = i % columns
            if c == 0 and i > 0:
                y += line + gap
                line = 0
            hint = item.sizeHint()
            if move:
                w = item.widget()
                if w is not None and w.sizePolicy().horizontalPolicy() != QtWidgets.QSizePolicy.Expanding:
                    w.setSizePolicy(QtWidgets.QSizePolicy.Expanding, w.sizePolicy().verticalPolicy())
                width = last_column if self.last_row_stretch and i // columns == last_row else column
                item.setGeometry(QtCore.QRect(QtCore.QPoint(area.x() + c * (width + gap), y),
                                              QtCore.QSize(width, hint.height())))
            line = max(line, hint.height())
        return y + line - rect.y() + m.bottom()


def chip_row(buttons, parent=None):
    """The chips of a block in an even grid (FlowLayout: up to three equal columns, wrapping)."""
    row = QtWidgets.QWidget(parent)
    flow = FlowLayout(row)
    for b in buttons:
        flow.addWidget(b)
    row.flow = flow
    return row


def pill_row(buttons, parent=None):
    """On/off toggles as pills (QToolButton[role="pill"], the mock's Chip): each as wide as its
    name, left to right, wrapping; off a thin outline and dim text, on the selection fill."""
    from groomlab.ui import theme
    row = QtWidgets.QWidget(parent)
    flow = FlowLayout(row, spacing=theme.px(6), natural=True)
    for b in buttons:
        b.setProperty("role", "pill")
        b.setSizePolicy(QtWidgets.QSizePolicy.Fixed, QtWidgets.QSizePolicy.Fixed)
        flow.addWidget(b)
    row.flow = flow
    return row


def seg_row(buttons, parent=None):
    """A one-of choice (or a few toggles read as one choice): its chips as segments on a sunken
    track (QWidget[role="segTrack"], components.segTrack), the chosen ones raised in a neutral tone."""
    from groomlab.ui import theme
    row = QtWidgets.QWidget(parent)
    row.setProperty("role", "segTrack")
    row.setAttribute(QtCore.Qt.WA_StyledBackground, True)
    pad = theme.component_px("segTrack", "padding", 2)
    # Every segment on one row while each still fits its word (FlowLayout._least); else a grid.
    buttons = list(buttons)
    flow = FlowLayout(row, spacing=pad, max_columns=max(4, len(buttons)), last_row_stretch=False)
    flow.setContentsMargins(pad, pad, pad, pad)
    for b in buttons:
        flow.addWidget(b)
    row.flow = flow
    return row


def hairline(faint=False):
    """A 1px rule across the column (QFrame[role="rule"]; faint: the blocks' lighter one)."""
    from groomlab.ui import theme
    line = QtWidgets.QFrame()
    line.setProperty("role", "ruleFaint" if faint else "rule")
    line.setFixedHeight(max(1, theme.px(1)))
    return line


def small_label(text, role="muted", wrap=False):
    label = QtWidgets.QLabel(text)
    label.setProperty("role", role)
    label.setWordWrap(wrap)
    return label


def field_row(text, *controls, **kwargs):
    """A control's row as one field (the app's fieldRow, QFrame[role="propField"]): the name inside
    at its left, the controls after it, flat in the field (a checkbox: a switch at the row's end).
    Returns (the row, its label)."""
    from groomlab.ui import theme
    box = QtWidgets.QFrame()
    box.setProperty("role", "propField")
    box.setMinimumHeight(SoftSlider.row_height())
    line = QtWidgets.QHBoxLayout(box)
    line.setContentsMargins(theme.px(8), 0, theme.px(2), 0)
    line.setSpacing(theme.px(6))
    label = QtWidgets.QLabel(text)
    label.setProperty("role", "propLabel")
    width = kwargs.get("label_width")
    label.setMinimumWidth(theme.px(width if width is not None else 72))
    line.addWidget(label, 0, QtCore.Qt.AlignVCenter)
    switches = []
    for c in controls:
        if isinstance(c, QtWidgets.QLayout):
            line.addLayout(c, 1)
        elif isinstance(c, QtWidgets.QCheckBox) and not c.text():
            switches.append(c)
        else:
            line.addWidget(c, 1 if isinstance(c, (QtWidgets.QComboBox, QtWidgets.QLineEdit, SoftSlider)) else 0,
                           QtCore.Qt.AlignVCenter)
    if switches:
        if not any(isinstance(c, (QtWidgets.QComboBox, QtWidgets.QLineEdit, QtWidgets.QLayout)) for c in controls):
            line.addStretch(1)
        for s in switches:
            s.setProperty("role", "switch")  # (no label gap: it ends where the rows' numbers end)
            line.addWidget(s, 0, QtCore.Qt.AlignVCenter)
        line.addSpacing(theme.px(6))
    return box, label


def disc_icon(name, size=40, glyph_size=20, t=None):
    """An empty state's icon (components.emptyState): a soft-accent disc with the glyph (GLYPHS, or
    a GroomLab icon) in the accent's ink. A QPixmap at Maya's interface scale."""
    from groomlab.ui import theme
    t = t or theme.current()
    side = theme.px(theme.component("emptyState", "disc", size))
    inner = theme.px(glyph_size)
    pixmap = QtGui.QPixmap(side, side)
    pixmap.fill(QtCore.Qt.transparent)
    p = QtGui.QPainter(pixmap)
    p.setRenderHint(QtGui.QPainter.Antialiasing, True)
    p.setPen(QtCore.Qt.NoPen)
    p.setBrush(QtGui.QColor(theme.component_color("emptyState", "fill", "accentSoft", t)))
    p.drawEllipse(QtCore.QRectF(0, 0, side, side))
    ink = theme.component_color("emptyState", "icon", "accentInk", t)
    p.drawPixmap((side - inner) // 2, (side - inner) // 2, tinted_pixmap(name, ink, inner))
    p.end()
    return pixmap


class EmptyState(QtWidgets.QFrame):
    """A list with nothing in it yet (the app's empty states): the soft-accent disc and its glyph, a
    bold title, a dim sentence, and any buttons, centered (no card of its own: it sits in a tray)."""

    def __init__(self, icon, title, text="", buttons=(), parent=None):
        super(EmptyState, self).__init__(parent)
        from groomlab.ui import theme
        self.setProperty("role", "emptyQuiet")
        self.icon_name = icon
        column = QtWidgets.QVBoxLayout(self)
        column.setContentsMargins(theme.px(4), theme.px(6), theme.px(4), theme.px(4))
        column.setSpacing(theme.px(4))
        self.icon = QtWidgets.QLabel()
        self.icon.setObjectName("emptyIcon")
        self.icon.setAlignment(QtCore.Qt.AlignCenter)
        column.addWidget(self.icon, 0, QtCore.Qt.AlignHCenter)
        self.title = QtWidgets.QLabel(title)
        self.title.setProperty("role", "emptyTitle")
        self.title.setAlignment(QtCore.Qt.AlignCenter)
        column.addWidget(self.title)
        self.text = QtWidgets.QLabel(text)
        self.text.setProperty("role", "emptyText")
        self.text.setAlignment(QtCore.Qt.AlignCenter)
        self.text.setWordWrap(True)
        self.text.setVisible(bool(text))
        column.addWidget(self.text)
        for b in buttons:
            column.addWidget(b, 0, QtCore.Qt.AlignHCenter)
        self.apply_theme()
        theme.listen(self, "apply_theme")

    def set_text(self, text):
        self.text.setText(text)
        self.text.setVisible(bool(text))

    def apply_theme(self, _t=None):
        self.icon.setPixmap(disc_icon(self.icon_name))
        self.icon.setFixedSize(self.icon.pixmap().size())


class Block(QtWidgets.QWidget):
    """One of a tool card's labeled blocks: a small semibold dim title over a faint hairline, any
    action glyphs on the title's right, then its rows (add()). set_foldable: a chevron before the
    title, and a click on either folds its rows away or shows them, remembered (folded_blocks)."""

    def __init__(self, title, actions=(), name=None, parent=None):
        super(Block, self).__init__(parent)
        from groomlab.ui import theme
        self.setProperty("role", "options")
        if name:
            self.setObjectName(name)
        column = QtWidgets.QVBoxLayout(self)
        column.setContentsMargins(0, theme.px(2), 0, 0)
        column.setSpacing(theme.px(4))
        self.rule = hairline(faint=True)  # (the card's rule: components.card, cardRule)
        column.addWidget(self.rule)
        head = QtWidgets.QHBoxLayout()
        head.setContentsMargins(0, 0, 0, 0)
        head.setSpacing(theme.px(2))
        self.title = QtWidgets.QLabel(title)
        self.title.setProperty("role", "block")
        self.title.setMinimumHeight(theme.px(20))
        head.addWidget(self.title, 1)
        self.head = head
        for a in actions:
            head.addWidget(a)
        column.addLayout(head)
        self.content = QtWidgets.QWidget()  # (the rows: what folding hides)
        self.body = QtWidgets.QVBoxLayout(self.content)
        self.body.setContentsMargins(0, 0, 0, 0)
        self.body.setSpacing(theme.px(4))
        column.addWidget(self.content)
        self.chevron = None
        self.fold_key = None  # set_foldable: folding on, remembered under this key
        self.titled = True
        self._folded = False

    # -- Folding ---------------------------------------------------------------------------

    def set_foldable(self, key):
        """Folding on under `key` (a tool's block: "<tool>/<block>"; its state remembered across
        tools and sessions), or off with None (the rows always shown, no chevron)."""
        from groomlab.ui import theme
        if key and self.chevron is None:
            self.chevron = QtWidgets.QToolButton()
            self.chevron.setAutoRaise(True)
            self.chevron.setProperty("role", "blockFold")
            self.chevron.setObjectName("blockFold")
            self.chevron.setCursor(QtCore.Qt.PointingHandCursor)
            self.chevron.setIconSize(QtCore.QSize(theme.px(12), theme.px(12)))
            self.chevron.setToolTip("Fold this section away, or show it (remembered)")
            self.chevron.clicked.connect(self.toggle_fold)
            self.head.insertWidget(0, self.chevron)
            self.title.installEventFilter(self)
            theme.listen(self, "apply_theme")
        self.fold_key = key or None
        self._folded = bool(key) and key in folded_blocks()
        self.title.setCursor(QtCore.Qt.PointingHandCursor if key else QtCore.Qt.ArrowCursor)
        self._show_fold()

    def set_titled(self, on):
        """The title (and its hairline) shown or not; a block with no title doesn't fold."""
        self.titled = bool(on)
        self.rule.setVisible(self.titled)
        self.title.setVisible(self.titled)
        self._show_fold()

    def folded(self):
        return self._folded

    def set_folded(self, on):
        """Fold the rows away (or show them), remembered under the block's key."""
        if not self.fold_key:
            return
        self._folded = bool(on)
        keys = folded_blocks()
        if self._folded:
            keys.add(self.fold_key)
        else:
            keys.discard(self.fold_key)
        _save_folded()
        self._show_fold()

    def toggle_fold(self):
        self.set_folded(not self._folded)

    def _show_fold(self):
        folding = bool(self.fold_key) and self.titled
        if self.chevron is not None:
            self.chevron.setVisible(folding)
            self._chevron_icon()
        self.content.setVisible(not (folding and self._folded))

    def _chevron_icon(self, t=None):
        if self.chevron is None:
            return
        from groomlab.ui import theme
        t = t or theme.current()
        self.chevron.setIcon(QtGui.QIcon(tinted_pixmap("chevronRight" if self._folded else "chevronDown",
                                                       t.token("textMuted"), theme.px(24))))

    def apply_theme(self, t):
        self._chevron_icon(t)

    def eventFilter(self, obj, event):
        if (obj is self.title and self.fold_key and event.type() == QtCore.QEvent.MouseButtonRelease
                and event.button() == QtCore.Qt.LeftButton):
            self.toggle_fold()
            return True
        return super(Block, self).eventFilter(obj, event)

    def add(self, item, stretch=0):
        """A widget or a layout as the next row."""
        if isinstance(item, QtWidgets.QLayout):
            self.body.addLayout(item)
        else:
            self.body.addWidget(item, stretch)
        return item

    def add_action(self, button):
        self.head.addWidget(button)
        return button

    def labeled(self, text, *controls, **kwargs):
        """A "name | control" row (combos and toggles) as one field (field_row): the name inside
        at its left in the dim text, the controls flat in it after the name."""
        box, label = field_row(text, *controls, label_width=kwargs.get("label_width"))
        self.body.addWidget(box)
        box.layout().label = label
        return label

    def named(self, text, widget):
        """A row with its name above it (chips don't fit a label column)."""
        self.body.addWidget(small_label(text))
        self.body.addWidget(widget)
        return widget


class ItemBox(QtWidgets.QFrame):
    """Under a list: the picked item's name and its own actions (glyphs, on the right), then its
    settings, in a small bordered box (the name says what the glyphs act on: set_title)."""

    def __init__(self, actions=(), parent=None):
        super(ItemBox, self).__init__(parent)
        from groomlab.ui import theme
        self.setProperty("role", "itemBox")
        column = QtWidgets.QVBoxLayout(self)
        pad = theme.px(6)
        column.setContentsMargins(pad, theme.px(3), pad, pad)
        column.setSpacing(theme.px(4))
        self.head = QtWidgets.QHBoxLayout()
        self.head.setContentsMargins(0, 0, 0, 0)
        self.head.setSpacing(theme.px(2))
        self.title = ElidedLabel()
        self.title.setObjectName("itemBoxTitle")
        font = self.title.font()
        font.setWeight(QtGui.QFont.DemiBold)
        self.title.setFont(font)
        self.title.setSizePolicy(QtWidgets.QSizePolicy.Ignored, QtWidgets.QSizePolicy.Preferred)
        self.head.addWidget(self.title, 1)
        for a in actions:
            self.head.addWidget(a)
        column.addLayout(self.head)
        self.body = column

    def add(self, item):
        if isinstance(item, QtWidgets.QLayout):
            self.body.addLayout(item)
        else:
            self.body.addWidget(item)
        return item

    def add_action(self, button):
        self.head.addWidget(button)
        return button

    def set_title(self, text):
        """The picked item's name (elided to the room the glyphs leave); empty: none."""
        self.title.set_full_text(text or "")


# ---------------------------------------------------------------------------
# List rows in the Simple layout (research/ui-redesign/SIMPLE.md): every list row is one line, its
# icons in one order (ROW_ORDER): muted text (a count, a tag) -> the settings popup -> state toggles
# (solo, in front / behind) -> the eye -> the lock -> the row's menu, always last. No row expands:
# a row's settings open from its icon as a small popup.


class PopupPanel(QtWidgets.QFrame):
    """A small popup card under a row's icon (a row's settings: segments, weight, map info, photo
    settings): the widgets added stay in it, shown again each time; it closes on a click outside."""

    def __init__(self, parent=None, width=240):
        super(PopupPanel, self).__init__(parent, QtCore.Qt.Popup | QtCore.Qt.FramelessWindowHint)
        from groomlab.ui import theme
        self.setProperty("role", "card")
        self.setAttribute(QtCore.Qt.WA_StyledBackground, True)
        self.setFixedWidth(theme.px(width))
        self.body = QtWidgets.QVBoxLayout(self)
        pad = theme.px(8)
        self.body.setContentsMargins(pad, pad, pad, pad)
        self.body.setSpacing(theme.px(6))
        self.about_to_show = []  # callables run before it shows (fill in the row's values)

    def add(self, item):
        if isinstance(item, QtWidgets.QLayout):
            self.body.addLayout(item)
        else:
            self.body.addWidget(item)
        return item

    def fit(self):
        """As tall as its rows at its width (rows that wrap, pills, report their height for the
        width: adjustSize alone takes their one-column height, the rest spread as gaps)."""
        self.adjustSize()
        if self.body.hasHeightForWidth():
            self.setFixedHeight(self.body.totalHeightForWidth(self.width()))

    def show_under(self, anchor):
        """Open under `anchor` (its right edges lined up), kept on the screen."""
        for fn in list(self.about_to_show):
            fn()
        self.fit()
        point = anchor.mapToGlobal(QtCore.QPoint(anchor.width() - self.width(), anchor.height() + 2))
        screen = QtWidgets.QApplication.desktop().availableGeometry(anchor) if hasattr(
            QtWidgets.QApplication, "desktop") else anchor.screen().availableGeometry()
        point.setX(max(screen.left(), min(point.x(), screen.right() - self.width())))
        if point.y() + self.height() > screen.bottom():
            point.setY(anchor.mapToGlobal(QtCore.QPoint(0, 0)).y() - self.height() - 2)
        self.move(point)
        self.show()


def row_glyph(name, tip="", slot=None, checkable=False, text=None, on=False):
    """A row's small icon button (ROW_ORDER's): 22 px, a 14 px glyph; `text` beside it (a count);
    `on`: the glyph in the accent (a locked photo, a soloed layer)."""
    from groomlab.ui import theme
    b = glyph_button(name, tip, slot, checkable)
    b.setIconSize(QtCore.QSize(theme.px(14), theme.px(14)))
    if on:
        b.setIcon(glyph(name, color=theme.current().color("ui.accent")))
        b.glyph = None  # (kept in the accent when the theme changes the other glyphs)
    if text is not None:
        b.setText(text)
        b.setToolButtonStyle(QtCore.Qt.ToolButtonTextBesideIcon)
        b.setFixedSize(theme.px(40), theme.px(22))
    else:
        b.setFixedSize(theme.px(22), theme.px(22))
    return b


def popup_button(name, tip, panel, before=None, text=None):
    """A row icon opening `panel` (PopupPanel) under it; `before()` runs first (pick the row)."""
    b = row_glyph(name, tip, text=text)

    def open_():
        if before is not None:
            before()
        panel.show_under(b)
    b.clicked.connect(lambda _=False: open_())
    b.popup = panel
    return b


def menu_button(tip, fill, before=None):
    """The row's menu (ROW_ORDER: always last): "more", its menu made again as it opens by
    `fill(menu)` (`before()` first: pick the row)."""
    b = row_glyph("more", tip)
    menu = QtWidgets.QMenu(b)
    menu.setToolTipsVisible(True)

    def show():
        if before is not None:
            before()
        menu.clear()
        menu.submenus = []
        fill(menu)
    menu.aboutToShow.connect(show)
    b.setMenu(menu)
    b.setPopupMode(QtWidgets.QToolButton.InstantPopup)
    b.setStyleSheet("QToolButton::menu-indicator { image: none; width: 0; }")
    b.row_menu = menu
    return b


class RowStrip(QtWidgets.QWidget):
    """A list row's icons on its right, in ROW_ORDER (the caller adds them in that order)."""

    def __init__(self, widgets_=(), parent=None):
        super(RowStrip, self).__init__(parent)
        row = QtWidgets.QHBoxLayout(self)
        row.setContentsMargins(0, 0, 0, 0)
        row.setSpacing(0)
        for w in widgets_:
            if w is not None:
                row.addWidget(w)
        self.setAttribute(QtCore.Qt.WA_TranslucentBackground, True)


class ListRow(QtWidgets.QWidget):
    """A QListWidget row (setItemWidget): its name, a muted tag, then a RowStrip. Clicks on the name
    reach the list (the row is picked as ever); the icons take their own."""

    def __init__(self, text, tag="", strip=(), parent=None, icon=None):
        super(ListRow, self).__init__(parent)
        from groomlab.ui import theme
        row = QtWidgets.QHBoxLayout(self)
        row.setContentsMargins(theme.px(6), 0, 0, 0)
        row.setSpacing(theme.px(4))
        if icon is not None:  # a small mark before the name (a map's swatch)
            mark = QtWidgets.QLabel(self)
            mark.setPixmap(icon.pixmap(theme.px(12), theme.px(12)))
            mark.setAttribute(QtCore.Qt.WA_TransparentForMouseEvents, True)
            row.addWidget(mark)
            row.addSpacing(theme.px(2))
        self.label = ElidedLabel()
        self.label.set_full_text(text)
        self.label.setSizePolicy(QtWidgets.QSizePolicy.Ignored, QtWidgets.QSizePolicy.Preferred)
        self.label.setAttribute(QtCore.Qt.WA_TransparentForMouseEvents, True)
        row.addWidget(self.label, 1)
        # Made inside the row and only ever hidden here: a parentless label shown (setVisible(True))
        # opens as a window of its own for a moment, each time the list is rebuilt.
        self.tag = QtWidgets.QLabel(tag, self)
        self.tag.setProperty("role", "count")
        self.tag.setAttribute(QtCore.Qt.WA_TransparentForMouseEvents, True)
        row.addWidget(self.tag)
        if not tag:
            self.tag.hide()
        self.strip = RowStrip(strip)
        row.addWidget(self.strip)
        self.setAttribute(QtCore.Qt.WA_TranslucentBackground, True)


class ElidedLabel(QtWidgets.QLabel):
    """A one-line label that elides its text to its width (the whole text in its tooltip)."""

    def __init__(self, text="", parent=None):
        super(ElidedLabel, self).__init__(parent)
        self._full = ""
        self.set_full_text(text)

    def set_full_text(self, text):
        self._full = text
        self.setToolTip(text)
        self._elide()

    def full_text(self):
        return self._full

    def resizeEvent(self, event):
        super(ElidedLabel, self).resizeEvent(event)
        self._elide()

    def _elide(self):
        self.setText(self.fontMetrics().elidedText(self._full, QtCore.Qt.ElideRight, max(0, self.width())))


def app_icon_dir():
    """The app's icons (hosts/app/icons: its mono ui_*.svg glyphs, the node buttons' ui_node_*),
    installed beside the shared definitions as ui/icons; "" when neither is there."""
    from groomlab.ui import definitions
    for folder in (os.path.join(definitions.folder(), "icons"),
                   os.path.normpath(os.path.join(definitions.folder(), os.pardir, os.pardir, "hosts", "app", "icons"))):
        if os.path.isdir(folder):
            return folder
    return ""


def node_glyph(op_type, color, size=48):
    """A QIcon of a node type's glyph (the app's ui_node_<Type>.svg, written by tools/make_icons.py)
    in `color` (its category's): the Graph Editor bar's node buttons. Empty when it has none."""
    path = os.path.join(app_icon_dir(), "ui_node_%s.svg" % op_type)
    if not os.path.isfile(path):
        return QtGui.QIcon()
    if path not in _svg_cache:
        with open(path, encoding="utf-8") as f:
            _svg_cache[path] = f.read()
    return QtGui.QIcon(_pixmap(_svg_cache[path].replace("#FFFFFF", color), size))


def glyph(name, color=None, size=48):
    """A QIcon of a line glyph (GLYPHS) in `color` (default: the theme's text color)."""
    from groomlab.ui import theme
    color = color or theme.current().color("ui.text", "#F5F5F7")
    svg = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">%s</svg>'
           % GLYPHS[name].replace("{c}", color))
    return QtGui.QIcon(_pixmap(svg, size))


class Tile(QtWidgets.QToolButton):
    """A tool tile: its icon over its name, the name elided to the tile's width (text() keeps the
    whole name, for scripts and accessibility)."""

    short = None  # the word the tile shows when its name doesn't fit a tile ("Keys" for Length Keys)

    def paintEvent(self, event):
        option = QtWidgets.QStyleOptionToolButton()
        self.initStyleOption(option)
        if option.text and self.short and self.toolButtonStyle() == QtCore.Qt.ToolButtonTextUnderIcon:
            option.text = self.short
        if option.text:
            room = option.rect.width() - 2 * max(2, self.width() // 14)
            option.text = self.fontMetrics().elidedText(option.text, QtCore.Qt.ElideRight, max(0, room))
        painter = QtWidgets.QStylePainter(self)
        painter.drawComplexControl(QtWidgets.QStyle.CC_ToolButton, option)


class ToolGrid(QtWidgets.QWidget):
    """Tiles in rows, as many to a row as the width holds at the tiles' minimum width: columns =
    (width + spacing) // (tile width + spacing), at least one (and up to `columns`, when given);
    the row's width is split evenly between them."""

    def __init__(self, buttons, columns=None, parent=None):
        super(ToolGrid, self).__init__(parent)
        from groomlab.ui import theme
        self.all_buttons = list(buttons)
        self.buttons = list(buttons)  # the ones shown (set_shown), placed in order
        self.max_columns = columns
        self.columns = None
        # No layout: the tiles are placed by hand (a layout would answer the height for a width in
        # this widget's place, and a grid layout has no such answer).
        self.spacing = theme.px(4)
        for b in self.buttons:
            b.setParent(self)
        policy = QtWidgets.QSizePolicy(QtWidgets.QSizePolicy.Preferred, QtWidgets.QSizePolicy.Preferred)
        policy.setHeightForWidth(True)
        self.setSizePolicy(policy)
        self._place(len(self.buttons) or 1)

    def _tile(self):
        """The tiles' width (the widest one's)."""
        return max(b.minimumWidth() for b in self.buttons) if self.buttons else 0

    def _tile_height(self):
        return max(b.minimumHeight() for b in self.buttons) if self.buttons else 0

    def _place(self, columns, force=False, width=None):
        columns = max(1, columns if not self.max_columns else min(columns, self.max_columns))
        if columns == self.columns and not force:
            return
        changed = columns != self.columns
        self.columns = columns
        # The row's width split evenly, the leftover pixels spread so every row ends at the edge.
        tile, height = self._tile(), self._tile_height()
        across = max(self.width() if width is None else width, tile)
        for i, b in enumerate(self.buttons):
            column = i % columns
            left = column * (across + self.spacing) // columns
            right = (column + 1) * (across + self.spacing) // columns - self.spacing
            b.setGeometry(left, (i // columns) * (height + self.spacing), max(right - left, tile), height)
        if changed:
            self.updateGeometry()

    def set_shown(self, keep):
        """Show the buttons `keep(button)` is true for, placed in order without gaps; hide the rest."""
        shown = [b for b in self.all_buttons if keep(b)]
        if shown == self.buttons:
            return
        self.buttons = shown
        for b in self.all_buttons:
            b.setVisible(b in shown)
        self._place(self.columns_for(self.width()), force=True)
        self.updateGeometry()

    def columns_for(self, width):
        return max(1, (width + self.spacing) // max(1, self._tile() + self.spacing))

    def rows_for(self, width):
        columns = self.columns_for(width)
        if self.max_columns:
            columns = min(columns, self.max_columns)
        return max(1, -(-len(self.buttons) // max(1, columns)))

    def resizeEvent(self, event):
        self._place(self.columns_for(event.size().width()), force=True, width=event.size().width())
        super(ToolGrid, self).resizeEvent(event)

    def hasHeightForWidth(self):
        return True

    def heightForWidth(self, width):
        if not self.buttons:
            return 0
        rows = self.rows_for(width)
        return rows * self._tile_height() + (rows - 1) * self.spacing

    def minimumSizeHint(self):
        # (one row: the height a width needs comes from heightForWidth)
        return QtCore.QSize(self._tile(), self._tile_height() if self.buttons else 0)

    def sizeHint(self):
        columns = max(1, self.columns or 1)
        spacing = self.spacing
        width = columns * self._tile() + (columns - 1) * spacing
        return QtCore.QSize(width, self.heightForWidth(max(width, self.width())))


class IconRail(QtWidgets.QWidget):
    """A panel's page icons (the app's icon rail, components.iconRail), along the panel's top in
    Maya (a side column would widen a docked panel): one checkable icon button per page, the open
    page's lit (the soft accent, its icon in the accent's ink); the tooltips name the pages. Page
    switching only (folding the panel is the standalone app's chrome). Signal: picked(index)."""

    picked = QtCore.Signal(int)

    def __init__(self, parent=None):
        super(IconRail, self).__init__(parent)
        from groomlab.ui import theme
        self.setObjectName("pageRail")
        self.setProperty("role", "iconRail")
        self.setAttribute(QtCore.Qt.WA_StyledBackground, True)
        self.setProperty("side", "top")
        height = theme.component_px("iconRail", "width", 44)  # (the rail's thickness)
        self.setFixedHeight(height)
        pad_y = max(0, (height - theme.component_px("iconRail", "button", 36)) // 2)
        pad_x = theme.px(12)  # (the panel's gutter: the first tile on the cards' left edge, as the header under it)
        self.column = QtWidgets.QHBoxLayout(self)
        self.column.setContentsMargins(pad_x, pad_y, pad_x, pad_y)
        self.column.setSpacing(theme.component_px("iconRail", "gap", 4))
        self.column.addStretch(1)
        self.buttons = []
        self.icons = []
        self.current = -1
        theme.listen(self, "apply_theme")

    def add_page(self, icon, name, tip=""):
        from groomlab.ui import theme
        b = QtWidgets.QToolButton(self)
        index = len(self.buttons)
        b.setObjectName("page_%d" % index)
        b.setProperty("role", "railButton")
        b.setCheckable(True)
        b.setAutoRaise(True)
        b.setAccessibleName(name)
        b.setToolTip(name + (": " + tip if tip else ""))
        size = theme.component_px("iconRail", "button", 36)
        b.setFixedSize(size, size)
        glyph_size = theme.component_px("iconRail", "icon", 20)
        b.setIconSize(QtCore.QSize(glyph_size, glyph_size))
        b.setCursor(QtCore.Qt.PointingHandCursor)
        b.clicked.connect(lambda _=False, i=index: self._clicked(i))
        self.column.insertWidget(index, b)  # (after the pages, before the stretch and what trails it)
        self.buttons.append(b)
        self.icons.append(icon)
        self._paint_icon(index)
        self.set_current(self.current)
        return b

    def add_trailing(self, widget):
        """A widget at the rail's right end, after the stretch (the Groom Tools' eyes, Graph Editor
        and More: on the rail, they stay in view however far the panel scrolls)."""
        self.column.addWidget(widget)
        return widget

    def _clicked(self, index):
        self.set_current(index)
        self.picked.emit(index)

    def set_current(self, index):
        self.current = index
        for i, b in enumerate(self.buttons):
            b.setChecked(i == index)

    def _paint_icon(self, index, t=None):
        from groomlab.ui import theme
        t = t or theme.current()
        size = max(16, theme.component_px("iconRail", "icon", 20) * 2)  # (drawn at twice the size: sharp when scaled)
        color = lambda key, fallback: theme.component_color("iconRail", key, fallback, t)  # noqa: E731
        self.buttons[index].setIcon(tinted_icon(self.icons[index], color("ink", "textMuted"), on=color("inkOn", "accentInk"),
                                                hover=color("inkHover", "text"), disabled=color("inkOff", "textDisabled"),
                                                size=size))

    def apply_theme(self, t):
        for i in range(len(self.buttons)):
            self._paint_icon(i, t)


class TextRail(QtWidgets.QWidget):
    """The pages as labeled tabs on one track (the Simple layout: Tools · Paint · Photos), the same
    interface as IconRail (add_page, set_current, picked, add_trailing)."""

    picked = QtCore.Signal(int)

    def __init__(self, parent=None):
        super(TextRail, self).__init__(parent)
        from groomlab.ui import theme
        self.setObjectName("pageTabs")
        self.buttons = []
        self.group = QtWidgets.QButtonGroup(self)
        self.group.setExclusive(True)
        self._row = QtWidgets.QHBoxLayout(self)
        pad = theme.px(8)
        self._row.setContentsMargins(pad, theme.px(2), pad, theme.px(6))
        self._row.setSpacing(theme.px(4))
        self._track = QtWidgets.QWidget()
        self._row.addWidget(self._track, 1)
        self._trailing = []

    def add_page(self, icon, name, tip=""):
        b = chip(name, tip, False, "page_" + name.lower())
        b.setAutoExclusive(False)
        b.setSizePolicy(QtWidgets.QSizePolicy.Expanding, QtWidgets.QSizePolicy.Fixed)
        index = len(self.buttons)
        b.clicked.connect(lambda _=False, i=index: self._clicked(i))
        self.group.addButton(b)
        self.buttons.append(b)
        # (one track: rebuilt with every page, a segmented row as seg_row makes it)
        old = self._track
        self._track = seg_row(self.buttons)
        self._row.replaceWidget(old, self._track)
        old.deleteLater()
        return b

    def add_trailing(self, widget):
        self._row.addWidget(widget)
        self._trailing.append(widget)

    def _clicked(self, index):
        self.set_current(index)
        self.picked.emit(index)

    def set_current(self, index):
        for i, b in enumerate(self.buttons):
            b.blockSignals(True)
            b.setChecked(i == index)
            b.blockSignals(False)


class Pages(QtWidgets.QWidget):
    """Pages switched by an icon rail (IconRail, `rail`: the window puts it along its top): only
    the page showing takes room, so what sits under it follows right below (the QTabWidget API:
    addTab, currentIndex, setCurrentIndex, currentChanged, count, widget, tabText)."""

    currentChanged = QtCore.Signal(int)

    def __init__(self, parent=None, text=False):
        super(Pages, self).__init__(parent)
        layout = QtWidgets.QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(0)
        self.rail = TextRail() if text else IconRail()
        self._pages = []
        self._titles = []
        self._current = -1
        self.rail.picked.connect(self.setCurrentIndex)

    def addTab(self, widget, title, icon="tools", tip=""):
        self._pages.append(widget)
        self._titles.append(title)
        self.layout().addWidget(widget)
        widget.setVisible(False)
        self.rail.add_page(icon, title, tip)
        if self._current < 0:
            self._current = 0
        self._show(self._current, emit=False)
        return len(self._pages) - 1

    def _show(self, index, emit=True):
        for i, page in enumerate(self._pages):
            page.setVisible(i == index)
        self.rail.set_current(index)
        if emit:
            self.currentChanged.emit(index)

    def currentIndex(self):
        return self._current

    def setCurrentIndex(self, index):
        if not 0 <= index < len(self._pages) or index == self._current:
            self.rail.set_current(self._current)
            return
        self._current = index
        self._show(index)

    def count(self):
        return len(self._pages)

    def widget(self, index):
        return self._pages[index]

    def tabText(self, index):
        return self._titles[index]


class StatusLabel(QtWidgets.QLabel):
    """A message line that takes no room while it has nothing to say. `single_line`: always one
    line high, shown even when empty, a longer message cut short with "..." and whole in its
    tooltip, so nothing under it moves as messages come and go (the Groom Tools panel, issue #114)."""

    def __init__(self, parent=None, single_line=False):
        super(StatusLabel, self).__init__(parent)
        self.single_line = single_line
        self.full_text = ""
        self.setProperty("role", "status")
        if single_line:
            self.setWordWrap(False)
            self.setSizePolicy(QtWidgets.QSizePolicy.Ignored, QtWidgets.QSizePolicy.Fixed)
            self.setProperty("quiet", True)
            self.fit_height()
        else:
            self.setWordWrap(True)
            self.setVisible(False)

    def text(self):
        return self.full_text if self.single_line else super(StatusLabel, self).text()

    def setText(self, text):
        text = text or ""
        if not self.single_line:
            super(StatusLabel, self).setText(text)
            self.setVisible(bool(text))
            return
        self.full_text = " ".join(text.split())  # (one line)
        self.setToolTip(self.full_text)
        # Nothing to say: the line keeps its room but shows no bar (QLabel[role="status"][quiet]).
        quiet = not self.full_text
        if self.property("quiet") != quiet:
            self.setProperty("quiet", quiet)
            self.style().unpolish(self)
            self.style().polish(self)
        self._elide()

    def fit_height(self):
        """One line high, with its margins (again after they or the font change)."""
        m = self.contentsMargins()
        self.setFixedHeight(self.fontMetrics().height() + m.top() + m.bottom() + 4)

    def _elide(self):
        width = max(self.contentsRect().width(), 1)
        super(StatusLabel, self).setText(self.fontMetrics().elidedText(self.full_text, QtCore.Qt.ElideRight, width))

    def resizeEvent(self, event):
        super(StatusLabel, self).resizeEvent(event)
        if self.single_line:
            self._elide()

    def changeEvent(self, event):
        super(StatusLabel, self).changeEvent(event)
        if self.single_line and event.type() == QtCore.QEvent.FontChange:
            self.fit_height()
            self._elide()


class Section(QtWidgets.QWidget):
    """A titled section that folds away: click its header to show or hide `content`. The header:
    a small chevron and the title as written, semibold in the text color (the app's list titles;
    the window puts a section on a card, its title inside)."""

    def __init__(self, title, content, expanded=False, parent=None, count=False, actions=()):
        super(Section, self).__init__(parent)
        from groomlab.ui import theme
        layout = QtWidgets.QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(4)
        self.title = title
        self.header = QtWidgets.QPushButton()
        self.header.setCheckable(True)
        self.header.setFlat(True)
        self.header.setProperty("role", "section")
        self.header.setCursor(QtCore.Qt.PointingHandCursor)
        self.header.setIconSize(QtCore.QSize(theme.px(12), theme.px(12)))
        self.header.toggled.connect(self.set_expanded)
        theme.listen(self, "apply_theme")
        self.content = content
        self.count = None
        if count or actions:
            # A list's section: the title, how many, then its glyphs (add, import...) on the right,
            # all on one row under the hairline.
            self.header.setProperty("inRow", "true")
            self.header.setSizePolicy(QtWidgets.QSizePolicy.Maximum, QtWidgets.QSizePolicy.Fixed)
            self.row = QtWidgets.QFrame()
            self.row.setProperty("role", "sectionRow")
            line = QtWidgets.QHBoxLayout(self.row)
            line.setContentsMargins(0, 0, 0, 0)
            line.setSpacing(theme.px(6))
            line.addWidget(self.header)
            if count:
                self.count = QtWidgets.QLabel()
                self.count.setProperty("role", "count")
                line.addWidget(self.count)
            line.addStretch(1)
            for a in actions:
                line.addWidget(a)
            self.actions_row = line
            layout.addWidget(self.row)
        else:
            layout.addWidget(self.header)
        layout.addWidget(content)
        self.set_expanded(expanded)

    def set_count(self, n):
        if self.count is not None:
            self.count.setText("" if n is None else str(n))

    def add_action(self, button):
        self.actions_row.addWidget(button)
        return button

    def set_expanded(self, on):
        self.header.blockSignals(True)
        self.header.setChecked(on)
        self.header.blockSignals(False)
        self.header.setText(" " + self.title.replace("&", "&&"))
        self._chevron()
        self.content.setVisible(on)

    def _chevron(self, t=None):
        from groomlab.ui import theme
        t = t or theme.current()
        self.header.setIcon(QtGui.QIcon(tinted_pixmap("chevronDown" if self.header.isChecked() else "chevronRight",
                                                      t.token("textMuted"), theme.px(24))))

    def apply_theme(self, t):
        self._chevron(t)

    def expanded(self):
        return self.header.isChecked()


def _theme_run(fn, *args):
    """A theme action; a theme file that can't be read is said (no dialog), the theme kept."""
    from groomlab.ui import messages
    try:
        fn(*args)
    except (ValueError, IOError, OSError) as e:
        messages.say("theme not applied: %s" % messages.plain(e))


def new_theme_from_current(parent=None):
    """Theme > New Theme from Current...: a copy of the active theme in the user's themes folder,
    made active and its folder opened to edit it."""
    from groomlab.ui import messages, theme
    name, ok = QtWidgets.QInputDialog.getText(parent, "New Theme", "Theme name:", text="my_theme")
    if not ok or not name:
        return None
    try:
        path = theme.create_theme(name)
    except (ValueError, IOError, OSError) as e:
        messages.say("no new theme: %s" % messages.plain(e))
        return None
    theme.set_theme(name)
    messages.done("made %s from the current theme: edit its colors, then Theme > Reload Theme" % path, seconds=6)
    QtGui.QDesktopServices.openUrl(QtCore.QUrl.fromLocalFile(os.path.dirname(path)))
    return path


def open_themes_folder():
    from groomlab.ui import theme
    folder = theme.user_dir()
    if not os.path.isdir(folder):
        os.makedirs(folder)
    QtGui.QDesktopServices.openUrl(QtCore.QUrl.fromLocalFile(folder))


def theme_actions(parent=None):
    """What the Theme menus' action ids run (menus/theme); theme.set is called with the theme's name."""
    from groomlab.ui import theme
    return {"theme.set": lambda name: _theme_run(theme.set_theme, name),
            "theme.new": lambda: new_theme_from_current(parent),
            "theme.reload": lambda: _theme_run(theme.reload),
            "theme.openFolder": open_themes_folder}


def theme_menu_items(parent=None):
    """Every Theme menu's items (engine/ui/menus.json's theme), one list for GroomLab > Theme and the
    windows' own menus: (label, action, checked, tip) with checked True/False for a theme (the
    active one True) and None for an action; None for a divider."""
    from groomlab.ui import definitions, theme
    try:
        entries = theme.menu_entries()
    except (ValueError, IOError, OSError):
        entries = []
    tip = definitions.action("theme.set")["tip"]

    def themes(entry):
        return [{"id": entry["action"], "value": name, "label": label, "checked": bool(active),
                 "tip": definitions.fill(tip, {"label": label})} for name, label, active in entries]
    bind = definitions.binder(theme_actions(parent))
    items = []
    for item in definitions.resolve(definitions.get("menus/theme")["items"], generators={"themes": themes}):
        if item["kind"] == "divider":
            items.append(None)
        else:
            checked = bool(item["entry"]["checked"]) if "checked" in item["entry"] else None
            items.append((item["label"], bind(item), checked, item["tip"]))
    return items


def theme_menu(parent):
    """A Theme menu (Qt): theme_menu_items, the active theme checked."""
    from groomlab.ui import definitions
    menu = QtWidgets.QMenu(definitions.get("menus/theme")["label"], parent)

    def fill():
        menu.clear()
        group = qt.QActionGroup(menu)
        for item in theme_menu_items(parent):
            if item is None:
                menu.addSeparator()
                continue
            label, run, checked, _tip = item
            action = menu.addAction(label)
            action.triggered.connect(lambda _=False, run=run: run())
            if checked is not None:
                action.setCheckable(True)
                action.setChecked(checked)
                group.addAction(action)

    menu.aboutToShow.connect(fill)
    return menu


def fill_menu(menu, entries, bind, state=(), values=None, generators=None, checked=None, wrap=None):
    """Fill a QMenu from UI definitions (engine/ui: a container's entries, definitions.resolve):
    each action's label (its shortcut's keys after a tab), tooltip (with the keys when it has them
    all), check box and enabled state. `bind(item)`: the callable an item runs (definitions.binder:
    a generated entry's value comes first); a checkable one gets the check state. `checked(item)`:
    an item's check state. `generators`: name -> a function giving entries, or filling the menu
    itself (called with the menu and the item) for the ones the files leave to the host. `wrap(fn,
    label)` guards the commands (menu._guarded). Submenus are parented to their menu (PySide would
    collect them) and show tooltips when it does. Returns {action id: QAction} (the last of an id)."""
    from groomlab.ui import definitions, shortcuts
    made = {}
    expanding = dict((k, v) for k, v in (generators or {}).items() if not getattr(v, "fills_menu", False))
    filling = dict((k, v) for k, v in (generators or {}).items() if getattr(v, "fills_menu", False))
    menu.submenus = getattr(menu, "submenus", [])

    def build(target, items):
        for item in items:
            if item["kind"] == "divider":
                target.addSeparator()
            elif item["kind"] == "submenu":
                sub = QtWidgets.QMenu(item["label"].replace("&", "&&"), target)
                sub.setToolTipsVisible(target.toolTipsVisible())
                if item["tip"]:
                    sub.setToolTip(item["tip"])
                target.addMenu(sub)
                menu.submenus.append(sub)
                build(sub, item["items"])
            elif item["kind"] == "generator":
                filling[item["name"]](target, item)
            else:
                label, tip = item["label"], item["tip"]
                if item["shortcut"]:
                    keys = shortcuts.keys(item["shortcut"])
                    if item["shortcutPart"] is not None:
                        keys = (keys.split(" / ") + [""] * (item["shortcutPart"] + 1))[item["shortcutPart"]]
                    elif tip:
                        tip = shortcuts.tip(tip, item["shortcut"])
                    label = "%s	%s" % (label, keys)
                fn = bind(item)
                if wrap is not None:
                    fn = wrap(fn, item["label"])
                if _destructive(item):
                    made[item["id"]] = danger_action(target, label, fn, tip, item["enabled"])
                    continue
                action = target.addAction(label)
                if tip:
                    action.setToolTip(tip)
                if item["checkable"]:
                    action.setCheckable(True)
                    action.setChecked(bool(checked(item)) if checked else False)
                    action.triggered.connect(_check_slot(fn))  # a click (or trigger()), not setChecked
                else:
                    action.triggered.connect(lambda _=False, fn=fn: fn())
                action.setEnabled(item["enabled"])
                made[item["id"]] = action

    build(menu, definitions.resolve(entries, state, values, expanding))
    return made


def _destructive(item):
    """An action the definitions mark destructive (actions.json "destructive": Delete, Remove)."""
    from groomlab.ui import definitions
    try:
        return bool(definitions.get("actions").get(item.get("id"), {}).get("destructive"))
    except (KeyError, AttributeError):
        return False


def danger_action(menu, text, slot, tip="", enabled=True):
    """A menu entry for a destructive action (Delete, Remove): its text and a trash glyph in the
    theme's error color, as the last entry of a row's menu. A QWidgetAction (a QAction's text color
    is the menu's): a flat button the width of the menu that closes the menu and runs `slot`."""
    from groomlab.ui import theme
    t = theme.current()
    color = t.color("ui.error", "#D9736C")  # (charcoal: ui.error is the palette's red)
    button = QtWidgets.QToolButton()
    button.setText(text.split("	")[0])
    button.setIcon(tinted_icon("delete", color))
    button.setToolButtonStyle(QtCore.Qt.ToolButtonTextBesideIcon)
    button.setAutoRaise(True)
    button.setSizePolicy(QtWidgets.QSizePolicy.Expanding, QtWidgets.QSizePolicy.Fixed)
    button.setStyleSheet("QToolButton { color: %s; text-align: left; padding: %dpx %dpx; border: none; } "
                         "QToolButton:hover { background: %s; }"
                         % (color, theme.px(3), theme.px(8), theme._blend(t.token("card"), color, 0.18)))
    button.setToolTip(tip)
    button.setEnabled(bool(enabled))
    action = QtWidgets.QWidgetAction(menu)
    action.setDefaultWidget(button)
    action.setText(text)  # (scripts and tests find it by its text)

    def run():
        top = menu
        while isinstance(top.parent(), QtWidgets.QMenu):
            top = top.parent()
        top.close()
        slot()
    button.clicked.connect(run)
    action.triggered.connect(lambda _=False: slot())
    menu.addAction(action)
    return action


def _check_slot(fn):
    """A slot passing a checkable action's state on to fn: a plain one-argument function, as PySide
    calls a lambda with defaults (lambda on=False, fn=fn) without the state."""
    def slot(on):
        fn(on)
    return slot


def menu_filler(fn):
    """A fill_menu generator that fills the menu itself: fn(menu, item)."""
    fn.fills_menu = True
    return fn


def icon_path(name):
    """A file of the icon in the active theme's colors, for Maya's menus."""
    from groomlab.ui import theme
    import tempfile
    t = theme.current()
    svg = icon_svg(name, t=t)
    if svg is None:
        return os.path.join(ICON_DIR, "groomLab_%s.svg" % name).replace("\\", "/")
    folder = os.path.join(tempfile.gettempdir(), "groomlab_icons", t.key)
    path = os.path.join(folder, "groomLab_%s.svg" % name)
    try:
        if not os.path.isdir(folder):
            os.makedirs(folder)
        with open(path, "w", encoding="utf-8") as f:
            f.write(svg)
    except (IOError, OSError):
        return os.path.join(ICON_DIR, "groomLab_%s.svg" % name).replace("\\", "/")
    return path.replace("\\", "/")


def nice_ceil(x):
    """The smallest of 1, 2, 5 x 10^k at or above x (> 0)."""
    if x <= 0:
        return 1.0
    k = math.floor(math.log10(x))
    for m in (1, 2, 5, 10):
        v = m * 10 ** k
        if v >= x - 1e-12:
            return float(v)
    return float(10 ** (k + 1))


def default_range(value, integer=False):
    """A soft slider range for a param whose value (or default) is `value`."""
    v = float(value)
    if integer:
        if v < 0:
            hi = nice_ceil(2 * -v)
            return -hi, hi
        return 0.0, max(10.0, nice_ceil(2 * v))
    if 0.0 <= v <= 1.0:
        return 0.0, 1.0
    if v > 1.0:
        return 0.0, nice_ceil(2 * v)
    hi = nice_ceil(2 * -v)
    return -hi, hi


def _load():
    global _ranges
    if _ranges is None:
        _ranges = {}
        try:
            from maya import cmds
            if cmds.optionVar(exists=RANGES_VAR):
                _ranges = json.loads(cmds.optionVar(query=RANGES_VAR)) or {}
        except Exception:
            _ranges = {}
    return _ranges


def _save():
    try:
        from maya import cmds
        cmds.optionVar(stringValue=(RANGES_VAR, json.dumps(_ranges)))
    except Exception:
        pass


def remembered_range(key):
    r = _load().get(key) if key else None
    return (float(r[0]), float(r[1])) if r else None


def remember_range(key, lo, hi):
    if not key:
        return
    _load()[key] = [lo, hi]
    _save()


def forget_range(key):
    if key and _load().pop(key, None) is not None:
        _save()


class CompactSpinBox(QtWidgets.QDoubleSpinBox):
    """A number field showing 0.5 or 100 rather than 0.500000 or 100.000000. With display_decimals
    (the spec's "decimals", as every host shows the param), at most that many, trailing zeros
    dropped: 0.35, not 0.350; the value itself keeps its precision."""

    display_decimals = None
    # The value settled (issue #152): typed (Enter, focus out) or stepped by an arrow button or key,
    # which commits at once and leaves the text unselected. Once per value: a focus out after an
    # arrow already committed says nothing again.
    committed = QtCore.Signal(float)

    def __init__(self, *args, **kwargs):
        super(CompactSpinBox, self).__init__(*args, **kwargs)
        self._committed = None
        self.editingFinished.connect(self._settle)

    def setValue(self, value):
        """A value set from outside (the param as stored): the one already committed."""
        super(CompactSpinBox, self).setValue(value)
        self._committed = self.value()

    def stepBy(self, steps):
        super(CompactSpinBox, self).stepBy(steps)
        self.lineEdit().deselect()
        self._settle()

    def _settle(self):
        value = self.value()
        if value != self._committed:
            self._committed = value
            self.committed.emit(value)

    def textFromValue(self, value):
        return format_number(value, self.display_decimals)

    def valueFromText(self, text):
        try:
            return float(text)
        except ValueError:
            return self.value()

    def validate(self, text, pos):
        stripped = text.strip()
        if stripped in ("", "-", "+", ".", "-.", "+."):
            return QtGui.QValidator.Intermediate, text, pos
        try:
            float(stripped)
            return QtGui.QValidator.Acceptable, text, pos
        except ValueError:
            return QtGui.QValidator.Invalid, text, pos


def format_number(value, decimals=None):
    """A number as every GroomLab host shows it: `decimals` places at most (the spec's), trailing zeros
    dropped (0.35, 12, 980), but a small number keeps two significant digits (0.035, not 0: a density
    fitted to a large scalp), six places at most; None: six significant digits."""
    if decimals is None:
        return "%.6g" % value
    decimals = max(0, int(decimals))
    if 0.0 < abs(value) < 1.0:
        import math
        decimals = max(decimals, min(6, int(math.ceil(-math.log10(abs(value)))) + 1))
    text = "%.*f" % (decimals, value)
    if "." in text:
        text = text.rstrip("0").rstrip(".")
    return "0" if text in ("-0", "") else text


def display_decimals(spec_decimals, factor=1.0):
    """The decimals for a value shown `factor` times larger than the spec's (a fraction as a
    percentage, a width in micrometers): fewer by the factor's decades, 0 to 6."""
    import math
    if spec_decimals is None:
        return None
    shift = int(round(math.log10(abs(factor)))) if factor else 0
    return max(0, min(6, int(spec_decimals) - shift))


def parse_number(text):
    """A typed value: a number or simple arithmetic ("0.5*2", "1/3", "-(2+3)", "," as the decimal
    point), as Maya's and Blender's fields take it; None when it is neither. Only numbers, + - * /,
    parentheses and a sign are read (ast, never eval)."""
    import ast
    s = (text or "").strip().replace(",", ".")
    if not s or len(s) > 200:
        return None
    try:
        tree = ast.parse(s, mode="eval")
    except (SyntaxError, ValueError):
        return None
    num = getattr(ast, "Num", None)  # Python 3.7 (Maya 2022) parses numbers as ast.Num
    binary = {ast.Add: lambda a, b: a + b, ast.Sub: lambda a, b: a - b,
              ast.Mult: lambda a, b: a * b, ast.Div: lambda a, b: a / b}

    def value(node):
        if isinstance(node, ast.Expression):
            return value(node.body)
        if isinstance(node, ast.BinOp) and type(node.op) in binary:
            return binary[type(node.op)](value(node.left), value(node.right))
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.USub, ast.UAdd)):
            v = value(node.operand)
            return -v if isinstance(node.op, ast.USub) else v
        if isinstance(node, getattr(ast, "Constant", ())):
            constant = node.value
        elif num is not None and isinstance(node, num):
            constant = node.n
        else:
            constant = None
        if isinstance(constant, (int, float)) and not isinstance(constant, bool):
            return float(constant)
        raise ValueError("not a number")

    try:
        v = value(tree)
    except (ValueError, ZeroDivisionError, OverflowError, RecursionError):
        return None
    return v if math.isfinite(v) else None


def _mix_color(a, b, f):
    """QColor a blended toward b by f (0-1)."""
    return QtGui.QColor(int(round(a.red() + (b.red() - a.red()) * f)), int(round(a.green() + (b.green() - a.green()) * f)),
                        int(round(a.blue() + (b.blue() - a.blue()) * f)))


def _readable_on(color):
    """Dark or light text, whichever reads on `color`."""
    luma = 0.2126 * color.redF() + 0.7152 * color.greenF() + 0.0722 * color.blueF()
    return QtGui.QColor(28, 29, 33) if luma > 0.55 else QtGui.QColor(255, 255, 255)


def _has(modifiers, flag):
    return bool(qt.to_int(modifiers) & qt.to_int(flag))


class SoftSlider(QtWidgets.QWidget):
    """A number as a fill field (the redesign's slider): one painted rounded field, its label inside
    on the left and the value (and unit) on the right, filled left to right by where the value is
    in its soft range.

    - Drag (past 3 px) scrubs relative to the press: the field's width is the whole range
      (Shift: a tenth as fast, Ctrl: steps of 10x); dragging stays inside the range.
    - A click without a drag types: an inline field over it, the value selected. Enter, Tab or
      clicking away commits, Esc puts the old value back. A number or simple arithmetic (0.5*2,
      1/3, "," as the decimal point); a typed value past the range stretches it to reach it.
    - Focused: Enter or F2 types, the arrows nudge by a step (Shift: 10).
    - Right-click: Reset to Default, the range (fit, set, reset) and menu_hook's actions (keys).
    - set_key_color: the Channel Box's key colors (keyed, animated, driven) tint the field.

    The range is soft, guessed from the value (0-1 for fractions, a round number above larger
    values), stretched by typed values and remembered per key ("Clump.strength") once set from the
    menu. minimum / maximum are hard limits (the core clamps there).

    Signals: dragged(value) while dragged (for live previews), committed(value) when a value is
    settled (the drag released, a value typed, an arrow, Reset to Default).
    """

    dragged = QtCore.Signal(float)
    committed = QtCore.Signal(float)
    DRAG_PX = 3  # a press moving less than this is a click (types a value)
    TIGHT_SUFFIXES = ("%", u"°", u"×")  # units written right after the number

    def __init__(self, value=0.0, lo=None, hi=None, integer=False, minimum=None, maximum=None, decimals=3,
                 key=None, default=None, parent=None, accent=None, shown_decimals=None, label=None, suffix=None):
        super(SoftSlider, self).__init__(parent)
        self.integer = integer
        self.key = key
        self.minimum = minimum
        self.maximum = maximum
        self.default = default  # the param's default, for Reset to Default
        self.decimals = decimals
        self.shown_decimals = shown_decimals  # the spec's, as every host shows it (None: decimals)
        self.accent = accent  # a theme color name filling the field (None: the theme's selection)
        self.menu_hook = None  # fn(menu): more actions atop the right-click menu (the Graph Editor's keys)
        self.unit_tip = ""     # what the unit means, in the tooltip
        base = default if default is not None else value
        self.default_range = (lo, hi) if lo is not None and hi is not None else default_range(base, integer)
        self.lo, self.hi = remembered_range(key) or self.default_range
        self._value = float(value)
        self._stretch_to(self._value)  # a value set elsewhere may be outside
        self._label = label or ""
        self._suffix = suffix or ""
        self._key_color = None
        self._press = None  # [x at the press, value at the press, moved past DRAG_PX] while the button is down
        self._hover = False
        self._editing = False
        self._typed_from = ""  # the inline field's text when opened: unchanged, nothing is committed

        self.setFocusPolicy(QtCore.Qt.StrongFocus)
        self.setCursor(QtCore.Qt.SizeHorCursor)
        self.setSizePolicy(QtWidgets.QSizePolicy.Expanding, QtWidgets.QSizePolicy.Fixed)
        self.setContextMenuPolicy(QtCore.Qt.CustomContextMenu)
        self.customContextMenuRequested.connect(self._menu)
        self.editor = QtWidgets.QLineEdit(self)  # the inline field, shown while typing
        self.editor.setObjectName("fillFieldEditor")
        self.editor.setAlignment(QtCore.Qt.AlignRight | QtCore.Qt.AlignVCenter)
        self.editor.editingFinished.connect(self._typed)
        self.editor.installEventFilter(self)
        self.editor.hide()

    # -- Value and range -------------------------------------------------------

    def value(self):
        return int(round(self._value)) if self.integer else self._value

    def setValue(self, v, stretch=True):
        """Set without emitting signals; stretches the range to include v when asked."""
        if float(v) == self._value:
            return
        self._value = float(v)
        if stretch:
            self._stretch_to(self._value)
        self.update()

    def setRange(self, lo, hi):
        self.lo, self.hi = float(lo), float(hi)
        self.update()

    def label(self):
        return self._label

    def setLabel(self, text):
        """The name inside the field, on the left."""
        self._label = text or ""
        self.updateGeometry()
        self.update()

    def suffix(self):
        return self._suffix

    def setSuffix(self, text, tip=None):
        """The unit after the value (px, cm, %, °...); `tip` says what it means in the tooltip."""
        self._suffix = text or ""
        if tip is not None:
            self.unit_tip = tip
        self.updateGeometry()
        self.update()

    def key_color(self):
        return self._key_color

    def set_key_color(self, color):
        """Tint the field with a key state's color (QColor; None: the theme's own look)."""
        self._key_color = QtGui.QColor(color) if color is not None else None
        self.update()

    def fraction(self):
        """Where the value is in the range, 0 to 1: how much of the field is filled."""
        span = self.hi - self.lo
        return max(0.0, min(1.0, (self._value - self.lo) / span)) if span > 0 else 0.0

    def step(self):
        """An arrow's nudge, and what a drag snaps to: 1 for whole numbers, else a round
        hundredth of the range (0.01 over 0-1, 1 over 0-400)."""
        if self.integer:
            return 1.0
        span = self.hi - self.lo
        return 10.0 ** math.floor(math.log10(span / 100.0)) if span > 0 else 0.01

    def text(self):
        """The value as the field shows it, with its unit."""
        if self.integer:
            number = "%d" % self.value()
        else:
            number = format_number(self._value, self.shown_decimals if self.shown_decimals is not None
                                   else self.decimals)
        if not self._suffix:
            return number
        return number + ("" if self._suffix in self.TIGHT_SUFFIXES else " ") + self._suffix

    def _stretch_to(self, v):
        if v > self.hi:
            self.hi = nice_ceil(v) if v > 0 else 0.0
        if v < self.lo:
            self.lo = -nice_ceil(-v) if v < 0 else 0.0

    def _limited(self, v, soft=False):
        """v within the hard limits (and the soft range with `soft`: a drag or an arrow), a whole
        number for an integer field."""
        if soft:
            v = max(self.lo, min(self.hi, v))
        if self.minimum is not None:
            v = max(v, self.minimum)
        if self.maximum is not None:
            v = min(v, self.maximum)
        return float(int(round(v))) if self.integer else float("%.12g" % v)

    @staticmethod
    def _snapped(v, step):
        return round(v / step) * step if step > 0 else v

    # -- Settling a value ---------------------------------------------------------

    def _commit(self, v, stretch=True):
        """Take a value the user settled (typed, nudged) and say so."""
        if v == self._value:
            return
        self._value = v
        # This slider stretches to reach it; the range every node of the type starts from
        # stays (one unusual value must not rescale them all). Set Range... keeps one.
        if stretch:
            self._stretch_to(v)
        self.update()
        self.committed.emit(self.value())

    def commit_text(self, text):
        """Take a typed value (a number or simple arithmetic, the unit allowed after it): True when
        it reads as one."""
        text = (text or "").strip()
        if self._suffix and text.endswith(self._suffix):
            text = text[:-len(self._suffix)]
        v = parse_number(text)
        if v is None:
            return False
        self._commit(self._limited(v))
        return True

    def isSliderDown(self):
        """The mouse button held on the field (a drag, or a click not yet released)."""
        return self._press is not None

    def setSliderDown(self, down):
        """Hold the field as a drag does (scripts and tests: then scrub()); releasing commits."""
        if down and self._press is None:
            self._press = [0, self._value, True]
        elif not down and self._press is not None:
            moved = self._press[2]
            self._press = None
            self.update()
            if moved:
                self.committed.emit(self.value())

    def scrub(self, v):
        """Move to v as a drag does, inside the range: a preview (dragged) while held, else committed."""
        v = self._limited(float(v), soft=True)
        if self._press is None:
            self._commit(v, stretch=False)
            return
        if v != self._value:
            self._value = v
            self.update()
            self.dragged.emit(self.value())

    def busy(self):
        """Being dragged or typed in: a refresh leaves it alone."""
        return self.isSliderDown() or self._editing

    # -- Typing --------------------------------------------------------------------

    def isEditing(self):
        return self._editing

    def edit(self):
        """Open the inline field over the field, its value selected; returns it (None when disabled)."""
        if not self.isEnabled():
            return None
        if self.integer:
            self._typed_from = "%d" % self.value()
        else:
            self._typed_from = "%.10g" % self._value
        e = self.editor
        e.setGeometry(self.rect())
        e.setText(self._typed_from)
        self._editing = True
        e.show()
        e.raise_()
        e.setFocus(QtCore.Qt.OtherFocusReason)
        e.selectAll()
        self.update()
        return e

    def _close_editor(self):
        self._editing = False
        if self.editor.hasFocus():
            self.setFocus(QtCore.Qt.OtherFocusReason)  # back to the field, not the next widget
        self.editor.hide()
        self.update()

    def _typed(self):
        """Enter, Tab or clicking away: the typed value committed (unchanged text: nothing)."""
        if not self._editing or not alive(self):  # (a field deleted while typed in: its focus leaving)
            return
        text = self.editor.text()
        self._close_editor()
        if text.strip() != self._typed_from:
            self.commit_text(text)

    def cancel_edit(self):
        """Esc: the field closed, the value as it was."""
        if self._editing:
            self._close_editor()

    def eventFilter(self, obj, event):
        if obj is self.editor and event.type() in (QtCore.QEvent.KeyPress, QtCore.QEvent.ShortcutOverride):
            key = event.key()
            if key in (QtCore.Qt.Key_Escape, QtCore.Qt.Key_Return, QtCore.Qt.Key_Enter):
                if event.type() == QtCore.QEvent.ShortcutOverride:
                    event.accept()  # the field's keys, not a shortcut's
                elif key == QtCore.Qt.Key_Escape:
                    self.cancel_edit()
                else:
                    self._typed()  # here, not passed on to the field (whose Enter would type again)
                return True
        return super(SoftSlider, self).eventFilter(obj, event)

    # -- Mouse and keys ------------------------------------------------------------------

    def mousePressEvent(self, event):
        if event.button() != QtCore.Qt.LeftButton or self._editing:
            return super(SoftSlider, self).mousePressEvent(event)
        self.setFocus(QtCore.Qt.MouseFocusReason)
        self._press = [qt.event_pos(event).x(), self._value, False]
        event.accept()

    def mouseMoveEvent(self, event):
        press = self._press
        if press is None:
            return super(SoftSlider, self).mouseMoveEvent(event)
        from groomlab.ui import theme
        dx = qt.event_pos(event).x() - press[0]
        if not press[2] and abs(dx) < theme.px(self.DRAG_PX):
            return
        press[2] = True
        mods = event.modifiers()
        speed = 0.1 if _has(mods, QtCore.Qt.ShiftModifier) else 1.0
        v = press[1] + dx / float(max(1, self.width())) * (self.hi - self.lo) * speed
        self.scrub(self._snapped(v, self.step() * (10.0 if _has(mods, QtCore.Qt.ControlModifier) else 1.0)))

    def mouseReleaseEvent(self, event):
        if event.button() != QtCore.Qt.LeftButton or self._press is None:
            return super(SoftSlider, self).mouseReleaseEvent(event)
        moved = self._press[2]
        self._press = None
        self.update()
        if moved:
            self.committed.emit(self.value())  # the drag settled: one undo step
        else:
            self.edit()  # a click: type a value

    def keyPressEvent(self, event):
        key = event.key()
        if key in (QtCore.Qt.Key_Return, QtCore.Qt.Key_Enter, QtCore.Qt.Key_F2):
            self.edit()
            return
        nudge = {QtCore.Qt.Key_Right: 1, QtCore.Qt.Key_Up: 1, QtCore.Qt.Key_Left: -1, QtCore.Qt.Key_Down: -1}
        if key in nudge:
            steps = nudge[key] * (10 if _has(event.modifiers(), QtCore.Qt.ShiftModifier) else 1)
            step = self.step()
            self._commit(self._limited(self._snapped(self._value + steps * step, step), soft=True), stretch=False)
            return
        super(SoftSlider, self).keyPressEvent(event)

    def enterEvent(self, event):
        self._hover = True
        self.update()
        super(SoftSlider, self).enterEvent(event)

    def leaveEvent(self, event):
        self._hover = False
        self.update()
        super(SoftSlider, self).leaveEvent(event)

    def focusInEvent(self, event):
        self.update()
        super(SoftSlider, self).focusInEvent(event)

    def focusOutEvent(self, event):
        self.update()
        super(SoftSlider, self).focusOutEvent(event)

    def resizeEvent(self, event):
        if self._editing:
            self.editor.setGeometry(self.rect())
        super(SoftSlider, self).resizeEvent(event)

    def changeEvent(self, event):
        if event.type() in (QtCore.QEvent.StyleChange, QtCore.QEvent.FontChange):
            self.updateGeometry()  # a theme's row height or font
        super(SoftSlider, self).changeEvent(event)

    def event(self, event):
        if event.type() == QtCore.QEvent.ToolTip:
            tip = "\n".join(t for t in (self.toolTip(), self.unit_tip, self.range_tip()) if t)
            QtWidgets.QToolTip.showText(qt.event_global_pos(event), tip, self)
            return True
        return super(SoftSlider, self).event(event)

    def range_tip(self):
        return ("%g to %g: drag (Shift: finer, Ctrl: steps of 10) or click to type (a value past it stretches "
                "it); right-click to set the range" % (self.lo, self.hi))

    # -- Painting ------------------------------------------------------------------

    @staticmethod
    def row_height():
        """The theme's row height (ui.rowHeight; 26 without one), at Maya's interface scale."""
        from groomlab.ui import theme
        return theme.px(float(theme.current().get("ui.rowHeight") or 26))

    def sizeHint(self):
        from groomlab.ui import theme
        fm = self.fontMetrics()
        advance = getattr(fm, "horizontalAdvance", None) or fm.width
        width = advance(self._label) + advance(self.text()) + theme.px(32)
        return QtCore.QSize(max(theme.px(120), width), self.row_height())

    def minimumSizeHint(self):
        from groomlab.ui import theme
        return QtCore.QSize(theme.px(48), self.row_height())

    def colors(self):
        """(background, fill, border, text, label) as the field paints them now (the app's
        ValueSlider: components.field and components.slider; the border transparent at rest
        unless the theme gives its fields an edge, ui.fieldEdge)."""
        from groomlab.ui import theme
        t = theme.current()
        raised = QtGui.QColor(t.color("ui.raised"))
        hovered = self._hover and self.isEnabled() and not self._editing
        background = QtGui.QColor(t.color("ui.hover")) if hovered else raised
        # (one fill for every field, as the app's solid themes: `accent` no longer tints it)
        fill = QtGui.QColor(theme.component_color("slider", "fill", "sliderFill", t))
        edge = t.get("ui.fieldEdge")
        border = QtGui.QColor(t.hex(edge)) if edge else QtGui.QColor(0, 0, 0, 0)
        text, label = QtGui.QColor(t.color("ui.text")), QtGui.QColor(t.token("textDim"))
        if self._key_color is not None:  # keyed, animated, driven: the Channel Box's colors
            key = self._key_color
            background = _mix_color(raised, key, 0.6 if hovered else 0.45)
            fill, border = QtGui.QColor(key), QtGui.QColor(key)
            text = _readable_on(key)
            label = QtGui.QColor(text)
            label.setAlpha(200)
        if self.hasFocus() and not self._editing:
            border = QtGui.QColor(theme.component_color("field", "focus", "accent", t))
        return background, fill, border, text, label

    def bar_color(self):
        """The value's bar along the fill's bottom edge (components.slider.bar): the accent, a key
        state's color when keyed, brighter under the mouse."""
        from groomlab.ui import theme
        bar = QtGui.QColor(self._key_color) if self._key_color is not None else QtGui.QColor(
            theme.component_color("slider", "bar", "accent"))
        return bar.lighter(115) if self._hover and self.isEnabled() else bar

    def paintEvent(self, _event):
        from groomlab.ui import theme
        p = QtGui.QPainter(self)
        p.setRenderHint(QtGui.QPainter.Antialiasing, True)
        if not self.isEnabled():
            p.setOpacity(0.45)
        background, fill, border, text, label = self.colors()
        line = max(1, theme.px(1))
        box = QtCore.QRectF(self.rect()).adjusted(line / 2.0, line / 2.0, -line / 2.0, -line / 2.0)
        radius = min(float(theme.px(int(theme.current().get("ui.radius", 6)))), box.height() / 2.0)
        path = QtGui.QPainterPath()
        path.addRoundedRect(box, radius, radius)
        p.fillPath(path, background)
        share = self.fraction()
        filled = round(self.width() * share)
        if filled > 0 and not self._editing:
            p.save()
            p.setClipPath(path)
            p.fillRect(QtCore.QRectF(0.0, 0.0, filled, self.height()), fill)
            # The value as a thin bar along the fill's bottom edge, in the accent: it never crosses
            # the words (inset from the rounded ends: a full field shows no stroke up its side).
            bar = max(1, theme.px(float(theme.component("slider", "barHeight", 2))))
            inset = min(radius, float(theme.px(4)))
            if filled > inset:
                p.fillRect(QtCore.QRectF(inset, self.height() - bar, min(filled, self.width() - inset) - inset, bar),
                           self.bar_color())
            p.restore()
        if self.hasFocus() and not self._editing and self._key_color is None:
            line = max(line, theme.px(2))  # (the focus ring: 2 px, as the app's fields)
            box = QtCore.QRectF(self.rect()).adjusted(line / 2.0, line / 2.0, -line / 2.0, -line / 2.0)
            path = QtGui.QPainterPath()
            path.addRoundedRect(box, radius, radius)
        p.setPen(QtGui.QPen(border, line))
        p.setBrush(QtCore.Qt.NoBrush)
        p.drawPath(path)
        if self._editing:
            return  # the inline field shows the text
        pad = theme.px(8)
        inner = self.rect().adjusted(pad, 0, -pad, 0)
        fm = self.fontMetrics()
        advance = getattr(fm, "horizontalAdvance", None) or fm.width
        value_text = self.text()
        p.setPen(text)
        if not self._label:
            p.drawText(inner, QtCore.Qt.AlignCenter, value_text)
            return
        p.drawText(inner, QtCore.Qt.AlignRight | QtCore.Qt.AlignVCenter, value_text)
        room = inner.width() - advance(value_text) - pad
        if room > 0:
            p.setPen(label)
            p.drawText(QtCore.QRect(inner.left(), inner.top(), room, inner.height()),
                       QtCore.Qt.AlignLeft | QtCore.Qt.AlignVCenter,
                       fm.elidedText(self._label, QtCore.Qt.ElideRight, room))

    # -- The right-click menu ----------------------------------------------------------

    def _menu(self, pos):
        menu = QtWidgets.QMenu(self)
        menu.setToolTipsVisible(True)
        if self.menu_hook is not None:
            self.menu_hook(menu)
            menu.addSeparator()
        if getattr(self, "default", None) is not None:
            menu.addAction("Reset to Default (%g)" % self.default, self._reset_value)
            menu.addSeparator()
        menu.addAction("Range %g to %g" % (self.lo, self.hi)).setEnabled(False)
        menu.addAction("Fit Range to Value", self._fit)
        menu.addAction("Set Range...", self._ask_range)
        menu.addAction("Reset Range", self._reset)
        qt.exec_(menu, self.mapToGlobal(pos))

    def _reset_value(self):
        self.setValue(self.default)
        self.committed.emit(self.value())

    def _fit(self):
        lo, hi = default_range(self._value if self._value != 0 else 1.0, self.integer)
        self.lo, self.hi = lo, hi
        remember_range(self.key, lo, hi)
        self.update()

    def _ask_range(self):
        text, ok = QtWidgets.QInputDialog.getText(self, "Slider Range", "Minimum and maximum:",
                                                  text="%g %g" % (self.lo, self.hi))
        if not ok:
            return
        try:
            lo, hi = [float(x) for x in text.replace(",", " ").split()]
        except ValueError:
            return
        if hi > lo:
            self.lo, self.hi = lo, hi
            remember_range(self.key, lo, hi)
            self.update()

    def _reset(self):
        forget_range(self.key)
        self.lo, self.hi = self.default_range
        self._stretch_to(self._value)
        self.update()


def _unit(x):
    """A curve coordinate, kept between 0 and 1."""
    return min(max(float(x), 0.0), 1.0)


# A handle's slope at most this steep either way (a vertical handle has no slope), and its length
# (a share of the span to the key on its side) between these; a third: the default (the core's
# kRampHandleLength, the cubic Hermite's).
_MAX_SLOPE = 50.0
_THIRD = 1.0 / 3.0
_MIN_LENGTH, _MAX_LENGTH = 0.02, 1.0


def _default_length(x):
    return abs(x - _THIRD) < 1e-6


def ramp_entries(value):
    """(keys [[position, value], ...], handles [None or [slope in, slope out, length in, length out],
    ...], linear) of a ramp param's value: [[position, value], ...] or {"keys": [...], "linear":
    true}, a key with its handles set [position, value, slope] (both sides), [position, value, in,
    out] (a corner), or [position, value, in, out, length in, length out] (handles of other lengths
    than a third of their spans)."""
    linear = isinstance(value, dict) and bool(value.get("linear"))
    entries = value.get("keys") if isinstance(value, dict) else value
    keys, handles = [], []
    for k in entries or []:
        if not isinstance(k, (list, tuple)) or len(k) < 2:
            continue
        keys.append([_unit(k[0]), _unit(k[1])])
        if len(k) > 2:
            slope_in, slope_out = float(k[2]), float(k[3] if len(k) > 3 else k[2])
            lengths = [float(k[4]), float(k[5])] if len(k) > 5 else [_THIRD, _THIRD]
            handles.append([slope_in, slope_out] + lengths)
        else:
            handles.append(None)
    return keys, handles, linear


def ramp_value(keys, handles, linear):
    """A ramp param's value from keys and their handles (ramp_entries' parts)."""
    out = []
    for (p, v), h in zip(keys, handles):
        if h is None:
            out.append([p, v])
        elif not (_default_length(h[2]) and _default_length(h[3])):
            out.append([p, v, h[0], h[1], h[2], h[3]])
        elif h[0] == h[1]:
            out.append([p, v, h[0]])
        else:
            out.append([p, v, h[0], h[1]])
    return {"keys": out, "linear": True} if linear else out


def flipped_ramp(value):
    """A ramp value mirrored end to end (each key at 1 - its position; its handles mirrored)."""
    keys, handles, linear = ramp_entries(value)
    keys = [[1.0 - p, v] for p, v in reversed(keys)]
    handles = [None if h is None else [-h[1], -h[0], h[3], h[2]] for h in reversed(handles)]
    return ramp_value(keys, handles, linear)


def _ramp_weighted(f, v0, m0, w0, v1, m1, w1):
    """shared/groom_math.h rampWeighted: the span's Bezier for handles of other lengths."""
    a, b = min(max(w0, 0.0), 1.0), min(max(w1, 0.0), 1.0)
    if a + b > 1.0:
        a, b = a / (a + b), b / (a + b)
    x1, x2 = a, 1.0 - b
    lo, hi = 0.0, 1.0
    for _ in range(24):
        u = 0.5 * (lo + hi)
        s = 1.0 - u
        if 3.0 * s * s * u * x1 + 3.0 * s * u * u * x2 + u * u * u < f:
            lo = u
        else:
            hi = u
    u = 0.5 * (lo + hi)
    s = 1.0 - u
    y1, y2 = v0 + a * m0, v1 - b * m1
    return s * s * s * v0 + 3.0 * s * s * u * y1 + 3.0 * s * u * u * y2 + u * u * u * v1


def ramp_auto_slope(keys, k):
    """Key k's automatic slope (the core's: ramp.cpp Ramp::tangent, a monotone cubic's)."""
    def secant(s):
        span = keys[s + 1][0] - keys[s][0]
        return (keys[s + 1][1] - keys[s][1]) / span if span > 0 else 0.0

    if len(keys) < 2:
        return 0.0
    if k == 0:
        return secant(0)
    if k == len(keys) - 1:
        return secant(k - 1)
    d0, d1 = secant(k - 1), secant(k)
    if d0 * d1 <= 0:
        return 0.0
    h0, h1 = keys[k][0] - keys[k - 1][0], keys[k + 1][0] - keys[k][0]
    return 3.0 * (h0 + h1) / ((2.0 * h1 + h0) / d0 + (h1 + 2.0 * h0) / d1)


def ramp_at(keys, handles, linear, t):
    """The ramp at t, as groomlab's core evaluates it (ramp.cpp: a cubic Hermite, each key's slopes
    its handles' or automatic; or straight segments)."""
    if not keys:
        return 1.0
    if t <= keys[0][0]:
        return keys[0][1]
    if t >= keys[-1][0]:
        return keys[-1][1]
    i = max(k for k in range(len(keys) - 1) if keys[k][0] <= t)
    (x0, y0), (x1, y1) = keys[i], keys[i + 1]
    h = x1 - x0
    if h <= 0:
        return y1
    f = (t - x0) / h
    if linear:
        return y0 + (y1 - y0) * f
    out0 = handles[i][1] if handles[i] is not None else ramp_auto_slope(keys, i)
    in1 = handles[i + 1][0] if handles[i + 1] is not None else ramp_auto_slope(keys, i + 1)
    w0 = handles[i][3] if handles[i] is not None else _THIRD
    w1 = handles[i + 1][2] if handles[i + 1] is not None else _THIRD
    m0, m1 = out0 * h, in1 * h
    if not (_default_length(w0) and _default_length(w1)):
        return _ramp_weighted(f, y0, m0, w0, y1, m1, w1)
    f2, f3 = f * f, f * f * f
    return (2 * f3 - 3 * f2 + 1) * y0 + (f3 - 2 * f2 + f) * m0 + (-2 * f3 + 3 * f2) * y1 + (f3 - f2) * m1


def _ramp_slopes(keys, handles, k):
    """Key k's slopes (in, out) and handle lengths (in, out): its handles', else automatic."""
    h = handles[k] if k < len(handles) else None
    if h is not None:
        return h[0], h[1], h[2], h[3]
    s = ramp_auto_slope(keys, k)
    return s, s, _THIRD, _THIRD


def ramp_with_ends(keys, handles, linear):
    """(keys, handles) with the curve's ends, a key at 0 and at 1: the core's Ramp::withEnds
    (ramp.h), as every host's curve editor shows a ramp. An end missing is added holding the value
    the ramp held there, the key beside it given the handles it had (flat toward the new end) so the
    curve is the same; one key (or none): two ends at its value. (The keys here are in 0..1 already:
    ramp_entries.)"""
    keys, handles = [list(k) for k in keys], [None if h is None else list(h) for h in handles]
    if len(keys) >= 2 and keys[0][0] == 0.0 and keys[-1][0] == 1.0:
        return keys, handles
    if len(keys) < 2:
        v = keys[0][1] if keys else 1.0
        return [[0.0, v], [1.0, v]], [None, None]
    out_keys, out_handles = list(keys), list(handles)
    add_first, add_last = keys[0][0] > 0.0, keys[-1][0] < 1.0
    if add_first:
        out_keys.insert(0, [0.0, keys[0][1]])
        out_handles.insert(0, None)
    if add_last:
        out_keys.append([1.0, keys[-1][1]])
        out_handles.append(None)
    if not linear:
        def keep(k, was, left):
            s_in, s_out, l_in, l_out = _ramp_slopes(keys, handles, was)
            want = [0.0, s_out, _THIRD, l_out] if left else [s_in, 0.0, l_in, _THIRD]
            if list(_ramp_slopes(out_keys, out_handles, k)) != want:
                out_handles[k] = want
        first_at, last_at = (1 if add_first else 0), len(out_keys) - (2 if add_last else 1)
        if add_first:
            keep(first_at, 0, True)
        if add_last:
            keep(last_at, len(keys) - 1, False)
    return out_keys, out_handles


def ramp_add_key(keys, handles, p, v):
    """An inner key at (p, v) on a ramp with its ends: after any key at p, never past an end (the
    core's Ramp::addKey). Returns its index."""
    if keys:
        p = min(max(p, keys[0][0]), keys[-1][0])
    k = len([key for key in keys if key[0] <= p])
    if len(keys) >= 2:
        k = min(max(k, 1), len(keys) - 1)
    keys.insert(k, [p, v])
    handles.insert(k, None)
    return k


class RampEditor(QtWidgets.QWidget):
    """A curve editor for ramp params: [[position, value], ...], a smooth curve through the keys
    (as the core evaluates them), or {"keys": [...], "linear": true} for straight segments.

    The curve has its ends, a key at 0 and at 1 (ramp_with_ends: added where a value has none, the
    curve the same; the value as it came until an edit), dragged up and down only and never
    removed, each showing one handle (the one into the curve).

    Drag a key to move it; click empty space to add one. The key last picked shows its handles
    (issue #102): drag one to set the key's slope (both sides) and that handle's length (farther out
    holds the slope longer), Alt+drag to set that side's slope alone (a corner); double-click a
    handle for the automatic slope and length again. Right-click a key for Remove,
    Corner and Auto Handles, or elsewhere for presets. Signals: dragged(value) while moving,
    committed(value) when settled. `ends` names the left and right ends under the plot (a brush's
    falloff runs from its center to its edge).
    """

    dragged = QtCore.Signal(object)
    committed = QtCore.Signal(object)
    HANDLE = 28  # a handle's length on screen (pixels, before the UI scale)

    @staticmethod
    def presets():
        """(label, keys, tip) of each curve preset (engine/ui/choices.json's rampPresets: every host
        offers the same)."""
        from groomlab.ui import definitions
        return [(c["label"], c["keys"], c.get("tip", "")) for c in definitions.choices("rampPresets")]

    def __init__(self, keys, parent=None, ends=("root", "tip")):
        super(RampEditor, self).__init__(parent)
        self.ends = ends
        self.keys, self.handles, self.linear = [], [], False
        self._set(keys if keys else [[0, 0], [1, 1]])  # curves live in 0-1
        from groomlab.ui import theme
        self.setMinimumSize(theme.px(200), theme.px(96))
        self.setMouseTracking(True)
        self._drag = None
        self._hover = None
        self._picked = None   # the key whose handles show
        self._handle = None   # (key, side) a handle being dragged: side 0 in, 1 out

    def _set(self, value):
        keys, handles, linear = ramp_entries(value)
        if isinstance(value, dict):  # (a plain key list keeps the segments as they were)
            self.linear = linear
        self.keys, self.handles = keys, handles
        self._sort()
        # With its ends (the core's Ramp::withEnds); value() gives the value as it came until the
        # curve is edited.
        read = bool(self.keys)
        self.keys, self.handles = ramp_with_ends(self.keys, self.handles, self.linear)
        self._loaded = (value, self._state()) if read else None

    def _state(self):
        return [list(k) for k in self.keys], [None if h is None else list(h) for h in self.handles], self.linear

    def is_end(self, k):
        """Whether key k is an end (at 0 or 1: moved up and down only, never removed)."""
        return len(self.keys) >= 2 and k in (0, len(self.keys) - 1)

    def handle_shown(self, k, side):
        """Whether key k's handle on that side (0 in, 1 out) shows: an end's one, into the curve."""
        if not self.is_end(k):
            return True
        return side == (1 if k == 0 else 0)

    def _sort(self, follow=None):
        """The keys in order, each with its handles; returns where key `follow` (an index) went."""
        tagged = sorted(range(len(self.keys)), key=lambda i: self.keys[i][0])
        self.keys = [self.keys[i] for i in tagged]
        self.handles = [self.handles[i] for i in tagged]
        return tagged.index(follow) if follow is not None else None

    # -- Geometry ----------------------------------------------------------------

    def value_range(self):
        return 0.0, 1.0  # curve points are always 0-1 on both axes

    def plot(self):
        return QtCore.QRectF(8, 6, self.width() - 16, self.height() - 22)

    def to_screen(self, p, v):
        r = self.plot()
        lo, hi = self.value_range()
        return QtCore.QPointF(r.left() + p * r.width(), r.bottom() - (v - lo) / (hi - lo) * r.height())

    def from_screen(self, point):
        r = self.plot()
        lo, hi = self.value_range()
        p = min(max((point.x() - r.left()) / r.width(), 0.0), 1.0)
        v = lo + (r.bottom() - point.y()) / r.height() * (hi - lo)
        return p, min(max(v, lo), hi)

    def key_at(self, point):
        for i, (p, v) in enumerate(self.keys):
            if QtCore.QLineF(self.to_screen(p, v), point).length() < 8:
                return i
        return None

    def slopes(self, k):
        """Key k's slopes, into it and out of it (its handles', or automatic)."""
        h = self.handles[k]
        if h is not None:
            return h[0], h[1]
        s = ramp_auto_slope(self.keys, k)
        return s, s

    def lengths(self, k):
        """Key k's handles' lengths, in and out (shares of the spans either side; a third: the default)."""
        h = self.handles[k]
        return (h[2], h[3]) if h is not None else (_THIRD, _THIRD)

    def span(self, k, side):
        """The span on that side of key k (0 left, 1 right), or None at the end of the curve."""
        other = k - 1 if side == 0 else k + 1
        if other < 0 or other >= len(self.keys):
            return None
        return abs(self.keys[other][0] - self.keys[k][0]) or None

    def handle_points(self, k):
        """Where key k's handles are drawn (in, out): at the curve's control points (its length along
        its slope, a share of its span), else a fixed length on screen past the curve's ends."""
        from groomlab.ui import theme
        r = self.plot()
        lo, hi = self.value_range()
        at = self.to_screen(*self.keys[k])
        out = []
        box = QtCore.QRectF(self.rect()).adjusted(4, 4, -4, -4)  # (kept where a click reaches it)
        for side, (slope, share) in enumerate(zip(self.slopes(k), self.lengths(k))):
            dx, dy = r.width(), -slope * r.height() / (hi - lo)  # one unit of position along the slope
            norm = (dx * dx + dy * dy) ** 0.5 or 1.0
            sign = -1.0 if side == 0 else 1.0
            ux, uy = sign * dx / norm, sign * dy / norm
            span = self.span(k, side)
            reach = share * span * norm if span else theme.px(self.HANDLE)
            if ux > 1e-6:
                reach = min(reach, (box.right() - at.x()) / ux)
            elif ux < -1e-6:
                reach = min(reach, (box.left() - at.x()) / ux)
            if uy > 1e-6:
                reach = min(reach, (box.bottom() - at.y()) / uy)
            elif uy < -1e-6:
                reach = min(reach, (box.top() - at.y()) / uy)
            reach = max(reach, 8.0)
            out.append(QtCore.QPointF(at.x() + ux * reach, at.y() + uy * reach))
        return out

    def handle_at(self, point):
        """(key, side) of the picked key's handle under `point`, or None."""
        k = self._picked
        if k is None or self.linear or k >= len(self.keys):
            return None
        for side, at in enumerate(self.handle_points(k)):
            if self.handle_shown(k, side) and QtCore.QLineF(at, point).length() < 7:
                return k, side
        return None

    def slope_toward(self, k, side, point):
        """(slope, length) a handle of key k dragged to `point` gives: the slope kept within
        _MAX_SLOPE, the length a share of the span on that side (None past the curve's ends)."""
        r = self.plot()
        lo, hi = self.value_range()
        at = self.to_screen(*self.keys[k])
        dp = (point.x() - at.x()) / r.width()
        dv = (at.y() - point.y()) / r.height() * (hi - lo)
        if side == 0:
            dp, dv = -dp, -dv  # the in handle points back along the curve
        dp = max(dp, 1e-4)
        span = self.span(k, side)
        length = min(max(dp / span, _MIN_LENGTH), _MAX_LENGTH) if span else None
        return max(-_MAX_SLOPE, min(_MAX_SLOPE, dv / dp)), length

    # -- Drawing -------------------------------------------------------------------

    def evaluate(self, t):
        """The ramp at t, as groomlab's core evaluates it (handles, or straight segments)."""
        return ramp_at(self.keys, self.handles, self.linear, t)

    def paintEvent(self, event):
        painter = QtGui.QPainter(self)
        painter.setRenderHint(QtGui.QPainter.Antialiasing)
        r = self.plot()
        from groomlab.ui import theme
        t = theme.current()
        curve = t.qcolor(t.get("ui.sliders", ["yellow"])[0] if t.get("ui.sliders") else "yellow")
        painter.fillRect(self.rect(), t.qcolor("ui.panel"))
        painter.setPen(QtGui.QPen(t.qcolor("ui.raised"), 1))
        for k in range(5):
            x = r.left() + r.width() * k / 4.0
            y = r.top() + r.height() * k / 4.0
            painter.drawLine(QtCore.QPointF(x, r.top()), QtCore.QPointF(x, r.bottom()))
            painter.drawLine(QtCore.QPointF(r.left(), y), QtCore.QPointF(r.right(), y))
        # The curve, flat past the end keys, as it evaluates.
        path = QtGui.QPainterPath(self.to_screen(0.0, self.evaluate(0.0)))
        for i in range(1, 129):
            u = i / 128.0  # not `t`: that is the theme, read again below
            path.lineTo(self.to_screen(u, self.evaluate(u)))
        fill = QtGui.QPainterPath(path)
        fill.lineTo(QtCore.QPointF(r.right(), r.bottom()))
        fill.lineTo(QtCore.QPointF(r.left(), r.bottom()))
        wash = QtGui.QColor(curve)
        wash.setAlpha(40)
        painter.fillPath(fill, wash)
        painter.setPen(QtGui.QPen(curve, 2))
        painter.drawPath(path)
        # The picked key's handles: a line each side, a dot at its end (hollow while automatic).
        picked = self._picked if self._picked is not None and self._picked < len(self.keys) and not self.linear else None
        if picked is not None:
            at = self.to_screen(*self.keys[picked])
            set_ = self.handles[picked] is not None
            for side, end in enumerate(self.handle_points(picked)):
                if not self.handle_shown(picked, side):
                    continue
                hot = self._handle == (picked, side)
                painter.setPen(QtGui.QPen(t.qcolor("ui.textDim"), 1))
                painter.drawLine(at, end)
                painter.setPen(QtGui.QPen(t.qcolor("ui.text") if hot else curve, 1.5))
                painter.setBrush(t.qcolor("ui.text") if hot else (curve if set_ else QtCore.Qt.NoBrush))
                painter.drawEllipse(end, 3.5, 3.5)
        for i, (p, v) in enumerate(self.keys):
            hot = i in (self._drag, self._hover, picked)
            painter.setPen(QtGui.QPen(t.qcolor("ui.border"), 1))
            painter.setBrush(t.qcolor("ui.text") if hot else curve)
            painter.drawEllipse(self.to_screen(p, v), 5 if hot else 4, 5 if hot else 4)
        painter.setPen(t.qcolor("ui.textDim"))
        lo, hi = self.value_range()
        label = self.ends[0] + " " * 6 + self.ends[1]
        shown = self._drag if self._drag is not None else self._hover
        if self._handle is not None:
            k, side = self._handle
            label = "%s: slope %.3f, length %.2f" % ("in" if side == 0 else "out", self.slopes(k)[side], self.lengths(k)[side])
        elif shown is not None:
            label = "%.2f : %.3f" % tuple(self.keys[shown])
        painter.drawText(QtCore.QRectF(r.left(), r.bottom() + 1, r.width(), 14),
                         QtCore.Qt.AlignLeft | QtCore.Qt.AlignVCenter, label)
        painter.drawText(QtCore.QRectF(r.left(), r.bottom() + 1, r.width(), 14),
                         QtCore.Qt.AlignRight | QtCore.Qt.AlignVCenter, "%g to %g" % (lo, hi))

    # -- Editing ---------------------------------------------------------------------

    def value(self):
        loaded = getattr(self, "_loaded", None)
        if loaded is not None and loaded[1] == self._state():
            return loaded[0]  # (not edited: as it came)
        return ramp_value(self.keys, self.handles, self.linear)

    def setValue(self, keys):
        self._set(keys or [])
        if self._picked is not None and self._picked >= len(self.keys):
            self._picked = None
        self.update()

    def set_handle(self, k, slope_in, slope_out=None, length_in=_THIRD, length_out=_THIRD):
        """Key k's handles: its slope into it and out of it (the same both sides without slope_out)
        and their lengths (shares of their spans); None: automatic."""
        if slope_in is None:
            self.handles[k] = None
        else:
            slope_out = slope_in if slope_out is None else slope_out
            self.handles[k] = [float(slope_in), float(slope_out), float(length_in), float(length_out)]
        self.update()

    def corner(self, k):
        """Key k a corner: straight toward each neighbor (its handles along the lines to them)."""
        keys = self.keys

        def secant(a, b):
            span = keys[b][0] - keys[a][0]
            return (keys[b][1] - keys[a][1]) / span if span > 0 else 0.0

        slope_in = secant(k - 1, k) if k > 0 else (secant(k, k + 1) if k + 1 < len(keys) else 0.0)
        slope_out = secant(k, k + 1) if k + 1 < len(keys) else slope_in
        self.set_handle(k, slope_in, slope_out, *self.lengths(k))

    def mousePressEvent(self, event):
        pos = qt.event_pos(event)
        if event.button() == QtCore.Qt.LeftButton:
            handle = self.handle_at(pos)
            if handle is not None:
                self._handle = handle
                self.update()
                return
        i = self.key_at(pos)
        if event.button() == QtCore.Qt.RightButton:
            if i is not None:
                self._key_menu(i, qt.event_global_pos(event))
            else:
                self._presets(qt.event_global_pos(event))
            return
        if event.button() != QtCore.Qt.LeftButton:
            return
        if i is None:
            p, v = self.from_screen(pos)
            i = ramp_add_key(self.keys, self.handles, p, v)  # (between the ends)
        self._drag = i
        self._picked = i
        self.update()

    def mouseMoveEvent(self, event):
        pos = qt.event_pos(event)
        if self._handle is not None:
            k, side = self._handle
            slope, length = self.slope_toward(k, side, pos)
            h = self.handles[k]
            alone = bool(event.modifiers() & QtCore.Qt.AltModifier) or (h is not None and h[0] != h[1])
            alone = alone and not self.is_end(k)  # (an end's one handle: both sides, the outer doing nothing)
            slopes, lengths = list(self.slopes(k)), list(self.lengths(k))
            if alone:
                slopes[side] = slope
            else:
                slopes = [slope, slope]
            if length is not None:  # (this handle's length alone: each side its own)
                lengths[side] = length
            self.handles[k] = slopes + lengths
            self.update()
            self.dragged.emit(self.value())
            return
        if self._drag is None:
            hover = self.key_at(pos)
            if hover != self._hover:
                self._hover = hover
                self.update()
            return
        p, v = self.from_screen(pos)
        if self.is_end(self._drag):
            p = self.keys[self._drag][0]  # (an end stays at 0 or 1: up and down only)
        self.keys[self._drag] = [p, v]
        self._drag = self._sort(self._drag)
        self._picked = self._drag
        self.update()
        self.dragged.emit(self.value())

    def mouseReleaseEvent(self, event):
        if self._handle is not None or self._drag is not None:
            self._handle = None
            self._drag = None
            self.update()
            self.committed.emit(self.value())

    def mouseDoubleClickEvent(self, event):
        handle = self.handle_at(qt.event_pos(event))
        if handle is not None:  # the automatic slope again
            self._handle = None
            self.set_handle(handle[0], None)
            self.committed.emit(self.value())

    def _key_menu(self, i, global_pos):
        menu = QtWidgets.QMenu(self)

        def remove():
            if self.is_end(i):
                return
            del self.keys[i]
            del self.handles[i]
            self._picked = None
            self.update()
            self.committed.emit(self.value())

        def corner():
            self.corner(i)
            self._picked = i
            self.committed.emit(self.value())

        def auto():
            self.set_handle(i, None)
            self.committed.emit(self.value())

        remove_action = menu.addAction("Remove Key", remove)
        remove_action.setEnabled(not self.is_end(i))
        if self.is_end(i):
            remove_action.setToolTip("The curve's ends stay (at 0 and 1: drag them up and down)")
        menu.addAction("Corner", corner).setToolTip("Straight toward each neighbor: a sharp turn at the key")
        auto_action = menu.addAction("Auto Handles", auto)
        auto_action.setToolTip("The key's slope worked out from its neighbors again")
        auto_action.setEnabled(self.handles[i] is not None)
        menu.setToolTipsVisible(True)
        qt.exec_(menu, global_pos)

    def _flipped(self):
        return flipped_ramp(self.value())

    def _presets(self, global_pos):
        menu = QtWidgets.QMenu(self)
        menu.setToolTipsVisible(True)
        for label, keys, tip in self.presets():
            # (A plain key list: the curve keeps its smooth or straight segments.)
            action = menu.addAction(label, lambda k=keys: (self.setValue(k), self.committed.emit(self.value())))
            action.setToolTip(tip)
        menu.addSeparator()
        straight = menu.addAction("Linear (straight segments)")
        straight.setCheckable(True)
        straight.setChecked(self.linear)
        straight.toggled.connect(lambda on: (setattr(self, "linear", on), self.update(),
                                             self.committed.emit(self.value())))
        menu.addAction("Flip (%s to %s)" % (self.ends[1], self.ends[0]), lambda: (self.setValue(self._flipped()),
                                                      self.committed.emit(self.value())))
        qt.exec_(menu, global_pos)


# ---------------------------------------------------------------------------
# Color swatches. A color param (a vec3 whose spec unit is "color") holds linear values in the
# rendering space (as Maya's own color attributes and Arnold's colors do); the swatch shows it as
# Maya shows a color: through the view transform with color management on
# (cmds.colorManagementConvert), as it is with it off. Clicking it opens Maya's color editor on
# the value (which works in the rendering space itself); the picked value goes to `picked`.

def display_color(rgb):
    """The display values (0-1) a linear rendering-space color shows as in Maya: through the view
    transform with color management on, the values themselves with it off (or outside Maya)."""
    rgb = [max(0.0, float(c)) for c in list(rgb)[:3]]
    try:
        from maya import cmds
        if cmds.colorManagementPrefs(query=True, cmEnabled=True):
            shown = cmds.colorManagementConvert(toDisplaySpace=rgb)
            if shown and len(shown) >= 3:
                rgb = [float(c) for c in shown[:3]]
    except Exception:
        pass
    return [min(1.0, max(0.0, c)) for c in rgb]


def ask_color(rgb):
    """Maya's color editor on `rgb` (linear, the rendering space); the color picked, or None when
    cancelled. (Modal: scripted sessions call ColorSwatch.apply instead of clicking.)"""
    from maya import cmds
    result = cmds.colorEditor(rgbValue=[float(c) for c in list(rgb)[:3]])
    parts = result.split()
    if len(parts) < 4 or float(parts[3]) == 0.0:  # the last value: 1 OK, 0 cancelled
        return None
    return [float(c) for c in parts[:3]]


class ColorSwatch(QtWidgets.QToolButton):
    """A color param's swatch: the color as Maya displays it (display_color), its linear values in
    the tooltip; a click picks another (`ask`, Maya's color editor by default) and emits `picked`
    with the new linear values. apply(rgb) does what a pick does, without the editor."""

    picked = QtCore.Signal(list)

    def __init__(self, rgb=(1.0, 1.0, 1.0), ask=None, parent=None):
        super(ColorSwatch, self).__init__(parent)
        self.setObjectName("colorSwatch")
        self.setAutoRaise(False)
        self.setFixedSize(QtCore.QSize(36, 20))
        self._ask = ask or ask_color
        self.rgb = [1.0, 1.0, 1.0]
        self.clicked.connect(self.choose)
        self.set_color(rgb)

    def set_color(self, rgb):
        """Show `rgb` (linear) without emitting."""
        self.rgb = [float(c) for c in list(rgb)[:3]]
        shown = self.shown()
        self.setStyleSheet("QToolButton#colorSwatch { background-color: rgb(%d, %d, %d); border: 1px solid #222; }"
                           % tuple(int(round(255 * c)) for c in shown))
        self.setToolTip("Linear %.3f, %.3f, %.3f (click to pick)" % tuple(self.rgb))

    def shown(self):
        """The display color the swatch paints (0-1)."""
        return display_color(self.rgb)

    def apply(self, rgb):
        """Take `rgb` (linear) as picked: show it and emit `picked`."""
        self.set_color(rgb)
        self.picked.emit(list(self.rgb))

    def choose(self):
        rgb = self._ask(self.rgb)
        if rgb is not None:
            self.apply(rgb)


# -- Brush alphas ----------------------------------------------------------------

_alpha_icons = {}  # path -> (modified time, QIcon)


def alpha_icon(path, size=64):
    """An alpha's thumbnail (white: full weight) as an icon, kept until its file changes; a dashed
    empty square for none ("")."""
    pixmap = QtGui.QPixmap(size, size)
    if not path:
        pixmap.fill(QtCore.Qt.transparent)
        painter = QtGui.QPainter(pixmap)
        pen = QtGui.QPen(QtGui.QColor(140, 140, 140), 2, QtCore.Qt.DashLine)
        painter.setPen(pen)
        painter.drawRect(4, 4, size - 9, size - 9)
        painter.drawLine(8, size - 9, size - 9, 8)
        painter.end()
        return QtGui.QIcon(pixmap)
    try:
        stamp = os.path.getmtime(path)
    except OSError:
        stamp = None
    cached = _alpha_icons.get(path)
    if cached and cached[0] == stamp:
        return cached[1]
    import groomlab_core
    try:
        data = groomlab_core.brush_alpha_thumbnail(path, size)
    except ValueError:
        return alpha_icon("", size)
    image = QtGui.QImage(data, size, size, size, QtGui.QImage.Format_Grayscale8).copy()
    icon = QtGui.QIcon(QtGui.QPixmap.fromImage(image))
    _alpha_icons[path] = (stamp, icon)
    return icon


class AlphaPicker(QtWidgets.QWidget):
    """The Paint brush's alpha: a thumbnail button (and the alpha's name) opening a grid of the
    library's alphas (None first, the user's own, then the shipped ones), with Add Alpha... and the
    folder below it; right-click the button for the same. Emits changed(path) ("" none)."""

    changed = QtCore.Signal(str)
    THUMB = 64

    def __init__(self, parent=None):
        super(AlphaPicker, self).__init__(parent)
        self.path = ""
        row = QtWidgets.QHBoxLayout(self)
        row.setContentsMargins(0, 0, 0, 0)
        row.setSpacing(theme_px(8))
        self.button = QtWidgets.QToolButton()
        self.button.setObjectName("alphaButton")
        self.button.setIconSize(QtCore.QSize(theme_px(40), theme_px(40)))
        self.button.setPopupMode(QtWidgets.QToolButton.InstantPopup)
        self.button.setContextMenuPolicy(QtCore.Qt.CustomContextMenu)
        self.button.customContextMenuRequested.connect(self.context_menu)
        self.name = QtWidgets.QLabel()
        row.addWidget(self.button)
        row.addWidget(self.name, 1)
        self.popup = QtWidgets.QMenu(self.button)
        self.grid = QtWidgets.QListWidget()
        self.grid.setObjectName("alphaGrid")
        self.grid.setViewMode(QtWidgets.QListView.IconMode)
        self.grid.setIconSize(QtCore.QSize(self.THUMB, self.THUMB))
        self.grid.setGridSize(QtCore.QSize(self.THUMB + theme_px(18), self.THUMB + theme_px(26)))
        self.grid.setResizeMode(QtWidgets.QListView.Adjust)
        self.grid.setMovement(QtWidgets.QListView.Static)
        self.grid.setWordWrap(True)
        self.grid.setFixedSize((self.THUMB + theme_px(18)) * 4 + theme_px(24), (self.THUMB + theme_px(26)) * 3 + theme_px(8))
        self.grid.itemClicked.connect(self._picked)
        panel = QtWidgets.QWidget()
        column = QtWidgets.QVBoxLayout(panel)
        column.setContentsMargins(theme_px(6), theme_px(6), theme_px(6), theme_px(6))
        column.addWidget(self.grid)
        buttons = QtWidgets.QHBoxLayout()
        add = QtWidgets.QPushButton("Add Alpha...")
        add.setToolTip("Copy an image (PNG, JPEG, TGA, PSD...) into your alpha folder: every host lists it")
        add.clicked.connect(self.add)
        folder = QtWidgets.QPushButton("Open Folder")
        folder.setToolTip("Your alpha folder (Documents/GroomLab/alphas): images dropped there are listed too")
        folder.clicked.connect(self.open_folder)
        buttons.addWidget(add)
        buttons.addWidget(folder)
        buttons.addStretch(1)
        column.addLayout(buttons)
        action = QtWidgets.QWidgetAction(self.popup)
        action.setDefaultWidget(panel)
        self.popup.addAction(action)
        self.popup.aboutToShow.connect(self.fill)
        self.button.setMenu(self.popup)
        self.show_alpha()

    def fill(self):
        """The library as it is now (images dropped in a folder since show up)."""
        import groomlab
        self.grid.clear()
        entries = [{"name": "None", "path": ""}] + groomlab.brush_alphas()
        for entry in entries:
            item = QtWidgets.QListWidgetItem(alpha_icon(entry["path"], self.THUMB), entry["name"])
            item.setData(QtCore.Qt.UserRole, entry["path"])
            item.setToolTip(entry["path"] or "No alpha: the brush's falloff alone")
            item.setTextAlignment(QtCore.Qt.AlignHCenter | QtCore.Qt.AlignTop)
            self.grid.addItem(item)
            if os.path.normcase(entry["path"]) == os.path.normcase(self.path):
                self.grid.setCurrentItem(item)

    def _picked(self, item):
        self.popup.close()
        self.set_path(item.data(QtCore.Qt.UserRole) or "")

    def set_path(self, path, emit=True):
        """Shows the alpha (a file gone: none) and, with `emit`, tells the brush."""
        path = path if path and os.path.isfile(path) else ""
        changed = path != self.path
        self.path = path
        self.show_alpha()
        if emit and changed:
            self.changed.emit(path)

    def show_alpha(self):
        self.button.setIcon(alpha_icon(self.path, self.THUMB))
        name = os.path.splitext(os.path.basename(self.path))[0] if self.path else "None"
        self.name.setText(name)
        self.button.setToolTip((self.path or "No alpha") + " (click: pick one; right-click: more)")

    def add(self):
        import groomlab
        self.popup.close()
        files, _filter = QtWidgets.QFileDialog.getOpenFileNames(
            self, "Add Alpha", "", "Images (*.png *.jpg *.jpeg *.tga *.bmp *.psd *.gif *.hdr *.pic *.pnm *.ppm *.pgm)")
        added = ""
        for f in files:
            try:
                added = groomlab.add_brush_alpha(f)
            except ValueError as e:
                QtWidgets.QMessageBox.warning(self, "Add Alpha", str(e))
        if added:
            self.set_path(added)

    def open_folder(self):
        import groomlab
        self.popup.close()
        folder = groomlab.brush_alpha_folder()
        if folder:
            QtGui.QDesktopServices.openUrl(QtCore.QUrl.fromLocalFile(folder))

    def context_menu(self, pos):
        menu = QtWidgets.QMenu(self)
        clear = menu.addAction("Clear Alpha")
        clear.setEnabled(bool(self.path))
        clear.triggered.connect(lambda: self.set_path(""))
        menu.addAction("Add Alpha...").triggered.connect(self.add)
        menu.addAction("Open Alpha Folder").triggered.connect(self.open_folder)
        qt.exec_(menu, self.button.mapToGlobal(pos))
