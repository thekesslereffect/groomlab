# SPDX-License-Identifier: Apache-2.0
"""The Groom Tools tabs besides the brushes (Qt: groomlab.ui.qt):

    Guides  (a section of the Tools tab) the groups guides live in, and edits on many at once
    Paint   maps: 0-1 values (gray, or color r g b a) painted on the guides, the scalp's vertices or a
            texture, that any param can read (and HairColor, as painted hair color)
    Sculpt  correctives: sculpt layers on top of the groom
    Reference  photos as cameras: look through them, line them up with the mesh (by points), lock them

Each tab works on its owner's groom (the Groom Tools' pinned or selected one)
and refreshes itself when the groom's guides or graph change.
"""

import os

from groomlab.ui import qt
from groomlab.ui.qt import QtCore, QtWidgets

import groomlab
from groomlab import graph as gm
from groomlab.ui import definitions, menu, theme, widgets


class _GroomTab(QtWidgets.QWidget):
    """A tab following one groom: refresh() when it or its guides and graph change."""

    WATCH = ("guideData", "graph")
    LIGHT = ()  # attributes whose change calls light_refresh() instead of refresh()

    def __init__(self, owner):
        super(_GroomTab, self).__init__()
        self.owner = owner
        self.groom = None
        self._callback = [None]  # the MMessage callback id, in a box the destroyed signal can reach
        self._pending = False
        # Qt deletes the widget under its wrapper (a closed dock, a workspace change): the
        # callback must go with it, or it keeps firing into a dead tab.
        self.destroyed.connect(lambda *_, box=self._callback: _remove_callback(box))

    def set_groom(self, groom):
        # The node, not just its name: a new scene's groom of the same name is another node,
        # and the attribute callback must move to it.
        from maya import cmds
        node = (cmds.ls(groom, uuid=True) or [None])[0] if groom else None
        if groom != self.groom or node != getattr(self, "_node", None):
            self.groom = groom
            self._node = node
            self._watch()
        self.refresh()

    def unwatch(self):
        """Stop following the groom (closing, or the owner closing)."""
        _remove_callback(self._callback)

    def closeEvent(self, event):
        self.unwatch()
        super(_GroomTab, self).closeEvent(event)

    def status(self, text):
        self.owner.status.setText(text)

    def run(self, fn, *args, **kwargs):
        try:
            result = fn(*args, **kwargs)
            self.status("")
            return result if result is not None else True
        except (RuntimeError, ValueError, gm.GraphError, OSError, IOError) as e:
            from groomlab.ui import messages
            self.status(messages.plain(e))
            return None

    def need(self):
        if not self.groom:
            self.status("Select a groom.")
        return bool(self.groom)

    def _watch(self):
        from maya.api import OpenMaya as om
        _remove_callback(self._callback)
        if not self.groom:
            return
        try:
            node = om.MSelectionList().add(self.groom).getDependNode(0)
        except RuntimeError:
            return
        box = self._callback

        def changed(message, plug, other, data):
            if not message & om.MNodeMessage.kAttributeSet:
                return
            name = plug.partialName(useLongNames=True)
            if name not in self.WATCH and name not in self.LIGHT:
                return
            if not widgets.alive(self):  # the tab is gone
                _remove_callback(box)
                return
            if name not in self.WATCH:
                if not getattr(self, "_light_pending", False):
                    self._light_pending = True
                    QtCore.QTimer.singleShot(0, self._light_deferred)
                return
            if not self._pending:
                self._pending = True
                QtCore.QTimer.singleShot(0, self._deferred)

        box[0] = om.MNodeMessage.addAttributeChangedCallback(node, changed)

    def _deferred(self):
        self._pending = False
        from maya import cmds
        try:
            self.objectName()
        except RuntimeError:
            return
        if self.groom and cmds.objExists(self.groom):
            self.refresh()

    def _light_deferred(self):
        self._light_pending = False
        from maya import cmds
        try:
            self.objectName()
        except RuntimeError:
            return
        if self.groom and cmds.objExists(self.groom):
            self.light_refresh()

    def refresh(self):
        pass

    def light_refresh(self):
        pass

    def show_empty(self, view, count, hide_view=True):
        """The list's empty state (the app's: a soft-accent disc, a title, a sentence) while the
        groom has none of its items; the list itself then hidden (`hide_view`)."""
        empty = count == 0 and bool(self.groom)
        self.empty.setVisible(empty)
        if hide_view:
            view.setVisible(not empty)


# Deleting a texture map deletes its file too (the maps list's right-click menu turns it off).
DELETE_MAP_FILES_VAR = "groomLabDeleteMapFiles"


def delete_map_files():
    """Whether Delete deletes a texture map's file too (on unless turned off)."""
    from maya import cmds
    return not cmds.optionVar(exists=DELETE_MAP_FILES_VAR) or bool(cmds.optionVar(query=DELETE_MAP_FILES_VAR))


def set_delete_map_files(on):
    from maya import cmds
    cmds.optionVar(intValue=(DELETE_MAP_FILES_VAR, int(bool(on))))


def _remove_callback(box):
    """Drop the MMessage callback whose id is in `box` (a one-item list), if any."""
    if box[0] is None:
        return
    from maya.api import OpenMaya as om
    try:
        om.MMessage.removeCallback(box[0])
    except RuntimeError:
        pass
    box[0] = None


def _action_bar(chips, glyphs):
    """One row of a list's actions, the same in every tab: the main ones as labelled chips on the
    left, the rest as small glyphs on the right. Each is (text, tooltip, slot), the glyphs' text a
    widgets.GLYPHS name; a slot may be a QMenu (the button opens it)."""
    bar = QtWidgets.QHBoxLayout()
    bar.setSpacing(theme.px(4))
    made = []
    for group, role in ((chips, "chip"), (glyphs, None)):
        if role is None:
            bar.addStretch(1)
        for text, tip, slot in group:
            b = QtWidgets.QToolButton()
            b.setText(text)
            b.setToolTip(tip)
            if role:
                b.setProperty("role", role)
            else:
                b.setAutoRaise(True)
                b.setFixedSize(theme.px(28), theme.px(26))
                if text in widgets.GLYPHS:  # a drawn glyph (it follows the theme's text color)
                    b.setText("")
                    b.setIcon(widgets.glyph(text))
                    b.setIconSize(QtCore.QSize(theme.px(18), theme.px(18)))
                    b.glyph = text
                    b.setProperty("role", "glyph")
            if isinstance(slot, QtWidgets.QMenu):
                b.setMenu(slot)
                b.setPopupMode(QtWidgets.QToolButton.InstantPopup)
            else:
                b.clicked.connect(lambda _=False, s=slot: s())
            bar.addWidget(b)
            made.append(b)
    return bar, made


def _bar(entries, bind, owner):
    """_action_bar from a list's bar (engine/ui/lists.json): the entries with a glyph on the right, the
    rest as chips; a submenu entry's button opens its menu (filled from the definitions)."""
    chips, glyphs = [], []
    for item in definitions.resolve(entries, None):
        if item["kind"] == "submenu":
            slot = QtWidgets.QMenu(owner)
            widgets.fill_menu(slot, definitions.items_of(item["entry"]), bind, None)
            slot.setToolTipsVisible(True)
        else:
            slot = bind(item)
        (glyphs if item["glyph"] else chips).append((item["glyph"] or item["label"], item["tip"], slot))
    return _action_bar(chips, glyphs)


# The lists' labelled actions (+ New, Import..., Fix Frame) as glyphs in their section's header.
HEADER_GLYPHS = {"group.new": "plus", "map.new": "plus", "map.import": "import", "corrective.new": "plus",
                 "corrective.fixFrame": "key", "photo.import": "import", "photo.addView": "camera"}


def _glyphs(entries, bind, owner):
    """A list's bar (engine/ui/lists.json) as glyph buttons, {action id: button}: the labelled ones
    with HEADER_GLYPHS' glyph (for the section's header), the rest with their own (for the picked
    item's box); a submenu entry's button opens its menu (filled from the definitions)."""
    made = {}
    for item in definitions.resolve(entries, None):
        name = HEADER_GLYPHS.get(item["id"]) or item["glyph"]
        if not name:
            continue
        tip = item["label"] + ": " + item["tip"] if item["label"] and item["tip"] else item["tip"] or item["label"]
        if item["kind"] == "submenu":
            menu_ = QtWidgets.QMenu(owner)
            widgets.fill_menu(menu_, definitions.items_of(item["entry"]), bind, None)
            menu_.setToolTipsVisible(True)
            made[item["id"]] = widgets.glyph_button(name, tip, menu=menu_)
        else:
            slot = bind(item)
            if isinstance(slot, QtWidgets.QMenu):  # (a menu the tab fills as it opens)
                made[item["id"]] = widgets.glyph_button(name, tip, menu=slot)
            else:
                made[item["id"]] = widgets.glyph_button(name, tip, slot)
    return made


def dot_icon(color, dashed=False):
    """A list row's color dot (a group's): `color` filled; dashed: its automatic one, in a ring."""
    from groomlab.ui.qt import QtGui
    size = theme.px(12)
    pixmap = QtGui.QPixmap(size, size)
    pixmap.fill(QtCore.Qt.transparent)
    painter = QtGui.QPainter(pixmap)
    painter.setRenderHint(QtGui.QPainter.Antialiasing)
    d = size * 0.72
    if dashed:  # the automatic color: a ring
        pen = QtGui.QPen(QtGui.QColor(color or "#888888"))
        pen.setWidthF(max(1.0, size / 6.0))
        painter.setPen(pen)
        painter.setBrush(QtCore.Qt.NoBrush)
        d -= pen.widthF()
    else:
        painter.setPen(QtCore.Qt.NoPen)
        painter.setBrush(QtGui.QColor(color or "#888888"))
    painter.drawEllipse(QtCore.QRectF((size - d) / 2.0, (size - d) / 2.0, d, d))
    painter.end()
    return QtGui.QIcon(pixmap)


def fit_rows(view, minimum=1, maximum=12):
    """A list (QListWidget / QTreeWidget) as tall as its rows, between `minimum` and `maximum`
    rows: plain rows in the column, no box of their own to scroll."""
    if view.property("role") != "rows":
        view.setProperty("role", "rows")
        widgets.repolish(view)
    if isinstance(view, QtWidgets.QTreeWidget):
        count, it = 0, QtWidgets.QTreeWidgetItemIterator(view)
        while it.value():
            count += 1
            it += 1
        row = view.sizeHintForRow(0) if count else 0
    else:
        count = view.count()
        row = view.sizeHintForRow(0) if count else 0
    row = max(row, theme.px(22))
    rows = min(max(count, minimum), maximum)
    view.setFixedHeight(rows * row + 2 * view.frameWidth() + theme.px(2))
    view.setVerticalScrollBarPolicy(QtCore.Qt.ScrollBarAsNeeded if count > maximum else QtCore.Qt.ScrollBarAlwaysOff)



def _missing_map_files(groom, entries):
    """groomlab.missing_map_files from the maps already read (groomlab.maps)."""
    from groomlab import presets
    return dict((m["name"], m["texture"]) for m in entries
                if m["kind"] == "texture" and m["texture"]
                and not presets.file_exists(groomlab.resolve_path(m["texture"], groom)))


def _group_users(groom):
    """{group: [(node, param)]}: groomlab.group_users for every group, from one read of the graph."""
    users = {}
    for node in groomlab.get_graph(groom, expand_default=True).get("nodes", []):
        params = node.get("params", {})
        if node.get("type") != "Guides":
            continue
        group = params.get("group")
        if group:
            users.setdefault(group, []).append((node["name"], "group"))
        seen = set()
        for name in groomlab._group_list(params.get("exclude")):
            if name not in seen:  # named twice: one user, as group_users counts it
                seen.add(name)
                users.setdefault(name, []).append((node["name"], "exclude"))
    return users


# ---------------------------------------------------------------------------
# Guides


