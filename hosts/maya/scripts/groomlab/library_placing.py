# SPDX-License-Identifier: Apache-2.0
"""A library groom set down by hand on a mesh: eyebrows, a beard, a tail, a patch of fur. The
gestures and where the groom goes are the core's, every host's (groom_placing.h); this is the
scene side: the groom itself follows the pointer over the mesh, at its size, on a hidden scalp of its
own, and Done puts it on the mesh as a groom of its own (one undo step).

    from groomlab import library_placing
    library_placing.start(asset.path, "head")          # then the mouse: groomLabPlaceGroomCtx
    library_placing.active().finish()

    library_placing.place(asset.path, "head", point=(3, 12, 8), turn=10, mirror=True)["grooms"]
"""

import os
import shutil
import tempfile
import time

from maya import cmds

import groomlab_core

from groomlab import library
from groomlab.base import ensure_plugin, no_undo, undo_chunk, _scalp_shape, _shape_of
from groomlab.library import _own_files, _transform, target_surface

CONTEXT = "groomLabPlaceGroomContext"
SLOW = 0.12  # seconds a move may take before the groom is shown thinner while it moves

_active = None
_in_event = False  # the viewport tool is calling (event)


def active():
    """The placing under way (a Placing), or None."""
    return _active


def _up_axis():
    return cmds.upAxis(query=True, axis=True).upper()


# ---- The grooms of a file on their own scalps ---------------------------------------------------

def _bring(path, fallback, in_place, suffix=""):
    """Every groom of the file, by its number in it, on a mesh made from its own scalp (one for those that share it), at the
    origin as saved, named as the core's plan names them (`fallback`: one without a name) and
    `suffix`. Returns ([(number, groom)], those meshes' transforms). `in_place`: images read where they are."""
    from groomlab.files import import_groom
    from groomlab.groom import clear_rest_mesh
    scalps, grooms = {}, []
    for part in groomlab_core.plan_library_asset(path, fallback=fallback).grooms:
        groom = import_groom(path, scalp=scalps.get(part.scalp), name=part.name + suffix, caches=False, use_selection=False,
                             index=part.index, in_place=in_place)
        cmds.setAttr(groom + ".groomFile", "", type="string")  # (Save to Groom File would write over the asset)
        # Its size is read off the scalp as it lies: the rest pose stays behind when the scalp is moved.
        clear_rest_mesh(groom)
        scalps.setdefault(part.scalp, cmds.ls(_scalp_shape(groom), long=True)[0])
        grooms.append((part.index, groom))
    return grooms, [_transform(s) for s in dict.fromkeys(scalps.values())]


class _Side(object):
    """The asset, or its mirrored copy, shown in the scene while it is placed."""

    def __init__(self, path, name):
        before = set(cmds.ls(long=True))
        self.path = path
        grooms, self.scalps = _bring(path, name, in_place=True, suffix="_placing")
        self.grooms = [g for _, g in grooms]
        self.nodes = [n for n in cmds.ls(long=True) if n not in before]
        self.density = dict((g, cmds.getAttr(g + ".previewDensity")) for g in self.grooms)
        from maya.api import OpenMaya as om
        for node in self.nodes:  # (a scene saved meanwhile does not keep them)
            sel = om.MSelectionList()
            sel.add(node)
            om.MFnDependencyNode(sel.getDependNode(0)).setDoNotWrite(True)
        for scalp in self.scalps:
            cmds.hide(scalp)
        self.show(False)

    def alive(self):
        return all(cmds.objExists(n) for n in self.grooms + self.scalps)

    def show(self, on):
        for g in self.grooms:
            cmds.setAttr(_transform(g) + ".visibility", on)

    def move(self, pose):
        matrix = groomlab_core.similarity_matrix(pose)
        for scalp in self.scalps:
            cmds.xform(scalp, matrix=matrix, worldSpace=True)

    def thin(self, share):
        for g, density in self.density.items():
            cmds.setAttr(g + ".previewDensity", density * share)

    def drop(self):
        for node in self.nodes:
            if cmds.objExists(node):
                cmds.delete(node)


# ---- Placing ------------------------------------------------------------------------------------

