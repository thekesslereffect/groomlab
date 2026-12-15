# SPDX-License-Identifier: Apache-2.0
"""The groom library in Maya: the scene's grooms and scalps saved as assets, with a picture, and
brought into any scene. The library itself (its folders, names, tags, search, versions) is the
core's, every host's (groom_library.h): an asset is a groom file in a folder of its own under
Documents/GroomLab/grooms, or a folder the user added.

    from groomlab import library
    asset = library.save(["hair", "brows"], "Long Curls", tags=["curly"])
    library.save_scalp("head", "Base Head")
    library.add(asset.path, target="otherHead")["grooms"]
"""

import os
import re

from maya import cmds

import groomlab_core

from groomlab.base import ensure_plugin, no_undo, undo_chunk, _scalp_shape, _shape_of
from groomlab.paths import asset_folder, asset_name, portable_path, resolve_path

PICTURE_SIZE = 512
PICTURE_FOV = 35.0


def _transform(node):
    return cmds.listRelatives(node, parent=True, fullPath=True)[0] if cmds.nodeType(node) != "transform" \
        else cmds.ls(node, long=True)[0]


def _box(nodes):
    b = cmds.exactWorldBoundingBox(nodes)
    return tuple(b[:3]), tuple(b[3:])


# ---- Saving -------------------------------------------------------------------------------------

def _asset_groom_names(grooms):
    """The grooms' names in the asset: their short names (no group or namespace of this scene)."""
    names = []
    for groom in grooms:
        base = re.sub(r"\W", "_", _transform(groom).split("|")[-1].split(":")[-1]) or "groom"
        name, k = base, 2
        while name in names:
            name, k = "%s_%d" % (base, k), k + 1
        names.append(name)
    return names


def save(grooms, name="", tags=(), folder="", over="", picture=None, report=None):
    """Saves the scene's `grooms` (one, or several to keep together: hair, brows, lashes) as one asset
    named `name`, in the library folder `folder` (the user's), or in place of the asset `over` (its
    groom file), which is kept as the previous version. `picture`: an image file to show it by; None
    takes one (none without a viewport). The scene is left as it is, the grooms not linked to the
    asset. `report`, a list, gets what could not come along. Returns the GroomAsset."""
    from groomlab.files import export_groom
    ensure_plugin()
    grooms = [_shape_of(g, "groomLabShape") for g in ([grooms] if isinstance(grooms, str) else grooms)]
    if not grooms:
        raise ValueError("select a groom to save")
    for g in grooms:
        if not _scalp_shape(g):
            raise ValueError("%s has no scalp: connect one first" % _transform(g).split("|")[-1])
    staged = groomlab_core.begin_library_save(name, folder, over)
    try:
        for i, (groom, entry) in enumerate(zip(grooms, _asset_groom_names(grooms))):
            export_groom(groom, staged, guide_cache=False, driver_cache=False, merge=i > 0, name=entry)
        _picture_for(staged, picture, grooms)
        asset, warnings = groomlab_core.finish_library_save(staged, name, "groom", list(tags), over)
    except Exception:
        groomlab_core.cancel_library_save(staged)
        raise
    _warn(warnings, report)
    return asset


def save_scalp(mesh, name="", tags=(), folder="", over="", picture=None, report=None):
    """Saves a mesh of the scene as a scalp asset: the mesh alone, to start a groom on. Returns the
    GroomAsset."""
    from groomlab.files import export_groom
    from groomlab.groom import create_groom
    ensure_plugin()
    mesh = _shape_of(mesh, "mesh")
    staged = groomlab_core.begin_library_save(name, folder, over)
    selection = cmds.ls(selection=True, long=True) or []
    try:
        _picture_for(staged, picture, [], mesh)
        # A groom on it for as long as the file is written: the mesh as every groom file keeps one
        # (its faces, UVs, color sets). Out of the undo queue, and gone after.
        with no_undo():
            before = set(cmds.ls(long=True))
            modified = cmds.file(query=True, modified=True)
            try:
                groom = create_groom(scalp=mesh, name="groomLabLibraryScalp")
                export_groom(groom, staged, guide_cache=False, driver_cache=False, name="scalp")
            finally:
                made = [n for n in cmds.ls(long=True) if n not in before]
                for node in made:
                    if cmds.objExists(node):
                        cmds.delete(node)
                if selection:
                    cmds.select([s for s in selection if cmds.objExists(s)], noExpand=True)
                else:
                    cmds.select(clear=True)
                cmds.file(modified=modified)
        asset, warnings = groomlab_core.finish_library_save(staged, name, "scalp", list(tags), over)
    except Exception:
        groomlab_core.cancel_library_save(staged)
        raise
    _warn(warnings, report)
    return asset


