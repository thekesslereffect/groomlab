# SPDX-License-Identifier: Apache-2.0
"""A library groom set down by hand on a mesh: eyebrows, a beard, a tail, a patch of fur. The
gestures and where the groom goes are the core's, every host's (patch_placement.h); this is the
scene side: the groom itself follows the pointer over the mesh, at its size, on a hidden scalp of its
own, and Done puts it on the mesh as a groom of its own (one undo step).

    from groomlab import library_placing
    library_placing.start(asset.path, "head")          # then the mouse: groomLabPlaceGroomCtx
    library_placing.active().finish()

    library_placing.place(asset.path, "head", point=(3, 12, 8), turn=10, mirror=True)["grooms"]
"""

import os
import re
import shutil
import tempfile
import time

from maya import cmds

import groomlab_core

from groomlab.base import ensure_plugin, no_undo, undo_chunk, _original_shape, _scalp_shape, _shape_of
from groomlab.library import _box, _own_files, _transform

CONTEXT = "groomLabPlaceGroomContext"
SLOW = 0.12  # seconds a move may take before the groom is shown thinner while it moves

_active = None


def active():
    """The placing under way (a Placing), or None."""
    return _active


def _up_axis():
    return cmds.upAxis(query=True, axis=True).upper()


def target_surface(mesh):
    """The mesh now, as the core's ScalpMesh (with its undeformed pose when it has one: the other side
    of a posed face is found on that)."""
    from groomlab.from_reference import _mesh
    from maya.api import OpenMaya as om
    shape = _shape_of(mesh, "mesh")
    surface = _mesh(shape)
    original = _original_shape(shape)
    if original:
        sel = om.MSelectionList()
        sel.add(original)
        surface.set_rest_points([(p.x, p.y, p.z) for p in om.MFnMesh(sel.getDependNode(0)).getPoints()])
    return surface


def by_hand(path, target):
    """The PatchAnchor of the asset at `path` when Add to Scene sets it down by hand on `target`: it is
    a patch (brows, a beard, a piece of skin), not a head of hair, and `target` is not the mesh it
    was made on. None otherwise."""
    from groomlab.files import groom_file_info
    target = cmds.ls(_shape_of(target, "mesh"), long=True)[0]
    count = len(groom_file_info(path).get("grooms") or [""])
    if all(not cmds.groomLabImportGroom(file=path, index=i, checkScalp=target) for i in range(count)):
        return None
    anchor = groomlab_core.library_anchor(path, _up_axis())
    return anchor if anchor.patch else None


# ---- The grooms of a file on their own scalps ---------------------------------------------------

def _names(path, fallback):
    from groomlab.files import groom_file_info
    return [re.sub(r"\W", "_", n or "") or fallback for n in groom_file_info(path).get("grooms") or [""]]


def _bring(path, names, in_place):
    """Every groom of the file on a mesh made from its own scalp (one for those that share it), at the
    origin as saved. Returns (grooms, those meshes' transforms). `in_place`: images read where they are."""
    from groomlab.files import import_groom
    from groomlab.groom import clear_rest_mesh
    shared = groomlab_core.shared_groom_scalps(path)
    scalps, grooms = {}, []
    for index, name in enumerate(names):
        groom = import_groom(path, scalp=scalps.get(shared[index]), name=name, caches=False, use_selection=False, index=index,
                             in_place=in_place)
        cmds.setAttr(groom + ".groomFile", "", type="string")  # (Save to Groom File would write over the asset)
        # Its size is read off the scalp as it lies: the rest pose stays behind when the scalp is moved.
        clear_rest_mesh(groom)
        scalps.setdefault(shared[index], cmds.ls(_scalp_shape(groom), long=True)[0])
        grooms.append(groom)
    return grooms, [_transform(s) for s in dict.fromkeys(scalps.values())]


