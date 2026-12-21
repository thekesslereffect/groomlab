# SPDX-License-Identifier: GPL-3.0-or-later
"""GroomLab > Groom Library...: the saved grooms and scalps as a grid of pictures over the 3D view,
in the app's look (uikit.py), as Maya's (groomlab/ui/library_window.py).

  - Find: type in the search (name, tag or groom), All / Grooms / Scalps / Favorites, a tag.
  - Add: double-click a picture, or Add to Scene. The line over the buttons says where it will go:
    the selected mesh (or the selected groom's), else the asset's own scalp. A patch (brows, a
    beard) is placed by hand: click it onto the mesh, drag, turn and size it, mirror it, Done
    (Enter; Esc cancels). A head of hair on a mesh of another shape opens Transfer Groom.
  - Save: select the groom (or several to keep together) and Save Groom...; a mesh, Save Scalp...
    The card that opens has the picture taken, the name filled in and the tags to type.
  - Linked, over Add to Scene: the groom follows the library. A picture saved again since is marked
    Update; the card over the buttons updates the selected groom, opens its original, cuts the link.
  - Right-click a picture for the rest.

Its words are the shared ones (engine/ui/lists.json's "library"), its work library.py's. Input as
the GroomLab window's: a gizmo over the window (hover, the press), operators that run only for a
press, its drag or typing, a right-click and the wheel; groomlab.library_place takes the viewport's
mouse while a groom is placed."""

import json
import math
import os
import tempfile
import textwrap
import time

import bpy
import gpu
import numpy as np
from bpy_extras import view3d_utils
from gpu_extras.batch import batch_for_shader
from mathutils import Vector

from . import definitions, groom, library, library_links, uikit
from .helper_client import HelperError, sentence

CACHE_SECONDS = 0.1
LINKS_SECONDS = 2.0
TILE = (72, 256)     # a picture's side, unscaled pixels: the size slider's range
TAGS_SHOWN = 10
GRID_MIN, GRID_MAX = 200, 460  # the grid's height, unscaled pixels
KINDS = (("all", ""), ("grooms", "groom"), ("scalps", "scalp"), ("favorites", "favorites"))
GLOW = ((0x8A, 0x8E, 0x96), (0x3C, 0x3F, 0x46))  # what a picture lies on, middle to edge (Maya's _backdrop)

state = uikit.WindowState()
_cache = {}          # a region -> (when, its window last laid out)
_draw_handles = []
_keymaps = []


def _t(text, **values):
    """The window's wording, shared by every host, {names} filled."""
    return definitions.fill(definitions.get("lists/library/" + text), values)


class Model(object):
    def __init__(self):
        self.assets, self.count, self.tags, self.dirs, self.folders = [], 0, [], [], []
        self.text, self.kind, self.tag, self.newest = "", "", "", False
        self.tile = 110.0
        self.path = ""       # the picked asset's
        self.scroll = 0.0    # the grid's, unscaled pixels
        self.reveal = False  # the picked one is scrolled into sight at the next draw
        self.under = -1      # the picture the pointer is over
        self.status, self.warning = "", False
        self.card = None     # a save or a rename: {title, ok, name, tags, folder, folders, picture, about, accept}
        self.clicked = ("", 0.0)  # the picture pressed last, and when (a double-click)
        self.linked = False  # Linked: what is added follows the library
        self._links = (None, 0.0, [])  # the grooms' link texts, when they were asked about, what they say

    def links(self, fresh=False):
        """The scene's linked grooms, each with what its link says: [(scalp, info)]. Asked again when a
        link changed, and now and then (another host saves into the library too)."""
        texts = tuple((s.name, library_links.link_text(s)) for s in groom.scalps() if library_links.link_text(s))
        if fresh or texts != self._links[0] or time.time() - self._links[1] > LINKS_SECONDS:
            try:
                found = [(s.name, i) for s, i in library_links.linked_grooms()] if texts else []
            except HelperError:
                found = []
            self._links = (texts, time.time(), found)
        here = ((bpy.data.objects.get(name), i) for name, i in self._links[2])
        return [(s, i) for s, i in here if s is not None]

    def behind(self):
        """An asset's path -> the grooms linked to an older version of it."""
        out = {}
        for scalp, found in self.links():
            if found["state"] == "update":
                out.setdefault(found["asset"], []).append(scalp)
        return out

    def asset(self):
        return next((a for a in self.assets if a["path"] == self.path), None)


model = Model()


# ---- Kept between sessions -----------------------------------------------------------------------

def _settings_path():
    try:
        folder = bpy.utils.extension_path_user(__package__, path="", create=True)
    except (ValueError, RuntimeError, AttributeError):
        return ""
    return os.path.join(folder, "library.json")


def save_settings():
    path = _settings_path()
    if path:
        try:
            with open(path, "w", encoding="utf-8") as f:
                json.dump({"right": state.right, "top": state.top, "tile": model.tile, "newest": model.newest}, f)
        except OSError:
            pass


def load_settings():
    try:
        with open(_settings_path(), encoding="utf-8") as f:
            data = json.load(f)
        state.right, state.top = max(0.0, float(data["right"])), max(0.0, float(data["top"]))
        model.tile = min(max(float(data["tile"]), TILE[0]), TILE[1])
        model.newest = bool(data["newest"])
    except (OSError, ValueError, KeyError, TypeError):
        pass


# ---- The pictures --------------------------------------------------------------------------------

class _Pictures(object):
    """The assets' pictures as textures, each on its glow, at full, half and quarter size (drawn small
    from the nearest larger one: smooth). Read between draws, a picture at a time."""

    def __init__(self):
        self.sizes, self.wanted = {}, []

    def texture(self, path, side):
        """The texture to draw `side` pixels wide, None while it is read (or there is none)."""
        try:
            key = (path, os.stat(path).st_mtime_ns) if path else None
        except OSError:
            key = None
        if key is None:
            return None
        if key not in self.sizes:
            if key not in self.wanted:
                self.wanted.append(key)
                if not bpy.app.timers.is_registered(_read_next_picture):
                    bpy.app.timers.register(_read_next_picture, first_interval=0.0)
            return None
        found = [t for t in self.sizes[key] if t.width >= side] or self.sizes[key][:1]
        return found[-1] if found else None

    def read_next(self):
        if not self.wanted:
            return None
        key = self.wanted.pop(0)
        for old in [k for k in self.sizes if k[0] == key[0]]:
            del self.sizes[old]
        try:
            self.sizes[key] = [uikit.texture(a) for a in _picture_sizes(key[0])]
        except (RuntimeError, ValueError, OSError) as e:
            print("GroomLab: library: %s: %s" % (key[0], e))
            self.sizes[key] = []
        _redraw()
        return 0.001 if self.wanted else None

    def clear(self):
        self.sizes, self.wanted = {}, []


def _read_next_picture():
    return pictures.read_next()


