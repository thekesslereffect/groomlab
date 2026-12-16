# SPDX-License-Identifier: Apache-2.0
"""GroomLab > Groom Library...: the saved grooms and scalps as a grid of pictures. Never modal.

  - Find: type in the search (name, tag or groom), All / Grooms / Scalps, the favorites' star, a tag.
  - Add: double-click a picture, or Add to Scene. The line above the buttons says where it will go:
    the selected mesh (or the selected groom's scalp), else the asset's own scalp. A patch (brows,
    a beard) is placed by hand: click it onto the mesh, drag, turn and size it, mirror it, Done. A
    head of hair on a mesh of another shape opens the Transfer Groom window to match points.
  - Save: select the groom (or several to keep together) and Save Groom...; a mesh, Save Scalp...
    The card that opens has the picture taken, the name filled in and the tags to type.
  - Linked, beside Add to Scene: the groom follows the library. A picture saved again since is marked
    Update; the card over the buttons updates the selected groom, opens its original, cuts the link.
  - Right-click a picture for the rest: rename, favorite, save over it, its previous version...

    from groomlab.ui import library_window
    w = library_window.show()
"""

import os
import tempfile

import groomlab_core

from groomlab import library, library_links
from groomlab.ui import definitions, theme, widgets
from groomlab.ui.qt import QtCore, QtGui, QtWidgets, exec_

_window = None
_PATH = QtCore.Qt.UserRole + 1
_TAGS_SHOWN = 10
_SIZE_VAR = "groomLabLibraryPictureSize"


def _backdrop(rect):
    """What a picture lies on (its own background is clear): a soft light behind the hair, so dark
    hair reads on a dark theme."""
    glow = QtGui.QRadialGradient(rect.center(), rect.width() * 0.75)
    glow.setColorAt(0.0, QtGui.QColor("#8A8E96"))
    glow.setColorAt(1.0, QtGui.QColor("#3C3F46"))
    return glow


def _t(text, **values):
    """The window's wording, shared by every host (engine/ui/lists.json's "library"), {names} filled."""
    return definitions.fill(definitions.get("lists/library/" + text), values)


def _leaf(node):
    return node.split("|")[-1]


class _PictureMark(QtWidgets.QWidget):
    """A picture drawn `size` wide: a small and a large one at the ends of the size slider say what
    it sets."""

    def __init__(self, size):
        super(_PictureMark, self).__init__()
        self.setFixedSize(theme.px(size), theme.px(size))

    def paintEvent(self, _event):
        painter = QtGui.QPainter(self)
        painter.setRenderHint(QtGui.QPainter.Antialiasing)
        w, h = float(self.width()), float(self.height())
        painter.setPen(QtGui.QPen(QtGui.QColor(theme.current().token("textDim")), max(1.0, w / 12.0)))
        painter.drawRoundedRect(QtCore.QRectF(1.0, 1.0, w - 2.0, h - 2.0), w * 0.15, w * 0.15)
        points = ((0.15, 0.78), (0.4, 0.45), (0.58, 0.66), (0.7, 0.54), (0.85, 0.78))
        painter.drawPolyline(QtGui.QPolygonF([QtCore.QPointF(x * w, y * h) for x, y in points]))
        painter.end()


class _Delegate(QtWidgets.QStyledItemDelegate):
    """A picture on a card, the name under it, a star on a favorite."""

    def __init__(self, window):
        super(_Delegate, self).__init__(window)
        self.window = window

    def sizeHint(self, option, index):
        side = self.window.picture_side()
        return QtCore.QSize(side + theme.px(8), side + theme.px(30))

    def paint(self, painter, option, index):
        asset = self.window.by_path.get(index.data(_PATH))
        if asset is None:
            return
        t = theme.current()
        painter.save()
        painter.setRenderHint(QtGui.QPainter.Antialiasing)
        painter.setRenderHint(QtGui.QPainter.SmoothPixmapTransform)
        side, pad = self.window.picture_side(), theme.px(4)
        card = QtCore.QRectF(option.rect.x() + pad, option.rect.y() + pad, side, side)
        chosen = bool(option.state & QtWidgets.QStyle.State_Selected)
        hover = bool(option.state & QtWidgets.QStyle.State_MouseOver)
        shape = QtGui.QPainterPath()
        shape.addRoundedRect(card, theme.px(6), theme.px(6))
        picture = self.window.pixmap(asset)
        painter.fillPath(shape, _backdrop(card) if picture is not None else QtGui.QColor(t.token("card")))
        if picture is not None:
            painter.setClipPath(shape)
            painter.drawPixmap(card, picture, QtCore.QRectF(picture.rect()))
            painter.setClipping(False)
        else:
            size = int(side * 0.4)
            blank = widgets.tinted_pixmap("layers" if asset.kind == "scalp" else "logo", t.token("textMuted"), size)
            painter.drawPixmap(QtCore.QRectF(card.center().x() - size / 2, card.center().y() - size / 2, size, size), blank,
                               QtCore.QRectF(blank.rect()))
        if chosen or hover:
            painter.setPen(QtGui.QPen(QtGui.QColor(t.color("ui.accent") if chosen else t.token("textMuted")), theme.px(2 if chosen else 1)))
            painter.drawPath(shape)
        if asset.favorite:
            painter.setPen(QtGui.QColor(t.color("ui.accent")))
            painter.drawText(card.adjusted(0, theme.px(3), -theme.px(6), 0), int(QtCore.Qt.AlignRight | QtCore.Qt.AlignTop), u"★")
        if asset.path in self.window.behind:
            text = _t("badge")
            metrics = option.fontMetrics
            badge = QtCore.QRectF(card.x() + theme.px(5), card.y() + theme.px(5), metrics.boundingRect(text).width() + theme.px(12), metrics.height() + theme.px(4))
            fill = QtGui.QColor(t.color("ui.accent"))
            painter.setPen(QtCore.Qt.NoPen)
            painter.setBrush(fill)
            painter.drawRoundedRect(badge, badge.height() / 2, badge.height() / 2)
            painter.setBrush(QtCore.Qt.NoBrush)
            painter.setPen(QtGui.QColor("#16181C" if fill.lightnessF() > 0.7 else "#FFFFFF"))
            painter.drawText(badge, int(QtCore.Qt.AlignCenter), text)
        painter.setPen(QtGui.QColor(t.token("text" if chosen else "textDim")))
        line = QtCore.QRectF(card.x(), card.bottom() + theme.px(2), side, theme.px(20))
        name = option.fontMetrics.elidedText(asset.name, QtCore.Qt.ElideRight, int(side))
        painter.drawText(line, int(QtCore.Qt.AlignHCenter | QtCore.Qt.AlignVCenter), name)
        painter.restore()