class GuidesTab(_GroomTab):
    # What the group list's bar, right-click menu and Edit Guides menu run (engine/ui/lists.json's
    # groups): method names, or functions of the tab.
    ACTIONS = {
        "group.new": lambda self: self.owner.new_group(),
        "group.rename": "rename_group",
        "group.color": lambda self: self.pick_color(self.group()),
        "group.defaultColor": lambda self: self.set_color(self.group(), None),
        "group.select": "select_group",
        "group.resetSegments": "reset_group_segments",
        "group.delete": "delete_group",
        "guides.children": "generate_children",
        "guides.syncPos": lambda self: self.menu_action(lambda: menu.symmetry_sync(False)),
        "guides.syncNeg": lambda self: self.menu_action(lambda: menu.symmetry_sync(True)),
        "guides.mirrorSelection": lambda self: self.menu_action(menu.mirror_selection),
        "guides.mirrorToOther": lambda self: self.menu_action(lambda: menu.mirror_to_other_side(
            self.owner.symmetry_name() if hasattr(self.owner, "symmetry_name") else "x")),
        "guides.mirrorGroup": lambda self: self.menu_action(menu.mirror_group_dialog),
        "guides.reparent": lambda self: self.menu_action(menu.reparent_dialog),
        "guides.moveToGroup": "move_to_group",
        "guides.newGroupFromSelection": "new_group_from_selection",
        "guides.copy": "copy_guides",
        "guides.paste": "paste_guides",
        "group.promoteDemote": "promote_demote",
        "guides.fromCurves": lambda self: self.menu_action(menu.guides_from_selected_curves),
        "guides.clearSelection": lambda self: self.menu_action(menu.clear_selection),
    }

    def __init__(self, owner):
        super(GuidesTab, self).__init__(owner)
        layout = QtWidgets.QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(0)
        lists = definitions.get("lists/groups")
        bind = definitions.binder(self.ACTIONS, self)
        glyphs = _glyphs(lists["bar"], bind, self)
        # The header: the title, how many, Isolate (the picked group at full color, the others
        # dimmed) and + (a new group).
        self.isolate = widgets.glyph_button("solo", "Isolate the picked group: it (and its child groups) at full "
                                            "color, the others dimmed", checkable=True)
        self.isolate.setObjectName("isolateGroup")
        self.isolate.setProperty("toggle", "true")
        self.isolate.toggled.connect(lambda _: self.owner.apply_isolation())
        body = QtWidgets.QWidget()
        column = QtWidgets.QVBoxLayout(body)
        column.setContentsMargins(0, 0, 0, 0)
        column.setSpacing(theme.px(6))
        section = next((s for s in definitions.get("palette/sections") if s["id"] == "groups"), {})
        self.section = widgets.Section(section.get("label", "Guide groups"), body, expanded=section.get("expanded", True),
                                       count=True, actions=(self.isolate, glyphs["group.new"]))
        self.section.setObjectName("guideGroups")
        layout.addWidget(self.section)

        # The groups: plain rows (a color dot, the name, the guide count, an eye); a click picks
        # the group brushes edit and new guides go into (the picked row again: all groups).
        self.tree = QtWidgets.QTreeWidget()
        self.tree.setObjectName("guideGroupList")
        self.tree.setColumnCount(3)
        self.tree.setHeaderHidden(True)
        self.tree.setRootIsDecorated(False)
        self.tree.setIndentation(theme.px(14))
        self.tree.header().setStretchLastSection(False)
        self.tree.header().setSectionResizeMode(0, QtWidgets.QHeaderView.Stretch)
        self.tree.header().setSectionResizeMode(1, QtWidgets.QHeaderView.ResizeToContents)
        self.tree.header().setSectionResizeMode(2, QtWidgets.QHeaderView.Fixed)
        self.tree.header().resizeSection(2, theme.px(86))  # the row's icons: segments, eye, menu
        self.tree.setEditTriggers(QtWidgets.QAbstractItemView.DoubleClicked | QtWidgets.QAbstractItemView.EditKeyPressed)
        self.tree.itemClicked.connect(lambda item, _: self.row_clicked(item))
        self.tree.setToolTip("Click: brushes and new guides use this group (again: all groups). Double-click the "
                             "name: rename. The segments, the eye, and the menu (or right-click): on the row")
        self.tree.itemChanged.connect(self.item_changed)
        self.tree.setContextMenuPolicy(QtCore.Qt.CustomContextMenu)
        self.tree.customContextMenuRequested.connect(self.context_menu)
        column.addWidget(self.tree)
        self.empty = widgets.EmptyState("spline", "No guide groups yet", "Place or Draw starts the first group.")
        self.empty.setObjectName("groupsEmpty")
        self.empty.setVisible(False)
        column.addWidget(self.empty)

        # A row's settings: Segments (with By length and what it applies to) in a popup under the
        # row's segments icon; the edits (Rename, Select, Generate Children, Mirror...) in its menu.
        self.segments_popup = widgets.PopupPanel(self, width=250)
        self.segments_popup.setObjectName("guideSegmentsPopup")
        # Segments: the selected guides' (else the picked group's, else every guide's) point count,
        # resampled live while dragging (a preview from the stored guides) and committed as one
        # undo step on release; a whole group's new guides get it too.
        self.segments = widgets.SoftSlider(12, lo=2, hi=64, integer=True, minimum=1, maximum=256,
                                           key="guides.segments", label="Segments")
        self.segments.setToolTip("Points along the guides, kept on their smooth curve: the selected guides (their own "
                                 "count from then on, kept when the group's changes; the group's count makes them "
                                 "follow it again), else the picked group's (its new guides get as many too), else "
                                 "every guide. Frozen guides keep theirs. Drag to see it live; release (or type a "
                                 "value) to apply it as one undo step. More segments let a guide curl tighter.")
        self.segments.dragged.connect(self.segments_dragged)
        self.segments.committed.connect(self.segments_committed)
        self.segments_popup.add(self.segments)
        # Segments by length (issue #98): toggled, the targets resampled at the slider's count by
        # length (on) or to it (off), one undo step.
        self.by_length = widgets.switch(definitions.text("segmentsByLength"), definitions.text("segmentsByLengthTip"), False,
                                        "segmentsByLength")
        self.by_length.toggled.connect(self.by_length_toggled)
        self.segments_popup.add(self.by_length.row)
        self.segments_scope = widgets.small_label("", wrap=True)  # what Segments applies to
        self.segments_scope.setObjectName("guideSegmentsScope")
        self.segments_popup.add(self.segments_scope)
        self._preview_segments = None
        self._previewing = False

    LIGHT = ("guideSelection",)

    def light_refresh(self):
        self.sync_segments()

    def segments_group(self):
        """The group Segments works on: the palette's picked one, with no guides selected (None: the
        selected guides, else every guide)."""
        picked = getattr(self.owner, "current_group", None)
        group = picked() if picked else ""
        if not group or not self.groom or groomlab.selected_guides(self.groom):
            return None
        return group if any(g["name"] == group for g in groomlab.list_guide_groups(self.groom)) else None

    def sync_segments(self):
        """The slider shows the targets' segment count (the most common; the label says when they differ)."""
        if self._previewing:
            return
        counts = []
        group = None
        if self.groom:
            try:
                group = self.segments_group()
                counts = groomlab.guide_segments(self.groom, group=group)
            except RuntimeError:
                counts = []
        selected = bool(self.groom and groomlab.selected_guides(self.groom))
        scope = ("%d selected" % len(counts) if selected else
                 "%s: %d" % (group, len(counts)) if group else "all %d" % len(counts))
        if counts:
            common = max(set(counts), key=counts.count)
            mixed = min(counts) != max(counts)
            self.segments.setValue(common)
            self.segments_scope.setText("Applies to %s%s" % (scope, " (mixed: %d to %d)" % (min(counts), max(counts))
                                                              if mixed else ""))
            self.segments.unit_tip = "%d to %d segments" % (min(counts), max(counts)) if mixed else ""
        else:
            self.segments_scope.setText("No guides yet")
            self.segments.unit_tip = ""
        self.segments.setEnabled(bool(counts))
        # The switch: on where the picked group goes by length (a selection keeps what it was set to).
        if group and not selected:
            picked = [g for g in groomlab.list_guide_groups(self.groom) if g["name"] == group]
            on = bool(picked) and picked[0].get("segmentLength", 0.0) > 0.0
            self.by_length.blockSignals(True)
            self.by_length.setChecked(on)
            self.by_length.blockSignals(False)
            if on and picked[0]["segments"] > 0:  # (by length: the count of a guide of the average length)
                self.segments.setValue(picked[0]["segments"])
                self.segments_scope.setText("Applies to %s, by length" % group)
        self.by_length.setEnabled(bool(counts))

    def segments_dragged(self, value):
        """Live: the guides resampled to `value` as a preview, at most one per 30 ms."""
        if not self.groom:
            return
        self._preview_segments = int(round(value))
        if not getattr(self, "_preview_queued", False):
            self._preview_queued = True
            QtCore.QTimer.singleShot(30, self._apply_preview)

    def _apply_preview(self):
        self._preview_queued = False
        if self._preview_segments is None or not self.groom:
            return
        try:
            groomlab.preview_resample_guides(self.groom, self._preview_segments, group=self.segments_group(),
                                             by_length=self.by_length.isChecked())
            self._previewing = True
        except Exception as e:  # a timer's slot: nothing above it would report it
            self.status(str(e).strip())

    def end_preview(self):
        self._preview_segments = None
        if self._previewing and self.groom:
            try:
                groomlab.end_guide_preview(self.groom)
            except RuntimeError:
                pass
        self._previewing = False

    def segments_committed(self, value):
        """Apply: the targets resampled to `value`, one undo step (selected guides already at it: none).
        A group (or every guide) commits anyway: its new guides take the count on."""
        segments = int(round(value))
        if not self.groom:
            return
        self._preview_segments = None
        group = self.segments_group()
        selected = bool(groomlab.selected_guides(self.groom))
        counts = groomlab.guide_segments(self.groom, group=group)
        by_length = self.by_length.isChecked()
        if counts and (by_length or not selected or any(c != segments for c in counts)):
            count = self.run(groomlab.resample_guides, self.groom, segments, group=group, by_length=by_length)
            if count is not None:
                scope = " (new guides of %s too)" % group if group else "" if selected else " (new guides too)"
                how = "by length, %d for the average guide" % segments if by_length else "to %d segments" % segments
                self.status("Resampled %d guides %s%s." % (count, how, scope))
        self.end_preview()
        self.sync_segments()

    def by_length_toggled(self, _on):
        """The switch: the targets resampled at the slider's count, by length or not (one undo step)."""
        if self.groom and groomlab.guide_segments(self.groom, group=self.segments_group()):
            self.segments_committed(self.segments.value())

    def set_groom(self, groom):
        if groom != self.groom:
            self.end_preview()
        super(GuidesTab, self).set_groom(groom)

    def closeEvent(self, event):
        self.end_preview()
        super(GuidesTab, self).closeEvent(event)

    def group(self):
        item = self.tree.currentItem()
        return item.data(0, QtCore.Qt.UserRole) if item else None

    def refresh(self):
        # The palette's group stays picked (a new group is picked there before the list is filled
        # again); with all groups picked there, no row is highlighted (the last one stays current
        # for the box's actions).
        before = self.group()
        self.tree.clear()
        self._rows = {}
        if not self.groom:
            self.section.set_count(None)
            fit_rows(self.tree)
            self.show_empty(self.tree, None)
            self.sync_segments()
            return
        items = self._rows
        hidden = set(groomlab.hidden_guide_groups(self.groom))
        # Tube hierarchies' levels (a row's tube: that level's tubes kept in view) and the one kept.
        self._tube_levels, self._viewed = {}, ""
        hierarchy = getattr(self.owner, "tube_hierarchy", None)
        colors = groomlab.guide_group_colors(self.groom)
        muted = theme.current().qcolor("ui.textMuted" if theme.current().get("ui.textMuted") else "ui.textDim")
        self.tree.blockSignals(True)
        groups = groomlab.list_guide_groups(self.groom)
        if hierarchy is not None:
            parents = set(g["parent"] for g in groups if g["parent"])
            for g in groups:
                if g["parent"] or g["name"] not in parents:
                    continue  # (a hierarchy starts at a top group with child groups)
                info = hierarchy(self.groom, g["name"])
                for n, name in enumerate((info or {}).get("levels") or []):
                    self._tube_levels[name] = n + 1
            self._viewed = self.owner.tube_view(self.groom)
        # The icons' column: room for a level's tube when the groom has tube levels (every row then
        # keeps its place, so the eyes line up).
        self.tree.header().resizeSection(2, theme.px(112 if self._tube_levels else 86))
        named = _group_users(self.groom)
        pending = list(groups)
        while pending:  # parents before children
            left = []
            for g in pending:
                parent = items.get(g["parent"]) if g["parent"] else self.tree.invisibleRootItem()
                if parent is None:
                    left.append(g)
                    continue
                users = ", ".join("%s (%s)" % u for u in named.get(g["name"], []))
                item = QtWidgets.QTreeWidgetItem(parent, [g["name"], str(g["count"]), ""])
                item.setData(0, QtCore.Qt.UserRole, g["name"])
                item.setFlags(item.flags() | QtCore.Qt.ItemIsEditable)
                item.setIcon(0, dot_icon(colors.get(g["name"]) or g["color"]))  # (solid, picked or automatic)
                item.setTextAlignment(1, int(QtCore.Qt.AlignRight | QtCore.Qt.AlignVCenter))
                item.setForeground(1, muted)
                if g["name"] in hidden:
                    item.setForeground(0, muted)
                item.setToolTip(0, "%s: double-click to rename; right-click: its color%s%s%s"
                                % (g["name"], "\nLevel %d: a child group of %s" % (g["depth"], g["parent"])
                                   if g.get("depth") and g["parent"] else "",
                                   "\nNamed in the graph by " + users if users else "",
                                   "\nNew guides: %d segments" % g["segments"] if g["segments"] else ""))
                item.setToolTip(1, "%d guides" % g["count"])
                items[g["name"]] = item
                self.tree.setItemWidget(item, 2, self._strip(g, g["name"] not in hidden))
            if len(left) == len(pending):
                break
            pending = left
        self.tree.blockSignals(False)
        self.tree.expandAll()
        self.section.set_count(len(groups))
        fit_rows(self.tree)
        self.show_empty(self.tree, len(groups))
        picked = getattr(self.owner, "current_group", None)
        current = (picked() if picked else "") or before
        if current in items:
            self.tree.setCurrentItem(items[current])
        elif items:
            self.tree.setCurrentItem(self.tree.topLevelItem(0))
        # The palette's group choice follows the groups (this runs when the guides change).
        fill = getattr(self.owner, "fill_levels", None)
        if fill is not None and getattr(self.owner, "groom", lambda: None)() == self.groom:
            fill(self.groom, select=self.owner.current_group(), groups=groups)
        self.show_picked()

    def show_picked(self):
        """The palette's picked group highlighted in the list (all groups: none), the box's
        actions on it, Segments on it."""
        picked = getattr(self.owner, "current_group", None)
        name = picked() if picked else ""
        found = getattr(self, "_rows", {}).get(name)
        self.tree.blockSignals(True)
        if found is not None:
            self.tree.setCurrentItem(found)
        else:
            self.tree.clearSelection()
        self.tree.blockSignals(False)
        self.sync_segments()

    def row_clicked(self, item):
        """A row clicked: its group picked for the brushes and new guides; the picked one again:
        all groups."""
        name = item.data(0, QtCore.Qt.UserRole)
        picked = getattr(self.owner, "current_group", lambda: "")()
        if name == picked:
            name = ""
        self.owner.pick_group(name)
        self.show_picked()

    CHILDREN_COUNTS = (1, 2, 3, 4, 6, 8)  # Generate Children's submenu

    def _strip(self, g, shown):
        """A row's icons (ROW_ORDER): the segments (a popup), the eye, the menu."""
        name = g["name"]
        try:
            counts = groomlab.guide_segments(self.groom, group=name)
        except RuntimeError:
            counts = []
        common = max(set(counts), key=counts.count) if counts else (g.get("segments") or 0)
        segments = widgets.popup_button("segments", "Segments: %d (click to change; By length)" % common,
                                        self.segments_popup, before=lambda: self.pick_row(name),
                                        text=str(common) if common else "")
        segments.setObjectName("groupSegments_" + name)
        more = widgets.menu_button("Rename, select, children, mirror, move, color, delete",
                                   lambda m: self.fill_row_menu(m, name), before=lambda: self.pick_row(name))
        more.setObjectName("groupMenu_" + name)
        icons = [segments, self._eye(name, shown), more]
        levels = getattr(self, "_tube_levels", {})
        if levels:
            gap = QtWidgets.QWidget()  # (apart from the segments' count beside it)
            gap.setFixedWidth(theme.px(4))
            if name in levels:
                icons[1:1] = [gap, self._tube(name, levels[name])]
            else:  # (no tube: its place kept, the eyes in a column)
                gap.setFixedWidth(theme.px(26))
                icons.insert(1, gap)
        return widgets.RowStrip(tuple(icons))

    def _tube(self, name, level):
        """A tube hierarchy level's tube: its tubes kept in view whichever level's guides are picked
        (view level 2's tubes, comb level 1's guides); again: the tubes follow their guides."""
        kept = getattr(self, "_viewed", "") == name
        tube = widgets.row_glyph("tube" if kept else "tubeOff",
                                 "Level %d's tubes %s" % (level, "kept in view: click to let the tubes follow their "
                                                          "guides again" if kept else
                                                          "kept in view whichever level's guides you pick and comb"),
                                 lambda: QtCore.QTimer.singleShot(0, lambda: self.owner.set_tube_view("" if kept else name)),
                                 on=kept)
        tube.setObjectName("groupTube_" + name)
        return tube

    def pick_row(self, name):
        """The row's popup or menu opened: its group picked first (what they act on)."""
        item = getattr(self, "_rows", {}).get(name)
        if item is not None and self.tree.currentItem() is not item:
            self.tree.setCurrentItem(item)
        if getattr(self.owner, "current_group", lambda: "")() != name:
            self.owner.pick_group(name)
        self.show_picked()

    def fill_row_menu(self, menu_, name):
        """The row's menu: lists.json's groups context (Rename first, Delete last); Generate Children
        a submenu of counts."""
        state, actions = {"group"}, dict(self.ACTIONS)
        if name in groomlab.guide_group_colors(self.groom):
            state.add("group.color")
        item = getattr(self, "_rows", {}).get(name)
        if item is not None:
            actions["group.rename"] = definitions.bound(lambda: self.tree.editItem(item, 0))  # in place
        made = widgets.fill_menu(menu_, definitions.get("lists/groups/context"), definitions.binder(actions, self), state,
                                 generators={"guideGroups": widgets.menu_filler(lambda m, it: self.fill_group_menu(m, it))})
        self.children_menu(menu_, made.get("guides.children"))

    def children_menu(self, menu_, action):
        """Generate Children's entry as a submenu: how many children per guide (the selected guides,
        else the picked group)."""
        if action is None:
            return
        target = action.parent() if isinstance(action.parent(), QtWidgets.QMenu) else menu_
        sub = QtWidgets.QMenu(action.text(), target)
        sub.setToolTip(action.toolTip())
        for n in self.CHILDREN_COUNTS:
            sub.addAction("%d per guide" % n, lambda n=n: self.generate_children(n))
        target.insertMenu(action, sub)
        target.removeAction(action)
        menu_.submenus = getattr(menu_, "submenus", []) + [sub]

    def _eye(self, name, shown):
        """A row's eye: show or hide the group in the viewport."""
        eye = widgets.row_glyph("eye" if shown else "eyeOff", "Show or hide %s in the viewport" % name,
                                lambda: self.set_shown(name, not shown))
        eye.setObjectName("groupEye_" + name)
        return eye

    def set_shown(self, name, on):
        if self.run(groomlab.show_guide_group, self.groom, name, on):
            QtCore.QTimer.singleShot(0, self.refresh)  # not from inside the eye's own click

    def pick_color(self, name):
        if not self.need():
            return
        from groomlab.ui.qt import QtGui
        current = groomlab.guide_group_colors(self.groom).get(name, "#3d7eff")
        chosen = QtWidgets.QColorDialog.getColor(QtGui.QColor(current), self.window(), "Color of " + name)
        if chosen.isValid():
            self.set_color(name, chosen.name())

    def set_color(self, name, color):
        if self.run(groomlab.set_guide_group_color, self.groom, name, color):
            QtCore.QTimer.singleShot(0, self.refresh)  # not from inside a menu's own click

    def item_changed(self, item, column):
        """A group row's name changed (rename in place)."""
        if column != 0 or not self.groom:
            return
        name = item.data(0, QtCore.Qt.UserRole)
        text = item.text(0).strip()
        if text and text != name:  # renamed in place
            made = self.run(groomlab.rename_guide_group, self.groom, name, text)  # one word: spaces as '_'
            if made:
                item.setData(0, QtCore.Qt.UserRole, made)
                self.owner.fill_levels(self.groom, select=made)
            QtCore.QTimer.singleShot(0, self.refresh)

    def context_menu(self, pos):
        """Right-click a row: its menu (the row's own); on no row: a new group."""
        item = self.tree.itemAt(pos)
        menu_ = QtWidgets.QMenu(self)
        menu_.setToolTipsVisible(True)
        if item is not None:
            name = item.data(0, QtCore.Qt.UserRole)
            self.pick_row(name)
            self.fill_row_menu(menu_, name)
        else:
            widgets.fill_menu(menu_, definitions.get("lists/groups/bar"), definitions.binder(self.ACTIONS, self))
        qt.exec_(menu_, self.tree.viewport().mapToGlobal(pos))

    def _need_group(self):
        if not self.need():
            return False
        if not self.group():
            self.status("The groom has no guide groups yet: New Group..., or Place or Draw guides.")
        return bool(self.group())

    def select_group(self):
        if self._need_group():
            from maya import cmds
            cmds.select(cmds.listRelatives(self.groom, parent=True))
            self.run(groomlab.select_guides, self.groom, group=self.group())
            self.status("Selected %d guides of %s." % (len(groomlab.selected_guides(self.groom)), self.group()))

    def reset_group_segments(self):
        if self._need_group():
            segments = self.run(groomlab.reset_group_segments, self.groom, self.group())
            if segments:
                self.status("Every guide of %s at %d segments (frozen ones kept)." % (self.group(), segments))
            self.sync_segments()

    def rename_group(self):
        if not self._need_group():
            return
        old = self.group()
        name, ok = QtWidgets.QInputDialog.getText(self, "Rename Group", "New name:", text=old)
        made = ok and name and name != old and self.run(groomlab.rename_guide_group, self.groom, old, name)
        if made:
            name = made  # one word: spaces as '_'
            self.refresh()
            found = self.tree.findItems(name, QtCore.Qt.MatchExactly | QtCore.Qt.MatchRecursive)
            if found:
                self.tree.setCurrentItem(found[0])
            self.owner.fill_levels(self.groom, select=name)

    def delete_group(self):
        if not self._need_group():
            return
        name = self.group()
        text = "Delete the group %s with its child groups and guides?" % name
        users = groomlab.group_users(self.groom, name)
        if users:
            text += "\n\nThe graph names it: %s." % ", ".join("%s (%s)" % u for u in users)
        if QtWidgets.QMessageBox.question(self, "Delete Group", text) == QtWidgets.QMessageBox.Yes:
            self.run(groomlab.remove_guide_group, self.groom, name)
            self.refresh()

    def promote_demote(self):
        box = QtWidgets.QMessageBox(self)
        box.setWindowTitle("Promote / Demote Group")
        box.setText("Move a guide group one level up (promote), or down under a sibling group (demote)?")
        promote = box.addButton("Promote...", QtWidgets.QMessageBox.AcceptRole)
        demote = box.addButton("Demote...", QtWidgets.QMessageBox.AcceptRole)
        box.addButton(QtWidgets.QMessageBox.Cancel)
        qt.exec_(box)
        if box.clickedButton() is promote:
            self.menu_action(menu.promote_group_dialog)
        elif box.clickedButton() is demote:
            self.menu_action(menu.demote_group_dialog)

    def menu_action(self, fn):
        self.run(fn)
        if self.groom:
            self.refresh()

    # ---- Regrouping (core guide_hierarchy.h: every host's) ----

    def fill_group_menu(self, target, item):
        """Move to Group: the groups beside the selected guides' (made again as the submenu opens,
        above the entries the files put after them: New Group)."""
        import groomlab
        made = []

        def fill():
            for action in made:
                target.removeAction(action)
            del made[:]
            names = []
            if self.groom:
                try:
                    names = groomlab.groups_beside(self.groom)
                except RuntimeError:
                    names = []
            before = target.actions()[0] if target.actions() else None
            for name in names or [None]:
                act = QtWidgets.QAction(name or "(select guides of one level)", target)
                if name:
                    act.triggered.connect(lambda _=False, n=name: self.regroup(n, False))
                else:
                    act.setEnabled(False)
                target.insertAction(before, act)
                made.append(act)
        target.aboutToShow.connect(fill)

    def regroup(self, group, duplicate):
        import groomlab
        if not self.need():
            return
        fn = groomlab.duplicate_guides_to_group if duplicate else groomlab.move_guides_to_group
        self.menu_action(lambda: fn(self.groom, group))

    def move_to_group(self, group):
        self.regroup(group, False)

    def new_group_from_selection(self):
        import groomlab
        if not self.need():
            return
        self.menu_action(lambda: groomlab.new_group_from_guides(self.groom, "group"))

    def copy_guides(self):
        """Copy Guides: the selected guides' text on the clipboard (Paste Guides in any host)."""
        import groomlab
        if not self.need():
            return
        text = self.run(lambda: groomlab.copy_guides(self.groom))
        if text and text is not True:
            QtWidgets.QApplication.clipboard().setText(text)
            self.status("guides copied: Paste Guides adds them to a group")

    def paste_guides(self):
        """Paste Guides: the clipboard's copied guides into the picked group."""
        import groomlab
        if not self.need():
            return
        group = self.group() or (self.owner.current_group() if hasattr(self.owner, "current_group") else "")
        if not group:
            self.status("pick a group to paste into")
            return
        text = QtWidgets.QApplication.clipboard().text()
        self.menu_action(lambda: groomlab.paste_guides(self.groom, text, group))

    def generate_children(self, count=None):
        """Generate Children: `count` children per guide (the row menu's submenu; else the last
        count used) for the selected guides, else for the picked group."""
        if count is not None:
            menu.CHILDREN_COUNT = int(count)
        group = self.owner.current_group() if hasattr(self.owner, "current_group") else ""
        self.menu_action(lambda: menu.generate_children_dialog(count=menu.CHILDREN_COUNT, group=group or None,
                                                               groom=self.groom))


