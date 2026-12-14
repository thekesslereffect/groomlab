# SPDX-License-Identifier: Apache-2.0
"""Find Command (GroomLab > Find Command..., the Groom Tools' search): one box over every GroomLab
command (the GroomLab menu's, engine/ui/menus.json), every brush and every graph preset. Type to
filter (words in any order; letters in order match too), Up / Down to move, Enter to run, Esc to
close. It is how the menus and panels can stay short: anything not on screen is a few keys away.

    from groomlab.ui import find_command
    find_command.show()
"""

import groomlab_core

from groomlab.ui.qt import QtCore, QtWidgets

from groomlab.ui import definitions, theme, widgets

_window = None


def entries():
    """[(label, detail, kind, fn)]: the brushes, the GroomLab menu's commands (by their submenu),
    the graph presets."""
    from groomlab.ui import menu, palette
    found = []
    for tool in palette.CATALOG:
        found.append((tool["label"], tool["hint"], "Brush",
                      lambda t=tool["id"]: _brush(t)))
    bind = definitions.binder(menu.ACTIONS)

    def walk(items, where):
        for item in items:
            if item["kind"] == "submenu":
                walk(item["items"], item["label"])
            elif item["kind"] == "action" and item["id"] != "commands.find":
                try:
                    fn = bind(item)
                except KeyError:  # (an entry the menu binds by hand, as the theme's: left out)
                    continue
                found.append((item["label"].replace("...", ""), item["tip"], where or "GroomLab", fn))
    try:
        walk(definitions.resolve(definitions.get("menus/main"), values=menu.VALUES, generators=menu.GENERATORS), "")
    except Exception:  # (a menu generator that needs a scene)
        walk(definitions.resolve(definitions.get("menus/main")), "")
    try:
        from groomlab import presets
        for name in presets.list_presets():
            found.append(("Preset: " + presets.title_of(name), "Apply the graph preset to the current groom",
                          "Graph", lambda n=name: _preset(n)))
    except Exception:
        pass
    return found


def _brush(tool):
    from groomlab.ui import palette
    tools = palette.show(tab="tools")
    if tools is not None:
        tools.activate(tool)


def _preset(name):
    import groomlab
    from groomlab import presets
    groom = groomlab.active_groom()
    if not groom:
        raise RuntimeError("select a groom first")
    presets.apply_preset(groom, name)


class FindCommand(QtWidgets.QFrame):
    """The search box and its results, a popup over the window that opened it."""

    def __init__(self, parent=None):
        super(FindCommand, self).__init__(parent, QtCore.Qt.Popup | QtCore.Qt.FramelessWindowHint | QtCore.Qt.NoDropShadowWindowHint)
        # A see-through window around a rounded card (a top-level window is square: its corners
        # show round only so).
        self.setAttribute(QtCore.Qt.WA_TranslucentBackground, True)
        self.setFixedWidth(theme.px(460))
        outer = QtWidgets.QVBoxLayout(self)
        outer.setContentsMargins(0, 0, 0, 0)
        self.body = QtWidgets.QFrame()
        self.body.setObjectName("findCommand")
        self.body.setProperty("role", "card")
        self.body.setAttribute(QtCore.Qt.WA_StyledBackground, True)
        outer.addWidget(self.body)
        column = QtWidgets.QVBoxLayout(self.body)
        pad = theme.px(8)
        column.setContentsMargins(pad, pad, pad, pad)
        column.setSpacing(theme.px(6))
        self.box = QtWidgets.QLineEdit()
        self.box.setObjectName("findCommandBox")
        self.box.setPlaceholderText("Find a GroomLab command: alembic, comb, bake, preset...")
        self.box.textChanged.connect(self.filter)
        self.box.installEventFilter(self)
        column.addWidget(self.box)
        self.list = QtWidgets.QListWidget()
        self.list.setObjectName("findCommandList")
        self.list.itemActivated.connect(lambda item: self.run(item))
        self.list.itemClicked.connect(lambda item: self.run(item))
        column.addWidget(self.list)
        self.foot = widgets.small_label("")
        column.addWidget(self.foot)
        self._entries = entries()
        theme.style(self.body, surface="panel")  # (the card: the window itself paints nothing)
        self.filter("")

    def filter(self, text):
        # The core's ranking (node_catalog.h findCommandShown: the app's too).
        picked = groomlab_core.find_command_shown(text, [(e[0], e[1], e[2] == "Brush") for e in self._entries])
        self.list.clear()
        for label, detail, kind, fn in (self._entries[i] for i in picked):
            item = QtWidgets.QListWidgetItem("%s    · %s" % (label, kind))
            item.setToolTip(detail)
            item.setData(QtCore.Qt.UserRole, fn)
            self.list.addItem(item)
        if self.list.count():
            self.list.setCurrentRow(0)
        rows = min(max(self.list.count(), 1), groomlab_core.COMMANDS_SHOWN)
        self.list.setFixedHeight(rows * max(self.list.sizeHintForRow(0), theme.px(22)) + theme.px(4))
        self.foot.setText("%d commands, brushes and presets · Enter runs · Esc closes" % len(self._entries)
                          if not text.strip() else "%d found" % self.list.count())
        self.adjustSize()

    def eventFilter(self, obj, event):
        if obj is self.box and event.type() == QtCore.QEvent.KeyPress:
            key = event.key()
            if key in (QtCore.Qt.Key_Down, QtCore.Qt.Key_Up):
                row = self.list.currentRow() + (1 if key == QtCore.Qt.Key_Down else -1)
                self.list.setCurrentRow(max(0, min(self.list.count() - 1, row)))
                return True
            if key in (QtCore.Qt.Key_Return, QtCore.Qt.Key_Enter):
                self.run(self.list.currentItem())
                return True
            if key == QtCore.Qt.Key_Escape:
                self.close()
                return True
        return super(FindCommand, self).eventFilter(obj, event)

    def run(self, item):
        if item is None:
            return
        fn = item.data(QtCore.Qt.UserRole)
        self.close()
        try:
            fn()
        except Exception as e:  # (a command run from here says why it couldn't, as the menu does)
            try:
                from maya import cmds
                cmds.warning("GroomLab: %s" % e)
            except Exception:
                pass

    def open_over(self, widget=None):
        anchor = widget.window() if widget is not None else None
        if anchor is not None:
            point = anchor.mapToGlobal(QtCore.QPoint((anchor.width() - self.width()) // 2, theme.px(60)))
            self.move(point)
        self.show()
        self.box.setFocus()


def show(widget=None):
    """Open Find Command over `widget`'s window (else Maya's main window)."""
    global _window
    if widget is None:
        try:
            widget = widgets._maya_main_window()
        except Exception:
            widget = None
    _window = FindCommand(widget)
    _window.open_over(widget)
    return _window
