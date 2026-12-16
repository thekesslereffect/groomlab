# SPDX-License-Identifier: GPL-3.0-or-later
"""The groom library in Blender: grooms and scalps kept to bring into any scene (Maya's
groomlab.library and groomlab.library_placing). The library itself (its folders, names, tags, saves),
how an asset goes on a mesh and the gestures of setting one down by hand are the core's, asked of the
helper (docs/BLENDER.md "Groom library"); here are Blender's objects, its render of the picture and
its undo. The window: library_window.py.

    library.save([scalp], "Long Curls", tags=["curly"])   # an asset, with its picture
    library.add(context, path, target)                    # on a mesh of the scene
    library.place(context, path, target, point, mirror=True)  # a patch set down by hand, scripted

A mesh object holds one groom. An asset goes on the mesh itself when it has no groom, else (brows on
a head that has hair) on a copy of the mesh parented to it, that moves, poses and deforms as it does,
renders nothing and can't be clicked by accident: a holder."""

import math
import os
import shutil
import tempfile

import bpy
import numpy as np
from mathutils import Matrix, Vector

from . import groom, process
from .helper_client import HelperError

PICTURE_FILL = 0.12  # the light from everywhere: what no lamp reaches is not black
PICTURE_SAMPLES = 64  # EEVEE's: every pixel of a picture smooth, the finest hairs too


def _call(cmd, **args):
    process.client()
    return process.call(cmd, **args)


def assets(**filters):
    """{"assets": those found (text, kind, tag, favorites, newest), "count": all, "tags", "dirs",
    "folders": the ones the user added}."""
    return _call("library_list", **filters)


def asset(path):
    return _call("library_asset", path=os.path.abspath(path))


def parse_tags(text):
    """Tags as they are kept, from as they are typed (with commas)."""
    return _call("library_tags", text=text)["tags"]


def set_folders(folders):
    """The library folders besides the user's own (a team's)."""
    _call("library_folders", folders=list(folders))


def edit(path, name, tags):
    """Another name and tags. Returns the asset (its path may have changed), as those below do."""
    return _call("library_edit", path=path, name=name, tags=list(tags))


def set_favorite(path, on=True):
    return _call("library_favorite", path=path, favorite=bool(on))


def previous(path):
    """The version before the last save over it back in its place (again: the last one)."""
    return _call("library_previous", path=path)


def remove(path):
    """Out of the library. Returns the folder its files are kept in."""
    return _call("library_remove", path=path)["folder"]


# ---- Saving -------------------------------------------------------------------------------------

def _finish(staged, name, kind, tags, over, report):
    try:
        done = _call("library_save_finish", staged=staged, name=name, kind=kind, tags=list(tags), over=over)
    except HelperError:
        _call("library_save_cancel", staged=staged)
        raise
    for w in done.get("warnings") or []:
        print("GroomLab: library: %s" % w)
        if report is not None:
            report.append(w)
    return done


def save(scalps, name="", tags=(), folder="", over="", picture=None, report=None, names=None):
    """Saves the grooms of `scalps` (one, or several kept together: hair, brows, lashes) as an asset,
    or over the one at `over` (the version there is kept). `picture`: a PNG for it (None: one is
    taken now). `names`: the grooms' in the asset (None: the scene's). `report`: a list that gets what
    could not be saved with it. Returns the asset."""
    begun = _call("library_save_begin", name=name, folder=folder, over=over,
                  grooms=names or [groom.groom_entry_name(s) for s in scalps])
    staged = begun["staged"]
    try:
        for i, (scalp, entry) in enumerate(zip(scalps, begun["names"])):
            groom.save_groom(scalp, staged, merge=i > 0, name=entry)
        _picture_for(begun["picture"], picture, scalps)
    except Exception:
        _call("library_save_cancel", staged=staged)
        raise
    return _finish(staged, name, "groom", tags, over, report)


def save_scalp(mesh, name="", tags=(), folder="", over="", picture=None, report=None):
    """Saves a mesh object as a scalp asset: the mesh alone, as it is posed now, to start a groom on."""
    begun = _call("library_save_begin", name=name, folder=folder, over=over)
    staged = begun["staged"]
    try:
        session = _call("new_session", space=groom.space_of(groom.scene_of(mesh)))["session"]
        try:
            _call("set_scalp", session=session, **process.client().put(**_scalp_arrays(mesh)))
            _call("save_groom", session=session, path=staged, name="scalp", merge=False)
        finally:
            _call("close_session", session=session)
        _picture_for(begun["picture"], picture, [], mesh)
    except Exception:
        _call("library_save_cancel", staged=staged)
        raise
    return _finish(staged, name, "scalp", tags, over, report)