def _warn(warnings, report):
    if report is not None:
        report.extend(warnings)
    for w in warnings:
        cmds.warning("GroomLab: library: %s" % w)


def _picture_for(groom_file, picture, grooms, mesh=None):
    """The asset's picture beside its groom file: `picture` copied, else one taken now."""
    target = groomlab_core.library_picture_path(groom_file)
    if picture:
        import shutil
        shutil.copyfile(picture, target)
        return
    try:
        take_picture(target, grooms, mesh)
    except RuntimeError as e:  # (an asset without its picture is still an asset)
        cmds.warning("GroomLab: library: no picture: %s" % e)


# ---- The picture --------------------------------------------------------------------------------

# The pictures' lights, turned from the camera (degrees about its x and y) and their intensity: a
# key over its shoulder, a fill from the other side, one from overhead and one from behind that
# give dark hair its shine (a weak one: the scalp shadows no hair, so it comes through the head,
# and a strong one shows as bands on short fur). The scene's own lights are in no picture: every asset is lit alike.
_PICTURE_LIGHTS = (((-35.0, -35.0), 1.4), ((-5.0, 50.0), 0.6), ((-100.0, 0.0), 1.0), ((-150.0, 25.0), 0.6))

_EDITOR_OFF = ("grid", "hud", "manipulators", "locators", "joints", "cameras", "lights", "nurbsCurves", "handles",
               "ikHandles", "deformers", "dimensions", "pivots", "selectionHiliteDisplay", "wireframeOnShaded", "xray",
               "jointXray", "activeComponentsXray", "imagePlane")


def _picture_lights(camera):
    """_PICTURE_LIGHTS as directional lights turned as `camera` (a transform) looks. Returns them."""
    made = []
    for (x, y), intensity in _PICTURE_LIGHTS:
        shape = cmds.directionalLight(intensity=intensity)
        light = cmds.listRelatives(shape, parent=True, fullPath=True)[0]
        made.append(light)
        cmds.matchTransform(light, camera, rotation=True)
        cmds.rotate(0, y, 0, light, relative=True, objectSpace=True)
        cmds.rotate(x, 0, 0, light, relative=True, objectSpace=True)
    return made


