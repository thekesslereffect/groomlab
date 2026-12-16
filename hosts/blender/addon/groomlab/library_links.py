# SPDX-License-Identifier: GPL-3.0-or-later
"""Linked grooms in Blender (Maya's groomlab.library_links): a groom that follows its asset in the groom
library. The link, when the asset is newer and what an update makes are the core's, every host's
(groom_link.h), asked of the helper; here are the scene's objects and Blender's undo.

    made = library.add(context, path, target, linked=True)["grooms"]
    library_links.update(context)                    # the assets as they are in the library now
    library_links.make_local(made[0])                # a groom of its own again
    library_links.edit_original(context, path)       # the asset itself, beside the scene's grooms
    library_links.save_original(path)                # back into the library
    library_links.close_original(path)

The link is the scalp object's groomlab_tools.library_link (the .blend keeps it), written into .groom
files too. The helper refuses edits of a linked groom's hair; its Controls are the scene's to set."""

import contextlib
import os
import shutil
import tempfile

import bpy
import numpy as np

from . import groom, library, process
from .helper_client import HelperError

# The groom as it was at a link's text, for Blender's undo of an update: (uid, link) -> tools.keep_state's.
_versions = {}


def link_text(scalp):
    return scalp.groomlab_tools.library_link


def set_link(scalp, text):
    """The groom linked as `text` (the helper's library_link) says; "" cuts the link."""
    scalp.groomlab_tools.library_link = text
    groom.ensure(scalp)  # (the helper has it too)


def infos(texts):
    """What each link says now: {"state": "" (none), "current", "update" (the asset was saved since),
    "missing" (it is not in the library) or "editing", "name", "asset" (its file), "groom", "refusal"}."""
    texts = list(texts)
    if not texts:
        return []
    process.client()
    return process.call("library_link_info", links=texts)["links"]


def info(scalp):
    return infos([link_text(scalp)])[0]


def linked_grooms(state=None):
    """The grooms with a link (in `state`), each with its info: [(scalp, info)]."""
    found = [s for s in groom.scalps() if link_text(s)]
    return [(s, i) for s, i in zip(found, infos(link_text(s) for s in found)) if state is None or i["state"] == state]


def refuse(scalp):
    """Raises HelperError when the groom's hair is not edited here."""
    why = info(scalp)["refusal"] if link_text(scalp) else ""
    if why:
        raise HelperError("linked", why)


@contextlib.contextmanager
def editable(scalp):
    """The helper takes edits of the linked groom meanwhile (its own: a transfer)."""
    link = link_text(scalp)
    if not link:
        yield
        return
    set_link(scalp, "")
    try:
        yield
    finally:
        set_link(scalp, link)


# ---- Following ----------------------------------------------------------------------------------

def update(context, scalps=None, report=None):
    """Each of `scalps` (None: every linked groom with a newer version) as its asset is in the library
    now, on the same mesh, where and as it was put there, its name and the Controls set here kept.
    `report`, a list, gets what could not come along. Returns the grooms updated."""
    scalps = [s for s, _ in linked_grooms("update")] if scalps is None else list(scalps)
    for scalp in scalps:
        _update(context, scalp, report)
    return scalps


def _update(context, scalp, report):
    from . import graph, graph_tree, tools
    was = link_text(scalp)
    uid = scalp.groomlab.uid
    before = tools.keep_state(scalp)
    root = groom.asset_folder() or groom.temp_root()
    name = groom._file_safe(scalp.name)
    folder = tempfile.mkdtemp(prefix="groomlab_link_")
    try:
        now, new = os.path.join(folder, "now.groom"), os.path.join(folder, "new.groom")
        groom.save_groom(scalp, now, merge=False)
        done = process.call("library_link_update", path=now, to=new, masks="%s/masks/%s" % (root, name), files="%s/files/%s" % (root, name))
        kept = scalp.groomlab.groom_name
        groom.load_groom(context, new, scalp, 0)
        scalp.groomlab.groom_name = kept
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    graph_tree.mark_replaced(scalp)
    graph.refresh(scalp)
    after = tools.keep_state(scalp)
    if before is not None and after is not None:
        _versions[(uid, was)], _versions[(uid, link_text(scalp))] = before, after
    for w in done.get("warnings") or []:
        print("GroomLab: library: %s" % w)
        if report is not None:
            report.append(w)


def make_local(scalp):
    """The link cut: the groom stays as it is, and is edited here as any other."""
    set_link(scalp, "")


def transferred(scalp, arrays, args):
    """The link a linked groom has once `transfer` (its `args`) moved it onto the mesh of `arrays`; "" for
    a groom of its own. Raises HelperError, saying what to do instead, when an update could not do it again."""
    if not link_text(scalp) or not info(scalp)["refusal"]:
        return ""
    folder = tempfile.mkdtemp(prefix="groomlab_link_")
    try:
        now = os.path.join(folder, "now.groom")
        groom.save_groom(scalp, now, merge=False)
        more = {"markers": args["markers"]} if args.get("markers") is not None else {}
        return process.call("library_link_moved", path=now, method=args.get("method") or ("bounds" if args.get("fit") else "closest"),
                            keepLengths=args["keepLengths"], fitSize=args["fitSize"], space=groom.space_of(groom.scene_of(scalp)),
                            **more, **process.client().put(**arrays))["link"]
    finally:
        shutil.rmtree(folder, ignore_errors=True)