def _scalp_arrays(obj, matrix=None, uvs=True):
    """A mesh object's surface as a groom on it has it (the cage, as posed now: groom.sync_scalp) for
    the helper, its points taken by `matrix`."""
    rest, counts, indices, corner = groom.read_scalp(obj)
    if len(counts) == 0:
        raise HelperError("state", "the mesh %s has no faces" % obj.name)
    now = rest
    if groom.deforms(obj):
        posed = groom.deformed_points(obj, None, len(rest))
        now = rest if posed is None else posed
    arrays = dict(points=now, faceCounts=counts, faceIndices=indices)
    if now is not rest:
        arrays["restPoints"] = rest
    if matrix is not None:
        m = np.array(matrix, np.float64)
        for k in ("points", "restPoints"):
            if k in arrays:
                arrays[k] = (arrays[k] @ m[:3, :3].T + m[:3, 3]).astype(np.float32)
    if uvs and corner is not None:
        arrays["uvs"] = corner
    return arrays


# ---- The picture --------------------------------------------------------------------------------

def _picture_for(target, picture, scalps, mesh=None):
    if picture:
        shutil.copyfile(picture, target)
        return
    try:
        take_picture(target, scalps, mesh)
    except (RuntimeError, HelperError) as e:  # (an asset without its picture is still an asset)
        print("GroomLab: library: no picture: %s" % e)


def _box(points):
    return (points.min(axis=0).tolist(), points.max(axis=0).tolist()) if len(points) else (None, None)


def _world(points, matrix):
    m = np.array(matrix, np.float64)
    return points @ m[:3, :3].T + m[:3, 3]


def _hair_points(scalp):
    hair = scalp.groomlab.hair
    if hair is None or not len(hair.data.points):
        return np.empty((0, 3))
    p = np.empty(len(hair.data.points) * 3, np.float32)
    hair.data.points.foreach_get("position", p)
    return _world(p.reshape(-1, 3), hair.matrix_world)


def _stack(arrays):
    return np.concatenate(arrays) if arrays else np.empty((0, 3))


def _camera_matrix(eye, target, up):
    back = (Vector(eye) - Vector(target)).normalized()
    right = Vector(up).cross(back).normalized()
    m = Matrix((right, back.cross(right), back)).transposed().to_4x4()
    m.translation = Vector(eye)
    return m


def _region_view(context):
    """The 3D view's camera now: (matrix, field of view or None, width of an orthographic view). The
    active view, else the screen's first."""
    space = getattr(context, "space_data", None)
    view = space.region_3d if space is not None and space.type == "VIEW_3D" else None
    if view is None:
        for area in (context.screen.areas if context.screen is not None else []):
            if area.type == "VIEW_3D":
                view = area.spaces.active.region_3d
                break
    if view is None:
        raise RuntimeError("no 3D view to take the picture in")
    w = view.window_matrix
    side = max(abs(w[0][0]), abs(w[1][1])) or 1.0  # (the square fits the view's shorter side)
    if view.is_perspective:
        return view.view_matrix.inverted(), 2.0 * math.atan(1.0 / side), None
    return view.view_matrix.inverted(), None, 2.0 / side


