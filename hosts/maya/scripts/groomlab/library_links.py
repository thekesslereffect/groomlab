# SPDX-License-Identifier: Apache-2.0
"""Linked grooms in Maya: a groom that follows its asset in the groom library. The link, when the
asset is newer and what an update makes are the core's, every host's (groom_link.h); here are the
scene's nodes. The link is the groom's libraryLink attribute, written into .groom files too.

    from groomlab import library, library_links
    groom = library.add(asset.path, target="head", linked=True)["grooms"][0]
    library_links.info(groom)["state"]         # "current", "update", "missing", "editing" or ""
    library_links.update([groom])              # the asset as it is in the library now
    library_links.make_local(groom)            # a groom of its own again

    grooms = library_links.edit_original(asset.path)   # the asset itself, beside the scene's grooms
    library_links.save_original(asset.path)            # back into the library
    library_links.close_original(asset.path)

A linked groom's hair is not edited in the scene (its data is locked); its Controls are."""

import contextlib
import os
import shutil
import tempfile

from maya import cmds

import groomlab_core

from groomlab.base import ensure_plugin, no_undo, undo_chunk, _scalp_shape
from groomlab.library import _box, _transform, _warn
from groomlab.paths import asset_folder, asset_name, portable_path

# What the asset has a say in: Maya refuses any edit of these while the groom is linked.
_LOCKED = ("graph", "guideData", "partData", "flowData", "correctiveData", "sculptData", "scalpMaps")


def link_text(groom):
    return cmds.getAttr(groom + ".libraryLink") or ""


def set_link(groom, text):
    """The groom linked as `text` (the core's library_link...) says; "" cuts the link."""
    if cmds.getAttr(groom + ".libraryLink", lock=True):
        cmds.setAttr(groom + ".libraryLink", lock=False)
    cmds.setAttr(groom + ".libraryLink", text, type="string")
    _lock(groom, bool(text) and groomlab_core.library_link_info(text)["state"] != "editing")


def _lock(groom, on):
    for attr in _LOCKED:
        if cmds.getAttr(groom + "." + attr, lock=True) != on:
            cmds.setAttr(groom + "." + attr, lock=on)


def info(groom):
    """{"state": "" (a groom of its own), "current", "update" (the asset was saved since), "missing" (it
    is not in the library) or "editing", "name" (the asset's), "asset" (its groom file), "groom" (which
    of its grooms), "refusal"}."""
    return groomlab_core.library_link_info(link_text(groom))


def linked_grooms(state=None):
    """The scene's grooms with a link (in `state`), each with its info: [(groom, info)]."""
    from groomlab.groom import list_grooms
    out = []
    for groom in cmds.ls(list_grooms(), long=True) or []:
        if not link_text(groom):
            continue
        found = info(groom)
        if state is None or found["state"] == state:
            out.append((groom, found))
    return out


# ---- Following ----------------------------------------------------------------------------------

def update(grooms=None, report=None):
    """Each of `grooms` (None: every linked groom with a newer version) as its asset is in the library
    now, on the same mesh, where and as it was put there: the same node, with its name, materials and
    the Controls set here. One undo step. `report`, a list, gets what could not come along. Returns
    the grooms updated."""
    ensure_plugin()
    if grooms is None:
        grooms = [g for g, _ in linked_grooms("update")]
    grooms = [grooms] if isinstance(grooms, str) else list(grooms)
    with undo_chunk("update from library"):
        for groom in grooms:
            _update(groom, report)
    return grooms


def _update(groom, report):
    from groomlab.files import export_groom, reload_groom
    name = asset_name(groom)
    was_file = cmds.getAttr(groom + ".groomFile") or ""
    folder = tempfile.mkdtemp(prefix="groomlab_link_")
    try:
        now, new = os.path.join(folder, "now.groom"), os.path.join(folder, "new.groom")
        export_groom(groom, now, guide_cache=False, driver_cache=False, name=name)
        link, warnings = groomlab_core.update_linked_groom(now, new, asset_folder("masks") + "/" + name,
                                                           asset_folder("files") + "/" + name)
        _lock(groom, False)
        try:
            reload_groom(groom, new)
            _portable_files(groom)
        finally:
            cmds.setAttr(groom + ".groomFile", was_file, type="string")  # (its own file, not the one it was read from)
            _lock(groom, True)
        set_link(groom, link)
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    _warn(warnings, report)


def _portable_files(groom):
    """The files the graph reads named from the scene, as every groom's are."""
    from groomlab import presets
    from groomlab.params import get_graph, set_graph
    graph = get_graph(groom)
    moved = dict((label, portable_path(stored)) for label, stored in presets.graph_files(graph)
                 if os.path.isabs(stored) and portable_path(stored) != stored)
    if moved:
        set_graph(groom, presets.with_graph_files(graph, moved))


def make_local(groom):
    """The link cut: the groom stays as it is, and is edited here as any other."""
    with undo_chunk("make local"):
        set_link(groom, "")