class _Side(object):
    """The asset, or its mirrored copy, shown in the scene while it is placed."""

    def __init__(self, path, name):
        before = set(cmds.ls(long=True))
        self.path = path
        self.grooms, self.scalps = _bring(path, [n + "_placing" for n in _names(path, name)], in_place=True)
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
    with what was made (add()'s dict) or None when it was canceled."""

    def __init__(self, path, target, anchor=None, changed=None, ended=None):
        ensure_plugin()
        self.path = os.path.abspath(path)
        self.asset = groomlab_core.library_asset(self.path)
        self.target = cmds.ls(_shape_of(target, "mesh"), long=True)[0]
        self.changed, self.ended = changed, ended
        self.surface = target_surface(self.target)
        self.placer = groomlab_core.PatchPlacer(anchor or groomlab_core.library_anchor(self.path, _up_axis()))
        self.mirror = False
        self.tool_on = False
        self._folder = None
        self._share = 1.0
        self._selection = cmds.ls(selection=True, long=True) or []
        with no_undo(), _unmodified():
            self.sides = [_Side(self.path, self._name())]
            cmds.select(clear=True)

    def _name(self):
        return re.sub(r"\W", "_", self.asset.name) or "groom"

    def alive(self):
        return cmds.objExists(self.target) and all(s.alive() for s in self.sides)

    def fit(self):
        """Set down where the asset's own place is on a mesh of about the same proportions (brows of one
        head on another), to adjust from there; left to follow the pointer on any other."""
        lo, hi = _box(self.sides[0].scalps)
        to_lo, to_hi = _box(_transform(self.target))
        if groomlab_core.library_placement(False, lo, hi, to_lo, to_hi) != "bounds":
            return False

        def size(a, b):
            return sum((b[i] - a[i]) ** 2 for i in range(3)) ** 0.5
        scale = size(to_lo, to_hi) / size(lo, hi)
        at = self.placer.anchor.point
        there = [(to_lo[i] + to_hi[i]) * 0.5 + (at[i] - (lo[i] + hi[i]) * 0.5) * scale for i in range(3)]
        self.placer.size = scale
        self.put(there)
        return True

    def put(self, point, normal=None):
        """Set down on the mesh at `point` (its nearest), facing `normal` (the mesh's way out there)."""
        at, facing = self._held(self.surface.closest_point(point))
        self.placer.down = False
        self.placer.hover(at, normal if normal is not None else facing)
        self.placer.down = True
        self.refresh()

    def _held(self, hit):
        """(point, way out) of the mesh at SurfacePoint `hit`, as the placer takes them."""
        return hit.position, groomlab_core.facing_over_patch(self.surface, hit, self.placer.anchor.radius * self.placer.size)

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
        self.mirror = bool(on)
        with no_undo(), _unmodified():
            if on and len(self.sides) == 1:
                self.sides.append(_Side(self._mirrored_path(), self._name()))
                self.sides[1].thin(self._share)
                cmds.select(clear=True)
        self.refresh()

    def poses(self):
        """Where the asset lies now, and its mirrored copy when there is one."""
        pose = self.placer.pose()
        return [pose] + ([groomlab_core.mirrored_pose(pose, self.placer.anchor, self.surface)] if self.mirror else [])

    def refresh(self):
        """The grooms where they are placed now."""
        if self.placer.on_mesh:
            with no_undo(), _unmodified():
                began = time.time()
                for side, pose in zip(self.sides, self.poses()):
                    side.move(pose)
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

    def spots(self):
        """The middle of each (poses()) on the mesh and its way out, [x, y, z] each."""
        anchor, out = self.placer.anchor, []
        for i, pose in enumerate(self.poses()):
            sign = -1.0 if i else 1.0
            a, b = [pose.apply((v[0] * sign, v[1], v[2])) for v in
                    (anchor.point, [anchor.point[k] + anchor.normal[k] for k in range(3)])]
            out.append(([a[k] for k in range(3)], [(b[k] - a[k]) / pose.scale for k in range(3)]))
        return out

    def _rings(self):
        if not self.tool_on:
            return
        numbers = []
        for point, facing in self.spots():
            numbers += point + facing + [self.placer.anchor.radius * self.placer.size]
        cmds.groomLabPlaceGroomCtx(CONTEXT, edit=True, rings=" ".join("%.6g" % n for n in numbers))

    # ---- The mouse

    def pick(self, x, y):
        """The mesh under pixel (x, y) of the active view (y up): (point, way out), or None."""
        from groomlab.transfer import view_ray
        from maya.api import OpenMayaUI as omui
        hit = self.surface.intersect_ray(*view_ray(omui.M3dView.active3dView(), x, y))
        return self._held(hit[0]) if hit else None

    def mouse(self, kind, x, y, how):
        moved = False
        if kind in ("hover", "press") and not self.placer.down:
            hit = self.pick(x, y)
            moved = bool(hit) and self.placer.hover(*hit)
            if kind == "press" and not hit:
                return  # (a click beside the mesh sets nothing down)
        if kind == "press":
            self.placer.press(how, x, y)
            moved = True
        elif kind == "drag":
            hit = self.pick(x, y) or (None, None)
            moved = self.placer.drag(x, y, *hit)
        elif kind == "release":
            self.placer.release()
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
        """Done: the groom on the mesh, with its mirrored copy. Returns library.add's dict."""
        if not self.placer.on_mesh:
            raise ValueError("click on the mesh to set the groom down first")
        poses, radius = self.poses(), self.placer.anchor.radius
        facings = [facing for _point, facing in self.spots()]
        paths = [self.path] + ([self._mirrored_path()] if self.mirror else [])
        self._drop()
        made = None
        try:
            made = _settle(self.asset, paths, poses, facings, radius, self.target)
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
    """The scene's modified mark left as it was: what is shown while placing is no change of it."""

    def __enter__(self):
        self.was = cmds.file(query=True, modified=True)

    def __exit__(self, *_):
        cmds.file(modified=self.was)


def _settle(asset, paths, poses, facings, radius, target):
    """Each file's grooms moved by its pose and put on `target`, one undo step."""
    from groomlab.transfer import transfer_groom
    out = {"grooms": [], "meshes": [], "placement": "hand", "target": target}
    base = re.sub(r"\W", "_", asset.name) or "groom"
    with undo_chunk("place from library"):
        for i, (path, pose, facing) in enumerate(zip(paths, poses, facings)):
            grooms, scalps = _bring(path, _names(path, groomlab_core.mirrored_side_name(base) if i else base), in_place=False)
            for scalp in scalps:
                cmds.xform(scalp, matrix=groomlab_core.similarity_matrix(pose), worldSpace=True)
            for groom in grooms:
                _own_files(groom, os.path.dirname(asset.path))
                transfer_groom(groom, target, method="closest", patch=radius * pose.scale, facing=facing)
            cmds.delete(scalps)
            out["grooms"] += grooms
        cmds.select([_transform(g) for g in out["grooms"]])
    return out


def start(path, target, anchor=None, changed=None, ended=None):
    """Starts placing the asset at `path` on mesh `target` with the mouse: it follows the pointer (or
    lies where it lay on its own head, on one alike), a click sets it down, then a drag moves it,
    Ctrl+drag turns it, Shift+drag sizes it, Enter is done and Esc cancels. Returns the Placing."""
    global _active
    if _active is not None:
        _active.cancel()
    placing = Placing(path, target, anchor, changed, ended)
    _active = placing
    _watch_scene()
    placing.fit()
    if not cmds.about(batch=True):
        placing.start_tool()
    return placing


def place(path, target, point, normal=None, turn=0.0, size=1.0, mirror=False):
    """The asset at `path` set down on mesh `target` at `point` (world space; the mesh's nearest),
    turned `turn` degrees about the mesh's way out there (counter-clockwise seen from outside), `size` times
    its own size, with a mirrored copy on the other side with `mirror`: a groom of its own each. One
    undo step. Returns library.add's dict."""
    placing = Placing(path, target)
    try:
        placing.mirror = bool(mirror)
        placing.placer.turn, placing.placer.size = turn, size
        at, facing = placing._held(placing.surface.closest_point(point))
        placing.placer.hover(at, normal if normal is not None else facing)
        return placing.finish()
    except Exception:
        placing._drop()
        placing._clean()
        raise


def event(kind, x=0, y=0, how="move"):
    """What the viewport tool sends (groomLabPlaceGroomCtx)."""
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
        placing, _active = _active, None
        if placing is not None:
            placing._clean()
            if placing.ended:
                placing.ended(None)
    _jobs.append(cmds.scriptJob(event=["deleteAll", gone], protected=True))