class Placing(object):
    """The asset at `path` being placed on mesh `target`. `changed` is called after it moved, `ended`
    with what was made (add()'s dict) or None when it was canceled. `linked`: the grooms it makes follow
    the asset (library_links)."""

    def __init__(self, path, target, changed=None, ended=None, linked=False):
        ensure_plugin()
        self.linked = linked
        self.path = os.path.abspath(path)
        self.asset = groomlab_core.library_asset(self.path)
        self.target = cmds.ls(_shape_of(target, "mesh"), long=True)[0]
        self.changed, self.ended = changed, ended
        self.core = groomlab_core.GroomPlacing(self.path, target_surface(self.target), _up_axis())
        self.tool_on = False
        self._folder = None
        self._share = 1.0
        self._selection = cmds.ls(selection=True, long=True) or []
        with no_undo(), _unmodified():
            self.sides = [_Side(self.path, self._name())]
            cmds.select(clear=True)

    placer = property(lambda self: self.core.placer, doc="The gestures' state: turn, size, down, on_mesh, anchor.")
    mirror = property(lambda self: self.core.mirror, doc="Whether its mirrored copy goes on the other side too.")

    @property
    def in_place(self):
        """It lies where it goes by itself: Done adds it as library.add does (strand for strand, or fitted)."""
        return self.core.way() != "hand"

    def _name(self):
        return self.asset.name

    def alive(self):
        return cmds.objExists(self.target) and all(s.alive() for s in self.sides)

    def fit(self):
        """Set down where the asset's own place is on the mesh it was made on, or on one of about the same
        proportions (brows of one head on another), to adjust from there; left to follow the pointer on any
        other."""
        if not self.core.fit():
            return False
        self.refresh()
        return True

    def put(self, point, normal=None):
        """Set down on the mesh at `point` (its nearest), facing `normal` (the mesh's way out there)."""
        self.core.put(point, normal)
        self.refresh()

    def set_turn(self, degrees):
        self.placer.turn = degrees
        self.refresh()

    def set_size(self, size):
        self.placer.size = size
        self.refresh()

    def _mirrored_path(self):
        if self._folder is None:
            self._folder = tempfile.mkdtemp(prefix="groomlab_mirrored_")
            path = os.path.join(self._folder, os.path.basename(self.path))
            for warning in groomlab_core.write_mirrored_groom_file(self.path, path):
                cmds.warning("GroomLab: library: %s" % warning)
        return os.path.join(self._folder, os.path.basename(self.path))

    def set_mirror(self, on):
        """Its mirrored copy on the other side of the mesh too."""
        self.core.mirror = bool(on)
        with no_undo(), _unmodified():
            if on and len(self.sides) == 1:
                self.sides.append(_Side(self._mirrored_path(), self._name()))
                self.sides[1].thin(self._share)
                cmds.select(clear=True)
        self.refresh()

    def spots(self):
        """Where the asset lies now, and its mirrored copy when there is one (GroomPlacing.Spot each)."""
        return self.core.spots()

    def refresh(self):
        """The grooms where they are placed now."""
        if self.placer.on_mesh:
            with no_undo(), _unmodified():
                began = time.time()
                for side, spot in zip(self.sides, self.spots()):
                    side.move(spot.pose)
                    side.show(True)
                    for g in side.grooms:
                        cmds.getAttr(g + ".outStrandCount")  # (grown now: what a move takes)
                for side in self.sides[1 if not self.mirror else 2:]:
                    side.show(False)
                took = time.time() - began
                if took > SLOW and self._share > 0.05:
                    self._share = max(0.05, self._share * SLOW / took)
                    for side in self.sides:
                        side.thin(self._share)
            self._rings()
        if self.changed:
            self.changed(self)

    def _rings(self):
        if not self.tool_on:
            return
        numbers = []
        for spot in self.spots():
            numbers += [spot.point[k] for k in range(3)] + [spot.normal[k] for k in range(3)] + [spot.radius]
        cmds.groomLabPlaceGroomCtx(CONTEXT, edit=True, rings=" ".join("%.6g" % n for n in numbers))

    # ---- The mouse

    def mouse(self, kind, x, y, how):
        """The pointer at pixel (x, y) of the active view (y up)."""
        from groomlab.transfer import view_ray
        from maya.api import OpenMayaUI as omui
        ray = view_ray(omui.M3dView.active3dView(), x, y) if kind != "release" else None
        if kind == "hover":
            moved = self.core.hover(*ray)
        elif kind == "press":
            moved = self.core.press(how, x, y, *ray)
        elif kind == "drag":
            moved = self.core.drag(x, y, *ray)
        else:
            self.core.release()
            moved = False
        if moved:
            self.refresh()

    def start_tool(self):
        if not cmds.contextInfo(CONTEXT, exists=True):
            cmds.groomLabPlaceGroomCtx(CONTEXT)
        cmds.setToolTo(CONTEXT)
        self.tool_on = True
        self.refresh()

    # ---- Ending

    def finish(self):
        """Done: the groom on the mesh, with its mirrored copy: as library.add puts it there while it was not
        moved, else from where it lies. Returns library.add's dict."""
        if not self.placer.on_mesh:
            raise ValueError("click on the mesh to set the groom down first")
        spots = self.spots()
        sides = list(zip([self.path] + ([self._mirrored_path()] if self.mirror else []), spots, (False, True)))
        in_place = self.in_place
        self._drop()
        made = None
        try:
            with undo_chunk("place from library"):
                made = library.add(self.path, self.target, linked=self.linked) if in_place else None
                if not in_place or self.mirror:
                    made = _settle(self.asset, sides[1:] if in_place else sides, self.target, self.linked, made)
        finally:
            self._clean()
            if self.ended:
                self.ended(made)
        return made

    def cancel(self):
        self._drop()
        self._clean()
        with no_undo():
            kept = [n for n in self._selection if cmds.objExists(n)]
            if kept:
                cmds.select(kept, noExpand=True)
        if self.ended:
            self.ended(None)

    def _drop(self):
        """The grooms shown while placing gone, the tool put away."""
        global _active
        if _active is self:
            _active = None
        if not cmds.about(batch=True) and cmds.currentCtx() == CONTEXT:
            cmds.setToolTo("selectSuperContext")
        self.tool_on = False
        with no_undo(), _unmodified():
            for side in self.sides:
                side.drop()

    def _clean(self):
        if self._folder:
            shutil.rmtree(self._folder, ignore_errors=True)
            self._folder = None