class _SaveCard(QtWidgets.QFrame):
    """The card a save or a rename is made in: the picture, the name, the tags, the folder."""

    def __init__(self, window):
        super(_SaveCard, self).__init__(window)
        self.setObjectName("libraryCard")
        self.setProperty("role", "card")
        self.setAttribute(QtCore.Qt.WA_StyledBackground, True)
        self.accept = None
        outer = QtWidgets.QVBoxLayout(self)
        pad = theme.px(10)
        outer.setContentsMargins(pad, pad, pad, pad)
        outer.setSpacing(theme.px(6))
        self.title = widgets.small_label("", role="subheading")
        outer.addWidget(self.title)
        line = QtWidgets.QHBoxLayout()
        line.setSpacing(theme.px(8))
        self.picture = QtWidgets.QLabel()
        self.picture.setFixedSize(theme.px(88), theme.px(88))
        self.picture.setAlignment(QtCore.Qt.AlignCenter)
        line.addWidget(self.picture, 0, QtCore.Qt.AlignTop)
        fields = QtWidgets.QVBoxLayout()
        fields.setSpacing(theme.px(6))
        self.name = QtWidgets.QLineEdit()
        self.name.setObjectName("libraryName")
        self.name.setPlaceholderText(_t("name"))
        self.tags = QtWidgets.QLineEdit()
        self.tags.setObjectName("libraryTags")
        self.tags.setPlaceholderText(_t("tags"))
        self.folder = QtWidgets.QComboBox()
        self.folder.setObjectName("libraryFolder")
        self.folder.setToolTip(_t("folderTip"))
        fields.addWidget(self.name)
        fields.addWidget(self.tags)
        fields.addWidget(self.folder)
        fields.addStretch(1)
        line.addLayout(fields, 1)
        outer.addLayout(line)
        self.about = widgets.small_label("", wrap=True)
        outer.addWidget(self.about)
        buttons = QtWidgets.QHBoxLayout()
        buttons.addStretch(1)
        self.cancel = QtWidgets.QPushButton(_t("cancel"))
        self.cancel.clicked.connect(lambda _=False: self.close_card())
        self.ok = QtWidgets.QPushButton(_t("save"))
        self.ok.setObjectName("librarySave")
        self.ok.setProperty("role", "primary")
        self.ok.clicked.connect(lambda _=False: self.run())
        self.name.returnPressed.connect(self.run)
        self.tags.returnPressed.connect(self.run)
        self.name.textChanged.connect(lambda text: self.ok.setEnabled(bool(text.strip())))
        buttons.addWidget(self.cancel)
        buttons.addWidget(self.ok)
        outer.addLayout(buttons)
        self.setVisible(False)

    def open_card(self, title, ok, name, tags, picture, folders, about, accept):
        self.accept = accept
        self.title.setText(title)
        self.ok.setText(ok)
        self.name.setText(name)
        self.tags.setText(", ".join(tags))
        shown = QtGui.QPixmap(picture) if picture else QtGui.QPixmap()
        self.picture.setVisible(not shown.isNull())
        if not shown.isNull():
            card = QtGui.QPixmap(self.picture.size())
            card.fill(QtCore.Qt.transparent)
            painter = QtGui.QPainter(card)
            painter.setRenderHint(QtGui.QPainter.Antialiasing)
            painter.setRenderHint(QtGui.QPainter.SmoothPixmapTransform)
            rect = QtCore.QRectF(card.rect())
            shape = QtGui.QPainterPath()
            shape.addRoundedRect(rect, theme.px(6), theme.px(6))
            painter.fillPath(shape, _backdrop(rect))
            painter.setClipPath(shape)
            painter.drawPixmap(rect, shown, QtCore.QRectF(shown.rect()))
            painter.end()
            self.picture.setPixmap(card)
        self.folder.clear()
        for f in folders:
            self.folder.addItem(os.path.basename(f.rstrip("/")) or f, f)
            self.folder.setItemData(self.folder.count() - 1, f, QtCore.Qt.ToolTipRole)
        self.folder.setVisible(len(folders) > 1)
        self.about.setText(about)
        self.about.setVisible(bool(about))
        self.ok.setEnabled(bool(name.strip()))
        self.setVisible(True)
        self.name.setFocus()
        self.name.selectAll()

    def close_card(self):
        self.accept = None
        self.setVisible(False)

    def run(self):
        if self.accept and self.name.text().strip():
            self.accept(self.name.text().strip(), groomlab_core.parse_library_tags(self.tags.text()), self.folder.currentData() or "")

    def keyPressEvent(self, event):
        if event.key() == QtCore.Qt.Key_Escape:
            self.close_card()
            return
        super(_SaveCard, self).keyPressEvent(event)