# ---------------------------------------------------------------------------
# Paint


KIND_LABELS = {"guides": "guides", "vertices": "vertices", "texture": "texture"}
# The map kinds and values (engine/ui/choices.json's mapKind, mapValues): what each is, said in the
# New Map dialog, the list's tooltips and Convert to.
KIND_TIPS = dict((c["value"], c["tip"]) for c in definitions.choices("mapKind"))
VALUES_TIPS = dict((c["value"], c["tip"]) for c in definitions.choices("mapValues"))
# A map row's indicator (issue #137): its kind and its values, the short tags choices.json gives them.
KIND_TAGS = dict((c["value"], c.get("tag", c["value"])) for c in definitions.choices("mapKind"))
VALUES_TAGS = dict((c["value"], c.get("tag", c["value"])) for c in definitions.choices("mapValues"))
CHANNELS = "rgba"
# The Paint card's Whole Faces chip (BrushToolSettings::paintWholeFaces): its name and tip on a scalp
# map, and on a guide map, where the same setting fills whole guides (issue 157).
WHOLE_FACES = ("Whole faces", "The brush fills the scalp's faces under it all the way, no falloff: masks by face "
                              "(Shift+drag still smooths)")
WHOLE_GUIDES = ("Whole guides", "The brush fills each guide it reaches all the way, root to tip, no falloff: masks "
                                "by guide (Shift+drag still smooths)")
MISSING_ROLE = QtCore.Qt.UserRole + 3  # a texture map's list row: its image's expected path when it is missing
IMAGE_FILTER = ("Images (*.png *.jpg *.jpeg *.tga *.bmp *.psd *.gif *.hdr *.pic *.pnm *.pgm *.ppm);;"
                "PNG (*.png);;All files (*.*)")


def reveal_file(path):
    """Show a file in the system's file browser (Explorer: its folder with the file selected); a
    file that is not there shows its folder, if that is. Returns what was shown, or ""."""
    import subprocess
    import sys
    from groomlab.ui.qt import QtGui
    path = os.path.normpath(path)
    if os.path.isfile(path) and sys.platform == "win32":
        subprocess.Popen(["explorer", "/select,", path])
        return path
    folder = path if os.path.isdir(path) else os.path.dirname(path)
    if not os.path.isdir(folder):
        return ""
    QtGui.QDesktopServices.openUrl(QtCore.QUrl.fromLocalFile(folder))
    return folder