def take_picture(path, scalps=(), mesh=None, view=None):
    """A square PNG of the grooms of `scalps` on their meshes (or of `mesh`) at `path`, rendered by
    EEVEE: they alone, every strand, on nothing, seen and lit as every host's (the core's
    library_view), or through `view` (_region_view). A scene of its own does it: the user's scene,
    its render settings and its last render are as they were. Returns the path."""
    scalps = list(scalps)
    source = groom.scene_of(scalps[0] if scalps else mesh)
    groom.flush()  # (an edit made a moment ago: the view is set by the hair as it is now)
    for s in scalps:
        groom.sync(s)
    meshes = [mesh] if mesh is not None else scalps
    bpy.context.view_layer.update()
    hair = _stack([_hair_points(s) for s in scalps])
    skin = _stack([_world(_scalp_arrays(m, uvs=False)["points"], m.matrix_world) for m in meshes])
    (hair_lo, hair_hi), (skin_lo, skin_hi) = _box(hair), _box(skin)
    look = _call("library_view", space=groom.space_of(source), hairLo=hair_lo, hairHi=hair_hi, scalpLo=skin_lo, scalpHi=skin_hi)
    hairs = [s.groomlab.hair for s in scalps if s.groomlab.hair is not None]
    linked = list(dict.fromkeys(meshes + hairs))
    hidden = [(o, o.hide_render) for o in linked]
    made, clay = [], bpy.data.materials.new("GroomLab Library Clay")
    scene, world = bpy.data.scenes.new("GroomLab Library Picture"), bpy.data.worlds.new("GroomLab Library Picture")
    try:
        # As the scene they are in has them: its frame and units (another would evaluate them again).
        scene.render.fps, scene.render.fps_base = source.render.fps, source.render.fps_base
        scene.frame_start, scene.frame_end = source.frame_start, source.frame_end
        scene.frame_set(source.frame_current, subframe=source.frame_subframe)
        scene.unit_settings.system = source.unit_settings.system
        scene.unit_settings.scale_length = source.unit_settings.scale_length
        for o in linked:
            scene.collection.objects.link(o)
            o.hide_render = o not in hairs  # (its mesh: a copy as it is now, below)

        def add(name, data):
            obj = bpy.data.objects.new(name, data)
            scene.collection.objects.link(obj)
            made.append(obj)
            return obj
        _as_clay(clay)
        graph = bpy.context.evaluated_depsgraph_get()
        for m in dict.fromkeys(_shown_by(m) for m in meshes):
            skin_mesh = bpy.data.meshes.new_from_object(m.evaluated_get(graph), depsgraph=graph)
            add("GroomLab Library Skin", skin_mesh).matrix_world = m.matrix_world
            if not any(skin_mesh.materials):
                skin_mesh.materials.clear()
                skin_mesh.materials.append(clay)
                skin_mesh.shade_smooth()
        camera = add("GroomLab Library Camera", bpy.data.cameras.new("GroomLab Library Camera"))
        matrix, fov, wide = view or (_camera_matrix(look["eye"], look["target"], look["up"]), math.radians(look["fov"]), None)
        camera.matrix_world = matrix
        if fov is None:
            camera.data.type, camera.data.ortho_scale = "ORTHO", wide
        else:
            camera.data.angle = fov
        every = np.concatenate([hair, skin])
        eye = np.array(matrix.translation)
        far = float(np.linalg.norm(every - eye, axis=1).max())
        camera.data.clip_start, camera.data.clip_end = max(far * 1e-3, 1e-6), far * 2.0
        scene.camera = camera
        for light in look["lights"]:
            sun = bpy.data.lights.new("GroomLab Library Light", "SUN")
            sun.energy = math.pi * light["intensity"]  # (a white wall facing a sun of pi is white)
            sun.angle = math.radians(5.0)
            add(sun.name, sun).matrix_world = matrix @ Matrix.Rotation(math.radians(light["turnY"]), 4, "Y") @ \
                Matrix.Rotation(math.radians(light["turnX"]), 4, "X")
        world.color = (PICTURE_FILL,) * 3
        scene.world = world
        r = scene.render
        r.engine = "BLENDER_EEVEE" if "BLENDER_EEVEE" in _engines(r) else "BLENDER_EEVEE_NEXT"
        scene.eevee.taa_render_samples = PICTURE_SAMPLES
        r.resolution_x = r.resolution_y = int(look["size"])
        r.resolution_percentage = 100
        r.hair_type = "STRIP"
        r.film_transparent = True
        r.image_settings.file_format, r.image_settings.color_mode = "PNG", "RGBA"
        scene.display_settings.display_device = source.display_settings.display_device
        try:
            scene.view_settings.view_transform = "Standard"
        except TypeError:  # (a color config of the studio's own)
            pass
        r.filepath = os.path.abspath(path)
        _render(scene)
    finally:
        for o, was in hidden:
            o.hide_render = was
        bpy.data.scenes.remove(scene)
        for obj in made:
            data = obj.data
            bpy.data.objects.remove(obj)
            bpy.data.batch_remove([data])
        bpy.data.batch_remove([clay, world])
    if not os.path.isfile(path):
        raise RuntimeError("EEVEE wrote no image")
    return path