class _PlaceCard(QtWidgets.QFrame):
    """The card shown while a groom is placed by hand: how to, its turn and size, Mirror, Done."""

    def __init__(self, window):
        super(_PlaceCard, self).__init__(window)
        self.setObjectName("libraryPlaceCard")
        self.setProperty("role", "card")
        self.setAttribute(QtCore.Qt.WA_StyledBackground, True)
        self.placing = None
        outer = QtWidgets.QVBoxLayout(self)
        pad = theme.px(10)
        outer.setContentsMargins(pad, pad, pad, pad)
        outer.setSpacing(theme.px(6))
        self.title = widgets.small_label("", role="subheading")
        outer.addWidget(self.title)
        self.hint = widgets.small_label("", wrap=True)
        outer.addWidget(self.hint)
        self.turn = widgets.SoftSlider(0.0, -180.0, 180.0, minimum=-180.0, maximum=180.0, default=0.0, shown_decimals=0,
                                       label=_t("turn"), suffix=u"°")
        self.turn.setObjectName("libraryPlaceTurn")
        self.turn.setToolTip(_t("turnTip"))
        self.size = widgets.SoftSlider(1.0, 0.1, 3.0, minimum=0.1, maximum=10.0, default=1.0, shown_decimals=2, label=_t("size"), suffix=u"×")
        self.size.setObjectName("libraryPlaceSize")
        self.size.setToolTip(_t("placeSizeTip"))
        for slider, setter in ((self.turn, "set_turn"), (self.size, "set_size")):
            slider.dragged.connect(lambda v, s=setter: self._set(s, v))
            slider.committed.connect(lambda v, s=setter: self._set(s, v))
            outer.addWidget(slider)
        self.mirror = QtWidgets.QCheckBox(_t("mirror"))
        self.mirror.setObjectName("libraryPlaceMirror")
        self.mirror.setToolTip(_t("mirrorTip"))
        self.mirror.toggled.connect(lambda on: self._set("set_mirror", on))
        outer.addWidget(self.mirror)
        buttons = QtWidgets.QHBoxLayout()
        self.again = QtWidgets.QPushButton(_t("again"))
        self.again.setObjectName("libraryPlaceAgain")
        self.again.setToolTip(_t("againTip"))
        self.again.clicked.connect(lambda _=False: self.placing and self.placing.start_tool())
        buttons.addWidget(self.again)
        buttons.addStretch(1)
        self.cancel = QtWidgets.QPushButton(_t("cancel"))
        self.cancel.clicked.connect(lambda _=False: self.placing and self.placing.cancel())
        self.done = QtWidgets.QPushButton(_t("done"))
        self.done.setObjectName("libraryPlaceDone")
        self.done.setProperty("role", "primary")
        self.done.clicked.connect(lambda _=False: self.placing and window._said(self.placing.finish))
        buttons.addWidget(self.cancel)
        buttons.addWidget(self.done)
        outer.addLayout(buttons)
        self.setVisible(False)

    def _set(self, setter, value):
        if self.placing is not None:
            getattr(self.placing, setter)(value)

    def open_card(self, placing):
        self.placing = None
        self.mirror.setChecked(False)
        self.title.setText(_t("placing", name=placing.asset.name, mesh=_leaf(library._transform(placing.target))))
        self.placing = placing
        self.setVisible(True)
        self.refresh()

    def refresh(self):
        p = self.placing
        if p is None:
            return
        self.turn.setValue(p.placer.turn)
        self.size.setValue(p.placer.size)
        self.done.setEnabled(p.placer.on_mesh)
        self.again.setVisible(not p.tool_on)
        self.mirror.setVisible(p.placer.anchor.patch)  # (a whole head of hair has no other side)
        self.hint.setText(_t("placeThere" if p.in_place else "placeDown" if p.placer.down else "placeFirst"))

    def close_card(self):
        self.placing = None
        self.setVisible(False)


class _LinkCard(QtWidgets.QFrame):
    """The scene's links: the originals open to edit, and the selected linked groom, or how many have a
    newer version. Hidden when there is nothing to say."""

    def __init__(self, window):
        super(_LinkCard, self).__init__(window)
        self.setObjectName("libraryLinkCard")
        self.setProperty("role", "card")
        self.setAttribute(QtCore.Qt.WA_StyledBackground, True)
        self.window_ = window
        self.column = QtWidgets.QVBoxLayout(self)
        pad = theme.px(10)
        self.column.setContentsMargins(pad, pad, pad, pad)
        self.column.setSpacing(theme.px(6))
        self.rows, self.buttons = [], {}
        self._shape, self._texts, self._row_buttons, self._actions = [], [], [], {}
        self.setVisible(False)

    def fill(self, rows):
        """`rows`: [(text, bar, state, actions, the main action's id)]. Rows of the same buttons keep
        them: a click on this window from another one fills the card between its press and its release (the
        window is activated), and a button made anew never gets that click."""
        self._actions = dict(((i, name), fn) for i, row in enumerate(rows) for name, fn in row[3].items())
        shape = [(bar, sorted(actions), main) for _, bar, _, actions, main in rows]
        if shape == self._shape:
            for label, buttons, (text, _, state, _, _) in zip(self._texts, self._row_buttons, rows):
                label.setText(text)
                for name, button in buttons.items():
                    button.setEnabled(name in state)
            self.setVisible(bool(rows))
            return
        self._shape, self._texts, self._row_buttons = shape, [], []
        for row in self.rows:
            self.column.removeWidget(row)
            row.hide()
            row.deleteLater()
        self.rows, self.buttons = [], {}
        for i, (text, bar, state, actions, main) in enumerate(rows):
            row = QtWidgets.QWidget()
            lines = QtWidgets.QVBoxLayout(row)
            lines.setContentsMargins(0, 0, 0, 0)
            lines.setSpacing(theme.px(6))
            self._texts.append(widgets.small_label(text, role="subheading", wrap=True))
            self._row_buttons.append({})
            lines.addWidget(self._texts[-1])
            line = QtWidgets.QHBoxLayout()
            line.setSpacing(theme.px(6))
            line.addStretch(1)
            for name in definitions.get("lists/library/" + bar):
                if name not in actions:
                    continue
                button = QtWidgets.QPushButton(definitions.label(name))
                button.setObjectName(name.replace(".", "_"))
                button.setToolTip(definitions.tip(name))
                button.setEnabled(name in state)
                if name == main:
                    button.setProperty("role", "primary")
                button.clicked.connect(lambda _=False, key=(i, name): self._actions[key]())
                line.addWidget(button)
                self.buttons[name] = self._row_buttons[-1][name] = button
            lines.addLayout(line)
            self.column.addWidget(row)
            self.rows.append(row)
        self.setVisible(bool(rows))