def _map_icon(channels):
    """A small swatch for the map list: a gray ramp for a gray map, red green blue for a color map."""
    from groomlab.ui.qt import QtGui
    size = theme.px(12)
    pixmap = QtGui.QPixmap(size, size)
    pixmap.fill(QtCore.Qt.transparent)
    painter = QtGui.QPainter(pixmap)
    painter.setPen(QtCore.Qt.NoPen)
    if channels == 4:
        third = max(1, size // 3)
        for i, color in enumerate(("#e0464b", "#3fbf5f", "#3d7eff")):
            painter.setBrush(QtGui.QColor(color))
            painter.drawRect(i * third, 0, third if i < 2 else size - 2 * third, size)
    else:
        ramp = QtGui.QLinearGradient(0, 0, size, 0)
        ramp.setColorAt(0.0, QtGui.QColor("#101010"))
        ramp.setColorAt(1.0, QtGui.QColor("#f0f0f0"))
        painter.setBrush(QtGui.QBrush(ramp))
        painter.drawRect(0, 0, size, size)
    painter.end()
    return QtGui.QIcon(pixmap)


FOR_TIP = definitions.get("lists/maps/forTip")


class NewMapDialog(QtWidgets.QDialog):
    """What the map is for (nothing yet, or a setting: Density, Width... or any mappable param),
    name, kind (guides, vertices, texture), gray or color values and, for a texture, its
    resolution. `targets`: groomlab.setting_targets' (settings, others)."""

    def __init__(self, parent, title="New Map", name="mask", kind="guides", color=False, targets=None):
        super(NewMapDialog, self).__init__(parent)
        self.setWindowTitle(title)
        form = QtWidgets.QFormLayout(self)
        settings, others = targets or ([], [])
        self.target = QtWidgets.QComboBox()
        self.target.setObjectName("newMapFor")
        self.target.addItem("Nothing yet (a blank map)", None)
        model = self.target.model()
        self.setting_kinds = {}  # node.param -> where a setting's new map lives by default
        self.setting_maps = {}  # node.param -> the name its new map gets by default (the core's <node>_<param>)
        for s in settings:
            self.target.addItem("Setting: %s" % s["label"], "%s.%s" % (s["node"], s["param"]) if s["node"] else None)
            if s["node"]:
                self.setting_kinds["%s.%s" % (s["node"], s["param"])] = s.get("kind", "vertices")
                self.setting_maps["%s.%s" % (s["node"], s["param"])] = s.get("map") or "%s_%s" % (s["node"], s["param"])
            row = self.target.count() - 1
            self.target.setItemData(row, s["hint"], QtCore.Qt.ToolTipRole)
            if not s["node"]:
                model.item(row).setEnabled(False)
        if others:
            self.target.addItem("Other setting...", "other")
        self.target.setToolTip(FOR_TIP)
        form.addRow("For", self.target)
        self.other = QtWidgets.QComboBox()
        self.other.setObjectName("newMapOther")
        for o in others:
            self.other.addItem(o["label"], "%s.%s" % (o["node"], o["param"]))
            self.setting_maps["%s.%s" % (o["node"], o["param"])] = o.get("map") or "%s_%s" % (o["node"], o["param"])
            self.other.setItemData(self.other.count() - 1, o["hint"], QtCore.Qt.ToolTipRole)
        self.other_label = QtWidgets.QLabel("Setting")
        form.addRow(self.other_label, self.other)
        self.name = QtWidgets.QLineEdit(name)
        self.name.setObjectName("newMapName")
        self.name.setToolTip("Letters, digits and _ (not starting with a digit)")
        self.blank_name = name
        self.auto_name = name  # what the field was filled with: replaced when the target changes, unless typed over
        form.addRow("Name", self.name)
        self.kind = QtWidgets.QComboBox()
        self.values_box = QtWidgets.QComboBox()
        self.values_box.setObjectName("newMapValues")
        self.resolution = QtWidgets.QComboBox()
        for box, name in ((self.kind, "mapKind"), (self.values_box, "mapValues"), (self.resolution, "mapResolution")):
            for c in definitions.choices(name):
                box.addItem(c["label"], c["value"])
                if c.get("tip"):
                    box.setItemData(box.count() - 1, c["tip"], QtCore.Qt.ToolTipRole)
            form.addRow(definitions.get("choices/" + name)["label"], box)
        self.kind.setCurrentIndex(self.kind.findData(kind))
        self.values_box.setCurrentIndex(self.values_box.findData("color" if color else "gray"))
        self.resolution.setCurrentIndex(self.resolution.findData(definitions.choice_default("mapResolution")))
        self.about = QtWidgets.QLabel()
        self.about.setWordWrap(True)
        self.about.setProperty("role", "about")
        form.addRow(self.about)
        self.kind.currentIndexChanged.connect(self._kind_changed)
        self.values_box.currentIndexChanged.connect(self._kind_changed)
        self.target.currentIndexChanged.connect(self._target_changed)
        self.other.currentIndexChanged.connect(self._other_changed)
        self._target_changed()
        buttons = QtWidgets.QDialogButtonBox(QtWidgets.QDialogButtonBox.Ok | QtWidgets.QDialogButtonBox.Cancel)
        buttons.accepted.connect(self.accept)
        buttons.rejected.connect(self.reject)
        form.addRow(buttons)

    def set_target(self, node, param):
        """Pick the setting node.param (a common one, else under Other). False when it is not offered."""
        key = "%s.%s" % (node, param)  # items hold "node.param" (a string: Qt keeps it as it is)
        for i in range(self.target.count()):
            if self.target.itemData(i) == key:
                self.target.setCurrentIndex(i)
                return True
        index = self.other.findData(key)
        other = self.target.findData("other")
        if index < 0 or other < 0:
            return False
        self.target.setCurrentIndex(other)
        self.other.setCurrentIndex(index)
        return True

    def chosen_target(self):
        """(node, param) the map is for, or None (a blank map)."""
        data = self.target.currentData()
        if data == "other":
            data = self.other.currentData()
        if not data:
            return None
        node, param = data.split(".", 1)
        return node, param

    def _target_changed(self, *_):
        target = self.target.currentData()
        self.other.setVisible(target == "other")
        self.other_label.setVisible(target == "other")
        for_setting = target is not None
        # A setting's map is named for it (<node>_<param>) unless named here, gray, on the scalp's
        # vertices unless picked otherwise (the regions: on the guides, a value a group of guides).
        self._default_name()
        if for_setting:
            self.values_box.setCurrentIndex(0)
            wanted = self.setting_kinds.get(target, "vertices")
            if wanted == "guides" or self.kind.currentData() == "guides":
                self.kind.setCurrentIndex(max(0, self.kind.findData(wanted)))
        self._kind_changed()

    def _other_changed(self, *_):
        self._default_name()
        self._kind_changed()

    def _default_name(self):
        """The Name field at the picked target's default (a setting's own name, else the blank
        map's), unless the user typed another name there."""
        target = self.chosen_target()
        wanted = self.setting_maps.get("%s.%s" % target, "%s_%s" % target) if target else self.blank_name
        if self.name.text().strip() in ("", self.auto_name):
            self.name.setText(wanted)
        self.auto_name = wanted

    def _kind_changed(self, *_):
        kind = self.kind.currentData()
        for_setting = self.chosen_target() is not None
        # Guide layers are gray: color lives on the scalp (vertices or a texture).
        self.values_box.setEnabled(kind != "guides" and not for_setting)
        if kind == "guides" and self.values_box.currentData() == "color":
            self.values_box.setCurrentIndex(0)
        text = KIND_TIPS[kind] + "\n\n" + VALUES_TIPS[self.values_box.currentData()]
        if for_setting:
            node, param = self.chosen_target()
            text = "For %s.%s: named as above (%s, or the map it reads already, unless named otherwise). %s\n\n%s" % (
                node, param, self.auto_name, FOR_TIP, KIND_TIPS[kind])
        if kind == "texture" and not groomlab.scene_folder():
            text += "\n\nThe scene is untitled: save it first, so the image lands beside it."
        self.about.setText(text)
        self.resolution.setEnabled(kind == "texture")

    def values(self):
        """(name, kind, resolution, color, target): color True for a color map; target (node, param)
        for a setting's map, else None."""
        return (self.name.text().strip(), self.kind.currentData(), int(self.resolution.currentData()),
                self.values_box.currentData() == "color" and self.kind.currentData() != "guides",
                self.chosen_target())


class _InfoBlock(QtWidgets.QFrame):
    """The picked map's info, in place under the maps list (issue #138; was a popup behind each
    row's i): the widgets added stay in it."""

    def __init__(self, parent=None):
        super(_InfoBlock, self).__init__(parent)
        self.setProperty("role", "options")
        self.body = QtWidgets.QVBoxLayout(self)
        self.body.setContentsMargins(0, theme.px(2), 0, theme.px(2))
        self.body.setSpacing(theme.px(4))

    def add(self, item):
        if isinstance(item, QtWidgets.QLayout):
            self.body.addLayout(item)
        else:
            self.body.addWidget(item)
        return item


class PaintTab(_GroomTab):
    """Maps: named 0-1 values painted on the scalp, of three kinds (a layer on the guides, a
    value per scalp vertex, a texture at the scalp's UVs) that convert into each other, read by
    any mappable param through a Map node."""

    # What the map list's bar and right-click menu run (engine/ui/lists.json's maps).
    ACTIONS = {
        "map.new": lambda self: self.new_map(),
        "map.import": lambda self: self.import_map(),
        "map.rename": "rename_map",
        "map.convert": "convert_map",
        "map.makeGray": lambda self: self.set_channels(1),
        "map.makeColor": lambda self: self.set_channels(4),
        "map.relink": lambda self: self.relink_image(),
        "map.reloadImage": "reload_image",
        "map.showFile": "show_in_explorer",
        "map.delete": "delete_map",
        "map.deleteFiles": definitions.bound(lambda on: set_delete_map_files(on)),
    }

    WATCH = ("guideData", "graph", "scalpMaps", "scalpMapDisplay", "scalpMapChannel", "strandColorMode",
             "strandColorSource")
    def __init__(self, owner):
        super(PaintTab, self).__init__(owner)
        # Called (no arguments) each time painting stops (end_painting): the Tube card's Paint
        # subdivision density finishes then.
        self.painting_ended = []
        self.paint_color = (1.0, 1.0, 1.0, 1.0)  # what paint puts on a color map (r g b a, 0-1)
        self.paint_channels = CHANNELS          # the channels it changes
        self.paint_mode = "replace"
        self.paint_whole_faces = False  # the brush fills the faces under it (Whole Faces)
        layout = QtWidgets.QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(0)
        bind = definitions.binder(self.ACTIONS, self)
        glyphs = _glyphs(definitions.get("lists/maps/bar"), bind, self)
        body = QtWidgets.QWidget()
        column = QtWidgets.QVBoxLayout(body)
        column.setContentsMargins(0, 0, 0, 0)
        column.setSpacing(theme.px(6))
        self.section = widgets.Section("Maps", body, expanded=True, count=True,
                                       actions=(glyphs["map.import"], glyphs["map.new"]))
        self.section.setObjectName("mapsSection")
        layout.addWidget(self.section)
        self.list = QtWidgets.QListWidget()
        self.list.setToolTip("A map is a 0-1 value painted on the scalp that any param can read (in the Graph "
                             "Editor, right-click a param > Paint). Double-click: rename; right-click: more")
        self.list.currentItemChanged.connect(lambda item, _: self.map_changed(item.data(QtCore.Qt.UserRole) if item else ""))
        self.list.itemDoubleClicked.connect(lambda _: self.rename_map())
        self.list.setContextMenuPolicy(QtCore.Qt.CustomContextMenu)
        self.list.customContextMenuRequested.connect(
            lambda pos: self.list_menu(self.list.viewport().mapToGlobal(pos)))
        column.addWidget(self.list)
        fit_rows(self.list)
        self.empty = widgets.EmptyState("paint", "No maps yet", "+ above makes one: for a setting such as Density, "
                                        "or blank.")
        self.empty.setObjectName("mapsEmpty")
        self.empty.setVisible(False)
        column.addWidget(self.empty)

        # The picked map's info, always shown under the list (issue #138: Show on is used all the
        # time, to take a map off the strands): its kind, what reads it (a link into the Graph
        # Editor), Use for (drive a param with it), and where it shows; its menu (Rename, Convert
        # to, the image, Delete) is the row's icon and the list's right-click.
        self.info_popup = _InfoBlock()
        self.info_popup.setObjectName("mapInfoBlock")
        self.info_popup.setVisible(False)
        column.addWidget(self.info_popup)
        self.info_title = QtWidgets.QLabel()  # (the row picked names it: not shown)
        self.info_title.setVisible(False)
        self.kind_label = widgets.small_label("", wrap=True)  # (the kind's description: not shown in the block)
        self.kind_label.setVisible(False)
        self.users = widgets.small_label("", wrap=True)
        self.users.setObjectName("mapUsers")
        self.info_popup.add(self.users)
        links = QtWidgets.QHBoxLayout()
        links.setContentsMargins(0, 0, 0, 0)
        links.setSpacing(theme.px(4))
        self.open_reader = QtWidgets.QPushButton("Show in Graph")
        self.open_reader.setObjectName("mapShowInGraph")
        self.open_reader.setToolTip("Open the Graph Editor on the node that reads this map")
        self.open_reader.clicked.connect(lambda: self.show_reader())
        links.addWidget(self.open_reader)
        self.use_for = QtWidgets.QPushButton("Use for  ▾")
        self.use_for.setObjectName("mapUseFor")
        self.use_for.setToolTip("Drive a setting with this map (a Map node feeds the param; the param's value times "
                                "the map)")
        self.use_for_menu = QtWidgets.QMenu(self.use_for)
        self.use_for_menu.setToolTipsVisible(True)
        self.use_for_menu.aboutToShow.connect(self.fill_use_for)
        self.use_for.setMenu(self.use_for_menu)
        links.addWidget(self.use_for)
        links.addStretch(1)
        self.info_popup.add(links)
        self.view_guides = widgets.chip("Guides", "Color the guides by the map", False, "paintShowOnGuides")
        self.view_guides.toggled.connect(self.toggle_view_guides)
        self.view_strands = widgets.chip("Strands", "Color the strands by the map", False, "paintShowOnStrands")
        self.view_strands.toggled.connect(self.toggle_view_strands)
        self.view_scalp = widgets.chip("Scalp", "Show the map on the scalp (black to white), whatever its kind",
                                       False, "paintShowOnScalp")
        self.view_scalp.toggled.connect(self.toggle_view_scalp)
        self.view_channel = QtWidgets.QComboBox()
        self.view_channel.setObjectName("paintScalpChannel")
        for c in definitions.choices("scalpChannel"):
            self.view_channel.addItem(c["label"], c["value"])
        self.view_channel.setToolTip(definitions.get("choices/scalpChannel")["tip"])
        self.view_channel.currentIndexChanged.connect(lambda _i: self.view_channel_changed())
        self.info_popup.add(widgets.small_label("Show on"))
        self.info_popup.add(widgets.chip_row((self.view_guides, self.view_strands, self.view_scalp)))
        # A color map: which of its channels the scalp shows.
        self.view_channel_row, _label = widgets.field_row("Channel", self.view_channel)
        self.info_popup.add(self.view_channel_row)

        # The Paint card's own block (the Groom Tools put it there): the mode, the value painted
        # and Fill; a color map: the color, its channels and Fill.
        self.paint_controls = QtWidgets.QWidget()
        self.paint_controls.setObjectName("paintControls")
        self.paint_controls.setProperty("role", "options")
        controls = QtWidgets.QVBoxLayout(self.paint_controls)
        controls.setContentsMargins(0, 0, 0, 0)
        controls.setSpacing(theme.px(4))
        self.mode_group = QtWidgets.QButtonGroup(self)
        self.mode_group.setExclusive(True)
        self.mode_buttons = {}
        for choice in definitions.choices("paintMode"):
            button = widgets.chip(choice["label"], choice.get("tip", ""), choice["value"] == "replace", "paintMode_" + choice["value"])
            button.clicked.connect(lambda _checked=False, value=choice["value"]: self.paint_mode_changed(value))
            self.mode_group.addButton(button)
            self.mode_buttons[choice["value"]] = button
        modes = widgets.seg_row(self.mode_buttons.values())  # one of them: segments on a track
        modes.setToolTip(definitions.get("choices/paintMode")["tip"])
        controls.addWidget(modes)
        self.whole_faces = widgets.chip(WHOLE_FACES[0], WHOLE_FACES[1], False, "paintWholeFaces")
        self.whole_faces.row = self.whole_faces  # (a chip in the card's toggles row)
        self.whole_faces.toggled.connect(self.whole_faces_changed)
        # The map on the scalp lit (issue #179): the groom's scalpMapShaded, kept in and out of painting.
        shaded = definitions.action("map.shaded")
        self.shaded = widgets.chip(shaded["label"], shaded["tip"], False, "paintShaded")
        self.shaded.row = self.shaded  # (a chip in the card's toggles row)
        self.shaded.toggled.connect(self.set_shaded)
        self.value = widgets.SoftSlider(1.0, 0.0, 1.0, minimum=0.0, maximum=1.0, key=None, label="Value")
        self.value.setToolTip("What the Paint brush paints toward, and what Fill sets")
        self.value.committed.connect(lambda v: self.owner.push(value=v))
        fill = QtWidgets.QPushButton("Fill")
        fill.setObjectName("paintFill")
        fill.setToolTip("Set the map to the value: on the selected guides when some are (a guide map), on "
                        "the scalp's selected faces when some are, else everywhere")
        fill.clicked.connect(lambda: self.fill())
        row = QtWidgets.QHBoxLayout()
        row.setContentsMargins(0, 0, 0, 0)
        row.setSpacing(theme.px(4))
        row.addWidget(self.value, 1)
        row.addWidget(fill)
        self.value_row = QtWidgets.QWidget()
        self.value_row.setLayout(row)
        controls.addWidget(self.value_row)  # the name inside the field
        # A color map: the color painted, the channels it goes into, and Fill with it.
        color_row = QtWidgets.QHBoxLayout()
        color_row.setContentsMargins(0, 0, 0, 0)
        color_row.setSpacing(theme.px(4))
        self.swatch = QtWidgets.QToolButton()
        self.swatch.setObjectName("paintColorSwatch")
        self.swatch.setFixedSize(theme.px(40), theme.px(24))
        self.swatch.setToolTip("The color the Paint brush paints on a color map (Ctrl: its inverse): click to pick")
        self.swatch.clicked.connect(lambda _=False: self.pick_paint_color())
        color_row.addWidget(self.swatch)
        self.channel_buttons = {}
        for letter in CHANNELS:
            b = widgets.chip(letter.upper(), definitions.choice("paintChannel", letter)["tip"], True,
                             "paintChannel_" + letter)
            b.toggled.connect(lambda _on, toggled=letter: self.channels_changed(toggled))
            color_row.addWidget(b)
            self.channel_buttons[letter] = b
        color_row.addStretch(1)
        fill_color = QtWidgets.QPushButton("Fill")
        fill_color.setObjectName("paintFillColor")
        fill_color.setToolTip("Fill the map with the color, in the channels ticked")
        fill_color.clicked.connect(lambda: self.fill())
        color_row.addWidget(fill_color)
        self.color_label = widgets.small_label("Color")
        controls.addWidget(self.color_label)
        self.color_row = QtWidgets.QWidget()
        self.color_row.setLayout(color_row)
        controls.addWidget(self.color_row)
        self._show_swatch()

    def menu_state(self):
        """The conditions the list menu's entries need (engine/ui/lists.json's maps): a map picked, on
        the scalp, in color, a texture."""
        if self.list.currentItem() is None:
            return set()
        state = {"map"}
        if self.current_kind() in ("vertices", "texture"):
            state.add("map.scalp")
            if self.current_channels() == 4:
                state.add("map.color")
        if self.current_kind() == "texture":
            state.add("map.texture")
        return state

    def list_menu(self, global_pos):
        """Right-click: the row's menu (on no map: New and Import)."""
        menu_ = QtWidgets.QMenu(self)
        menu_.setToolTipsVisible(True)
        item = self.list.itemAt(self.list.viewport().mapFromGlobal(global_pos))
        if item is not None:
            self.list.setCurrentItem(item)
            self.fill_row_menu(menu_)
        else:
            widgets.fill_menu(menu_, definitions.get("lists/maps/bar"), definitions.binder(self.ACTIONS, self))
        qt.exec_(menu_, global_pos)

    def fill_row_menu(self, menu_):
        """A map's menu (lists.json's maps context): Rename first, Convert to, the image, Delete last."""
        widgets.fill_menu(menu_, definitions.get("lists/maps/context"), definitions.binder(self.ACTIONS, self),
                          self.menu_state(), checked=lambda item: delete_map_files())

    def _row(self, m, color, lost):
        """A map's row: a swatch (a gray ramp, or red green blue on a color map), its name (a lost
        image marked), its kind and values (Texture \u00b7 RGBA), then its menu (its info shows
        under the list when it is picked)."""
        name = m["name"]
        pick = lambda: self.select(name)  # noqa: E731
        more = widgets.menu_button("Rename, convert, the image, delete", self.fill_row_menu, before=pick)
        more.setObjectName("mapMenu_" + name)
        tag = "%s \u00b7 %s" % (KIND_TAGS.get(m["kind"], m["kind"]), VALUES_TAGS["color" if color else "gray"])
        return widgets.ListRow(("\u26a0 " if lost else "") + name, tag, (more,), icon=_map_icon(4 if color else 1))

    def show_reader(self):
        """The Graph Editor, on the first node reading the picked map."""
        users = groomlab.map_users(self.groom, self.current()) if self.groom and self.current() else []
        from groomlab.ui import graph_editor
        editor = graph_editor.show(self.groom)
        if users and editor is not None:
            node = users[0][0]
            item = getattr(editor, "items", {}).get(node)
            if item is not None:
                editor.scene.clearSelection()
                item.setSelected(True)
                editor.view.centerOn(item)

    def fill_use_for(self):
        """Use for: the common settings the graph has, then every other mappable param."""
        self.use_for_menu.clear()
        name = self.current()
        if not (self.groom and name):
            return
        try:
            settings, others = groomlab.setting_targets(self.groom)
        except (RuntimeError, ValueError, KeyError):
            settings, others = [], []
        used = set(groomlab.map_users(self.groom, name))
        for t in settings:
            if not t.get("node"):
                continue
            action = self.use_for_menu.addAction("%s  (%s.%s)" % (t["label"], t["node"], t["param"]),
                                                 lambda t=t: self.use_map_for(t["node"], t["param"]))
            action.setToolTip(t.get("hint", ""))
            action.setEnabled((t["node"], t["param"]) not in used)
        if others:
            sub = self.use_for_menu.addMenu("Other")
            for t in others:
                node, _, param = t["id"].partition(".")
                action = sub.addAction(t["id"], lambda n=node, p=param: self.use_map_for(n, p))
                action.setEnabled((node, param) not in used)

    def use_map_for(self, node, param):
        """Drive node.param with the picked map (groomlab.use_map: a Map node feeds it), one undo step."""
        name = self.current()
        if not (self.groom and name):
            return
        channel = "luminance"
        if self.run(groomlab.use_map, self.groom, node, param, name, kind=self.current_kind() or "guides",
                    channel=channel):
            self.status("%s.%s reads %s now" % (node, param, name))
            self.map_changed(name, push=False)

    def image_actions(self):
        """The list menu's entries for the picked map's image: (label, tip, function)."""
        bind = definitions.binder(self.ACTIONS, self)
        return [(item["label"], item["tip"], bind(item))
                for item in definitions.resolve(definitions.get("lists/maps/image"), self.menu_state())]

    def current_missing(self):
        """The picked texture map's expected image path when the file is missing, else ""."""
        self._fresh()
        item = self.list.currentItem()
        return (item.data(MISSING_ROLE) or "") if item else ""

    # -- The list --------------------------------------------------------------

    def _fresh(self):
        """The list as the groom has it, when a refresh was put off while the tab was hidden."""
        if getattr(self, "_stale", False):
            self.refresh(force=True)

    def current(self):
        self._fresh()
        item = self.list.currentItem()
        return item.data(QtCore.Qt.UserRole) if item else ""

    def current_kind(self):
        self._fresh()
        item = self.list.currentItem()
        return item.data(QtCore.Qt.UserRole + 1) if item else ""

    def current_channels(self):
        """1 for a gray map (or none), 4 for a color map."""
        self._fresh()
        item = self.list.currentItem()
        return (item.data(QtCore.Qt.UserRole + 2) or 1) if item else 1

    def select(self, name):
        for i in range(self.list.count()):
            if self.list.item(i).data(QtCore.Qt.UserRole) == name:
                self.list.setCurrentItem(self.list.item(i))
                return True
        return False

    def showEvent(self, event):
        super(PaintTab, self).showEvent(event)
        if getattr(self, "_stale", False):  # changed while hidden
            self.refresh()

    def refresh(self, force=False):
        if not force and not self.isVisible() and self.owner.tool != "paint":
            self._stale = True  # read when the tab shows, or when its map is asked for
            return
        self._stale = False
        current = self.current()
        self.list.blockSignals(True)
        self.list.clear()
        entries, missing = [], {}
        if self.groom:
            try:
                # The Freeze tool's own mask left out: Paint on it is Freeze (issue #156).
                entries = [m for m in groomlab.maps(self.groom) if not m.get("freezeMask")]
                missing = _missing_map_files(self.groom, entries)
            except RuntimeError:
                entries, missing = [], {}
        for m in entries:
            color = m.get("channels") == 4
            lost = m["name"] in missing
            item = QtWidgets.QListWidgetItem("")
            item.setSizeHint(QtCore.QSize(0, theme.px(24)))
            item.setData(QtCore.Qt.UserRole, m["name"])
            item.setData(QtCore.Qt.UserRole + 1, m["kind"])
            item.setData(QtCore.Qt.UserRole + 2, 4 if color else 1)
            tip = KIND_TIPS.get(m["kind"], "") + "\n" + VALUES_TIPS["color" if color else "gray"] + \
                ("\n" + m["texture"] if m.get("texture") else "")
            if lost:
                expected = groomlab.map_texture(self.groom, m["name"])
                item.setData(MISSING_ROLE, expected)
                item.setForeground(theme.current().qcolor(theme.current().get("ui.warning", "yellow")))
                tip = ("The image is missing: %s\nRight-click > Relink Image... to point the map at it (or GroomLab > "
                       "Utilities > Find Missing Files...)." % expected)
            item.setToolTip(tip)
            self.list.addItem(item)
            self.list.setItemWidget(item, self._row(m, color, lost))
        if not (current and self.select(current)) and self.list.count():
            self.list.setCurrentItem(self.list.item(0))
        self.list.blockSignals(False)
        self.section.set_count(self.list.count() if self.groom else None)
        fit_rows(self.list)
        self.show_empty(self.list, self.list.count())
        self.map_changed(self.current(), push=False)
        self.push_paint_flags()

    def push_paint_flags(self):
        """While painting, the tool follows this tab's groom and map: after the active groom
        changes (or its maps do) the tool gets the map's kind and this groom's file, never
        keeping the previous groom's."""
        name = self.current()
        if self.groom and name and self.owner.tool == "paint":
            self.owner.push(attribute=name, **self.context_flags())

    def paint_flags(self):
        """The Paint brush's flags for the picked map (brush_tool's names): where it lives (and a
        texture's file), and the color and channels a color map is painted with."""
        kind = self.current_kind() or "guides"
        texture = ""
        if kind == "texture" and self.groom:
            texture = next((m["texture"] for m in groomlab.maps(self.groom) if m["name"] == self.current()), "")
        return {"paint_kind": kind, "paint_texture": texture, "paint_color": self.paint_color,
                "paint_channels": self.paint_channels, "paint_mode": self.paint_mode,
                "paint_whole_faces": self.paint_whole_faces}

    def context_flags(self):
        """paint_flags as the brush context's flags."""
        flags = self.paint_flags()
        return {"paintKind": flags["paint_kind"], "paintTexture": flags["paint_texture"],
                "paintColor": tuple(flags["paint_color"]), "paintChannels": flags["paint_channels"],
                "paintMode": flags["paint_mode"], "paintWholeFaces": flags["paint_whole_faces"]}

    def paint_mode_changed(self, mode):
        self.paint_mode = mode or "replace"
        if self.owner.tool == "paint":
            self.owner.push(paintMode=self.paint_mode)

    def _sync_whole_faces(self):
        """Whole Faces reads Whole guides on a guide map: the same setting fills each guide the brush
        reaches, root to tip (issue 157)."""
        text, tip = WHOLE_GUIDES if self.current_kind() == "guides" else WHOLE_FACES
        self.whole_faces.setText(text)
        self.whole_faces.setToolTip(tip)

    def whole_faces_changed(self, on):
        self.paint_whole_faces = bool(on)
        if self.owner.tool == "paint":
            self.owner.push(paintWholeFaces=self.paint_whole_faces)

    # -- Color maps --------------------------------------------------------------

    def _show_swatch(self):
        r, g, b, a = [int(round(c * 255)) for c in self.paint_color]
        self.swatch.setStyleSheet("QToolButton { background: rgb(%d, %d, %d); border-radius: %dpx; border: %dpx solid %s; }"
                                  % (r, g, b, theme.px(4), max(1, theme.px(1)), theme.current().color("ui.textDim")))
        self.swatch.setToolTip("Paint color r %.2f g %.2f b %.2f a %.2f: click to pick (Ctrl paints its inverse)"
                               % self.paint_color)

    def pick_paint_color(self):
        """The swatch's click: Qt's color dialog (never opened by scripts; they call set_paint_color)."""
        from groomlab.ui.qt import QtGui
        start = QtGui.QColor.fromRgbF(*self.paint_color)
        chosen = QtWidgets.QColorDialog.getColor(start, self.window(), "Paint Color",
                                                 QtWidgets.QColorDialog.ShowAlphaChannel)
        if chosen.isValid():
            self.set_paint_color((chosen.redF(), chosen.greenF(), chosen.blueF(), chosen.alphaF()))

    def set_paint_color(self, color):
        """The color painted on a color map (r, g, b[, a]), sent to the Paint brush."""
        values = [min(max(float(c), 0.0), 1.0) for c in color]
        if len(values) == 3:
            values.append(1.0)
        self.paint_color = tuple(values)
        self._show_swatch()
        if self.owner.tool == "paint":
            self.owner.push(paintColor=self.paint_color)

    def set_paint_channels(self, letters):
        """The channels painting, smoothing and filling change ("rgba" or a subset)."""
        letters = "".join(c for c in CHANNELS if c in (letters or ""))
        if not letters:
            raise ValueError("pick at least one channel")
        for letter, b in self.channel_buttons.items():
            b.blockSignals(True)
            b.setChecked(letter in letters)
            b.blockSignals(False)
        self.channels_changed()

    def channels_changed(self, toggled=None):
        """A channel toggle changed (`toggled`, its letter): the channels sent to the tool."""
        letters = "".join(c for c in CHANNELS if self.channel_buttons[c].isChecked())
        if not letters:  # at least one: the last one stays on
            self.channel_buttons[toggled or "r"].setChecked(True)
            return
        self.paint_channels = letters
        if self.owner.tool == "paint":
            self.owner.push(paintChannels=letters)

    def set_channels(self, channels):
        """Make the picked map gray (1) or color (4)."""
        if not self._need_map():
            return
        name = self.current()
        if self.run(groomlab.set_map_channels, self.groom, name, channels):
            self.refresh()
            self.select(name)

    def set_shaded(self, on=None):
        """Light the map on the scalp (on), or draw its flat colors; None flips it. The groom keeps it."""
        if not self.groom:
            return
        from maya import cmds
        try:
            now = bool(cmds.getAttr(self.groom + ".scalpMapShaded"))
        except (RuntimeError, ValueError):
            return  # (a groom from before the setting: a plug-in reload brings it)
        on = (not now) if on is None else bool(on)
        if on != now:
            from groomlab.base import no_undo
            with no_undo():  # a display, not an edit
                cmds.setAttr(self.groom + ".scalpMapShaded", on)
        self.sync_shaded()

    def sync_shaded(self):
        """The Shaded chip as the groom has it."""
        on = False
        if self.groom:
            from maya import cmds
            try:
                on = bool(cmds.getAttr(self.groom + ".scalpMapShaded"))
            except (RuntimeError, ValueError):
                on = False
        self.shaded.blockSignals(True)
        self.shaded.setChecked(on)
        self.shaded.blockSignals(False)

    def view_channel_changed(self):
        if self.groom:
            from maya import cmds
            cmds.setAttr(self.groom + ".scalpMapChannel", self.view_channel.currentData() or "rgb", type="string")

    def _sync_color_controls(self):
        """A gray map shows the value; a color map the swatch and channels (the value too: Fill with it)."""
        color = self.current_channels() == 4
        for widget in (self.color_label, self.color_row, self.view_channel_row):
            widget.setVisible(color)
        self.value_row.setVisible(not color)
        if self.groom:
            from maya import cmds
            try:
                shown = cmds.getAttr(self.groom + ".scalpMapChannel") or "rgb"
            except (RuntimeError, ValueError):
                shown = "rgb"
            self.view_channel.blockSignals(True)
            self.view_channel.setCurrentIndex(max(0, self.view_channel.findData(shown)))
            self.view_channel.blockSignals(False)

    # What painting turns on to show the map: the strands colored by it, and the scalp.
    PAINT_VIEWS = (("strandColorMode", None), ("strandColorSource", "string"), ("strandColorMin", None),
                   ("strandColorMax", None), ("scalpMapDisplay", "string"), ("guideColorMode", None),
                   ("guideColorLayer", "string"))

    def _views(self, groom):
        from maya import cmds
        return {attr: cmds.getAttr(groom + "." + attr) for attr, _ in self.PAINT_VIEWS}

    def show_while_painting(self, name):
        """While the Paint brush is on a map, it shows where it is painted: a guide map on the guides,
        a vertex or texture map on the scalp; end_painting() puts back what showed before."""
        if not self.groom or not name:
            return
        painted = self.__dict__.setdefault("_painted_views", {})
        if self.groom not in painted:
            painted[self.groom] = [self._views(self.groom), None]
        from groomlab import painting
        painting.show_painted_map(self.groom, name, self.current_kind())
        painted[self.groom][1] = self._views(self.groom)  # what painting shows now
        self._sync_views()

    def end_painting(self):
        """Painting stopped: every groom it showed a map on shows what it did before, except a
        view the artist changed since (that stays as they set it)."""
        from maya import cmds
        painted, self._painted_views = self.__dict__.get("_painted_views", {}), {}
        for groom, (before, shown) in painted.items():
            try:
                now = self._views(groom)
                for attr, kind in self.PAINT_VIEWS:
                    if now[attr] == shown[attr] and now[attr] != before[attr]:
                        value = before[attr] if before[attr] is not None else ""
                        if kind:
                            cmds.setAttr(groom + "." + attr, value, type=kind)
                        else:
                            cmds.setAttr(groom + "." + attr, value)
            except (RuntimeError, ValueError):
                continue  # the groom is gone (a new scene, deleted)
        if self.groom:
            try:
                self._sync_views()
            except (RuntimeError, ValueError):
                pass
        for done in list(self.painting_ended):
            done()

    def map_changed(self, name, push=True):
        self.info_popup.setVisible(bool(self.groom and name))
        if not self.groom:
            self.users.setText("")
            return
        self._sync_color_controls()
        self._sync_whole_faces()
        self.sync_shaded()
        self.owner.sync_alpha()  # a scalp map takes an alpha, a guide map not
        if push and name and self.owner.tool == "paint":
            self.owner.push(attribute=name, **self.context_flags())
            self.show_while_painting(name)
        self._sync_views()
        if self.owner.tool == "paint" and hasattr(self.owner, "show_editing"):
            self.owner.show_editing()  # the Paint card's header: the map it paints
        users = groomlab.map_users(self.groom, name) if name else []
        self.info_title.setText(name or "")
        kind = self.current_kind()
        self.kind_label.setText("%s%s" % (KIND_TIPS.get(kind, "").split(".")[0], ", in color" if self.current_channels() == 4
                                          else "") if name else "")
        self.open_reader.setEnabled(bool(users))
        self.users.setText("Read by " + ", ".join("%s.%s" % u for u in users) if users else
                           "Not read by the graph yet: Use for picks a setting" if name else
                           "No maps yet: + (a new map) above")
        self.users.setToolTip("" if users else
                              "+ (New Map) > For a setting makes a map a setting reads; or in the Graph Editor, "
                              "right-click a param > Paint, or add a Map node.")

    def _sync_views(self):
        from maya import cmds
        name = self.current()
        mode = cmds.getAttr(self.groom + ".strandColorMode")
        source = cmds.getAttr(self.groom + ".strandColorSource")
        for box, on in ((self.view_strands, bool(name) and mode == 2 and source == name),
                        (self.view_guides, bool(name) and cmds.getAttr(self.groom + ".guideColorMode") == 1 and
                         cmds.getAttr(self.groom + ".guideColorLayer") == name),
                        (self.view_scalp, bool(name) and cmds.getAttr(self.groom + ".scalpMapDisplay") == name)):
            box.blockSignals(True)
            box.setChecked(on)
            box.blockSignals(False)

    def _need_map(self):
        if not self.need():
            return False
        if not self.current():
            self.status("Make a map first (New...).")
        return bool(self.current())

    # -- Actions -----------------------------------------------------------------

    def new_map(self, kind="guides", color=False):
        if not self.need():
            return None
        try:
            targets = groomlab.setting_targets(self.groom)
        except (RuntimeError, ValueError, KeyError):
            targets = None
        dialog = NewMapDialog(self, kind=kind, color=color, targets=targets)
        if qt.exec_(dialog) != QtWidgets.QDialog.Accepted:
            return None
        name, kind, resolution, color, target = dialog.values()
        if kind == "texture" and not menu.ensure_scene_saved("texture maps"):
            return None
        # Faces of the scalp selected: the new map is white on them, black elsewhere.
        faces = groomlab.selected_scalp_faces(self.groom)
        if target:
            return self.map_for_setting(target[0], target[1], kind=kind, resolution=resolution, faces=faces, name=name)
        return self.make_map(name, kind, resolution=resolution, color=color, faces=faces)

    def map_for_setting(self, node, param, kind="vertices", resolution=1024, faces=None, name=None):
        """+ New Map > for a setting: the map node.param reads, or a white one made (`kind`) and
        linked to it (groomlab.paint_param, the Graph Editor's Paint), picked, and the Paint brush
        on it toward 1 (Ctrl: toward 0; on Density, no hair), all one undo step. `name`: what the
        dialog's Name field holds (its default, <node>_<param>, as without it; another names a new
        map, refused when taken or not a valid name). Returns the map's name, or None (the status
        line says why)."""
        if not self.need():
            return None
        from groomlab.base import undo_chunk
        with undo_chunk("map for %s.%s" % (node, param)):
            before = groomlab.param_map(self.groom, node, param)
            # (New Map for a setting: the map's Map node wired into the param, seen in the graph.)
            typed = {"name": name, "typed": True} if name is not None else {}
            name = self.run(groomlab.paint_param, self.groom, node, param, kind=kind, resolution=resolution, paint=False,
                            faces=faces, map_node=True, **typed)
            if not name:
                return None
            if before and before[0] != name:
                before = None  # a new map named in the dialog: it reads that one now
            self.refresh(force=True)
            self.select(name)
            channel = before[1] if before else "luminance"
            if channel in CHANNELS:  # one channel of a color map feeds it: paint that one, white
                self.set_paint_channels(channel)
                self.set_paint_color((1.0, 1.0, 1.0, 1.0))
            self.value.setValue(1.0)
            from maya import cmds
            if self.owner.tool == "paint" and cmds.currentCtx() == groomlab.BRUSH_CONTEXT:
                self.owner.push(value=1.0)  # painting already (the Paint tile again would stop it)
                self.map_changed(name)
            else:
                self.owner.activate("paint")
        self.status("%s %s, which %s.%s reads%s: Ctrl paints it toward 0%s, strokes back toward the value" %
                    ("Painting" if before else "Made", name, node, param,
                     " (white on the %d selected faces)" % len(faces) if faces and not before else "",
                     " (no hair there)" if param == "density" else ""))
        return name

    def make_map(self, name, kind, resolution=1024, color=False, faces=None):
        """Make a map (a color map: black, alpha 1) and pick it; New Map's work after the dialog.
        With `faces` (the scalp's selected faces) it is white on them, black elsewhere."""
        if not name:
            return None
        if faces:
            ok = self.run(groomlab.add_map, self.groom, name, 1.0, kind=kind, resolution=resolution,
                          color=(1.0, 1.0, 1.0, 1.0) if color else None, faces=faces)
        else:
            ok = self.run(groomlab.add_map, self.groom, name, 0.0, kind=kind, resolution=resolution,
                          color=(0.0, 0.0, 0.0, 1.0) if color else None)
        if ok:
            self.refresh()
            self.select(name)
            if faces:
                self.status("Made %s: white on the %d selected faces" % (name, len(faces)))
            return name
        return None

    def import_map(self, path=None):
        """New texture maps from images (groomlab.import_map), a map each: `path` (one path or a
        list of them), else picked in a file dialog, several at once with Ctrl or Shift (only a
        click gets there; scripts pass the paths). Returns the last map's name (the one picked)."""
        if not self.need():
            return None
        if path is None:
            folder = groomlab.scene_folder() or groomlab.project_root()
            paths, _ = QtWidgets.QFileDialog.getOpenFileNames(self, "Import Images as Maps", folder, IMAGE_FILTER)
        elif isinstance(path, str):
            paths = [path]
        else:
            paths = list(path)
        if not paths:
            return None
        if any(not p.lower().endswith(".png") for p in paths) and not menu.ensure_scene_saved("texture maps"):
            return None
        names = []
        for p in paths:
            name = self.run(groomlab.import_map, self.groom, p)
            if name:
                names.append(name)
        if not names:
            return None
        name = names[-1]
        self.refresh()
        self.select(name)
        if self.owner.tool == "paint":
            self.map_changed(name)
        if len(names) == 1:
            self.status("%s reads %s" % (name, groomlab.map_texture(self.groom, name)))
        else:
            self.status("Imported %d maps: %s" % (len(names), ", ".join(names)))
        return name

    def relink_image(self, path=None, copy=None):
        """Point the picked map at another image (groomlab.set_map_texture): `path`, else picked in
        a file dialog (only a click gets there; scripts pass the path). Returns the stored path."""
        if not self._need_map():
            return None
        name = self.current()
        if path is None:
            start = self.current_missing() or (groomlab.map_texture(self.groom, name) if self.current_kind() == "texture"
                                               else "")
            folder = os.path.dirname(start) if start else ""
            if not folder or not os.path.isdir(folder):
                folder = groomlab.scene_folder() or groomlab.project_root()
            path, _ = QtWidgets.QFileDialog.getOpenFileName(self, "Relink Image: %s" % name, folder, IMAGE_FILTER)
            if not path:
                return None
            if not path.lower().endswith(".png") and not menu.ensure_scene_saved("texture maps"):
                return None
        stored = self.run(groomlab.set_map_texture, self.groom, name, path, copy=copy)
        if not stored:
            return None
        self.refresh()
        self.select(name)
        if self.owner.tool == "paint":
            self.map_changed(name)
        self.status("%s reads %s" % (name, stored))
        return stored

    def reload_image(self):
        """Read the picked texture map's image again (edited outside Maya)."""
        if not self._need_map():
            return None
        name = self.current()
        files = self.run(groomlab.reload_map, self.groom, name)
        if files:
            self.refresh()
            self.status("%s: image reloaded" % name if not self.current_missing() else
                        "%s: the image is missing (%s)" % (name, self.current_missing()))
        return files

    def show_in_explorer(self):
        """Show the picked texture map's image in the file browser (its folder when the file is
        missing). Returns what was shown, or ""."""
        if not self._need_map() or self.current_kind() != "texture":
            return ""
        path = groomlab.map_texture(self.groom, self.current())
        shown = reveal_file(path) if path else ""
        if not shown:
            self.status("Neither the image nor its folder is there: %s" % path)
        return shown

    def rename_map(self):
        if not self._need_map():
            return
        old = self.current()
        name, ok = QtWidgets.QInputDialog.getText(self, "Rename Map", "New name:", text=old)
        if ok and name and name != old and self.run(groomlab.rename_map, self.groom, old, name):
            self.refresh()
            self.select(name)

    def delete_map(self):
        if not self._need_map():
            return
        name = self.current()
        users = groomlab.map_users(self.groom, name)
        if users and QtWidgets.QMessageBox.question(
                self, "Delete Map", "Delete %s? %s go%s back to %s own value%s (undo brings the map back)."
                % (name, ", ".join("%s.%s" % u for u in users), "" if len(users) > 1 else "es",
                   "their" if len(users) > 1 else "its", "s" if len(users) > 1 else "")) != QtWidgets.QMessageBox.Yes:
            return
        self.run(groomlab.remove_map, self.groom, name, delete_file=delete_map_files())
        self.refresh()

    def convert_map(self, kind):
        if not self._need_map():
            return
        name = self.current()
        if kind == self.current_kind():
            self.status("%s already lives on %s." % (name, {"guides": "the guides", "vertices": "the scalp's vertices", "texture": "a texture"}[kind]))
            return
        resolution = 1024
        if kind == "texture":
            if not menu.ensure_scene_saved("texture maps"):
                return
            sizes = ["512", "1024", "2048", "4096"]
            picked, ok = QtWidgets.QInputDialog.getItem(self, "Convert to Texture", "Resolution:", sizes, 1, False)
            if not ok:
                return
            resolution = int(picked)
        if self.run(groomlab.convert_map, self.groom, name, kind, resolution=resolution):
            self.refresh()
            self.select(name)
            if self.owner.tool == "paint":
                self.map_changed(name)

    def fill(self, selected_only=None):
        """Set the map to the value: on the selected guides when there are some and the map lives on
        the guides (`selected_only` None), on the scalp's selected faces when some are, else
        everywhere."""
        if not self._need_map():
            return
        if selected_only is None:
            selected_only = self.current_kind() == "guides" and bool(groomlab.selected_guides(self.groom))
        faces = [] if selected_only else groomlab.selected_scalp_faces(self.groom)
        where = " on the %d selected faces" % len(faces) if faces else ""
        if self.current_channels() == 4:  # a color map: the color, in the channels ticked
            if self.run(groomlab.fill_map, self.groom, self.current(), color=self.paint_color,
                        channels=self.paint_channels, mode=self.paint_mode, faces=faces):
                self.status("Filled %s's %s with the color%s." % (self.current(), self.paint_channels, where))
            return
        if self.run(groomlab.fill_map, self.groom, self.current(), self.value.value(), selected_only=selected_only,
                    mode=self.paint_mode, faces=faces):
            self.status("Filled %s with %g%s." % (self.current(), self.value.value(),
                                                  " on the selected guides" if selected_only else where))

    def unfreeze_all(self):
        if self.need():
            self.run(groomlab.unfreeze_all, self.groom)

    def invert_frozen(self):
        if self.need():
            self.run(groomlab.invert_frozen, self.groom)

    def toggle_view_guides(self, on):
        if self._need_map():
            groomlab.color_guides_by_map(self.groom, self.current() if on else None)

    def toggle_view_strands(self, on):
        if self._need_map():
            groomlab.view_map(self.groom, self.current() if on else None)

    def toggle_view_scalp(self, on):
        if self._need_map():
            groomlab.show_map_on_scalp(self.groom, self.current() if on else None)


# ---------------------------------------------------------------------------
# Correctives (the Correctives tab)

BASE = "<base groom>"  # the base groom's row (never a layer name: those are identifiers)
NODE = "node:"  # a Sculpt node's row: NODE + its name (a layer name has no colon)


class CorrectivesBox(_GroomTab):
    """The groom as a stack, as Yeti's layers: the base groom (its guides) and
    correctives on top. The picked row is what brushes edit. A corrective's
    weight is keyable (its name in the Channel Box): unkeyed it applies on every
    frame; a shot fix is keyed 0 -> 1 -> 0 around its frame. The graph's Sculpt
    nodes show above the base groom ("Node: sculpt1"): picked, brushes shape that
    node's guides (groomlab.sculpts)."""

    WATCH = ("correctiveData", "shotLayer", "shotSculpt", "sculptData", "sculptNode", "graph")
    # What the stack's bar and right-click menus run (engine/ui/lists.json's correctives); the menus
    # act on the row clicked (picked first).
    ACTIONS = {
        "corrective.new": "new_layer",
        "corrective.fixFrame": "fix_frame",
        "corrective.up": lambda self: self.move(1),
        "corrective.down": lambda self: self.move(-1),
        "corrective.solo": "solo",
        "corrective.delete": "delete",
        "corrective.goTo": lambda self: (self.run(self.shots.go_to_layer, self.groom, self.current()), self._changed()),
        "corrective.keyWeight": "key_weight",
        "corrective.clearKeys": lambda self: (self.run(self.shots.clear_keys, self.groom, self.current()),
                                              self._changed()),
        "corrective.rename": lambda self: self.tree.editItem(self.tree.currentItem(), 0),
        "sculpt.clearEdits": "clear_node_edits",
    }

    def __init__(self, owner):
        super(CorrectivesBox, self).__init__(owner)
        self.owner = owner
        from groomlab import sculpts, shots
        self.shots = shots
        self.sculpts = sculpts
        layout = QtWidgets.QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(0)
        lists = definitions.get("lists/correctives")
        glyphs = _glyphs(lists["bar"], definitions.binder(self.ACTIONS, self), self)
        body = QtWidgets.QWidget()
        column = QtWidgets.QVBoxLayout(body)
        column.setContentsMargins(0, 0, 0, 0)
        column.setSpacing(theme.px(6))
        self.section = widgets.Section("Correctives", body, expanded=True, count=True,
                                       actions=(glyphs["corrective.fixFrame"], glyphs["corrective.new"]))
        self.section.setObjectName("layersSection")
        self.section.setToolTip(lists["about"].replace("<b>", "").replace("</b>", ""))
        layout.addWidget(self.section)

        self.tree = QtWidgets.QTreeWidget()
        self.tree.setObjectName("correctivesList")
        self.tree.setHeaderLabels(["Layer", "Weight", "Keys"])
        self.tree.setHeaderHidden(True)
        self.tree.setRootIsDecorated(False)
        self.tree.header().setStretchLastSection(False)
        self.tree.header().setSectionResizeMode(0, QtWidgets.QHeaderView.Stretch)
        self.tree.setEditTriggers(QtWidgets.QAbstractItemView.DoubleClicked | QtWidgets.QAbstractItemView.EditKeyPressed)
        self.tree.setToolTip("Click: what brushes edit (again: the base groom). The weight, Solo, the eye and the "
                             "menu (or right-click): on the row. Double-click the name: rename")
        self.tree.currentItemChanged.connect(lambda item, _: self.picked(item))
        self.tree.itemClicked.connect(lambda item, _: self.row_clicked(item))
        self.tree.setColumnCount(3)
        self.tree.header().setSectionResizeMode(1, QtWidgets.QHeaderView.ResizeToContents)
        self.tree.header().setSectionResizeMode(2, QtWidgets.QHeaderView.Fixed)
        self.tree.header().resizeSection(2, theme.px(108))  # the row's icons: weight, solo, eye, menu
        self.tree.itemChanged.connect(self.item_changed)
        self.tree.setContextMenuPolicy(QtCore.Qt.CustomContextMenu)
        self.tree.customContextMenuRequested.connect(self.context_menu)
        column.addWidget(self.tree)
        fit_rows(self.tree)
        self.empty = widgets.EmptyState("layers", "No correctives yet", "Correctives sculpt per-shot fixes on top of "
                                        "the groom, keyed over time.")
        self.empty.setObjectName("correctivesEmpty")
        self.empty.setVisible(False)
        column.addWidget(self.empty)

        # A layer's weight (and its key) in a popup under the row's weight icon.
        self.weight_popup = widgets.PopupPanel(self, width=230)
        self.weight_popup.setObjectName("correctiveWeightPopup")
        row = QtWidgets.QHBoxLayout()
        row.setContentsMargins(0, 0, 0, 0)
        row.setSpacing(theme.px(4))
        self.weight = widgets.SoftSlider(1.0, 0.0, 1.0, minimum=0.0, key=None, label="Weight")
        self.weight.setToolTip("The corrective's weight on this frame (above 1 exaggerates). A keyed weight is "
                               "keyed here as you change it")
        self.weight.committed.connect(self.set_weight)
        self.weight.dragged.connect(self.set_weight)
        row.addWidget(self.weight, 1)
        self.key = widgets.glyph_button("key", definitions.action("corrective.keyWeight")["tip"], self.key_weight)
        self.key.setObjectName("correctiveKey")
        row.addWidget(self.key)
        self.weight_popup.add(row)
        # How the strands draw while sculpting (the groom's sculptDisplay and sculptDensity: they left
        # the Attribute Editor for here), folded under the list.
        display = QtWidgets.QWidget()
        rows = QtWidgets.QVBoxLayout(display)
        rows.setContentsMargins(0, 0, 0, 0)
        rows.setSpacing(theme.px(4))
        self.sculpt_display = QtWidgets.QComboBox()
        self.sculpt_display.setObjectName("sculptDisplay")
        for c in definitions.choices("sculptDisplay"):
            self.sculpt_display.addItem(c["label"], c["value"])
        self.sculpt_display.setToolTip(definitions.get("choices/sculptDisplay")["tip"])
        self.sculpt_display.activated.connect(lambda _i: self.set_sculpt_display())
        line, _label = widgets.field_row("Strands", self.sculpt_display)
        rows.addWidget(line)
        self.sculpt_density = widgets.SoftSlider(0.25, 0.0, 1.0, minimum=0.0, maximum=1.0, key=None,
                                                 label="Strand density")
        self.sculpt_density.setObjectName("sculptDensity")
        self.sculpt_density.setToolTip("The share of the strands evaluated while a stroke is live (the rest come "
                                       "back when it ends)")
        self.sculpt_density.committed.connect(self.set_sculpt_density)
        rows.addWidget(self.sculpt_density)
        self.sculpt_segments = widgets.SoftSlider(32, 0, 64, integer=True, minimum=0, maximum=1024, key=None,
                                                  default=32, label="Strand points")
        self.sculpt_segments.setObjectName("sculptSegments")
        self.sculpt_segments.setToolTip("The most segments each strand carries while a stroke is live, so dabs "
                                        "evaluate faster (every point comes back when it ends; 0: all of them)")
        self.sculpt_segments.committed.connect(self.set_sculpt_segments)
        rows.addWidget(self.sculpt_segments)
        self.display_section = widgets.Section("Display while sculpting", display, expanded=False)
        self.display_section.setObjectName("sculptDisplaySection")
        column.addWidget(self.display_section)
        self._state = None

    # -- helpers

    def current(self):
        """The picked corrective's name ("" for the base groom, a Sculpt node or nothing)."""
        item = self.tree.currentItem()
        name = item.data(0, QtCore.Qt.UserRole) if item else ""
        return "" if name == BASE or (name or "").startswith(NODE) else (name or "")

    def _picked_layer(self):
        if not self.need():
            return None
        name = self.current()
        if not name:
            self.status("Pick a corrective.")
        return name or None

    def _changed(self):
        self._state = None
        self._layers = None
        self.refresh()
        self._tell_owner()  # (a delete or new layer moves the pick without a click)

    # -- actions

    def new_layer(self):
        if self.need():
            self.run(self.shots.add_layer, self.groom, all_frames=True)
            self._changed()

    def fix_frame(self):
        if self.need():
            self.run(self.shots.add_layer, self.groom, fade=6.0)
            self._changed()

    def move(self, step):
        name = self._picked_layer()
        if name:
            self.run(self.shots.move_layer, self.groom, name, step)
            self._changed()

    def solo(self):
        name = self._picked_layer()
        if name:
            self.run(self.shots.solo_layer, self.groom, name)
            self._changed()

    def delete(self):
        name = self._picked_layer()
        if name:
            self.run(self.shots.remove_layer, self.groom, name)
            self._changed()

    def set_weight(self, value):
        name = self.current()
        if self.groom and name:
            self.run(self.shots.set_layer, self.groom, name, weight=value)
            self._changed()

    def key_weight(self):
        name = self._picked_layer()
        if name:
            self.run(self.shots.key_weight, self.groom, name, value=self.weight.value())
            self._changed()

    def _strip(self, item, layer, extra):
        """A row's icons (ROW_ORDER): the weight (a popup), Solo, the eye, the menu; a Sculpt node's
        row: its menu only."""
        pick = lambda: self.tree.currentItem() is not item and self.tree.setCurrentItem(item)  # noqa: E731
        if layer is None:  # a Sculpt node
            node = extra
            more = widgets.menu_button("Clear Edits", lambda m: widgets.fill_menu(
                m, definitions.get("lists/correctives/nodeContext"),
                definitions.binder(dict(self.ACTIONS, **{"sculpt.clearEdits": definitions.bound(
                    lambda: self.clear_node_edits(node))}), self)), before=pick)
            return widgets.RowStrip((more,))
        now = extra
        name = layer["name"]
        weight = widgets.popup_button("weight", "Weight %.2f on this frame (click to change, key it)" % now,
                                      self.weight_popup, before=pick, text="%.1f" % now)
        weight.setObjectName("correctiveWeight_" + name)
        solo = widgets.row_glyph("solo", definitions.action("corrective.solo")["tip"],
                                 lambda: (pick(), self.solo()))
        eye = widgets.row_glyph("eye" if layer["enabled"] else "eyeOff",
                                "Turn %s %s" % (name, "off (keeps it)" if layer["enabled"] else "on"),
                                lambda: self.set_enabled(name, not layer["enabled"]))
        eye.setObjectName("correctiveEye_" + name)
        more = widgets.menu_button("Rename, move, keys, delete", lambda m: widgets.fill_menu(
            m, definitions.get("lists/correctives/context"), definitions.binder(self.ACTIONS, self)), before=pick)
        more.setObjectName("correctiveMenu_" + name)
        return widgets.RowStrip((weight, solo, eye, more))

    def set_enabled(self, name, on):
        if self.groom:
            self.run(self.shots.set_layer, self.groom, name, enabled=on)
            QtCore.QTimer.singleShot(0, self._changed)

    def sync_display(self):
        """Display while sculpting: the groom's sculptDisplay, sculptDensity and sculptSegments."""
        from maya import cmds
        if not self.groom:
            return
        try:
            mode = cmds.getAttr(self.groom + ".sculptDisplay")
            density = cmds.getAttr(self.groom + ".sculptDensity")
            segments = cmds.getAttr(self.groom + ".sculptSegments")
        except (RuntimeError, ValueError, TypeError):
            return
        values = [c["value"] for c in definitions.choices("sculptDisplay")]
        if isinstance(mode, int) and 0 <= mode < len(values):
            self.sculpt_display.blockSignals(True)
            self.sculpt_display.setCurrentIndex(mode)
            self.sculpt_display.blockSignals(False)
        if density is not None and not self.sculpt_density.busy():
            self.sculpt_density.setValue(float(density))
        if segments is not None and not self.sculpt_segments.busy():
            self.sculpt_segments.setValue(int(segments))

    def set_sculpt_display(self):
        if self.groom:
            from maya import cmds
            self.run(cmds.setAttr, self.groom + ".sculptDisplay", self.sculpt_display.currentIndex())

    def set_sculpt_density(self, value):
        if self.groom:
            from maya import cmds
            self.run(cmds.setAttr, self.groom + ".sculptDensity", float(value))

    def set_sculpt_segments(self, value):
        if self.groom:
            from maya import cmds
            self.run(cmds.setAttr, self.groom + ".sculptSegments", int(round(value)))

    def clear_node_edits(self, node=None):
        """A Sculpt node's row: drop the strokes kept in it (the picked row's node by default)."""
        if node is None:
            item = self.tree.currentItem()
            name = item.data(0, QtCore.Qt.UserRole) if item else ""
            node = name[len(NODE):] if name.startswith(NODE) else None
        if node:
            self.run(self.sculpts.clear_edits, self.groom, node)
            self._changed()

    def row_clicked(self, item):
        """The picked layer clicked again (the click didn't change the pick): the brushes back on
        the base groom."""
        if getattr(self, "_just_picked", False):
            self._just_picked = False
            return
        name = item.data(0, QtCore.Qt.UserRole) if item else None
        if name and name != BASE and self.groom:
            base = self.tree.findItems("Base groom", QtCore.Qt.MatchExactly)
            if base:
                self.tree.setCurrentItem(base[0])
                self._just_picked = False

    def picked(self, item):
        self._just_picked = True  # (row_clicked: this click picked it)
        if not (self.groom and item):
            return
        name = item.data(0, QtCore.Qt.UserRole)
        if name.startswith(NODE):
            node = name[len(NODE):]
            if node != self.sculpts.target(self.groom):
                self.run(self.sculpts.set_target, self.groom, node)
            self._tell_owner()
            QtCore.QTimer.singleShot(0, self._changed)
            return
        target = None if name == BASE else name
        if target != self.shots.target(self.groom) or self.sculpts.target(self.groom):
            self.run(self.shots.set_target, self.groom, target)
        self._tell_owner()
        QtCore.QTimer.singleShot(0, self._changed)  # not while the tree is changing its current item

    def _tell_owner(self):
        """The Groom Tools grey or free the tiles at once (not at the next poll)."""
        changed = getattr(self.owner, "layer_changed", None)
        if changed is not None:
            changed(force=True)

    def item_changed(self, item, column):
        name = item.data(0, QtCore.Qt.UserRole)
        if not self.groom or name == BASE or name.startswith(NODE) or column != 0:
            return
        layer = next((l for l in self.shots.layers(self.groom) if l["name"] == name), None)
        if layer is None:
            return
        text = item.text(0).strip()  # (on / off: the row's eye)
        if text and text != name:
            self.run(self.shots.set_layer, self.groom, name, rename=text)
        QtCore.QTimer.singleShot(0, self._changed)  # not inside the item's own signal

    def context_menu(self, pos):
        item = self.tree.itemAt(pos)
        name = item.data(0, QtCore.Qt.UserRole) if item else None
        if not name or name == BASE:
            return
        m = QtWidgets.QMenu(self)
        if name.startswith(NODE):
            node = name[len(NODE):]
            actions = dict(self.ACTIONS, **{"sculpt.clearEdits": definitions.bound(lambda: self.clear_node_edits(node))})
            widgets.fill_menu(m, definitions.get("lists/correctives/nodeContext"), definitions.binder(actions, self))
            qt.exec_(m, self.tree.viewport().mapToGlobal(pos))
            return
        self.tree.setCurrentItem(item)
        widgets.fill_menu(m, definitions.get("lists/correctives/context"), definitions.binder(self.ACTIONS, self))
        qt.exec_(m, self.tree.viewport().mapToGlobal(pos))

    # -- refresh

    def tick(self, full=False):
        """The palette's poll: the weights on this frame (`full`: the whole stack), only while the box
        shows; shown again, it reads the whole stack."""
        if not self.isVisible():
            self._hidden = True
            return
        if getattr(self, "_hidden", False):
            self._hidden = False
            full = True
        self.refresh(weights_only=not full)

    def refresh(self, weights_only=False):
        """Rebuild the stack. With `weights_only` (the palette's tick) the layers read last time are
        kept and only their weights on this frame are read again: cheap enough for every tick."""
        from maya import cmds
        if not self.groom or not cmds.objExists(self.groom):
            self.tree.clear()
            self.section.set_count(None)
            fit_rows(self.tree)
            self.show_empty(self.tree, None, hide_view=False)
            self._state = None
            self._layers = None
            return
        cached = getattr(self, "_layers", None)
        if weights_only and cached is not None and cached[0] == self.groom:
            layers, plugs = cached[1], cached[2]
            for l in layers:
                plug = plugs.get(l["name"])
                if plug is None:
                    continue
                try:
                    l["weight"] = cmds.getAttr(plug)  # on this frame
                except (RuntimeError, ValueError):  # gone meanwhile: the next full refresh drops it
                    pass
        else:
            layers = self.shots.layers(self.groom)
            self._layers = (self.groom, layers, self.shots.weight_plugs(self.groom))
        frame = cmds.currentTime(query=True)
        target = self.shots.target(self.groom)
        sculpting = self.sculpts.target(self.groom)
        # The Sculpt nodes and their edit counts: read again on a full refresh only (the edits are
        # JSON the size of the strokes), the tick keeping the last read.
        if not weights_only or getattr(self, "_nodes", None) is None or self._nodes[0] != self.groom:
            self._nodes = (self.groom, [(n, self.sculpts.edited_guides(self.groom, n))
                                        for n in self.sculpts.sculpt_nodes(self.groom)])
        nodes = self._nodes[1]
        state = (self.groom, frame, target, sculpting, nodes, [sorted((k, str(v)) for k, v in l.items()) for l in layers])
        if state == self._state:
            return
        self._state = state
        self.tree.blockSignals(True)
        self.tree.clear()
        picked = None
        pending_strips = []
        for l in reversed(layers):  # top of the stack first
            now = l["weight"] if l["enabled"] else 0.0
            keys = "\u25c6 %d" % len(l["keys"]) if l["keyed"] else ""
            item = QtWidgets.QTreeWidgetItem(self.tree, [l["name"], keys, ""])
            item.setData(0, QtCore.Qt.UserRole, l["name"])
            item.setFlags(item.flags() | QtCore.Qt.ItemIsEditable)
            item.setForeground(1, theme.current().qcolor("ui.textDim"))
            item.setToolTip(1, "Keyed on %d frames" % len(l["keys"]) if l["keyed"] else "On every frame")
            if not l["enabled"]:
                item.setForeground(0, theme.current().qcolor("ui.textDim"))
            pending_strips.append((item, l, now))
            item.setToolTip(0, "%s: %d guides corrected%s" % (
                l["name"], l["guides"], "; strongest on frame %g" % l["frame"] if l["frame"] is not None else ""))
            if l["name"] == target:
                picked = item
        # The Sculpt nodes: their guides as the graph makes them, brushed in the node.
        for node, edited in nodes:
            item = QtWidgets.QTreeWidgetItem(self.tree, ["Node: " + node, "%d edited" % edited if edited else "", ""])
            item.setData(0, QtCore.Qt.UserRole, NODE + node)
            item.setForeground(1, theme.current().qcolor("ui.textDim"))
            pending_strips.append((item, None, node))
            item.setToolTip(0, "Brushes shape %s's guides (the graph's, made again when what feeds it changes; the "
                               "strokes follow them). Right-click: Clear Edits" % node)
            if node == sculpting:
                picked = item
        # The base groom at the bottom: the stack's foundation.
        base = QtWidgets.QTreeWidgetItem(self.tree, ["Base groom", "", ""])
        base.setData(0, QtCore.Qt.UserRole, BASE)
        base.setToolTip(0, "Brushes edit the guides themselves")
        font = base.font(0)
        font.setBold(True)
        base.setFont(0, font)
        self.tree.setCurrentItem(picked or base)
        self.tree.blockSignals(False)
        for item, layer, extra in pending_strips:
            self.tree.setItemWidget(item, 2, self._strip(item, layer, extra))
        self.tree.resizeColumnToContents(1)
        self.section.set_count(len(layers))
        fit_rows(self.tree)
        self.show_empty(self.tree, len(layers) + len(nodes), hide_view=False)  # (the base groom stays listed)
        layer = next((l for l in layers if l["name"] == target), None)
        self.sync_display()
        self.weight.setEnabled(layer is not None)
        self.key.setEnabled(layer is not None)
        if layer is not None and not self.weight.busy():
            self.weight.setValue(layer["weight"])


# ---------------------------------------------------------------------------
# Reference (photos as cameras)


PHOTO_FILTER = "Images (*.png *.jpg *.jpeg *.tif *.tiff *.tga *.bmp *.exr *.iff);;All Files (*.*)"


class ReferenceTab(_GroomTab):
    """Grooming from photos: each photo a camera (groomlab.reference). Line one up with the mesh
    (Align Photo...: the Photos window, the photo and the mesh side by side, or by eye looking
    through it), lock it, and set how the photo shows. The list follows the viewport: looking
    through a reference elsewhere picks it here."""

    WATCH = ()
    # What the photo list's and the point pairs' bars and menus run (engine/ui/lists.json's photos).
    ACTIONS = {
        "photo.import": lambda self: self.import_photo(),
        "photo.lookThrough": "look_through",
        "photo.rename": "rename",
        "photo.selectCamera": "select_camera",
        "photo.remove": "remove",
        "photo.addView": "cameras_menu",  # a menu: the cameras with an image plane, as it opens
        "photo.align": lambda self: self.open_window("align"),
    }

    def __init__(self, owner):
        super(ReferenceTab, self).__init__(owner)
        from groomlab import reference
        self.ref = reference
        self._thumbs = {}   # (path, mtime) -> QIcon
        self._rows = None   # what the list shows
        self._shown = None  # what the controls and pairs show
        # No scroll area of its own: the Groom Tools' column scrolls (a second one inside it clipped
        # the sections below and scrolled apart from the rest).
        layout = QtWidgets.QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(theme.px(6))
        lists = definitions.get("lists/photos")
        bind = definitions.binder(self.ACTIONS, self)
        self.cameras_menu = QtWidgets.QMenu(self)  # Add Camera: the cameras with an image plane
        self.cameras_menu.aboutToShow.connect(lambda m=self.cameras_menu: self._fill_cameras_menu(m))
        glyphs = _glyphs(lists["bar"], bind, self)
        glyphs["photo.import"].setObjectName("referenceImport")
        glyphs["photo.addView"].setObjectName("referenceAddView")
        body = QtWidgets.QWidget()
        column = QtWidgets.QVBoxLayout(body)
        column.setContentsMargins(0, 0, 0, 0)
        column.setSpacing(theme.px(6))
        self.section = widgets.Section("Photos", body, expanded=True, count=True,
                                       actions=(glyphs["photo.addView"], glyphs["photo.import"]))
        self.section.setObjectName("photosSection")
        self.section.setToolTip(lists["about"].replace("<b>", "").replace("</b>", ""))
        layout.addWidget(self.section)

        self.list = QtWidgets.QListWidget()
        self.list.setObjectName("referenceList")
        self.list.setToolTip("The reference photos. Click: look through it (again: back to the camera before). "
                             "The settings, in front / behind, the eye, the lock and the menu: on the row")
        self.list.currentItemChanged.connect(lambda *_: self.picked())
        self.list.itemClicked.connect(self.row_clicked)
        self.list.setContextMenuPolicy(QtCore.Qt.CustomContextMenu)
        self.list.customContextMenuRequested.connect(
            lambda pos: self.list_menu(self.list.viewport().mapToGlobal(pos)))
        column.addWidget(self.list)
        fit_rows(self.list)
        self.empty = widgets.EmptyState("imagePlus", "No photos yet", "Import one to groom to: each photo is a camera.")
        self.empty.setObjectName("photosEmpty")
        self.empty.setVisible(False)
        column.addWidget(self.empty)

        # A photo's settings (opacity, the lens, where the alignment stands) in a popup under the
        # row's sliders icon; in front / behind, the eye and the lock are the row's icons; Rename,
        # Align Photo, Select Camera and Remove its menu.
        self.settings_popup = widgets.PopupPanel(self, width=250)
        self.settings_popup.setObjectName("photoSettingsPopup")
        self.opacity = widgets.SoftSlider(reference.DEFAULT_OPACITY, 0.0, 1.0, minimum=0.0, maximum=1.0, key=None,
                                          label="Opacity")
        self.opacity.setObjectName("referenceOpacity")
        self.opacity.setToolTip("How opaque the photo is: see the mesh through it")
        self.opacity.committed.connect(self.set_opacity)
        self.opacity.dragged.connect(self.set_opacity)
        self.settings_popup.add(self.opacity)  # the name inside the field
        self.focal = widgets.SoftSlider(reference.DEFAULT_FOCAL, reference.FOCAL_RANGE[0], reference.FOCAL_RANGE[1],
                                        minimum=2.5, maximum=3500.0, key=None, label="Focal length", suffix="mm")
        self.focal.setObjectName("referenceFocal")
        self.focal.setToolTip("The photo camera's focal length (mm): Align Photo works it out from the point pairs; set "
                              "it by hand when you know the lens (Keep focal length turns on, so the alignment keeps "
                              "it). A locked camera keeps its own")
        self.focal.committed.connect(self.set_focal)
        self.focal.dragged.connect(self.set_focal)
        self.focal.menu_hook = lambda menu_: menu_.addAction(
            "Reset Focal Length (%g mm)" % reference.DEFAULT_FOCAL, self.reset_focal)
        self.settings_popup.add(self.focal)
        self.align_about = widgets.small_label("", wrap=True)  # where the alignment stands
        self.align_about.setObjectName("referenceAlignAbout")
        self.settings_popup.add(self.align_about)
        self._controls = (self.opacity, self.focal)
        self.refresh()

    def open_window(self, stage="align"):
        """The Photos window on this groom (on the picked photo): Align Photo (line the photo up)."""
        from groomlab.ui import reference_window
        if not self.need():
            return None
        window = reference_window.show(self.groom, stage=stage)
        if window is not None and self.current():
            window.select_photo(self.current())
        return window

    def _fill_cameras_menu(self, menu_):
        menu_.clear()
        try:
            cameras = self.ref.image_plane_cameras()
        except (RuntimeError, ValueError):
            cameras = []
        if not cameras:
            action = menu_.addAction("(no other camera has an image plane)")
            action.setEnabled(False)
        for camera in cameras:
            menu_.addAction(camera.split("|")[-1], lambda c=camera: self.add_view(c))

    def add_view(self, camera):
        """A camera with a photo on its image plane, as a reference."""
        made = self.run(self.ref.adopt_camera, camera)
        if made:
            self.refresh()
            self.select(made)
            self.status("%s is a reference now: Align Photo lines it up." % made.split("|")[-1])
        return made

    # -- The list ------------------------------------------------------------------

    def current(self):
        """The picked reference camera, or None."""
        item = self.list.currentItem()
        name = item.data(QtCore.Qt.UserRole) if item else None
        return name if name and self._exists(name) else None

    @staticmethod
    def _exists(name):
        from maya import cmds
        return bool(name) and cmds.objExists(name)

    def select(self, camera):
        for i in range(self.list.count()):
            if self.list.item(i).data(QtCore.Qt.UserRole) == camera:
                self.list.setCurrentRow(i)
                return True
        return False

    def _thumbnail(self, path):
        from groomlab.ui.qt import QtGui
        try:
            key = (path, os.path.getmtime(path))
        except OSError:
            return QtGui.QIcon()
        if key not in self._thumbs:
            size = self.list.iconSize()
            image = QtGui.QImage(path)
            pixmap = QtGui.QPixmap.fromImage(image.scaled(size, QtCore.Qt.KeepAspectRatio,
                                                          QtCore.Qt.SmoothTransformation)) if not image.isNull() else None
            self._thumbs[key] = QtGui.QIcon(pixmap) if pixmap is not None else QtGui.QIcon()
        return self._thumbs[key]

    def refresh(self):
        """The list of references (rebuilt when they change), then the picked one's controls."""
        try:
            names = self.ref.list_references()
            rows = []
            for name in names:
                info = self.ref.reference_info(name)
                rows.append((name, info["image"], info["width"], info["height"], info["locked"],
                             info["visible"], info["depth"]))
        except (RuntimeError, ValueError):
            rows = []
        if rows != self._rows:
            self._rows = rows
            current = self.current()
            self.list.blockSignals(True)
            self.list.clear()
            try:
                viewing = self.ref.current_reference()
            except (RuntimeError, ValueError):
                viewing = None
            for name, path, width, height, locked, visible, depth in rows:
                item = QtWidgets.QListWidgetItem("")
                item.setSizeHint(QtCore.QSize(0, theme.px(24)))
                item.setData(QtCore.Qt.UserRole, name)
                item.setToolTip("%s\n%d x %d" % (path, width, height))
                self.list.addItem(item)
                self.list.setItemWidget(item, self._row(name, locked, visible, depth,
                                                        bool(viewing) and self.ref._same_node(viewing, name)))
            # The picked photo stays picked; none picked (a photo left with a click again): the one
            # looked through, if any, else none (no first row picked for you).
            if not (current and self.select(current)) and viewing:
                self.select(viewing)
            self.list.blockSignals(False)
            self._shown = None
            self.section.set_count(len(rows))
            fit_rows(self.list)
            self.show_empty(self.list, len(rows))
        self.show_controls()

    def _row(self, name, locked, visible, depth, viewing):
        """A photo's row: the camera mark while looking through it, its name, then (ROW_ORDER) the
        settings, in front / behind, the eye, the lock and the menu."""
        short = name.split("|")[-1]
        pick = lambda: self.select(name)  # noqa: E731
        settings = widgets.popup_button("sliders", "Opacity and focal length", self.settings_popup, before=pick)
        settings.setObjectName("photoSettings_" + short)
        side = widgets.row_glyph("behind" if depth == "behind" else "front",
                                 "Behind the mesh: click to draw it in front" if depth == "behind" else
                                 "In front of the mesh: click to draw it behind",
                                 lambda: (pick(), self.set_depth("front" if depth == "behind" else "behind"),
                                          self.refresh()))
        eye = widgets.row_glyph("eye" if visible else "eyeOff", "Show or hide the photo (the camera stays)",
                                lambda: (pick(), self.set_visible(not visible), self.refresh()))
        lock = widgets.row_glyph("lock" if locked else "lockOpen",
                                 "Locked: the camera can't move. Click to unlock" if locked else
                                 "Lock the camera: its position, rotation, focal length and the photo on it",
                                 lambda: (pick(), self.set_locked(not locked)), on=locked)
        lock.setObjectName("photoLock_" + short)
        more = widgets.menu_button("Rename, Align Photo, Select Camera, Remove", self.fill_row_menu, before=pick)
        more.setObjectName("photoMenu_" + short)
        row = widgets.ListRow(("\u25c9 " if viewing else "") + short, "", (settings, side, eye, lock, more))
        return row

    def fill_row_menu(self, menu_):
        widgets.fill_menu(menu_, definitions.get("lists/photos/context"), definitions.binder(self.ACTIONS, self),
                          {"photo"} if self.current() else ())

    def row_clicked(self, item):
        """A click on a photo: look through its camera; on the one looked through: back to the camera
        before, the photo unpicked."""
        name = item.data(QtCore.Qt.UserRole) if item else None
        if not name:
            return
        try:
            viewing = self.ref.current_reference()
        except (RuntimeError, ValueError):
            viewing = None
        if viewing and self.ref._same_node(viewing, name):
            self.look_back()
            self.list.blockSignals(True)
            self.list.clearSelection()
            self.list.setCurrentRow(-1)
            self.list.blockSignals(False)
            self._rows = None
            self.refresh()
            return
        self.select(name)
        self.look_through()
        self._rows = None
        self.refresh()

    def picked(self):
        """Another reference picked: its controls. While the viewport looks through a reference, it
        looks through the picked one instead (Back to Perspective still returns to the camera before)."""
        camera = self.current()
        try:
            viewing = self.ref.current_reference()
        except (RuntimeError, ValueError):
            viewing = None
        if camera and viewing and not self.ref._same_node(viewing, camera):
            self.run(self.ref.look_through, camera)
        self._shown = None
        self.show_controls()

    def show_controls(self):
        camera = self.current()
        for widget in self._controls:
            widget.setEnabled(camera is not None)
        if not camera:
            self.align_about.setText("Import a photo to start.")
            self._shown = None
            return
        info = self.ref.reference_info(camera)
        state = (camera, info["locked"], info["visible"], round(info["opacity"], 4), info["depth"])
        self.focal.setEnabled(not info["locked"])  # (a locked camera keeps its focal length)
        if not self.focal.busy() and abs(self.focal.value() - info["focal"]) > 1e-4:
            self.focal.setValue(info["focal"])
        if state != (self._shown or (None,))[0:5]:
            if not self.opacity.busy():
                self.opacity.setValue(info["opacity"])
        self.show_alignment(info)
        self._shown = state
        self.follow_view(camera)

    def show_alignment(self, info):
        """Where the picked photo's alignment stands (its pairs are edited in the Photos window)."""
        complete = sum(1 for p in info["pairs"] if p.get("image") and p.get("mesh"))
        need = self.ref.MIN_PAIRS_FIXED if info["keepFocal"] else self.ref.MIN_PAIRS
        if info["rms"] >= 0 and complete >= self.ref.MIN_PAIRS_FIXED:
            text = "Lined up by %d pairs: %.2f px off on average, %.1f mm." % (complete, info["rms"], info["focal"])
        elif complete:
            text = "%d of %d pairs%s: Align Photo to add more." % (
                complete, need, " (focal length kept)" if info["keepFocal"] else ", or 4 keeping the focal length")
        else:
            text = "Not lined up yet: Align Photo, then click a feature on the photo and the same one on the mesh."
        self.align_about.setText(text)

    def list_menu(self, global_pos):
        menu_ = QtWidgets.QMenu(self)
        widgets.fill_menu(menu_, definitions.get("lists/photos/context"), definitions.binder(self.ACTIONS, self),
                          {"photo"} if self.current() else ())
        qt.exec_(menu_, global_pos)

    # -- Following the viewport ------------------------------------------------------

    def poll(self, full=False):
        """The palette's tick: the list and the controls follow the scene and the viewport's camera,
        rebuilt only when something changed (the photos, the camera looked through, the tool) or with
        `full` (every few seconds, for edits made elsewhere: a photo's landmarks, its opacity)."""
        from maya import cmds
        try:
            names = tuple(self.ref.list_references())
            viewing = self.ref.current_reference()
        except (RuntimeError, ValueError):
            names, viewing = (), None
        state = (names, viewing, cmds.currentCtx(), self.current())
        old = getattr(self, "_poll_state", None)
        if full or state != old:
            self._poll_state = state
            looked = old is None or old[1] != viewing  # (a camera looked through, or left, elsewhere)
            if looked:
                self._rows = None  # (the rows again: the looked-through mark moves)
            self.refresh()
            if looked and viewing:
                self.follow_view()  # the list picks the photo looked through

    def follow_view(self, camera=None):
        """The viewport looks through a reference: pick it here; Look Through shows whether it is on."""
        try:
            viewing = self.ref.current_reference()
        except (RuntimeError, ValueError):
            viewing = None
        if viewing and viewing != self.current() and self.select(viewing):
            return  # picked(): the controls follow

    # -- Actions ----------------------------------------------------------------------

    def _need(self):
        camera = self.current()
        if not camera:
            self.status("Import a photo first.")
        return camera

    def import_photo(self, path=None):
        """A photo as a reference camera; without `path`, a file dialog asks for one (a click)."""
        if path is None:
            from maya import cmds
            start = cmds.workspace(query=True, rootDirectory=True)
            path, _ = QtWidgets.QFileDialog.getOpenFileName(self, "Import Reference Photo", start, PHOTO_FILTER)
            if not path:
                return None
        if not menu.ensure_scene_saved("reference photos"):
            return None
        camera = self.run(self.ref.import_reference, path, groom=self.groom)
        if camera:
            self.refresh()
            self.select(camera)
            self.status("Imported %s: Align Photo... lines it up with the mesh." % camera.split("|")[-1])
        return camera

    def rename(self):
        camera = self._need()
        if not camera:
            return
        name, ok = QtWidgets.QInputDialog.getText(self, "Rename Reference", "New name:", text=camera.split("|")[-1])
        if ok and name:
            new = self.run(self.ref.rename_reference, camera, name)
            if new:
                self.refresh()
                self.select(new)

    def remove(self):
        """Remove the picked reference (undoable; its photo file stays)."""
        camera = self._need()
        if camera and self.run(self.ref.remove_reference, camera):
            self.status("Removed %s (Undo brings it back; its photo stays on disk)." % camera.split("|")[-1])
            self.refresh()

    def select_camera(self):
        camera = self._need()
        if camera:
            from maya import cmds
            cmds.select(camera)

    def look_through(self):
        camera = self._need()
        if camera and self.run(self.ref.look_through, camera):
            self.status("")
        self.follow_view()

    def look_back(self):
        self.run(self.ref.look_back)
        self.follow_view()

    def set_locked(self, on):
        camera = self._need()
        if camera:
            self.run(self.ref.lock_reference, camera, on)
            self._rows = None
            self.refresh()

    def set_visible(self, on):
        camera = self._need()
        if camera:
            self.run(self.ref.set_reference_visible, camera, on)

    def set_opacity(self, value):
        camera = self._need()
        if camera:
            self.run(self.ref.set_reference_opacity, camera, value)

    def set_focal(self, value):
        """The focal length set by hand (Keep focal length turns on: the alignment keeps it)."""
        camera = self._need()
        if camera:
            self.run(self.ref.set_reference_focal, camera, value)

    def reset_focal(self):
        """The focal length back to the default lens and the slider to its starting range (a solve gone
        wrong); Keep focal length turns on, as with any focal length set by hand."""
        camera = self._need()
        if camera:
            self.focal.setRange(*self.ref.FOCAL_RANGE)
            self.focal.setValue(self.ref.DEFAULT_FOCAL)
            self.set_focal(self.ref.DEFAULT_FOCAL)

    def set_depth(self, where):
        camera = self._need()
        if camera:
            self.run(self.ref.set_reference_depth, camera, where)