# ---- Its original -------------------------------------------------------------------------------

def original_grooms(path):
    """The grooms brought in to change the asset at `path`, and those made since on their meshes."""
    path = library.asset(path)["path"]
    editing = [s for s, found in linked_grooms("editing") if found["asset"] == path]
    meshes = list(dict.fromkeys(library._shown_by(s) for s in editing))
    more = [c for m in meshes for c in [m] + list(m.children) if groom.is_groom(c) and c not in editing and not link_text(c)]
    return editing + more


def _world_box(objects):
    corners = [np.array(o.matrix_world) @ np.append(np.array(c), 1.0) for o in objects for c in o.bound_box]
    return np.min(corners, axis=0)[:3], np.max(corners, axis=0)[:3]


def edit_original(context, path):
    """Edit Original: the asset at `path` in the scene to change it, its grooms on its own scalp, set
    down beside what is there. Already there: those. Returns the grooms."""
    found = library.asset(path)
    if found["kind"] == "scalp":
        raise HelperError("state", "%s is a scalp: add it to the scene, change it, then Save Selected Over It" % found["name"])
    here = original_grooms(found["path"])
    if here:
        library._done(context, {"grooms": here, "meshes": [library._shown_by(here[0])]})
        return here
    shown = [o for o in context.view_layer.objects if o.type == "MESH" and o.visible_get()]
    box = _world_box(shown) if shown else None
    made = library.add(context, found["path"])
    for part, scalp in zip(library.plan(found["path"])["grooms"], made["grooms"]):
        set_link(scalp, process.call("library_link", path=found["path"], index=part["index"], way="own", editing=True)["link"])
    if box is not None:
        own = _world_box(made["meshes"])
        aside = float(box[1][0] - own[0][0] + 0.15 * (own[1][0] - own[0][0]))
        for mesh in made["meshes"]:
            mesh.location.x += aside
        context.view_layer.update()
    return made["grooms"]


def save_original(path, report=None):
    """Save to Library: the grooms edit_original brought in (and any made since on their mesh) in place
    of the asset at `path`, with a new picture; the version there is kept. They stay in the scene to go
    on. Returns the asset."""
    found = library.asset(path)
    scalps = original_grooms(found["path"])
    if not scalps:
        raise HelperError("state", "%s is not open to edit: Edit Original first" % found["name"])
    names = [(info(s)["groom"] if link_text(s) else "") or groom.groom_entry_name(s) for s in scalps]
    done = library.save(scalps, over=found["path"], names=names, report=report)
    for i, scalp in enumerate(scalps):
        set_link(scalp, process.call("library_link", path=done["path"], index=i, way="own", editing=True)["link"])
    return done


def close_original(path):
    """The grooms edit_original brought in gone from the scene, with their meshes."""
    scalps = original_grooms(path)
    for scalp in sorted(scalps, key=lambda s: s.parent not in scalps):  # (what hangs on another first)
        library._drop(scalp)
    groom._redraw()


# ---- Undo ---------------------------------------------------------------------------------------

@bpy.app.handlers.persistent
def _after_undo(*_args):
    """Blender's undo or redo of an update put the link back as it was: the groom too (opening a groom
    starts GroomLab's own history anew, which can't take it back)."""
    from . import tools
    for scalp in groom.scalps():
        rt = groom.runtime_if_any(scalp)
        link = link_text(scalp)
        if rt is None or rt.session is None or rt.link == link or rt.generation != process.generation() or not process.running():
            continue
        uid = scalp.groomlab.uid
        version = _versions.get((uid, link))
        try:
            if version is not None and (uid, rt.link) in _versions:
                tools.put_state(scalp, rt, version)
                rt.link = None
            groom.ensure(scalp)
            groom.mark(scalp, "eval")
        except HelperError as e:
            print("GroomLab: the groom of %s did not follow the undo: %s" % (scalp.name, e.message))


@bpy.app.handlers.persistent
def _on_load(*_args):
    _versions.clear()


def register():
    for handlers in (bpy.app.handlers.undo_post, bpy.app.handlers.redo_post):
        handlers.insert(0, _after_undo)  # (before the graph's and the tools': they go on from it)
    bpy.app.handlers.load_post.append(_on_load)


def unregister():
    for handlers, fn in ((bpy.app.handlers.undo_post, _after_undo), (bpy.app.handlers.redo_post, _after_undo),
                         (bpy.app.handlers.load_post, _on_load)):
        if fn in handlers:
            handlers.remove(fn)