class LibraryWindow(QtWidgets.QWidget):
    def __init__(self, parent=None):
        super(LibraryWindow, self).__init__(parent)
        self.setObjectName("groomLabLibrary")
        self.setWindowTitle(_t("title"))
        self.assets, self.by_path, self._pixmaps = [], {}, {}
        self.tag, self.newest = "", False
        self._job = None
        self._scene_jobs = []
        self._pending_picture = ""
        self.behind = {}  # an asset's path -> the scene's grooms linked to an older version of it

        outer = QtWidgets.QVBoxLayout(self)
        pad = theme.px(10)
        outer.setContentsMargins(pad, pad, pad, pad)
        outer.setSpacing(theme.px(8))

        head = QtWidgets.QHBoxLayout()
        head.setSpacing(theme.px(4))
        self.search = QtWidgets.QLineEdit()
        self.search.setObjectName("librarySearch")
        self.search.setPlaceholderText(_t("search"))
        self.search.setClearButtonEnabled(True)
        self.search.textChanged.connect(lambda _: self.fill())
        head.addWidget(self.search, 1)
        self.more = widgets.menu_button(_t("moreTip"), self._fill_more)
        head.addWidget(self.more)
        outer.addLayout(head)

        self.kinds = QtWidgets.QButtonGroup(self)
        chips = []
        for label, value, tip in ((_t(key), kind, _t(key + "Tip")) for key, kind in
                                 (("all", ""), ("grooms", "groom"), ("scalps", "scalp"), ("favorites", "favorites"))):
            chip = widgets.chip(label, tip, checked=not value, name="libraryKind_" + (value or "all"))
            chip.kind = value
            self.kinds.addButton(chip)
            chips.append(chip)
        self.kinds.setExclusive(True)
        self.kinds.buttonClicked.connect(lambda *_: self.fill())
        outer.addWidget(widgets.seg_row(chips))
        self.tag_holder = QtWidgets.QVBoxLayout()
        self.tag_holder.setContentsMargins(0, 0, 0, 0)
        outer.addLayout(self.tag_holder)
        self.tag_row = None

        self.list = QtWidgets.QListWidget()
        self.list.setObjectName("libraryList")
        self.list.setProperty("role", "rows")
        self.list.setViewMode(QtWidgets.QListView.IconMode)
        self.list.setResizeMode(QtWidgets.QListView.Adjust)
        self.list.setMovement(QtWidgets.QListView.Static)
        self.list.setUniformItemSizes(True)
        self.list.setMouseTracking(True)
        self.list.setVerticalScrollMode(QtWidgets.QAbstractItemView.ScrollPerPixel)
        self.list.setItemDelegate(_Delegate(self))
        self.list.setContextMenuPolicy(QtCore.Qt.CustomContextMenu)
        self.list.customContextMenuRequested.connect(self._menu_at)
        self.list.itemDoubleClicked.connect(lambda _: self.add())
        self.list.itemSelectionChanged.connect(self.refresh_target)
        outer.addWidget(self.list, 1)
        self.empty = widgets.EmptyState("layers", _t("empty"), "")
        self.empty_holder = QtWidgets.QWidget()
        column = QtWidgets.QVBoxLayout(self.empty_holder)
        column.addStretch(1)
        column.addWidget(self.empty)
        column.addStretch(2)
        outer.addWidget(self.empty_holder, 1)

        self.card = _SaveCard(self)
        outer.addWidget(self.card)
        self.place_card = _PlaceCard(self)
        outer.addWidget(self.place_card)

        self.link_card = _LinkCard(self)
        outer.addWidget(self.link_card)

        size_line = QtWidgets.QHBoxLayout()
        self.where = widgets.small_label("")
        self.where.setObjectName("libraryWhere")
        self.where.setSizePolicy(QtWidgets.QSizePolicy.Ignored, QtWidgets.QSizePolicy.Preferred)
        size_line.addWidget(self.where, 1)
        self.size = QtWidgets.QSlider(QtCore.Qt.Horizontal)
        self.size.setObjectName("librarySize")
        self.size.setRange(72, 256)
        self.size.setFixedWidth(theme.px(90))
        self.size.setToolTip(_t("sizeTip"))
        self.size.setValue(self._stored_size())
        self.size.valueChanged.connect(self._resized)
        size_line.addWidget(_PictureMark(12))
        size_line.addWidget(self.size)
        size_line.addWidget(_PictureMark(18))
        outer.addLayout(size_line)

        buttons = QtWidgets.QHBoxLayout()
        buttons.setSpacing(theme.px(6))
        self.save_groom = QtWidgets.QPushButton(definitions.label("library.saveGroom"))
        self.save_groom.setObjectName("librarySaveGroom")
        self.save_groom.clicked.connect(lambda _=False: self._said(self.begin_save))
        self.save_scalp = QtWidgets.QPushButton(definitions.label("library.saveScalp"))
        self.save_scalp.setObjectName("librarySaveScalp")
        self.save_scalp.clicked.connect(lambda _=False: self._said(self.begin_save_scalp))
        self.add_button = QtWidgets.QPushButton(definitions.label("library.add"))
        self.add_button.setObjectName("libraryAdd")
        self.add_button.setProperty("role", "primary")
        self.add_button.clicked.connect(lambda _=False: self.add())
        for b in (self.save_groom, self.save_scalp):
            buttons.addWidget(b)
        buttons.addStretch(1)
        self.linked = QtWidgets.QCheckBox(definitions.label("library.linked"))
        self.linked.setObjectName("libraryLinked")
        self.linked.setToolTip(definitions.tip("library.linked"))
        buttons.addWidget(self.linked)
        buttons.addWidget(self.add_button)
        outer.addLayout(buttons)
        self.status = widgets.StatusLabel()
        self.status.setProperty("role", "about")
        outer.addWidget(self.status)

        theme.style(self, surface="panel")
        self.reload()

    # ---- The assets

    def reload(self, select=None):
        """The library read again (a save, another host's), `select` (a path) picked."""
        self.assets = groomlab_core.library_assets()
        self.by_path = dict((a.path, a) for a in self.assets)
        tags = groomlab_core.library_tags(self.assets)
        if self.tag not in tags:
            self.tag = ""
        self._fill_tags(tags[:_TAGS_SHOWN] + ([self.tag] if self.tag and self.tag not in tags[:_TAGS_SHOWN] else []))
        self._read_links()
        self.fill(select)

    def _fill_tags(self, tags):
        if self.tag_row is not None:
            self.tag_holder.removeWidget(self.tag_row)
            self.tag_row.hide()
            self.tag_row.deleteLater()
            self.tag_row = None
        if not tags:
            return
        pills = []
        for tag in tags:
            pill = widgets.chip(tag, _t("tagTip", tag=tag), checked=tag == self.tag, name="libraryTag_" + tag)
            # (Read off the pill: PySide2 leaves `clicked`'s value out for a callable of defaults alone.)
            pill.clicked.connect(lambda _=False, p=pill, t=tag: self.set_tag(t if p.isChecked() else ""))
            pills.append(pill)
        self.tag_row = widgets.pill_row(pills)
        self.tag_row.pills = pills
        self.tag_holder.addWidget(self.tag_row)

    def set_tag(self, tag):
        self.tag = tag
        for pill in self.tag_row.pills if self.tag_row is not None else []:
            pill.setChecked(pill.text() == tag)
        self.fill()

    def kind(self):
        return self.kinds.checkedButton().kind

    def set_kind(self, kind):
        for chip in self.kinds.buttons():
            if chip.kind == kind:
                chip.setChecked(True)
        self.fill()

    def fill(self, select=None):
        select = select or self.current_path()
        kind = self.kind()
        shown = groomlab_core.filter_library_assets(self.assets, text=self.search.text(), kind="" if kind == "favorites" else kind,
                                                    tag=self.tag, favorites=kind == "favorites", newest=self.newest)
        self.list.blockSignals(True)
        self.list.clear()
        for asset in shown:
            item = QtWidgets.QListWidgetItem(asset.name)
            item.setData(_PATH, asset.path)
            item.setToolTip(self._tip(asset))
            self.list.addItem(item)
            if asset.path == select:
                self.list.setCurrentItem(item)
        self.list.blockSignals(False)
        self.list.setVisible(bool(shown))
        self.empty_holder.setVisible(not shown)
        if not self.assets:
            self.empty.title.setText(_t("empty"))
            self.empty.set_text(_t("emptyAbout"))
        elif not shown:
            self.empty.title.setText(_t("nothing"))
            self.empty.set_text(_t("nothingAbout"))
        self.refresh_target()

    def _tip(self, asset):
        lines = [asset.name]
        if asset.path in self.behind:
            lines.append(_t("badgeTip", grooms=", ".join(_leaf(library._transform(g)) for g in self.behind[asset.path])))
        if len(asset.grooms) > 1:
            lines.append("Grooms: " + ", ".join(asset.grooms))
        elif asset.kind == "scalp":
            lines.append("A scalp to start a groom on")
        if asset.tags:
            lines.append("Tags: " + ", ".join(asset.tags))
        return "\n".join(lines)

    def shown_paths(self):
        return [self.list.item(i).data(_PATH) for i in range(self.list.count())]

    def current_path(self):
        items = self.list.selectedItems()
        return items[0].data(_PATH) if items else None

    def current(self):
        return self.by_path.get(self.current_path())

    def pick(self, path):
        for i in range(self.list.count()):
            if self.list.item(i).data(_PATH) == path:
                self.list.setCurrentRow(i)

    def pixmap(self, asset):
        if not asset.picture:
            return None
        try:
            stamp = os.stat(asset.picture).st_mtime
        except OSError:
            return None
        kept = self._pixmaps.get(asset.picture)
        if kept is None or kept[0] != stamp:
            kept = self._pixmaps[asset.picture] = (stamp, QtGui.QPixmap(asset.picture))
        return None if kept[1].isNull() else kept[1]

    # ---- The pictures' size

    def picture_side(self):
        return theme.px(self.size.value())

    @staticmethod
    def _stored_size():
        from maya import cmds
        return cmds.optionVar(query=_SIZE_VAR) if cmds.optionVar(exists=_SIZE_VAR) else 120

    def _resized(self, value):
        from maya import cmds
        cmds.optionVar(intValue=(_SIZE_VAR, int(value)))
        self.list.scheduleDelayedItemsLayout()
        self.list.viewport().update()

    # ---- The scene's selection

    def refresh_target(self, *_):
        """The line saying where Add to Scene puts the asset, and the buttons the selection enables."""
        from groomlab.base import selected_meshes
        asset = self.current()
        grooms, meshes = self.scene_grooms(), selected_meshes()
        placing = self.place_card.placing is not None
        self.save_groom.setEnabled(bool(grooms) and not placing)
        self.save_groom.setToolTip(definitions.fill(definitions.tip("library.saveGroom"), {"groom": ", ".join(
            _leaf(library._transform(g)) for g in grooms)}) if grooms else _t("noGroom"))
        self.save_scalp.setEnabled(bool(meshes) and not placing)
        self.save_scalp.setToolTip(definitions.fill(definitions.tip("library.saveScalp"), {"mesh": _leaf(
            library._transform(meshes[0]))}) if meshes else _t("noMesh"))
        self.add_button.setEnabled(asset is not None and not placing)
        self.linked.setEnabled(asset is not None and asset.kind == "groom" and not placing)
        self.refresh_links()
        target = library.target_mesh()
        if placing:
            text = ""  # (its card says it)
        elif asset is None:
            text = ""
        elif asset.kind == "scalp":
            text = _t("whereScalp")
        elif target:
            text = _t("whereTarget", mesh=_leaf(library._transform(target)))
        else:
            text = _t("whereOwn")
        self.where.setText(text)
        self.where.setToolTip(text)

    def _read_links(self):
        """What the scene's linked grooms are behind on, for the pictures' badges. Returns every link's info."""
        links = library_links.linked_grooms()
        self.behind = {}
        for groom, info in links:
            if info["state"] == "update":
                self.behind.setdefault(info["asset"], []).append(groom)
        return links

    def refresh_links(self):
        """The link card for the scene and its selection now, and the badges."""
        from groomlab.groom import selected_grooms
        before = self.behind
        links = self._read_links()
        if before != self.behind:
            for i in range(self.list.count()):
                item = self.list.item(i)
                if item.data(_PATH) in self.by_path:
                    item.setToolTip(self._tip(self.by_path[item.data(_PATH)]))
            self.list.viewport().update()
        if self.place_card.placing is not None:
            self.link_card.fill([])
            return
        rows = []
        originals = dict((info["asset"], info["name"]) for _, info in links if info["state"] == "editing" and info["asset"])
        for path, name in sorted(originals.items()):
            both = {"library.saveOriginal": lambda p=path: self.save_original(p), "library.closeOriginal": lambda p=path: self.close_original(p)}
            rows.append((_t("editing", name=name), "editBar", set(both), both, "library.saveOriginal"))
        from maya import cmds
        picked = cmds.ls(selected_grooms(), long=True)
        groom, info = next(((g, i) for g, i in links if g in picked and i["state"] != "editing"), (None, None))
        behind = sum(len(grooms) for grooms in self.behind.values())
        if groom:
            state = set(["library.makeLocal"])
            if info["state"] != "missing":
                state.add("library.editOriginal")
            if info["state"] == "update":
                state.add("library.update")
            rows.append((_t({"update": "linkUpdate", "missing": "linkMissing"}.get(info["state"], "linkCurrent"), groom=_leaf(library._transform(groom)),
                            name=info["name"]), "linkBar", state,
                         {"library.update": lambda: self.update_links([groom]), "library.editOriginal": lambda: self.edit_original(info["asset"]),
                          "library.makeLocal": lambda: self.make_local(groom)}, "library.update"))
        if behind > (1 if groom and info["state"] == "update" else 0):
            rows.append((_t("linksBehind", count=behind), "linksBar", {"library.updateAll"}, {"library.updateAll": self.update_links}, "library.updateAll"))
        self.link_card.fill(rows)

    @staticmethod
    def scene_grooms():
        """The grooms a save takes: the selected ones (several are kept together), else the one the
        tools work on."""
        from groomlab.groom import active_groom, selected_grooms
        return selected_grooms() or [g for g in [active_groom()] if g]

    def _watch(self, on):
        from maya import cmds
        if on and self._job is None:
            self._job = cmds.scriptJob(event=["SelectionChanged", self._selection_changed])
            self._scene_jobs = [cmds.scriptJob(event=[event, self._selection_changed])
                                for event in ("Undo", "Redo", "SceneOpened", "NewSceneOpened", "SceneImported")]
        elif not on and self._job is not None:
            jobs, self._job, self._scene_jobs = [self._job] + self._scene_jobs, None, []
            for job in jobs:
                if cmds.scriptJob(exists=job):
                    cmds.scriptJob(kill=job, force=True)

    def _selection_changed(self):
        if widgets.alive(self):
            self.refresh_target()

    def showEvent(self, event):
        super(LibraryWindow, self).showEvent(event)
        self._watch(True)
        self.refresh_target()

    def closeEvent(self, event):
        self._watch(False)
        if self.place_card.placing is not None:
            self.place_card.placing.cancel()
        self.card.close_card()
        self._drop_picture()
        super(LibraryWindow, self).closeEvent(event)

    def changeEvent(self, event):
        super(LibraryWindow, self).changeEvent(event)
        # Back from another program or host: what it saved shows.
        if event.type() == QtCore.QEvent.ActivationChange and hasattr(self, "status") and self.isActiveWindow() \
                and not self.card.isVisible():
            found = groomlab_core.library_assets()
            self.refresh_links()
            if [(a.path, a.modified, a.name, a.tags) for a in found] != [(a.path, a.modified, a.name, a.tags) for a in self.assets]:
                self.reload()

    # ---- Doing

    def say(self, text, warning=False):
        """A line under the buttons; `warning`: in the theme's warning color."""
        role = "status" if warning else "about"
        if self.status.property("role") != role:
            self.status.setProperty("role", role)
            widgets.repolish(self.status)
        self.status.setText(text)

    def _said(self, fn, *args, **kwargs):
        """fn(...), what went wrong said in the window. Returns what it returns (None: it failed)."""
        from groomlab.ui import messages
        self.say("")
        try:
            return fn(*args, **kwargs)
        except (RuntimeError, ValueError, OSError) as e:
            self.say(messages.plain(e), warning=True)
            return None

    def add(self, own_scalp=False):
        """Add to Scene: the picked asset, on the selected mesh or its own scalp."""
        return self._said(self._add, own_scalp)

    def _add(self, own_scalp):
        asset = self.current()
        if asset is None:
            return None
        target = None if own_scalp or asset.kind == "scalp" else library.target_mesh()
        if target:
            if library.plan(asset.path, target).way == "hand":
                return self._place(asset, target)
        with widgets.busy([self.add_button], self.status, _t("adding", name=asset.name)):
            made = library.add(asset.path, target, linked=self.linked.isChecked())
        if not made["grooms"]:
            self.say(_t("addedScalp", name=asset.name))
            return made
        return self._added(asset, made, target, self.linked.isChecked())

    def _added(self, asset, made, target, linked, both=False):
        """Says what was added, and opens what is left to do for it."""
        import groomlab
        from groomlab.ui import transfer_window
        groomlab.pin_new_groom(made["grooms"][0])
        on = _leaf(library._transform(target)) if target else ""
        if made["placement"] == "markers":
            self.say(_t("otherShape", mesh=on, name=asset.name), warning=True)
            transfer_window.show(made["grooms"][0], scalp=target)
        elif made["placement"] == "bounds":
            self.say(_t("addedFitted", name=asset.name, mesh=on, again=definitions.label("library.matchPoints")))
        else:
            self.say(_t("addedBoth" if both else "addedOn" if on else "added", name=asset.name, mesh=on) + (_t("addedLinked") if linked else ""))
        self.refresh_links()
        return made

    def _place(self, asset, target):
        from groomlab import library_placing
        self.card.close_card()
        with widgets.busy([self.add_button], self.status, _t("adding", name=asset.name)):
            placing = library_placing.start(asset.path, target, changed=lambda _: self._placing_moved(), ended=self._placed,
                                            linked=self.linked.isChecked())
        self.say("")
        self.place_card.open_card(placing)
        self.refresh_target()
        return placing

    def _placing_moved(self):
        if widgets.alive(self):
            self.place_card.refresh()

    def _placed(self, made):
        """The placing ended: `made`, or None when it was canceled."""
        if not widgets.alive(self):
            return
        placing = self.place_card.placing
        self.place_card.close_card()
        self.refresh_target()
        if made and placing is not None:
            self._added(placing.asset, made, made["target"], placing.linked, placing.mirror)

    def match_points(self):
        """The asset on its own scalp with the Transfer Groom window open onto the selected mesh."""
        return self._said(self._match_points)

    def _match_points(self):
        import groomlab
        from groomlab.ui import transfer_window
        asset, target = self.current(), library.target_mesh()
        if asset is None or not target:
            raise ValueError(_t("noTarget"))
        made = library.add(asset.path, linked=self.linked.isChecked())
        groomlab.pin_new_groom(made["grooms"][0])
        self.say(_t("matchPoints"))
        return transfer_window.show(made["grooms"][0], scalp=target)

    # ---- Linked grooms

    def update_links(self, grooms=None):
        """Update: `grooms` (None: every one that is behind) as their assets are in the library now."""
        def run():
            report = []
            with widgets.busy([self.add_button], self.status, definitions.label("library.update")):
                done = library_links.update(grooms, report)
            self.refresh_links()
            self.say((_t("updated", names=", ".join(_leaf(library._transform(g)) for g in done)) if done else _t("upToDate"))
                     + (". " + "; ".join(report) if report else ""), warning=bool(report))
            return done
        return self._said(run)

    def make_local(self, groom):
        def run():
            library_links.make_local(groom)
            self.refresh_links()
            self.say(_t("madeLocal", groom=_leaf(library._transform(groom))))
        return self._said(run)

    def edit_original(self, path=None):
        """Edit Original: the asset's own grooms beside the scene's, to change and save back."""
        def run():
            import groomlab
            grooms = library_links.edit_original(path or self.current_path())
            groomlab.pin_new_groom(grooms[0])
            self.refresh_links()
            self.say(_t("editOriginal"))
            return grooms
        return self._said(run)

    def save_original(self, path):
        def run():
            report = []
            with widgets.busy([self.add_button], self.status, _t("saving", name=self.by_path[path].name if path in self.by_path else "")):
                done = library_links.save_original(path, report)
            self.reload(done.path)
            self.say(_t("savedOriginal", name=done.name) + (_t("leftOut", what="; ".join(report)) if report else ""), warning=bool(report))
            return done
        return self._said(run)

    def close_original(self, path):
        def run():
            library_links.close_original(path)
            self.refresh_links()
        return self._said(run)

    def _take(self, grooms, mesh=None):
        """The picture for the save card, taken as it opens ("" without a viewport)."""
        self._drop_picture()
        handle, path = tempfile.mkstemp(prefix="groomlab_library_", suffix=".png")
        os.close(handle)
        os.remove(path)
        try:
            self._pending_picture = library.take_picture(path, grooms, mesh) or ""
        except RuntimeError:
            self._pending_picture = ""
        return self._pending_picture

    def _drop_picture(self):
        path, self._pending_picture = self._pending_picture, ""
        if path and os.path.isfile(path):
            os.remove(path)

    def begin_save(self):
        """Save Groom...: the card for the selected grooms, or the one the tools work on."""
        grooms = self.scene_grooms()
        if not grooms:
            raise ValueError(_t("noGroom"))
        names = [_leaf(library._transform(g)).split(":")[-1] for g in grooms]
        about = _t("together", names=", ".join(names)) if len(names) > 1 else ""
        self.card.open_card(_t("saveGroomTitle"), _t("save"), names[0].replace("_", " "), [], self._take(grooms), groomlab_core.library_dirs(),
                            about + _t("sharesMesh"),
                            lambda name, tags, folder: self._save(library.save, grooms, name, tags, folder))

    def begin_save_scalp(self):
        """Save Scalp...: the card for the selected mesh."""
        from groomlab.base import selected_meshes
        meshes = selected_meshes()
        if not meshes:
            raise ValueError(_t("noMesh"))
        mesh = meshes[0]
        name = _leaf(library._transform(mesh)).split(":")[-1].replace("_", " ")
        self.card.open_card(_t("saveScalpTitle"), _t("save"), name, [], self._take([], mesh), groomlab_core.library_dirs(), "",
                            lambda name, tags, folder: self._save(library.save_scalp, mesh, name, tags, folder))

    def _save(self, fn, what, name, tags, folder):
        def run():
            report = []
            with widgets.busy([self.card.ok], self.status, _t("saving", name=name)):
                asset = fn(what, name, tags=tags, folder=folder, picture=self._pending_picture or None, report=report)
            self._drop_picture()
            self.card.close_card()
            self._show(asset)
            self.say(_t("saved", name=asset.name) + (_t("leftOut", what="; ".join(report)) if report else ""), warning=bool(report))
            return asset
        return self._said(run)

    def _show(self, asset):
        """The library with `asset` in sight, whatever was searched for."""
        self.reload(asset.path)
        if asset.path not in self.shown_paths():
            self.search.blockSignals(True)
            self.search.clear()
            self.search.blockSignals(False)
            self.tag = ""
            self.kinds.buttons()[0].setChecked(True)
            self.reload(asset.path)
        if self.list.currentItem() is not None:
            self.list.scrollToItem(self.list.currentItem())

    def rename(self):
        """Rename and Tags...: the card for the picked asset."""
        asset = self.current()
        if asset is None:
            return
        self._drop_picture()

        def accept(name, tags, _folder):
            def run():
                changed = groomlab_core.edit_library_asset(asset.path, name, tags)
                self.card.close_card()
                self._show(changed)
                return changed
            return self._said(run)
        self.card.open_card(_t("renameTitle"), _t("done"), asset.name, asset.tags, asset.picture, [], "", accept)

    def favorite(self, on=None):
        asset = self.current()
        if asset is not None:
            groomlab_core.set_library_favorite(asset.path, (not asset.favorite) if on is None else on)
            self.reload(asset.path)

    def save_over(self):
        """The selected groom (a scalp asset: the selected mesh) in place of the picked asset."""
        return self._said(self._save_over)

    def _save_over(self):
        from groomlab.base import selected_meshes
        from groomlab.groom import selected_grooms
        asset = self.current()
        what = selected_meshes()[:1] if asset.kind == "scalp" else selected_grooms()
        if not what:
            raise ValueError(_t("noMeshPicked" if asset.kind == "scalp" else "noGroomPicked"))
        report = []
        with widgets.busy([self.add_button], self.status, _t("saving", name=asset.name)):
            if asset.kind == "scalp":
                done = library.save_scalp(what[0], over=asset.path, report=report)
            else:
                done = library.save(what, over=asset.path, report=report)
        self.reload(done.path)
        self.say(_t("savedOver", name=done.name) + (_t("leftOut", what="; ".join(report)) if report else ""))
        return done

    def previous_version(self):
        def run():
            asset = groomlab_core.restore_previous_library_asset(self.current_path())
            self.reload(asset.path)
            self.say(_t("previous", name=asset.name))
            return asset
        return self._said(run)

    def picture_from_view(self):
        """New Picture from View: the viewport as it is now, the selected grooms alone in it (else all it shows)."""
        from groomlab.groom import selected_grooms

        def run():
            grooms = selected_grooms()
            if not grooms:
                raise ValueError(_t("noPictured"))
            asset = library.new_picture(self.current_path(), grooms)
            self.reload(asset.path)
            return asset
        return self._said(run)

    def remove(self):
        """Out of the library, its files kept in the folder's .removed."""
        asset = self.current()

        def run():
            where = groomlab_core.remove_library_asset(asset.path)
            self.reload()
            self.say(_t("removed", name=asset.name, folder=where))
            return where
        return self._said(run)

    @staticmethod
    def open_folder(path):
        QtGui.QDesktopServices.openUrl(QtCore.QUrl.fromLocalFile(path))

    # ---- The menus

    def _menu_at(self, point):
        item = self.list.itemAt(point)
        if item is None:
            return
        self.list.setCurrentItem(item)
        menu = QtWidgets.QMenu(self)
        self.fill_asset_menu(menu)
        exec_(menu, self.list.viewport().mapToGlobal(point))

    ACTIONS = {
        "library.saveGroom": lambda self: self._said(self.begin_save),
        "library.saveScalp": lambda self: self._said(self.begin_save_scalp),
        "library.add": lambda self: self.add(),
        "library.addOwnScalp": lambda self: self.add(own_scalp=True),
        "library.matchPoints": "match_points",
        "library.linked": lambda self, on=True: self.linked.setChecked(bool(on)),
        "library.update": lambda self: self.update_links(self.behind.get(self.current_path(), [])),
        "library.editOriginal": lambda self: self.edit_original(),
        "library.favorite": lambda self: self.favorite(True),
        "library.unfavorite": lambda self: self.favorite(False),
        "library.rename": "rename",
        "library.newPicture": "picture_from_view",
        "library.saveOver": "save_over",
        "library.previous": "previous_version",
        "library.showFolder": lambda self: self.open_folder(os.path.dirname(self.current_path())),
        "library.remove": "remove",
        "library.newest": "set_newest",
        "library.refresh": lambda self: self.reload(),
        "library.addFolder": lambda self: self.add_folder(),
    }

    def fill_asset_menu(self, menu):
        asset = self.current()
        state = set(name for name, on in (("asset.groom", asset.kind == "groom"), ("asset.favorite", asset.favorite),
                                          ("asset.ownFolder", asset.own_folder), ("asset.previous", asset.previous),
                                          ("asset.update", asset.path in self.behind)) if on)
        menu.setToolTipsVisible(True)
        widgets.fill_menu(menu, definitions.get("lists/library/context"), definitions.binder(self.ACTIONS, self), state)

    def _fill_more(self, menu):
        widgets.fill_menu(menu, definitions.get("lists/library/more"), definitions.binder(self.ACTIONS, self),
                          checked=lambda _: self.newest)
        added = groomlab_core.library_folders()
        for folder in groomlab_core.library_dirs():
            sub = menu.addMenu(os.path.basename(folder.rstrip("/")) or folder)
            sub.setToolTip(folder)
            actions = {"library.openFolder": lambda f=folder: self._open_library_folder(f),
                       "library.dropFolder": lambda f=folder: self.drop_folder(f)}
            widgets.fill_menu(sub, definitions.get("lists/library/folder"), definitions.binder(actions),
                              {"folder.added"} if folder in added else set())
            menu.submenus.append(sub)

    def set_newest(self, on):
        self.newest = bool(on)
        self.fill()

    def _open_library_folder(self, folder):
        if not os.path.isdir(folder):
            os.makedirs(folder)
        self.open_folder(folder)

    def add_folder(self, folder=None):
        if not folder:
            from maya import cmds
            picked = cmds.fileDialog2(fileMode=3, dialogStyle=2, caption="Add a Library Folder")
            if not picked:
                return
            folder = picked[0]
        self._said(groomlab_core.set_library_folders, groomlab_core.library_folders() + [folder])
        self.reload()

    def drop_folder(self, folder):
        self._said(groomlab_core.set_library_folders, [f for f in groomlab_core.library_folders() if f != folder])
        self.reload()


def show():
    """Open (or raise) the Groom Library."""
    global _window
    from maya.app.general.mayaMixin import MayaQWidgetBaseMixin

    class MayaLibraryWindow(MayaQWidgetBaseMixin, LibraryWindow):
        pass

    if _window is not None and not widgets.alive(_window):
        _window = None
    if _window is None:
        _window = MayaLibraryWindow()
        _window.setWindowIcon(widgets.icon("logo"))
        _window.setWindowFlags(_window.windowFlags() | QtCore.Qt.Window)
        _window.resize(theme.px(460), theme.px(640))
        widgets.remember_geometry(_window, "library")
        widgets.at_exit(_close_at_exit)
    else:
        _window.reload()
    _window.show()
    _window.raise_()
    return _window


def window():
    """The open Groom Library, or None."""
    return _window if _window is not None and widgets.alive(_window) and _window.isVisible() else None


def _close_at_exit():
    global _window
    w, _window = _window, None
    if w is not None and widgets.alive(w):
        w._watch(False)
        widgets.dispose(w)