class _unmodified(object):
    """The scene's modified mark left as it was: what is shown while placing is no change of it. Not from
    inside the tool's own events: setting the mark makes Maya put the tool away and take it up again, and
    the drag under way is lost. Moved with the mouse, a saved scene counts as changed."""

    def __enter__(self):
        self.was = cmds.file(query=True, modified=True)

    def __exit__(self, *_):
        if not self.was and not _in_event:
            cmds.file(modified=False)


def _settle(asset, sides, target, linked=False, made=None):
    """The grooms of each side (file, spot, whether it is the mirrored copy) moved to its spot and put on
    `target`, one undo step. `made`: what was added before, to go on with."""
    from groomlab import library_links
    from groomlab.transfer import transfer_groom
    out = made or {"grooms": [], "meshes": [], "placement": "hand", "target": target}
    surface = target_surface(target) if linked else None
    with undo_chunk("place from library"):
        for path, spot, mirrored in sides:
            grooms, scalps = _bring(path, groomlab_core.mirrored_side_name(asset.name) if mirrored else asset.name, in_place=False)
            for scalp in scalps:
                cmds.xform(scalp, matrix=groomlab_core.similarity_matrix(spot.pose), worldSpace=True)
            for index, groom in grooms:
                _own_files(groom, os.path.dirname(asset.path))
                transfer_groom(groom, target, method="closest", patch=spot.radius, facing=[spot.facing[k] for k in range(3)])
                if linked:
                    library_links.set_link(groom, groomlab_core.library_link_by_hand(asset.path, index, spot, surface, mirrored, _up_axis()))
            cmds.delete(scalps)
            out["grooms"] += [g for _, g in grooms]
        cmds.select([_transform(g) for g in out["grooms"]])
    return out


def start(path, target, changed=None, ended=None, linked=False):
    """Starts placing the asset at `path` on mesh `target` with the mouse: it lies in its place on the
    mesh it was made on and on one alike, else it follows the pointer and a click sets it down; then a drag
    moves it, Ctrl+drag turns it, Shift+drag sizes it, Enter is done and Esc cancels. Returns the Placing."""
    global _active
    if _active is not None:
        _active.cancel()
    placing = Placing(path, target, changed, ended, linked)
    _active = placing
    _watch_scene()
    placing.fit()
    if not cmds.about(batch=True):
        placing.start_tool()
    return placing


def place(path, target, point, normal=None, turn=0.0, size=1.0, mirror=False, linked=False):
    """The asset at `path` set down on mesh `target` at `point` (world space; the mesh's nearest),
    turned `turn` degrees about the mesh's way out there (counter-clockwise seen from outside), `size` times
    its own size, with a mirrored copy on the other side with `mirror`: a groom of its own each, or
    with `linked` one that follows the asset (library_links). One undo step. Returns library.add's dict."""
    placing = Placing(path, target, linked=linked)
    try:
        placing.core.mirror = bool(mirror)
        placing.placer.turn, placing.placer.size = turn, size
        placing.core.put(point, normal)
        return placing.finish()
    except Exception:
        placing._drop()
        placing._clean()
        raise


def event(kind, x=0, y=0, how="move"):
    """What the viewport tool sends (groomLabPlaceGroomCtx)."""
    global _in_event
    was, _in_event = _in_event, True
    try:
        _event(kind, x, y, how)
    finally:
        _in_event = was


def _event(kind, x, y, how):
    placing = _active
    if placing is None:
        return
    if not placing.alive():  # (the mesh deleted, the step before undone)
        cmds.evalDeferred(placing.cancel)
        return
    if kind in ("on", "off"):  # (Maya puts a tool away and takes it up again by itself now and then)
        placing.tool_on = kind == "on"
        if placing.tool_on:
            placing._rings()
        if placing.changed:
            placing.changed(placing)
    elif kind in ("done", "cancel"):  # (once the tool's own callback is over: it is put away)
        cmds.evalDeferred(lambda: _end(placing, kind))
    else:
        placing.mouse(kind, x, y, how)


def _end(placing, kind):
    if _active is not placing:
        return
    if kind == "cancel":
        placing.cancel()
        return
    try:
        placing.finish()
    except (RuntimeError, ValueError) as e:
        cmds.warning("GroomLab: library: %s" % e)


_jobs = []


def _watch_scene():
    """A new scene ends the placing (its nodes went with the old one). Once per session."""
    if _jobs or cmds.about(batch=True):
        return

    def gone():
        global _active
        placing = _active
        if placing is None or placing.alive():  # (said once Maya is idle: this one may be of the new scene)
            return
        _active = None
        placing._clean()
        if placing.ended:
            placing.ended(None)
    _jobs.append(cmds.scriptJob(event=["deleteAll", gone], protected=True))