def transferred_link(groom, mesh, method, markers, keep_lengths, fit_size):
    """The link a linked groom has once it is moved to `mesh` (transfer_groom asks before it
    moves it). Raises ValueError, saying what to do instead, for a move an update could not repeat."""
    from groomlab.files import export_groom
    from groomlab.library import target_surface
    folder = tempfile.mkdtemp(prefix="groomlab_link_")
    try:
        now = os.path.join(folder, "now.groom")
        export_groom(groom, now, guide_cache=False, driver_cache=False, name=asset_name(groom))
        return groomlab_core.moved_library_link(now, method, markers or "", bool(keep_lengths), bool(fit_size), target_surface(mesh))
    finally:
        shutil.rmtree(folder, ignore_errors=True)


@contextlib.contextmanager
def moving(groom, link):
    """Its data open to the move between, and `link` its link after it ("": a groom without one)."""
    if not link:
        yield
        return
    _lock(groom, False)
    was = link_text(groom)
    cmds.setAttr(groom + ".libraryLink", "", type="string")  # (the commands refuse a linked groom)
    try:
        yield
        was = link
    finally:
        set_link(groom, was)


# ---- Its original -------------------------------------------------------------------------------

def original_grooms(path):
    """The grooms brought in to change the asset at `path`, and those made since on their scalps."""
    from groomlab.groom import list_grooms
    path = groomlab_core.library_asset(os.path.abspath(path)).path
    editing = [g for g, found in linked_grooms("editing") if found["asset"] == path]
    scalps = set(cmds.ls([s for s in (_scalp_shape(g) for g in editing) if s], long=True))
    more = [g for g in cmds.ls(list_grooms(), long=True) or [] if g not in editing and not link_text(g)
            and cmds.ls(_scalp_shape(g) or [], long=True)[:1] and cmds.ls(_scalp_shape(g), long=True)[0] in scalps]
    return editing + more


def _scalp_transforms(grooms):
    return [_transform(s) for s in dict.fromkeys(cmds.ls([s for s in (_scalp_shape(g) for g in grooms) if s], long=True))]


def edit_original(path):
    """Edit Original: the asset at `path` in the scene to change it, its grooms on its own scalp, set
    down beside what is there. Already there: those. Returns the grooms, selected."""
    from groomlab import library
    ensure_plugin()
    asset = groomlab_core.library_asset(os.path.abspath(path))
    if asset.kind == "scalp":
        raise ValueError("%s is a scalp: add it to the scene, change it, then Save Selected Over It" % asset.name)
    here = original_grooms(asset.path)
    if here:
        cmds.select([_transform(g) for g in here])
        return here
    shown = [n for n in cmds.ls(type=("mesh", "groomLabShape"), long=True, noIntermediate=True, visible=True) or []]
    with undo_chunk("edit original"):
        made = library.add(asset.path)
        for part, groom in zip(library.plan(asset.path).grooms, made["grooms"]):
            set_link(groom, groomlab_core.library_link(asset.path, part.index, "own", editing=True))
        if shown:
            (lo, hi), (own_lo, own_hi) = _box(shown), _box(made["meshes"] + made["grooms"])
            aside = hi[0] - own_lo[0] + 0.15 * (own_hi[0] - own_lo[0])
            for scalp in made["meshes"]:
                cmds.move(aside, 0, 0, scalp, relative=True, worldSpace=True)
        cmds.select([_transform(g) for g in made["grooms"]])
    return made["grooms"]


def save_original(path, report=None):
    """Save to Library: the grooms edit_original brought in (and any made since on their scalp) in place
    of the asset at `path`, with a new picture; the version there is kept. They stay in the scene to
    go on. Every scene with a groom linked to it has an update. Returns the GroomAsset."""
    from groomlab import library
    asset = groomlab_core.library_asset(os.path.abspath(path))
    grooms = original_grooms(asset.path)
    if not grooms:
        raise ValueError("%s is not open to edit: Edit Original first" % asset.name)
    names = []
    for groom in grooms:  # (the names its linked grooms know them by, whatever this scene had to call them)
        names.append((groomlab_core.library_link_info(link_text(groom))["groom"] if link_text(groom) else "") or _transform(groom).split("|")[-1])
    names = groomlab_core.library_groom_names(names)
    # Where its own scalp was saved, for as long as it is written: the scene's place is not the asset's.
    scalps = _scalp_transforms(grooms)
    was = [cmds.xform(s, query=True, matrix=True, worldSpace=True) for s in scalps]
    modified = cmds.file(query=True, modified=True)
    with no_undo():
        try:
            for s in scalps:
                cmds.xform(s, matrix=(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1), worldSpace=True)
            done = library.save(grooms, over=asset.path, names=names, report=report)
        finally:
            for s, matrix in zip(scalps, was):
                cmds.xform(s, matrix=matrix, worldSpace=True)
            cmds.file(modified=modified)
    with undo_chunk("save to library"):
        for i, groom in enumerate(grooms):
            set_link(groom, groomlab_core.library_link(done.path, i, "own", editing=True))
    return done


def close_original(path):
    """The grooms edit_original brought in gone from the scene, with their scalps. One undo step."""
    grooms = original_grooms(path)
    scalps = _scalp_transforms(grooms)
    with undo_chunk("close original"):
        for groom in grooms:
            cmds.delete(_transform(groom))
        for scalp in scalps:
            if cmds.objExists(scalp):
                cmds.delete(scalp)