def take_picture(path, grooms=(), mesh=None, current_view=False):
    """A square PNG of `grooms` on their scalps (or of `mesh`) at `path`, drawn in the active viewport:
    they alone, lit and anti-aliased as GroomLab renders them, no grid, guides or selection, from
    the library's own view (the core's library_view, so every asset is seen alike), or with
    `current_view` the viewport's. The viewport, the selection and the undo queue come back as they
    were. Returns the path, None without a viewport (batch)."""
    from groomlab import groom as groom_module
    from groomlab import hardware2_render
    from groomlab import reference
    if cmds.about(batch=True):
        return None
    panel = reference.active_panel()
    if not panel:
        return None
    grooms = list(grooms)
    meshes = [mesh] if mesh else list(dict.fromkeys(s for s in (_scalp_shape(g) for g in grooms) if s))
    shown = [_transform(n) for n in grooms + meshes]
    editor = dict((flag, cmds.modelEditor(panel, query=True, **{flag: True})) for flag in _EDITOR_OFF)
    look = dict((flag, cmds.modelEditor(panel, query=True, **{flag: True}))
                for flag in ("displayAppearance", "displayTextures", "displayLights", "camera"))
    isolated = cmds.isolateSelect(panel, query=True, state=True)
    isolated_set = cmds.isolateSelect(panel, query=True, viewObjects=True) if isolated else None
    members = cmds.sets(isolated_set, query=True) or [] if isolated_set else []
    selection = cmds.ls(selection=True, long=True) or []
    modified = cmds.file(query=True, modified=True)
    pictured = cmds.ls(grooms, long=True) if grooms else []
    saved = hardware2_render._Saved()
    lights = []
    camera = None
    with no_undo():
        try:
            cmds.select(clear=True)
            # The hair as GroomLab renders it (lit and shaded, each strand its own width), not as the
            # viewport draws it to work on. What GroomLab draws is not isolated with the meshes: the
            # other grooms hidden.
            for g in cmds.ls(groom_module.list_grooms(), long=True) or []:
                for attr, value in (hardware2_render.GROOM_DISPLAY if g in pictured else
                                    [(a, False) for a in ("displayHair", "displayGuides", "displayTubes")]):
                    saved.set(g + "." + attr, value)
            saved.set("hardwareRenderingGlobals.multiSampleEnable", True)
            saved.set("hardwareRenderingGlobals.multiSampleCount", hardware2_render.QUALITY["final"])
            if not current_view:
                camera = cmds.camera(horizontalFilmAperture=1.0, verticalFilmAperture=1.0, filmFit="horizontal")
                empty = ((1.0, 1.0, 1.0), (-1.0, -1.0, -1.0))
                hair = _box(grooms) if grooms else empty
                scalp = _box(meshes) if meshes else hair
                eye, target, up = groomlab_core.library_view(hair[0], hair[1], scalp[0], scalp[1],
                                                             cmds.upAxis(query=True, axis=True).upper(), PICTURE_FOV)
                eye, target, up = [(v[0], v[1], v[2]) for v in (eye, target, up)]
                cmds.viewPlace(camera[0], eyePoint=eye, lookAt=target, upDirection=up)
                cmds.camera(camera[1], edit=True, horizontalFieldOfView=PICTURE_FOV)
                distance = sum((a - b) ** 2 for a, b in zip(eye, target)) ** 0.5
                cmds.setAttr(camera[1] + ".nearClipPlane", distance * 0.01)
                cmds.setAttr(camera[1] + ".farClipPlane", distance * 10.0)
                cmds.modelEditor(panel, edit=True, camera=camera[0])
            cmds.modelEditor(panel, edit=True, displayAppearance="smoothShaded", displayTextures=True, displayLights="selected",
                             **dict((flag, False) for flag in _EDITOR_OFF))
            cmds.isolateSelect(panel, state=False)
            cmds.isolateSelect(panel, state=True)
            lights = _picture_lights(cmds.ls(camera[0] if camera else look["camera"], long=True)[0])
            for node in shown + lights:
                cmds.isolateSelect(panel, addDagObject=node)
            cmds.select(lights)
            # Drawn once before: the strands at the render's density, and the self-shadowing from them.
            cmds.refresh(currentView=True, force=True)
            cmds.refresh(currentView=True, force=True)
            cmds.playblast(frame=[cmds.currentTime(query=True)], format="image", compression="png", viewer=False,
                           showOrnaments=False, percent=100, widthHeight=(PICTURE_SIZE * 2, PICTURE_SIZE * 2), editorPanelName=panel,
                           offScreen=True, forceOverwrite=True, completeFilename=path.replace("\\", "/"))
        finally:
            cmds.isolateSelect(panel, state=False)
            if isolated:
                cmds.isolateSelect(panel, state=True)
                for node in members:
                    cmds.isolateSelect(panel, addDagObject=node)
            cmds.modelEditor(panel, edit=True, displayAppearance=look["displayAppearance"],
                             displayTextures=look["displayTextures"], displayLights=look["displayLights"],
                             camera=look["camera"], **editor)
            cmds.delete(lights + ([camera[0]] if camera else []))
            saved.restore()
            cmds.select(clear=True)
            if selection:
                cmds.select(selection, noExpand=True)
            cmds.file(modified=modified)
    return path if os.path.isfile(path) and _halve(path) else None


def _halve(path):
    """The picture at `path`, drawn at twice its size, filtered down to it: each pixel four of the
    draw's (multisampled too), so the finest hairs are smooth lines."""
    from groomlab.ui.qt import QtCore, QtGui
    image = QtGui.QImage(path)
    if image.isNull():
        return False
    return image.scaled(PICTURE_SIZE, PICTURE_SIZE, QtCore.Qt.IgnoreAspectRatio, QtCore.Qt.SmoothTransformation).save(path, "PNG")


def new_picture(path, grooms=(), mesh=None):
    """The asset at `path` (its groom file) shown by the viewport as it is now."""
    target = groomlab_core.library_picture_path(path)
    if not take_picture(target, grooms, mesh, current_view=True):
        raise RuntimeError("no viewport to take the picture in")
    return groomlab_core.library_asset(path)


# ---- Bringing in --------------------------------------------------------------------------------

def target_mesh(selection=None):
    """The mesh a library groom goes on: a selected mesh, or the scalp of a selected groom; None."""
    from groomlab.base import selected_meshes
    from groomlab.groom import selected_grooms
    meshes = selected_meshes(selection)
    if meshes:
        return cmds.ls(meshes[0], long=True)[0]
    for groom in selected_grooms(selection):
        scalp = _scalp_shape(groom)
        if scalp:
            return cmds.ls(scalp, long=True)[0]
    return None