def _shown_by(mesh):
    """The mesh that shows a groom's skin: a holder's is its parent."""
    return mesh.parent if mesh.groomlab_tools.library_holder and mesh.parent is not None else mesh


def _as_clay(material):
    """A plain gray, for a mesh with no material of its own."""
    material.use_nodes = True
    skin = next(n for n in material.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
    skin.inputs["Base Color"].default_value = (0.25, 0.25, 0.25, 1.0)
    skin.inputs["Roughness"].default_value = 1.0
    skin.inputs["Specular IOR Level"].default_value = 0.0


def _engines(render):
    return [i.identifier for i in render.bl_rna.properties["engine"].enum_items]


def _render(scene):
    """The scene rendered to its file, in another slot of the Render Result (the last): the render
    the user looks at stays."""
    result = bpy.data.images.get("Render Result")
    slots = result.render_slots if result is not None else None
    was = slots.active_index if slots is not None else 0
    wm = bpy.context.window_manager
    window = bpy.context.window or (wm.windows[0] if wm is not None and len(wm.windows) else None)
    if slots is not None and len(slots) > 1:
        slots.active_index = len(slots) - 1 if was != len(slots) - 1 else 0
    try:
        if window is None or bpy.app.background:
            bpy.ops.render.render(write_still=True, scene=scene.name)
        else:
            with bpy.context.temp_override(window=window, screen=window.screen):
                bpy.ops.render.render(write_still=True, scene=scene.name)
    finally:
        if slots is not None:
            slots.active_index = was


def new_picture(context, path, scalps=(), mesh=None):
    """The asset at `path` shown as the 3D view is now."""
    take_picture(_call("library_picture_path", path=path)["picture"], scalps, mesh, view=_region_view(context))
    return asset(path)


# ---- Bringing in --------------------------------------------------------------------------------

def target_mesh(context):
    """The mesh a library groom goes on: the active object when it is a selected mesh, else another
    selected mesh, or a selected groom's; None. A holder's: the mesh it stands for."""
    active = context.view_layer.objects.active
    picked = list(context.view_layer.objects.selected)
    for obj in ([active] if active in picked else []) + picked:
        scalp = groom.scalp_of(obj)
        found = scalp if scalp is not None else obj if obj.type == "MESH" else None
        if found is not None:
            return _shown_by(found)
    return None


def _target_args(target, scene):
    return dict(space=groom.space_of(scene), **process.client().put(**_scalp_arrays(target, target.matrix_world)))


def plan(path, target=None, by_hand=True):
    """How the asset at `path` goes on `target` (None: its own scalps), the core's, every host's:
    {"way": "own", "same", "hand", "bounds" or "markers", "grooms": [{index, name, mirroredName,
    scalp, way}]}. `by_hand`: "hand" where the artist is to set it down with the pointer, else how it
    goes there by itself."""
    args = _target_args(target, groom.scene_of(target)) if target is not None else {}
    return _call("library_plan", path=os.path.abspath(path), byHand=bool(by_hand), **args)


def _reset(settings):
    """A PropertyGroup's values all back to their defaults."""
    for p in (p for p in settings.bl_rna.properties if p.is_runtime):  # (the add-on's own)
        if p.type == "COLLECTION":
            getattr(settings, p.identifier).clear()
        elif p.identifier != "rna_type" and not p.is_readonly:
            settings.property_unset(p.identifier)
        elif p.type == "POINTER" and isinstance(getattr(settings, p.identifier), bpy.types.PropertyGroup):
            _reset(getattr(settings, p.identifier))


def _holder(target, name):
    """The object a groom named `name` goes on: `target` itself when it has no groom, else a copy of
    it, as posed and deformed as it is (the module's doc)."""
    if target.groomlab.role == "NONE":
        return target
    from . import graph_authoring, mesh_maps, props
    copy = target.copy()
    copy.data = target.data.copy()
    copy.name = copy.data.name = name
    copy.animation_data_clear()
    for c in list(copy.constraints):
        copy.constraints.remove(c)
    for collection in target.users_collection:
        collection.objects.link(copy)
    with props.quiet():  # (the copy is no groom yet: the target's settings, graph and state go)
        for key in [k for k in copy.keys() if k.startswith(graph_authoring.CONTROL_PREFIX)]:
            del copy[key]
        _reset(copy.groomlab)
        _reset(copy.groomlab_tools)
        copy.groomlab_tools.library_holder = True
    mesh_maps.forget(copy.data)
    copy.parent = target
    copy.matrix_parent_inverse = Matrix.Identity(4)
    copy.matrix_basis = Matrix.Identity(4)
    copy.hide_render = True  # the target shows the skin
    copy.hide_select = True
    groom.forget_cache()
    bpy.context.view_layer.update()
    return copy


def _load(context, path, holder, part, name, folder, place=None):
    """Groom `part` of the file at `path` on `holder` (None: a mesh made from its own scalp), named
    `name`, its files the scene's own. `place`: what transfer takes to bring it from its own scalp
    onto the holder. Returns its scalp object."""
    from . import graph, graph_tree

    def put(scalp, rt):
        if place is not None:
            for w in _call("transfer", session=rt.session, fresh=True, **place,
                           **process.client().put(**_scalp_arrays(scalp))).get("warnings") or []:
                print("GroomLab: library: %s" % w)
        _own_files(scalp, rt)
    scalp, _info, _r = groom.load_groom(context, path, holder, part["index"], prepare=put)
    if holder is None:
        scalp.name = scalp.data.name = name
    scalp.groomlab.groom_name = name
    scalp.groomlab.groom_file = ""  # (Save to Groom File would write over the asset)
    graph_tree.mark_replaced(scalp)
    graph.refresh(scalp)
    return scalp


def _own_files(scalp, rt):
    """The images and files the groom reads, copied out of the asset's folder into the .blend's: the
    groom stands without the library (an untitled .blend's: the temp folder its first save takes)."""
    root = groom.asset_folder() or groom.temp_root()
    safe = groom._file_safe(scalp.name)
    _call("files_collect", session=rt.session, dir=root, **{k: "%s/%s/%s" % (root, k, safe) for k in ("masks", "cards", "caches")})


def _upright(target):
    """The target's world back into its own space: an asset lies upright in the world whatever way the
    object is turned (a mesh imported Y up)."""
    return [list(row) for row in target.matrix_world.inverted_safe()]


def _done(context, out):
    """The groom brought in is the current one; a mesh made is selected."""
    from . import pipeline
    if out["meshes"]:
        pipeline._select_only(context, out["meshes"][0])
    if out["grooms"]:
        context.scene.groomlab.groom = out["grooms"][0]
    context.view_layer.update()  # (the new hair where its mesh is, for a script that asks)
    groom._redraw()
    return out


def add(context, path, target=None, linked=False):
    """Brings the asset at `path` into the scene, every groom of it a groom of its own (Maya's
    library.add). With `target`, a mesh object, each goes on it: exactly when it is the mesh it was
    made on, fitted when it is another of about the same proportions; a mesh of another shape needs
    matching points: it comes in on its own scalp for Transfer Groom. Without, on its own scalp.
    `linked`: the grooms follow the asset (library_links.py).
    Returns {"grooms": scalp objects, "meshes": mesh objects made, "placement", "target"}."""
    from . import library_links
    found = asset(path)
    path, name = found["path"], found["name"]
    if found["kind"] == "scalp":
        mesh = groom._scalp_from_file(context, path)
        mesh.name = mesh.data.name = name
        return _done(context, {"grooms": [], "meshes": [mesh], "placement": "own", "target": None})
    planned = plan(path, target, by_hand=False)
    out = {"grooms": [], "meshes": [], "placement": planned["way"], "target": target}
    own = {}  # a groom's index -> the mesh made from its scalp
    for part in planned["grooms"]:
        way = part["way"]
        if way in ("same", "bounds"):
            holder = _holder(target, part["name"])
            place = {"method": "bounds", "fitSize": True, "pose": _upright(target)} if way == "bounds" else None
            try:
                scalp = _load(context, path, holder, part, part["name"], found["folder"], place)
                if linked:
                    lay = _target_args(target, context.scene) if way == "bounds" else {}
                    library_links.set_link(scalp, _call("library_link", path=path, index=part["index"], way=way, **lay)["link"])
                out["grooms"].append(scalp)
                continue
            except HelperError as e:
                _drop(holder, keep=holder == target)
                if way == "same":
                    raise
                print("GroomLab: library: %s does not fit %s by itself: %s" % (part["name"], target.name, e))
                out["placement"] = "markers"
        shared = own.get(part["scalp"])
        scalp = _load(context, path, _holder(shared, part["name"]) if shared is not None else None, part, part["name"], found["folder"])
        if linked:
            library_links.set_link(scalp, _call("library_link", path=path, index=part["index"], way="own")["link"])
        if shared is None:
            own[part["scalp"]] = scalp
            out["meshes"].append(scalp)
        out["grooms"].append(scalp)
    return _done(context, out)


def _drop(scalp, keep=False):
    """A groom this module brought in, gone with its objects (`keep`: its mesh stays, a plain one)."""
    from . import cards_view, graph_tree
    groom.close(scalp)
    graph_tree.remove_tree(scalp)
    cards_view.remove_objects(scalp)
    g = scalp.groomlab
    for obj in (g.guides, g.hair):
        if obj is not None:
            data = obj.data
            bpy.data.objects.remove(obj)
            if data is not None and data.users == 0:
                bpy.data.hair_curves.remove(data)
    if keep:
        from . import props
        with props.quiet():
            g.role, g.uid, g.graph_json, g.snapshot = "NONE", "", "", ""
            scalp.groomlab_tools.state = ""
    else:
        mesh = scalp.data
        bpy.data.objects.remove(scalp)
        if mesh.users == 0:
            bpy.data.meshes.remove(mesh)
    groom.forget_cache()


# ---- Setting one down by hand -------------------------------------------------------------------

_active = [None]


def active():
    """The asset being placed, or None."""
    placing = _active[0]
    if placing is not None and not placing.alive():  # (undone, its mesh deleted)
        placing.cancel()
        return None
    return placing


class _Side(object):
    """The asset, or its mirrored copy, shown in the scene while it is placed: on its own scalps,
    hidden, that carry it about."""

    def __init__(self, context, path, parts, found, mirrored):
        self.names = []
        for part in parts:
            name = (part["mirroredName"] if mirrored else part["name"]) + "_placing"
            scalp, _info, _r = groom.load_groom(context, path, None, part["index"])
            scalp.name = scalp.data.name = name
            scalp.hide_set(True)
            scalp.hide_render = True
            if scalp.groomlab.hair is not None:
                scalp.groomlab.hair.hide_render = True
            self.names.append(scalp.name)

    def scalps(self):
        return [bpy.data.objects.get(n) for n in self.names]

    def alive(self):
        return all(s is not None and groom.is_groom(s) for s in self.scalps())

    def move(self, matrix):
        for s in self.scalps():
            s.matrix_world = Matrix(matrix)

    def show(self, on):
        for s in self.scalps():
            if s.groomlab.hair is not None:
                s.groomlab.hair.hide_viewport = not on

    def drop(self):
        for s in self.scalps():
            if s is not None:
                _drop(s)


class Placing(object):
    """The asset at `path` being placed on mesh object `target`. The core says where it lies
    (place_event, place_set: the answer, `state`); `changed` is called after it moved, `ended` with
    what was made (add()'s dict) or None when it was canceled. `linked`: what it makes follows the asset."""

    def __init__(self, context, path, target, fit=True, changed=None, ended=None, linked=False):
        self.linked = linked
        self.asset = asset(path)
        self.path = self.asset["path"]
        self.target_name = target.name
        self.scene = context.scene
        self.changed, self.ended = changed, ended
        self.parts = plan(self.path)["grooms"]
        self.folder = ""
        self.sides = []
        r = _call("place_begin", path=self.path, fit=fit, **_target_args(target, context.scene))
        self.id, self.state = r["placing"], r
        try:
            self.sides.append(_Side(context, self.path, self.parts, self.asset, False))
        except Exception:
            self._end()
            raise
        self.refresh()

    @property
    def target(self):
        return bpy.data.objects.get(self.target_name)

    def alive(self):
        return self.target is not None and all(s.alive() for s in self.sides)

    def mirrored_path(self):
        """The asset's mirrored copy, written once (beside its own images, read where they are)."""
        if not self.folder:
            self.folder = tempfile.mkdtemp(prefix="groomlab_place_")
            for w in _call("library_mirrored", path=self.path, to=os.path.join(self.folder, "mirrored.groom"))["warnings"]:
                print("GroomLab: library: %s" % w)
        return os.path.join(self.folder, "mirrored.groom")

    def event(self, kind, x=0.0, y=0.0, origin=None, direction=None, ctrl=False, shift=False):
        """The pointer (pixels, y up) and its ray in the world. Whether the groom moved."""
        args = {} if origin is None else {"origin": list(origin), "direction": list(direction), "x": x, "y": y}
        self.state = _call("place_event", placing=self.id, kind=kind, ctrl=ctrl, shift=shift, **args)
        if self.state["moved"]:
            self.refresh()
        return self.state["moved"]

    def set(self, **values):
        """turn (degrees), size, mirror, point (and normal): those given."""
        self.state = _call("place_set", placing=self.id, **values)
        if self.state["mirror"] and len(self.sides) < 2:
            self.sides.append(_Side(bpy.context, self.mirrored_path(), self.parts, self.asset, True))
        self.refresh()

    def refresh(self):
        spots = self.state["spots"]
        for i, side in enumerate(self.sides):
            side.show(i < len(spots))
            if i < len(spots):
                side.move(spots[i]["matrix"])
        if self.changed:
            self.changed()

    def _end(self):
        if _active[0] is self:
            _active[0] = None
        for side in self.sides:
            side.drop()
        self.sides = []
        try:
            _call("place_end", placing=self.id)
        except HelperError:
            pass

    def _clean(self):
        if self.folder:
            shutil.rmtree(self.folder, ignore_errors=True)
            self.folder = ""

    def finish(self, context):
        """Done: the groom on the mesh, with its mirrored copy a groom of its own: as add() puts it there
        while it was not moved, else from where it lies. add()'s dict."""
        spots, target = self.state["spots"], self.target
        if not spots:
            raise HelperError("state", "click on the mesh to set the groom down first")
        out = None
        from . import library_links
        paths = [self.path] + ([self.mirrored_path()] if len(spots) > 1 else [])
        in_place = self.state["way"] != "hand"
        self._end()
        try:
            made = add(context, self.path, target, self.linked) if in_place else {
                "grooms": [], "meshes": [], "placement": "hand", "target": target}
            world = target.matrix_world.copy()
            into = world.inverted_safe()
            scale = abs(world.to_3x3().determinant()) ** (1.0 / 3.0) or 1.0
            for k, (path, spot) in list(enumerate(zip(paths, spots)))[1 if in_place else 0:]:
                # The spot in the mesh's own space: its points there, its way out, its reach.
                place = {"method": "closest", "pose": [list(row) for row in into @ Matrix(spot["matrix"])],
                         "patch": spot["radius"] / scale,
                         "facing": list((world.to_3x3().transposed() @ Vector(spot["facing"])).normalized())}
                for part in self.parts:
                    name = part["mirroredName"] if k else part["name"]
                    scalp = _load(context, path, _holder(target, name), part, name, self.asset["folder"], place)
                    made["grooms"].append(scalp)
                    if self.linked:
                        library_links.set_link(scalp, _call(
                            "library_link", path=self.path, index=part["index"], pose=place["pose"], mirrored=k > 0,
                            space=groom.space_of(context.scene), **process.client().put(**_scalp_arrays(target)))["link"])
            out = _done(context, made)
        finally:
            self._clean()
            if self.ended:
                self.ended(out)
        return out

    def cancel(self):
        self._end()
        self._clean()
        if self.ended:
            self.ended(None)


def start(context, path, target, changed=None, ended=None, linked=False):
    """Starts placing the asset at `path` on `target`: it lies in its place on the mesh it was made on
    and on one alike, else waits for the pointer (library_window.py's operator feeds it). Returns the Placing."""
    if active() is not None:
        active().cancel()
    _active[0] = Placing(context, path, target, changed=changed, ended=ended, linked=linked)
    return _active[0]


def place(context, path, target, point, normal=None, turn=0.0, size=1.0, mirror=False, linked=False):
    """The asset at `path` set down on `target` at `point` (the world's; the mesh's nearest), turned
    `turn` degrees, `size` times its own size, `mirror` for the other side too. add()'s dict."""
    placing = Placing(context, path, target, fit=False, linked=linked)
    try:
        values = {"turn": float(turn), "size": float(size), "point": list(point)}
        if normal is not None:
            values["normal"] = list(normal)
        placing.set(**values)
        if mirror:
            placing.set(mirror=True)
        return placing.finish(context)
    except Exception:
        placing._end()
        placing._clean()
        raise