def _picture_sizes(path):
    """A picture on its glow, linear RGBA rows bottom up: full, half and quarter size."""
    image = bpy.data.images.load(path, check_existing=False)
    try:
        image.colorspace_settings.name = "Non-Color"  # (its own values: laid on the glow as they are)
        w, h = image.size
        if not w or not h:
            raise ValueError("it can not be read")
        a = np.empty(w * h * 4, np.float32)
        image.pixels.foreach_get(a)
    finally:
        bpy.data.images.remove(image)
    a = a.reshape(h, w, 4)
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    away = np.clip(np.hypot((x + 0.5) / w - 0.5, (y + 0.5) / h - 0.5) / 0.75, 0.0, 1.0)[..., None]
    glow = (np.array(GLOW[0], np.float32) * (1.0 - away) + np.array(GLOW[1], np.float32) * away) / 255.0
    rgb = a[..., :3] * a[..., 3:] + glow * (1.0 - a[..., 3:])
    rgb = np.where(rgb <= 0.04045, rgb / 12.92, ((rgb + 0.055) / 1.055) ** 2.4)
    out = [np.dstack([rgb, np.ones((h, w), np.float32)]).astype(np.float32)]
    while len(out) < 3 and min(out[-1].shape[:2]) >= 2:
        b = out[-1][:out[-1].shape[0] // 2 * 2, :out[-1].shape[1] // 2 * 2]
        out.append((b[0::2, 0::2] + b[1::2, 0::2] + b[0::2, 1::2] + b[1::2, 1::2]) * 0.25)
    return out


pictures = _Pictures()


# ---- The assets -----------------------------------------------------------------------------------

def reload(select=None):
    """The library read again with what is searched for, `select` (a path) picked."""
    favorites = model.kind == "favorites"
    found = library.assets(text=model.text, kind="" if favorites else model.kind, tag=model.tag, favorites=favorites,
                           newest=model.newest)
    model.assets, model.count, model.tags = found["assets"], found["count"], found["tags"]
    model.dirs, model.folders = found["dirs"], found["folders"]
    if model.tag and model.tag not in model.tags:
        model.tag = ""
        reload(select)
        return
    if select:
        model.path = select
    _redraw()


def _filter(**values):
    for k, v in values.items():
        setattr(model, k, v)
    model.scroll = 0.0
    _said(reload)


def _show_asset(asset):
    """The library with `asset` in sight, whatever was searched for."""
    reload(asset["path"])
    if model.asset() is None:
        model.text, model.tag, model.kind = "", "", ""
        reload(asset["path"])
    model.reveal = True


def say(text, warning=False):
    """A line under the buttons; `warning`: in the theme's warning color."""
    model.status, model.warning = text, warning
    _redraw()


def _said(fn, *args, **kwargs):
    """fn(...), what went wrong said in the window. Returns what it returns (None: it failed)."""
    say("")
    window = bpy.context.window
    if window is not None:
        window.cursor_set("WAIT")
    try:
        return fn(*args, **kwargs)
    except (HelperError, RuntimeError, ValueError, OSError) as e:
        say(sentence(e.message if isinstance(e, HelperError) else str(e)), warning=True)
        return None
    finally:
        if window is not None:
            window.cursor_set("DEFAULT")


def _push_undo(label):
    from . import tools
    tools.push_undo_step(label)


def picked_meshes(context):
    """The selected meshes a groom can go on or a scalp be made of, the active one first."""
    active = context.view_layer.objects.active
    found = sorted((o for o in context.view_layer.objects.selected if o.type == "MESH"), key=lambda o: o != active)
    return [o for o in found if not o.groomlab_tools.library_holder]


def picked_grooms(context):
    """The selected grooms' scalp objects, every groom on a selected mesh; none selected: the one
    the tools work on."""
    from .ops import active_groom
    found = []
    for o in context.view_layer.objects.selected:
        scalp = groom.scalp_of(o)
        if scalp is not None:
            found += [scalp] + [c for c in scalp.children if c.groomlab_tools.library_holder and groom.is_groom(c)]
    if not found and active_groom(context) is not None:
        found = [active_groom(context)]
    return list(dict.fromkeys(found))


# ---- Doing ----------------------------------------------------------------------------------------

def _object_mode(context):
    if context.mode != "OBJECT" and bpy.ops.object.mode_set.poll():
        bpy.ops.object.mode_set(mode="OBJECT")


def add(context, own_scalp=False):
    """Add to Scene: the picked asset, on the selected mesh or its own scalp."""
    return _said(_add, context, own_scalp)


def _add(context, own_scalp):
    found = model.asset()
    if found is None:
        return None
    _object_mode(context)
    name = found["name"]
    target = None if own_scalp or found["kind"] == "scalp" else library.target_mesh(context)
    if target is not None and library.plan(found["path"], target)["way"] == "hand":
        return _place(context, found, target)
    made = library.add(context, found["path"], target, linked=model.linked)
    _push_undo("add from library")
    _added(found, made, target, model.linked)
    return made


def _added(found, made, target, linked, both=False):
    """Says what was added, and starts what is left to do for it."""
    name = found["name"]
    if not made["grooms"]:
        say(_t("addedScalp", name=name))
    elif made["placement"] == "markers":
        say(_t("otherShapePick", mesh=target.name, name=name), warning=True)
        if not bpy.app.background:
            bpy.ops.groomlab.transfer_groom("INVOKE_DEFAULT", target=target.name)
    elif made["placement"] == "bounds":
        say(_t("addedFittedPick", name=name, mesh=target.name, own=definitions.label("library.addOwnScalp")))
    elif target is not None:
        say(_t("addedBoth" if both else "addedOn", name=name, mesh=target.name) + (_t("addedLinked") if linked else ""))
    else:
        say(_t("added", name=name) + (_t("addedLinked") if linked else ""))


def _place(context, found, target):
    _close_card()
    state.scroll = 0.0
    placing = library.start(context, found["path"], target, changed=_redraw, ended=lambda made: _placed(found, made),
                            linked=model.linked)
    start_tool(context)
    return placing


def start_tool(context):
    """The viewport's mouse places the groom (again: another tool took over)."""
    if not bpy.app.background and not GROOMLAB_OT_library_place.running:
        bpy.ops.groomlab.library_place("INVOKE_DEFAULT")


def _placed(found, made):
    """The placing ended: `made`, or None when it was canceled."""
    if made:
        _added(found, made, made["target"], bool(library_links.link_text(made["grooms"][0])), len(made["grooms"]) > len(found["grooms"]))
    _redraw()


def finish_placing(context):
    placing = library.active()
    if placing is not None and _said(placing.finish, context):
        _push_undo("place from library")


def _close_card():
    card, model.card = model.card, None
    if card and card["temporary"] and os.path.isfile(card["picture"]):
        os.remove(card["picture"])


def _open_card(title, ok, name, accept, tags=(), picture="", about="", folders=(), temporary=False):
    _close_card()
    model.card = {"title": title, "ok": ok, "name": name, "tags": ", ".join(tags), "picture": picture, "about": about,
                  "folder": folders[0] if folders else "", "folders": list(folders), "accept": accept, "temporary": temporary}
    _redraw()


def _shot(scalps, mesh=None):
    """The picture for the save card, taken as it opens ("" when it can't be)."""
    handle, path = tempfile.mkstemp(prefix="groomlab_library_", suffix=".png")
    os.close(handle)
    os.remove(path)
    try:
        return library.take_picture(path, scalps, mesh)
    except (RuntimeError, HelperError) as e:
        print("GroomLab: library: no picture: %s" % e)
        return ""


def _plain(name):
    return name.replace("_", " ").strip()


def begin_save(context):
    """Save Groom...: the card for the selected grooms, or the one the tools work on."""
    def run():
        grooms = picked_grooms(context)
        if not grooms:
            raise ValueError(_t("noGroom"))
        _object_mode(context)
        names = [groom.groom_entry_name(g) for g in grooms]
        about = (_t("together", names=", ".join(names)) if len(names) > 1 else "") + _t("sharesMesh")
        _open_card(_t("saveGroomTitle"), _t("save"), _plain(names[0]), lambda **card: _save(library.save, grooms, **card),
                   picture=_shot(grooms), about=about, folders=model.dirs, temporary=True)
    _said(run)


def begin_save_scalp(context):
    """Save Scalp...: the card for the selected mesh."""
    def run():
        meshes = picked_meshes(context)
        if not meshes:
            raise ValueError(_t("noMesh"))
        _object_mode(context)
        _open_card(_t("saveScalpTitle"), _t("save"), _plain(meshes[0].name),
                   lambda **card: _save(library.save_scalp, meshes[0], **card), picture=_shot([], meshes[0]),
                   folders=model.dirs, temporary=True)
    _said(run)


def _left_out(report):
    return _t("leftOut", what="; ".join(report)) if report else ""


def _save(fn, what, name, tags, folder, picture):
    report = []
    done = fn(what, name, tags=tags, folder=folder, picture=picture or None, report=report)
    _close_card()
    _show_asset(done)
    say(_t("saved", name=done["name"]) + _left_out(report), warning=bool(report))


def accept_card(context=None):
    """The open card's Save or Done (Enter in its name or tags)."""
    card = model.card
    if card is None or not card["name"].strip():
        return
    _said(lambda: card["accept"](name=card["name"].strip(), tags=library.parse_tags(card["tags"]), folder=card["folder"],
                                 picture=card["picture"] if card["temporary"] else ""))


def rename():
    """Rename and Tags...: the card for the picked asset."""
    found = model.asset()

    def accept(name, tags, **_):
        changed = library.edit(found["path"], name, tags)
        _close_card()
        _show_asset(changed)
    _open_card(_t("renameTitle"), _t("done"), found["name"], accept, tags=found["tags"], picture=found["picture"])


def favorite(on):
    _said(lambda: reload(library.set_favorite(model.path, on)["path"]))


def save_over(context):
    """The selected groom (a scalp asset: the selected mesh) in place of the picked asset."""
    def run():
        found, report = model.asset(), []
        scalp = found["kind"] == "scalp"
        picked = len(context.view_layer.objects.selected) > 0
        what = picked_meshes(context)[:1] if scalp else picked_grooms(context) if picked else []
        if not what:
            raise ValueError(_t("noMeshPicked" if scalp else "noGroomPicked"))
        _object_mode(context)
        if scalp:
            done = library.save_scalp(what[0], over=found["path"], report=report)
        else:
            done = library.save(what, over=found["path"], report=report)
        reload(done["path"])
        say(_t("savedOver", name=done["name"]) + _left_out(report), warning=bool(report))
    _said(run)


def previous_version():
    def run():
        done = library.previous(model.path)
        reload(done["path"])
        say(_t("previous", name=done["name"]))
    _said(run)


def picture_from_view(context):
    """New Picture from View: the selected grooms (a scalp asset: the selected mesh) as the 3D view shows them."""
    def run():
        scalp = model.asset()["kind"] == "scalp"
        what = picked_meshes(context)[:1] if scalp else picked_grooms(context)
        if not what:
            raise ValueError(_t("noMesh" if scalp else "noPictured"))
        done = library.new_picture(context, model.path, [] if scalp else what, what[0] if scalp else None)
        reload(done["path"])
    _said(run)


def remove():
    """Out of the library, its files kept in the folder's .removed."""
    def run():
        name, where = model.asset()["name"], library.remove(model.path)
        model.path = ""
        reload()
        say(_t("removed", name=name, folder=where))
    _said(run)


def set_newest(on):
    _filter(newest=on)
    save_settings()


def set_folders(folders):
    def run():
        library.set_folders(folders)
        reload()
    _said(run)


# ---- Linked grooms --------------------------------------------------------------------------------

def update_links(context, scalps=None):
    """Update: `scalps` (None: every one that is behind) as their assets are in the library now."""
    def run():
        _object_mode(context)
        report = []
        done = library_links.update(context, scalps, report)
        if done:
            _push_undo("update from library")
        model.links(fresh=True)
        say((_t("updated", names=", ".join(s.name for s in done)) if done else _t("upToDate")) + (". " + "; ".join(report) if report else ""),
            warning=bool(report))
        return done
    return _said(run)


def linked_pick(context):
    """The selected groom that follows the library, with what its link says; (None, None)."""
    picked = picked_grooms(context)
    return next(((s, i) for s, i in model.links() if s in picked and i["state"] != "editing"), (None, None))


def make_local(context):
    def run():
        scalp, _ = linked_pick(context)
        if scalp is None:
            return
        library_links.make_local(scalp)
        _push_undo("make local")
        say(_t("madeLocal", groom=scalp.name))
    _said(run)


def edit_original(context, path=None):
    """Edit Original: the asset's own grooms beside the scene's, to change and save back."""
    def run():
        _object_mode(context)
        made = library_links.edit_original(context, path or model.path)
        _push_undo("edit original")
        say(_t("editOriginal"))
        return made
    return _said(run)


def save_original(context, path=None):
    def run():
        _object_mode(context)
        report = []
        done = library_links.save_original(path or model.path, report)
        _push_undo("save to library")
        model.links(fresh=True)
        reload(done["path"])
        say(_t("savedOriginal", name=done["name"]) + _left_out(report), warning=bool(report))
        return done
    return _said(run)


def close_original(context, path=None):
    def run():
        _object_mode(context)
        library_links.close_original(path or model.path)
        _push_undo("close original")
    _said(run)


def set_linked(on):
    model.linked = bool(on)
    _redraw()


# What groomlab.library_do runs, by the action's id past "library." (the bindings: actions.py).
ACTIONS = {
    "saveGroom": begin_save,
    "saveScalp": begin_save_scalp,
    "add": add,
    "addOwnScalp": lambda context: add(context, own_scalp=True),
    "linked": lambda context: set_linked(not model.linked),
    "update": lambda context: update_links(context, model.behind().get(model.path, [])),
    "updateAll": lambda context: update_links(context),
    "editOriginal": edit_original,
    "makeLocal": make_local,
    "saveOriginal": save_original,
    "closeOriginal": close_original,
    "favorite": lambda context: favorite(True),
    "unfavorite": lambda context: favorite(False),
    "rename": lambda context: rename(),
    "newPicture": picture_from_view,
    "saveOver": save_over,
    "previous": lambda context: previous_version(),
    "showFolder": lambda context: bpy.ops.wm.path_open(filepath=os.path.dirname(model.path)),
    "remove": lambda context: remove(),
    "newest": lambda context: set_newest(not model.newest),
    "refresh": lambda context: _said(reload),
}
_OF_THE_LIBRARY = {"saveGroom", "saveScalp", "newest", "refresh", "linked", "updateAll", "makeLocal"}  # (the others work on the picked asset)


def conditions():
    """The conditions of the shared menus that hold for the picked asset (menu.state)."""
    found = model.asset()
    if found is None:
        return set()
    return set(name for name, on in (("asset.groom", found["kind"] == "groom"), ("asset.favorite", found["favorite"]),
                                     ("asset.ownFolder", found["ownFolder"]), ("asset.previous", found["previous"]),
                                     ("asset.update", found["path"] in model.behind())) if on)


def draw_more(layout, _context):
    """The ... menu's end: the library's folders, each with what can be done with it."""
    for folder in model.dirs:
        layout.separator()
        layout.label(text=_folder_name(folder), icon="FILE_FOLDER")
        for what in ("openFolder",) + (("dropFolder",) if folder in model.folders else ()):
            op = layout.operator("groomlab.library_folder", text=definitions.label("library." + what))
            op.what, op.folder = what, folder


def _folder_name(folder):
    return os.path.basename(folder.rstrip("/\\")) or folder


# ---- Widgets --------------------------------------------------------------------------------------

class _Grid(uikit.Widget):
    """The pictures, names under them: a press picks one, a double-click adds it, a right-click opens
    its menu, the wheel scrolls."""

    def __init__(self, rect, scale):
        super().__init__("library:grid", rect)
        s = self.s = scale
        _, _, w, h = rect
        self.gap, self.name_h = 8 * s, 22 * s
        inner = w - 6 * s  # (beside the scroll bar)
        self.side = min(model.tile * s, inner)
        self.columns = self.columns_in(w, s)
        self.step = self.side + self.name_h + self.gap
        rows = (len(model.assets) + self.columns - 1) // self.columns
        self.overflow = max(0.0, (rows * self.step - self.gap - h) / s)
        if model.reveal and model.asset() is not None:
            row = [a["path"] for a in model.assets].index(model.path) // self.columns
            model.scroll = min(max(model.scroll, ((row + 1) * self.step - self.gap - h) / s), row * self.step / s)
        model.reveal = False
        model.scroll = min(max(model.scroll, 0.0), self.overflow)

    @staticmethod
    def columns_in(width, s):
        return max(1, int((width + 2 * s) // ((model.tile + 8) * s)))

    @staticmethod
    def height_for(width, s):
        """Every row shown, unscaled pixels."""
        columns = _Grid.columns_in(width, s)
        return (len(model.assets) + columns - 1) // columns * (model.tile + 30) - 8

    def tile(self, i):
        x, y, _, h = self.rect
        return (x + (i % self.columns) * (self.side + self.gap),
                y + h + model.scroll * self.s - (i // self.columns) * self.step - self.side, self.side, self.side)

    def index_at(self, mx, my):
        if uikit.contains(self.rect, mx, my):
            for i in range(len(model.assets)):
                x, y, w, h = self.tile(i)
                if uikit.contains((x, y - self.name_h, w, h + self.name_h), mx, my):
                    return i
        return -1

    def tooltip_text(self):
        i = self.index_at(*state.mouse)
        if i < 0:
            return ""
        a = model.assets[i]
        old = model.behind().get(a["path"], [])
        lines = [a["name"], _t("badgeTip", grooms=", ".join(s.name for s in old)) if old else "", ", ".join(a["tags"]), ", ".join(a["grooms"]) if len(a["grooms"]) > 1 else ""]
        return "\n".join(line for line in lines if line)

    def draw(self, p, win):
        t, s = p.theme, p.scale
        x, y, w, h = self.rect
        under = self.index_at(*win.mouse) if win.hover == self.id else -1
        behind = model.behind()
        gpu.state.scissor_set(int(x - 2 * s), int(max(y, win.content[1])), int(w + 4 * s), int(h + 2 * s))
        for i, a in enumerate(model.assets):
            r = self.tile(i)
            if r[1] - self.name_h > y + h or r[1] + r[3] < y:
                continue
            picked = a["path"] == model.path
            radius = 6 * s
            texture = pictures.texture(a["picture"], self.side)
            if texture is not None:
                p.picture(texture, r, radius)
            else:
                p.rect(r, t.role("card", "fill", "card"), radius)
                if not a["picture"]:
                    g = self.side * 0.4
                    p.glyph("ui_layers" if a["kind"] == "scalp" else "ui_logo",
                            (r[0] + (r[2] - g) * 0.5, r[1] + (r[3] - g) * 0.5, g, g), t.textMuted, mono=True)
            if picked or i == under:
                edge = t.accent if picked else t.textMuted
                p.rect(r, uikit.with_alpha(edge, 0.0), radius, edge, (2 if picked else 1) * s)
            if a["path"] in behind:
                wide = uikit.text_width(_t("badge"), t.small_size * s) + 12 * s
                badge = (r[0] + 5 * s, r[1] + r[3] - 5 * s - 16 * s, wide, 16 * s)
                p.rect(badge, t.accentFill, 8 * s)
                p.text(_t("badge"), badge, t.accentText, t.small_size, "center")
            if a["favorite"]:
                _star(p, r[0] + r[2] - 13 * s, r[1] + r[3] - 13 * s, 7 * s, t.accent)
            p.text(a["name"], (r[0], r[1] - self.name_h, r[2], self.name_h), t.text if picked else t.textSoft, t.small_size,
                   "center")
        if self.overflow > 0:
            length = max(24 * s, h * h / (h + self.overflow * s))
            p.rect((x + w - 4 * s, y + (h - length) * (1.0 - model.scroll / self.overflow), 4 * s, length), t.scroll, 2 * s)

    def press(self, win, context, event):
        i = self.index_at(event.mouse_region_x, event.mouse_region_y)
        if i < 0:
            return None
        path, now = model.assets[i]["path"], time.time()
        wait = context.preferences.inputs.mouse_double_click_time / 1000.0
        twice = model.clicked[0] == path and now - model.clicked[1] < wait
        model.path, model.clicked = path, ("", 0.0) if twice else (path, now)
        if twice and library.active() is None:
            add(context)
        return None

    def open_menu(self, event):
        i = self.index_at(event.mouse_region_x, event.mouse_region_y)
        if i >= 0 and library.active() is None:
            model.path = model.assets[i]["path"]
            bpy.ops.wm.call_menu(name="GROOMLAB_MT_library_context")

    def wheel(self, delta):
        model.scroll = min(max(model.scroll + delta * self.step / self.s * 0.5, 0.0), self.overflow)


def _star(p, cx, cy, r, color):
    p.fan((cx, cy), [(cx + math.sin(k * math.pi / 5) * r * (0.45 if k % 2 else 1.0),
                      cy + math.cos(k * math.pi / 5) * r * (0.45 if k % 2 else 1.0)) for k in range(11)], color)


class _PictureMark(uikit.Widget):
    """A small picture drawn in lines: one at each end of the size slider says what it sets."""
    passive = True
    LAND = ((0.15, 0.78), (0.4, 0.45), (0.58, 0.66), (0.7, 0.54), (0.85, 0.78))

    def draw(self, p, win):
        x, y, w, h = self.rect
        color = p.theme.textDim
        p.rect(self.rect, uikit.with_alpha(color, 0.0), w * 0.15, color, max(1.0, p.scale))
        p.lines([(x + a * w, y + (1.0 - b) * h) for a, b in self.LAND], color, 1.1)


class _SizeBar(uikit.Widget):
    """The pictures' size: a thin track with a knob."""

    cursor = "SCROLL_X"
    tooltip = staticmethod(lambda: _t("sizeTip"))

    def draw(self, p, win):
        t, s = p.theme, p.scale
        x, y, w, h = self.rect
        knob = 6 * s
        at = x + knob + (w - 2 * knob) * (model.tile - TILE[0]) / (TILE[1] - TILE[0])
        mid = y + h * 0.5
        p.rect((x, mid - 2 * s, w, 4 * s), t.raised, 2 * s)
        p.rect((x, mid - 2 * s, at - x, 4 * s), t.accentFill, 2 * s)
        p.rect((at - knob, mid - knob, 2 * knob, 2 * knob), t.text, knob)

    def put(self, event):
        x, _, w, _ = self.rect
        share = (event.mouse_region_x - x) / w
        model.tile = min(max(TILE[0] + (TILE[1] - TILE[0]) * share, TILE[0]), TILE[1])
        model.reveal = True

    def press(self, win, context, event):
        self.put(event)
        return _SizeDrag(self)


class _SizeDrag(uikit.Interaction):
    def __init__(self, bar):
        self.bar = bar

    def event(self, win, context, event):
        if event.type == "LEFTMOUSE" and event.value == "RELEASE":
            save_settings()
            return "FINISHED"
        if event.type == "MOUSEMOVE":
            self.bar.put(event)
        return "RUNNING"


class _CardPicture(uikit.Widget):
    passive = True

    def draw(self, p, win):
        texture = pictures.texture(model.card["picture"], self.rect[2]) if model.card else None
        if texture is not None:
            p.picture(texture, self.rect, 6 * p.scale)
        else:
            p.rect(self.rect, p.theme.raised, 6 * p.scale)


class LibraryWindow(uikit.Window):
    width = 356


# ---- The window -----------------------------------------------------------------------------------

def content(layout, context):
    win, s = layout.win, layout.s
    t = win.theme
    row, gap = layout.row, layout.gap
    x0, w = layout.x, layout.w
    placing = library.active()
    if placing is not None:
        # The browser cannot change the picked asset during placement. Keep the controls
        # and Done/Cancel at the top even in a short viewport or at a large UI scale.
        _place_card(layout, placing)
        return

    # Finding.
    r = _take(layout, row)
    search = uikit.Value("", "STRING", lambda: model.text, lambda v: _filter(text=v) if v != model.text else None)
    layout.add(uikit.TextField("library:search", (r[0], r[1], r[2] - row - gap, row), search, _t("search"), live=True))
    layout.add(uikit.Button("library:more", (r[0] + r[2] - row, r[1], row, row), "",
                            lambda ctx: bpy.ops.wm.call_menu(name="GROOMLAB_MT_library_more"), icon="ui_more",
                            tooltip=_t("moreTip")))
    r = _take(layout, row, 8 * s)
    kind = uikit.Choice("", [], lambda: model.kind, lambda v: _filter(kind=v))
    layout.add(uikit.Backdrop("track:kinds", r, "track"))
    pad = t.size("segTrack", "padding", 2) * s
    each = (w - 2 * pad) / len(KINDS)
    for i, (key, value) in enumerate(KINDS):
        layout.add(uikit.Segment("library:kind:" + key, (x0 + pad + i * each, r[1] + pad, each, row - 2 * pad), kind, value,
                                 _t(key), tooltip=_t(key + "Tip"), tracked=True))
    _tags(layout)

    # The pictures.
    if model.assets:
        # Leave room for the size, destination and action rows. Reserving space for a
        # nonexistent card can clip the second row of assets on high-DPI screens.
        footer = row + 3 * gap + (18 + 18 + 8 + 10 + 8) * s
        room = (layout.y - footer) / s - win.state.scroll
        if model.card is not None or model.links():
            room = min(room, context.region.height / s - 420)
        height = min(max(_Grid.height_for(w, s), GRID_MIN), GRID_MAX, max(room, 150))
        layout.add(_Grid(_take(layout, height * s, 8 * s), s))
    else:
        words = "nothing" if model.count else "empty"
        layout.space(24)
        layout.add(uikit.EmptyIcon("library:empty", _take(layout, 44 * s), "ui_layers"))
        layout.add(uikit.Label("library:emptyTitle", _take(layout, 18 * s, 2 * s), _t(words), style="emptyTitle", align="center"))
        _wrapped(layout, "library:emptyBody", _t(words + "About"), "emptyBody", x0, w, align="center")
        layout.space(22)

    if model.card is not None:
        _save_card(layout, model.card)

    else:
        _link_cards(layout, context)

    # How large the pictures are.
    r = _take(layout, 18 * s)
    right, bar = r[0] + r[2], 84 * s
    small = right - 18 * s - 8 * s - bar - 8 * s - 12 * s
    layout.add(_PictureMark("library:small", (small, r[1] + 3 * s, 12 * s, 12 * s)))
    layout.add(_SizeBar("library:size", (small + 20 * s, r[1], bar, r[3])))
    layout.add(_PictureMark("library:large", (right - 18 * s, r[1], 18 * s, 18 * s)))
    found = model.asset()

    # Where it goes, and whether it stays linked.
    words = definitions.label("library.linked")
    wide = uikit.text_width(words, t.font_size * s) + (t.size("switch", "width", 28) + 36) * s
    if found is not None:
        target = library.target_mesh(context) if found["kind"] == "groom" else None
        where = _t("whereScalp") if found["kind"] == "scalp" else _t("whereTarget", mesh=target.name) if target else _t("whereOwn")
        r = _take(layout, 18 * s)
        label = uikit.Label("library:where", (x0, r[1], w - wide - 8 * s, r[3]), where, size=t.small_size, style="about")
        label.passive, label.tooltip = False, where  # (cut short by a narrow window: whole in its tooltip)
        layout.add(label)
        linked = uikit.Value(words, "BOOLEAN", lambda: model.linked, set_linked, definitions.plain(definitions.tip("library.linked")))
        layout.add(uikit.Check("library:linked", (right - wide, r[1], wide, r[3]), linked)).disabled = found["kind"] != "groom"

    # Saving and adding.
    r = _take(layout, row)
    x = x0
    for action, enabled in (("saveGroom", picked_grooms(context)), ("saveScalp", picked_meshes(context))):
        x += _button(layout, action, x, r, not enabled) + gap
    _button(layout, "add", None, r, found is None, primary=True)
    if model.status:
        _wrapped(layout, "library:status", model.status, "status" if model.warning else "about", x0, w)


def _take(layout, h, after=None):
    r = (layout.x, layout.y - h, layout.w, h)
    layout.y -= h + (layout.gap if after is None else after)
    return r


def _wrapped(layout, wid, text, style, x, width, align="left"):
    """A text over as many lines as it needs."""
    s = layout.s
    for i, line in enumerate(textwrap.wrap(text, max(16, int(width / (6.2 * s))))):
        layout.add(uikit.Label("%s:%d" % (wid, i), (x, layout.y - 16 * s, width, 16 * s), line,
                               size=layout.win.theme.small_size, style=style, align=align))
        layout.y -= 16 * s
    layout.y -= layout.gap


def _button(layout, action, x, r, disabled, primary=False):
    """An action's button in row `r` at `x` (None: at its right end). Returns its width."""
    name = "library." + action
    text = definitions.label(name)
    wide = uikit.text_width(text, layout.win.theme.font_size * layout.s) + (24 if primary else 18) * layout.s
    x = r[0] + r[2] - wide if x is None else x
    b = layout.add(uikit.Button("library:" + action, (x, r[1], wide, r[3]), text, ACTIONS[action], primary=primary,
                                tooltip=definitions.plain(definitions.tip(name))))
    b.disabled = disabled
    return wide


def _tags(layout):
    """The most used tags as pills, on as many rows as they take."""
    shown = model.tags[:TAGS_SHOWN]
    if model.tag and model.tag not in shown:
        shown.append(model.tag)
    if not shown:
        return
    s, x, high = layout.s, layout.x, 22 * layout.s
    for tag in shown:
        wide = min(uikit.text_width(tag, layout.win.theme.small_size * s) + 2 * uikit.Pill.PAD * s, layout.w)
        if x > layout.x and x + wide > layout.x + layout.w:
            x = layout.x
            layout.y -= high + layout.gap
        only = uikit.Choice("", [], lambda tag=tag: model.tag == tag, lambda on, tag=tag: _filter(tag=tag if on else ""),
                            tooltip=_t("tagTip", tag=tag))
        layout.add(uikit.Pill("library:tag:" + tag, (x, layout.y - high, wide, high), only, tag))
        x += wide + uikit.Pill.GAP * s
    layout.y -= high + 8 * s


def _card(layout, wid, title, fill, buttons, left=None):
    """A card: its title (None: none), what `fill(x, width)` lays out, its buttons [(id, text, action,
    primary, disabled[, tip])] at the right and `left` (id, text, action, tip) at the left."""
    s, size = layout.s, layout.win.theme.font_size * layout.s
    top, first, pad = layout.y, len(layout.widgets), 8 * layout.s
    layout.y -= pad
    if title is not None:
        r = _take(layout, 18 * s)
        layout.add(uikit.Label(wid + ":title", (r[0] + pad, r[1], r[2] - 2 * pad, r[3]), title, style="title"))
    fill(layout.x + pad, layout.w - 2 * pad)
    r = _take(layout, layout.row, pad)
    x = r[0] + r[2] - pad
    for name, text, action, primary, disabled, *tip in reversed(buttons):
        wide = max(60 * s, uikit.text_width(text, size) + 22 * s)
        x -= wide
        layout.add(uikit.Button("%s:%s" % (wid, name), (x, r[1], wide, r[3]), text, action, primary=primary,
                                tooltip=tip[0] if tip else "")).disabled = disabled
        x -= layout.gap
    if left is not None:
        name, text, action, tip = left
        layout.add(uikit.Button("%s:%s" % (wid, name), (r[0] + pad, r[1], uikit.text_width(text, size) + 22 * s, r[3]), text,
                                action, tooltip=tip))
    layout.widgets.insert(first, uikit.Backdrop(wid, (layout.x, layout.y, layout.w, top - layout.y), "card"))
    layout.y -= 8 * s


def _link_cards(layout, context):
    """The scene's links: the originals open to edit, and the selected linked groom, or how many have a
    newer version (Maya's _LinkCard)."""
    def card(wid, text, bar, runs, primary, off=()):
        buttons = [(name, definitions.label(name), runs[name], name == primary, name in off, definitions.plain(definitions.tip(name)))
                   for name in definitions.get("lists/library/" + bar) if name in runs]
        _card(layout, wid, None, lambda x, w: _wrapped(layout, wid + ":text", text, "title", x, w), buttons)
    links = model.links()
    originals = dict((i["asset"], i["name"]) for _, i in links if i["state"] == "editing" and i["asset"])
    for k, (path, name) in enumerate(sorted(originals.items())):
        card("library:editing%d" % k, _t("editing", name=name), "editBar", {
            "library.saveOriginal": lambda ctx, p=path: save_original(ctx, p),
            "library.closeOriginal": lambda ctx, p=path: close_original(ctx, p)}, "library.saveOriginal")
    scalp, found = linked_pick(context)
    if scalp is not None:
        now = found["state"]
        off = (() if now == "update" else ("library.update",)) + (("library.editOriginal",) if now == "missing" else ())
        card("library:link", _t({"update": "linkUpdate", "missing": "linkMissing"}.get(now, "linkCurrent"), groom=scalp.name, name=found["name"]),
             "linkBar", {"library.update": lambda ctx, s=scalp: update_links(ctx, [s]),
                         "library.editOriginal": lambda ctx, p=found["asset"]: edit_original(ctx, p),
                         "library.makeLocal": make_local}, "library.update", off)
    behind = sum(1 for _, i in links if i["state"] == "update")
    if behind > (1 if scalp is not None and found["state"] == "update" else 0):
        card("library:links", _t("linksBehind", count=behind), "linksBar", {"library.updateAll": update_links}, "library.updateAll")


def _save_card(layout, card):
    """The card a save or a rename is made in: the picture, the name, the tags, the folder."""
    s, row = layout.s, layout.row

    def fill(x, w):
        side, top = 88 * s, layout.y
        left, width = x, w
        if card["picture"]:
            layout.add(_CardPicture("library:card:picture", (x, top - side, side, side)))
            left, width = x + side + 8 * s, w - side - 8 * s
        for key in ("name", "tags"):
            value = uikit.Value("", "STRING", lambda key=key: card[key], lambda v, key=key: card.__setitem__(key, v))
            layout.add(uikit.TextField("library:card:" + key, (left, _take(layout, row)[1], width, row), value, _t(key), live=True))
        if len(card["folders"]) > 1:
            folder = uikit.Choice("", [(f, _folder_name(f), f) for f in card["folders"]], lambda: card["folder"],
                                  lambda v: card.__setitem__("folder", v), tooltip=_t("folderTip"))
            layout.add(uikit.Dropdown("library:card:folder", (left, _take(layout, row)[1], width, row), folder, show_label=False))
        if card["picture"]:
            layout.y = min(layout.y, top - side - layout.gap)
        if card["about"]:
            _wrapped(layout, "library:card:about", card["about"], "about", x, w)
    _card(layout, "library:card", card["title"], fill, [
        ("cancel", _t("cancel"), lambda context: _close_card(), False, False),
        ("ok", card["ok"], accept_card, True, not card["name"].strip())])


def _placing_hint(placing):
    now = placing.state
    return _t("placeThere" if now["way"] != "hand" else "placeDown" if now["down"] else "placeFirst")


def _place_card(layout, placing):
    """The card shown while a groom is placed by hand: how to, its turn and size, Mirror, Done."""
    now, row = placing.state, layout.row
    hint = _placing_hint(placing)

    def fill(x, w):
        _wrapped(layout, "library:place:hint", hint, "about", x, w)
        for key, tip, span, shown in (("turn", "turnTip", (-180.0, 180.0), "%.0f°"), ("size", "placeSizeTip", (0.1, 3.0), "%.2f×")):
            value = uikit.Value(_t(key), "FLOAT", lambda key=key: placing.state[key],
                                lambda v, key=key: placing.set(**{key: float(v)}), _t(tip), span)
            value.text = lambda v=None, value=value, shown=shown: shown % (value.get() if v is None else v)
            layout.add(uikit.Slider("library:place:" + key, (x, _take(layout, row)[1], w, row), value))
        if not now["patch"]:  # (a whole head of hair has no other side)
            return
        mirror = uikit.Value(_t("mirror"), "BOOLEAN", lambda: placing.state["mirror"],
                             lambda v: _said(placing.set, mirror=bool(v)), _t("mirrorTip"))
        layout.add(uikit.Check("library:place:mirror", (x, _take(layout, row)[1], w, row), mirror))
    _card(layout, "library:place", _t("placing", name=placing.asset["name"], mesh=placing.target_name), fill, [
        ("cancel", _t("cancel"), lambda context: placing.cancel(), False, False),
        ("done", _t("done"), finish_placing, True, not now["spots"])],
        None if GROOMLAB_OT_library_place.running else ("again", _t("again"), start_tool, _t("againTip")))


def _window(context, region=None, reuse=False):
    region = region or context.region
    key = region.as_pointer()
    if reuse:
        hit = _cache.get(key)
        if hit is not None and time.time() - hit[0] < CACHE_SECONDS and state.interaction is None:
            return hit[1]
    win = LibraryWindow(state, context, region, _t("title"), "logo", content)
    _cache[key] = (time.time(), win)
    return win


def _shows_here(context):
    area = context.area
    return state.shown and area is not None and area.type == "VIEW_3D" and area.as_pointer() == state.area


_last_error = [None]


def _drawn(fn):
    """`fn` as a draw callback: what it raises is said once (it is called again every redraw)."""
    def draw():
        if not _shows_here(bpy.context):
            return
        try:
            fn(bpy.context)
        except Exception as e:  # noqa: BLE001
            if _last_error[0] != str(e):
                _last_error[0] = str(e)
                import traceback
                traceback.print_exc()
    return draw


def _draw_window(context):
    _window(context).draw()


def _draw_rings(context):
    """Where the groom being placed lies: a ring of its reach on the skin, a line the way out."""
    placing = library.active()
    if placing is None:
        return
    color = uikit.current_theme().accent
    shader = gpu.shader.from_builtin("POLYLINE_UNIFORM_COLOR")
    gpu.state.blend_set("ALPHA")
    shader.bind()
    shader.uniform_float("viewportSize", gpu.state.viewport_get()[2:])
    shader.uniform_float("lineWidth", 2.0 * context.preferences.system.ui_scale)
    shader.uniform_float("color", uikit.builtin_color(uikit.with_alpha(color, 0.9)))
    for spot in placing.state["spots"]:
        at, out, reach = Vector(spot["point"]), Vector(spot["normal"]).normalized(), spot["radius"]
        side = out.orthogonal().normalized()
        up = out.cross(side)
        ring = [at + (side * math.cos(a) + up * math.sin(a)) * reach for a in (k * math.tau / 64 for k in range(65))]
        for points in (ring, [at, at + out * reach * 0.5]):
            batch_for_shader(shader, "LINE_STRIP", {"pos": [tuple(p) for p in points]}).draw(shader)
    gpu.state.blend_set("NONE")


def over(context, event):
    """Whether the event's pointer is over the library, or a press in it still goes on (window.over)."""
    return uikit.pointer_over(state, _window, context, event)


def _redraw():
    _cache.clear()
    wm = bpy.context.window_manager
    for window in wm.windows if wm is not None else []:
        for area in window.screen.areas:
            if area.type == "VIEW_3D":
                area.tag_redraw()


def show(context=None):
    """Open the library over the 3D view (the context's, else the largest)."""
    from . import window
    context = context or bpy.context
    state.area = 0
    if context.area is not None and context.area.type == "VIEW_3D":
        state.area = context.area.as_pointer()
    else:
        views = [a for a in context.screen.areas if a.type == "VIEW_3D"] if context.screen else []
        state.area = max(views, key=lambda a: a.width * a.height).as_pointer() if views else 0
    beside = window.state.right + uikit.Window.width + 12
    if window.state.shown and window.state.area == state.area and state.right < beside:
        state.right = beside  # (beside the GroomLab window, not over it)
    state.shown = True
    _said(reload)


def close():
    if library.active() is not None:
        library.active().cancel()
    _close_card()
    uikit.close(state)


# ---- Input ------------------------------------------------------------------------------------------

class GROOMLAB_GT_library(bpy.types.Gizmo):
    """The Groom Library as one gizmo: test_select is the hit test (and the hover); a press starts
    groomlab.library_interact."""
    bl_idname = "GROOMLAB_GT_library"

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
        under = widget.index_at(x, y) if isinstance(widget, _Grid) else -1
        if hover != state.hover or under != model.under:
            state.hover_since = time.time()
            context.region.tag_redraw()
        state.hover, state.mouse, model.under = hover, (x, y), under
        return 0 if inside else -1

    def setup(self):
        self.target_set_operator("groomlab.library_interact")


class GROOMLAB_GGT_library(bpy.types.GizmoGroup):
    bl_idname = "GROOMLAB_GGT_library"
    bl_label = "GroomLab Groom Library"
    bl_space_type = "VIEW_3D"
    bl_region_type = "WINDOW"
    bl_options = {"PERSISTENT", "SCALE"}

    @classmethod
    def poll(cls, context):
        return _shows_here(context)

    @classmethod
    def setup_keymap(cls, keyconfig):
        km = keyconfig.keymaps.new(name="GroomLab Groom Library", space_type="VIEW_3D", region_type="WINDOW")
        km.keymap_items.new("gizmogroup.gizmo_tweak", "LEFTMOUSE", "PRESS", any=True)
        km.keymap_items.new("groomlab.library_context", "RIGHTMOUSE", "PRESS", any=True)
        for key, delta in (("WHEELUPMOUSE", -1), ("WHEELDOWNMOUSE", 1)):
            km.keymap_items.new("groomlab.library_wheel", key, "PRESS", any=True).properties.delta = delta
        return km

    def setup(self, context):
        gz = self.gizmos.new(GROOMLAB_GT_library.bl_idname)
        gz.use_tooltip = False


class GROOMLAB_OT_library_interact(bpy.types.Operator):
    """A press in the Groom Library: a picture, a button, a field, a slider, the title's drag"""
    bl_idname = "groomlab.library_interact"
    bl_label = "Groom Library"
    bl_options = {"INTERNAL"}  # (what changes the scene pushes its own undo step)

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
            if isinstance(interaction, uikit.MoveInteraction):
                save_settings()
            if not state.shown:  # its close button
                close()
            elif result == "FINISHED" and isinstance(interaction, uikit.TypingInteraction) and event.type != "TAB" \
                    and interaction.widget.id.startswith("library:card:"):
                accept_card(context)  # (Enter in the name or the tags saves, as in Maya)
        _redraw()
        return uikit.RESULTS[result]

    def cancel(self, context):
        state.interaction = None


class GROOMLAB_OT_library_context(bpy.types.Operator):
    """A right-click in the Groom Library: the picture's menu"""
    bl_idname = "groomlab.library_context"
    bl_label = "Groom Library Menu"
    bl_options = {"INTERNAL"}

    @classmethod
    def poll(cls, context):
        return _shows_here(context)

    def invoke(self, context, event):
        win = _window(context)
        x, y = event.mouse_region_x, event.mouse_region_y
        if not uikit.contains(win.rect, x, y):
            return {"PASS_THROUGH"}
        widget = win.widget_at(x, y)
        if isinstance(widget, _Grid):
            widget.open_menu(event)
            _redraw()
        return {"FINISHED"}


class GROOMLAB_OT_library_wheel(bpy.types.Operator):
    """The wheel over the Groom Library: its pictures, else its window, scrolled"""
    bl_idname = "groomlab.library_wheel"
    bl_label = "Groom Library Wheel"
    bl_options = {"INTERNAL"}

    delta: bpy.props.IntProperty()

    @classmethod
    def poll(cls, context):
        return _shows_here(context)

    def invoke(self, context, event):
        win = _window(context)
        x, y = event.mouse_region_x, event.mouse_region_y
        if not uikit.contains(win.rect, x, y):
            return {"PASS_THROUGH"}
        widget = win.widget_at(x, y)
        if isinstance(widget, _Grid) and widget.overflow > 0:
            widget.wheel(self.delta)
        else:
            state.scroll = min(max(state.scroll + self.delta * 40.0, 0.0), win.overflow)
        _redraw()
        return {"FINISHED"}


def _view_under(context, event):
    """(region, its 3D view) the pointer is over, or None (over a panel, another editor)."""
    at = event.mouse_x, event.mouse_y
    for area in context.window.screen.areas:
        if area.type != "VIEW_3D":
            continue
        under = [r for r in area.regions if uikit.contains((r.x, r.y, r.width, r.height), *at)]
        if under:
            return (under[0], area.spaces.active.region_3d) if all(r.type == "WINDOW" for r in under) else None
    return None


class GROOMLAB_OT_library_place(bpy.types.Operator):
    """The groom being placed follows the mouse: a click sets it down, a drag moves it, Ctrl+drag
    turns it, Shift+drag sizes it; Enter is done, Esc cancels"""
    bl_idname = "groomlab.library_place"
    bl_label = "Place Groom"
    bl_options = {"INTERNAL"}

    running = False

    @classmethod
    def poll(cls, context):
        return library.active() is not None

    def invoke(self, context, event):
        self.held = None  # the view a press started in, until its release
        type(self).running = True
        context.window_manager.modal_handler_add(self)
        return {"RUNNING_MODAL"}

    def _ended(self, context, result):
        type(self).running = False
        context.workspace.status_text_set(None)
        _redraw()
        return result

    def modal(self, context, event):
        placing = library.active()
        if placing is None:
            return self._ended(context, {"FINISHED"})
        context.workspace.status_text_set(_placing_hint(placing))
        pressed = event.value == "PRESS"
        if event.type == "ESC" and pressed:
            placing.cancel()
            return self._ended(context, {"CANCELLED"})
        if event.type in ("RET", "NUMPAD_ENTER") and pressed and placing.state["spots"]:
            finish_placing(context)
            return self._ended(context, {"FINISHED"})
        if event.type not in ("LEFTMOUSE", "MOUSEMOVE"):
            return {"PASS_THROUGH"}
        view = self.held or (None if over(context, event) else _view_under(context, event))
        if view is None:
            return {"PASS_THROUGH"}
        try:
            return self._mouse(placing, view, event)
        except HelperError as e:
            placing.cancel()
            say(sentence(e.message), warning=True)
            return self._ended(context, {"CANCELLED"})

    def _mouse(self, placing, view, event):
        if event.type == "LEFTMOUSE" and event.value == "RELEASE":
            if self.held is None:
                return {"PASS_THROUGH"}
            self.held = None
            placing.event("release")
            return {"RUNNING_MODAL"}
        region, rv3d = view
        at = (event.mouse_x - region.x, event.mouse_y - region.y)
        kind = "press" if event.type == "LEFTMOUSE" else "drag" if self.held else "hover"
        if kind == "press":
            self.held = view
        placing.event(kind, at[0], at[1], view3d_utils.region_2d_to_origin_3d(region, rv3d, at),
                      view3d_utils.region_2d_to_vector_3d(region, rv3d, at), ctrl=event.ctrl, shift=event.shift)
        return {"RUNNING_MODAL"} if self.held else {"PASS_THROUGH"}

    def cancel(self, context):
        type(self).running = False


class GROOMLAB_OT_library(bpy.types.Operator):
    """Save grooms and scalps, and bring them into any scene"""
    bl_idname = "groomlab.library"
    bl_label = "Groom Library..."
    bl_options = {"REGISTER"}

    def execute(self, context):
        show(context)
        return {"FINISHED"}


class GROOMLAB_OT_library_do(bpy.types.Operator):
    """What the Groom Library's menus run on the picked picture"""
    bl_idname = "groomlab.library_do"
    bl_label = "Groom Library"
    bl_options = {"INTERNAL"}

    what: bpy.props.StringProperty()

    @classmethod
    def description(cls, context, properties):
        return definitions.plain(definitions.tip("library." + properties.what))

    def execute(self, context):
        if self.what not in _OF_THE_LIBRARY and model.asset() is None:
            return {"CANCELLED"}
        ACTIONS[self.what](context)
        _redraw()
        return {"FINISHED"}


class GROOMLAB_OT_library_folder(bpy.types.Operator):
    """A folder of the Groom Library opened, or taken off its list"""
    bl_idname = "groomlab.library_folder"
    bl_label = "Library Folder"
    bl_options = {"INTERNAL"}

    what: bpy.props.StringProperty()
    folder: bpy.props.StringProperty()

    @classmethod
    def description(cls, context, properties):
        return "%s\n%s" % (definitions.plain(definitions.tip("library." + properties.what)), properties.folder)

    def execute(self, context):
        if self.what == "dropFolder":
            set_folders([f for f in model.folders if f != self.folder])
        elif self.folder:
            os.makedirs(self.folder, exist_ok=True)
            bpy.ops.wm.path_open(filepath=self.folder)
        return {"FINISHED"}


class GROOMLAB_OT_library_add_folder(bpy.types.Operator):
    """Another folder of saved grooms in the library, a team's shared one"""
    bl_idname = "groomlab.library_add_folder"
    bl_label = "Add Library Folder"
    bl_options = {"INTERNAL"}

    directory: bpy.props.StringProperty(subtype="DIR_PATH")

    def invoke(self, context, event):
        context.window_manager.fileselect_add(self)
        return {"RUNNING_MODAL"}

    def execute(self, context):
        set_folders(model.folders + [os.path.normpath(bpy.path.abspath(self.directory))])
        return {"FINISHED"}


CLASSES = (GROOMLAB_GT_library, GROOMLAB_GGT_library, GROOMLAB_OT_library_interact, GROOMLAB_OT_library_context,
           GROOMLAB_OT_library_wheel, GROOMLAB_OT_library_place, GROOMLAB_OT_library, GROOMLAB_OT_library_do,
           GROOMLAB_OT_library_folder, GROOMLAB_OT_library_add_folder)


@bpy.app.handlers.persistent
def _on_load_pre(*_args):
    if library.active() is not None:  # (what it shows goes with the file)
        library.active().cancel()


@bpy.app.handlers.persistent
def _on_load_post(*_args):
    _close_card()
    _cache.clear()
    state.shown, state.interaction = False, None
    GROOMLAB_OT_library_place.running = False


def register():
    bpy.app.handlers.load_pre.append(_on_load_pre)
    bpy.app.handlers.load_post.append(_on_load_post)
    for c in CLASSES:
        bpy.utils.register_class(c)
    for fn, when in ((_draw_rings, "POST_VIEW"), (_draw_window, "POST_PIXEL")):
        _draw_handles.append(bpy.types.SpaceView3D.draw_handler_add(_drawn(fn), (), "WINDOW", when))
    kc = bpy.context.window_manager.keyconfigs.addon if bpy.context.window_manager else None
    if kc is not None:
        # The window's input without the gizmo (the viewport's Gizmos off; a click from one field into
        # the next): each passes on what is not over the window.
        km = kc.keymaps.new(name="3D View", space_type="VIEW_3D")
        for idname, kind, delta in (("groomlab.library_interact", "LEFTMOUSE", 0), ("groomlab.library_context", "RIGHTMOUSE", 0),
                                    ("groomlab.library_wheel", "WHEELUPMOUSE", -1), ("groomlab.library_wheel", "WHEELDOWNMOUSE", 1)):
            kmi = km.keymap_items.new(idname, kind, "PRESS", any=True)
            if delta:
                kmi.properties.delta = delta
            _keymaps.append((km, kmi))
    load_settings()


def unregister():
    if library.active() is not None:
        library.active().cancel()
    _close_card()
    for handlers, fn in ((bpy.app.handlers.load_pre, _on_load_pre), (bpy.app.handlers.load_post, _on_load_post)):
        if fn in handlers:
            handlers.remove(fn)
    if bpy.app.timers.is_registered(_read_next_picture):
        bpy.app.timers.unregister(_read_next_picture)
    while _keymaps:
        km, kmi = _keymaps.pop()
        km.keymap_items.remove(kmi)
    while _draw_handles:
        bpy.types.SpaceView3D.draw_handler_remove(_draw_handles.pop(), "WINDOW")
    for c in reversed(CLASSES):
        bpy.utils.unregister_class(c)
    state.shown = False
    _cache.clear()
    pictures.clear()