def add(path, target=None):
    """Brings the asset at `path` (its groom file) into the scene, every groom of it a new groom of its
    own, the scene's untouched. With `target`, a mesh, each goes on it: exactly when it is the
    mesh the groom was made on, fitted when it is another of about the same proportions
    (groomlab.transfer_groom by bounds, the size with it); a mesh of another shape (a whole body for
    a head) needs matching points: the groom comes in on its own scalp for the Transfer Groom
    window. Without `target`, on the asset's own scalp, one mesh for the grooms that share it.

    The maps and images are copied into the scene's folders and no groom is linked to the asset, so
    nothing done here changes the library. One undo step. Returns {"grooms": [...], "meshes": the
    meshes made, "placement": "own", "same", "bounds" or "markers", "target"}. A scalp asset: its
    mesh, selected ("grooms" empty)."""
    from groomlab.files import groom_file_info, import_groom
    from groomlab.transfer import transfer_groom
    ensure_plugin()
    path = os.path.abspath(path)
    asset = groomlab_core.library_asset(path)
    out = {"grooms": [], "meshes": [], "placement": "own", "target": None}
    with undo_chunk("add from library"):
        if asset.kind == "scalp":
            mesh = cmds.groomLabImportGroom(file=path, index=0, makeScalp=True,
                                            name=re.sub(r"\W", "_", asset.name) or "scalp")
            mesh = _transform(cmds.ls(mesh, long=True)[0])
            cmds.select(mesh)
            out["meshes"].append(mesh)
            return out
        target = cmds.ls(_shape_of(target, "mesh"), long=True)[0] if target else None
        names = groom_file_info(path).get("grooms") or [""]
        shared = groomlab_core.shared_groom_scalps(path)
        made = {}  # a groom's index -> the mesh made from its scalp
        rank = ("own", "same", "bounds", "markers")
        for index, entry in enumerate(names):
            name = re.sub(r"\W", "_", entry or "") or re.sub(r"\W", "_", asset.name) or "groom"
            same = bool(target) and not cmds.groomLabImportGroom(file=path, index=index, checkScalp=target)
            own = target if same else made.get(shared[index])
            groom = import_groom(path, scalp=own, name=name, caches=False, use_selection=False, index=index)
            cmds.setAttr(groom + ".groomFile", "", type="string")  # (Save to Groom File would write over the asset)
            _own_files(groom, os.path.dirname(path))
            placement = "same" if same else "own"
            if not same:
                own = cmds.ls(_scalp_shape(groom), long=True)[0]
                made.setdefault(shared[index], own)
                if target:
                    lo, hi = _box(_transform(own))
                    to_lo, to_hi = _box(_transform(target))
                    placement = groomlab_core.library_placement(False, lo, hi, to_lo, to_hi)
                    if placement == "bounds":
                        try:
                            transfer_groom(groom, target, method="bounds", fit_size=True)
                        except (RuntimeError, ValueError) as e:
                            cmds.warning("GroomLab: library: %s does not fit %s by itself: %s" % (name, target.split("|")[-1], e))
                            placement = "markers"
            out["grooms"].append(groom)
            if rank.index(placement) > rank.index(out["placement"]):
                out["placement"] = placement
        out["target"] = target
        # The scalps made only to fit from: gone once no groom is on them.
        used = set(cmds.ls([s for s in (_scalp_shape(g) for g in out["grooms"]) if s], long=True))
        for mesh in made.values():
            if mesh in used:
                out["meshes"].append(_transform(mesh))
            elif cmds.objExists(mesh):
                cmds.delete(_transform(mesh))
        cmds.select([_transform(g) for g in out["grooms"]])
    return out


def _own_files(groom, folder):
    """The images the graph reads from inside the asset's `folder`, copied into the scene's own
    masks folder: the groom stands without the library."""
    from groomlab import presets
    from groomlab.params import get_graph, set_graph
    graph = get_graph(groom)
    moved = {}
    for label, stored in presets.graph_files(graph) if graph else []:
        full = resolve_path(stored, groom)
        if full and groomlab_core.inside_folder(full, folder) and presets.file_exists(full):
            moved[label] = portable_path(groomlab_core.collect_file(full, asset_folder("masks") + "/" + asset_name(groom)))
    if moved:
        set_graph(groom, presets.with_graph_files(graph, moved))
