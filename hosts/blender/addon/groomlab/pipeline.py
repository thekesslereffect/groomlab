# SPDX-License-Identifier: GPL-3.0-or-later
"""The groom's way out of Blender and its other inputs, over the helper (docs/BLENDER.md, "Pipeline"):
what Maya's groomlab.game, exports, cards, sim, collision, extra_scalps and transfer modules do.

The helper writes every file but FBX: for Unreal and Unity cards, the scales' mesh and Unity's
feathers it answers the meshes (points, faces, per-corner UVs, normals and colors) and they are
written here with Blender's own FBX exporter. Everything crosses the pipe in the scalp object's
local space, as the groom does (groom.py); other objects (colliders, other scalps, a transfer's new
scalp) are taken into that space by their matrices, instance prototypes stay in their own."""

import json
import os

import bpy
import numpy as np

from . import groom, process, units
from .helper_client import HelperError

# export's formats the helper writes alone, and those whose meshes come back for an FBX.
STRAND_FORMATS = ("alembic", "usd", "scalesUsd", "vrscene", "guides", "unrealGroom", "unityStrands")
MESH_FORMATS = ("unrealCards", "unityCards", "scalesFbx", "unityFeathers")
TRANSFER_METHODS = ("closest", "bounds", "markersAlign", "markersWarp", "uv")


def _session(scalp, scene=None):
    """The groom's session with the scene's inputs sent (scalp, guides, time), not evaluated."""
    rt = groom.ensure(scalp, scene)
    groom.sync(scalp, scene=scene, evaluate_now=False)
    return rt


def call(scalp, cmd, **args):
    rt = _session(scalp)
    return process.call(cmd, session=rt.session, **args)


def _after_edit(scalp, r):
    """An edit of the groom (an undo step): the palette's undo label and the strands follow."""
    from . import tools
    tools.after_edit(scalp, groom.scene_of(scalp), r.get("undo"), refresh=True)
    return r


# ---- Meshes the helper answers, as Blender objects ---------------------------------------------------

def mesh_from_arrays(name, ref, client=None):
    """A Blender mesh of a mesh the helper answered (pipeline meshes: points, faceCounts, faceIndices,
    uvs, normals, uvSets, colors per face corner), in the space it was answered in."""
    client = client or process.client()
    points = client.array(ref["points"]).astype(np.float32)
    counts = client.array(ref["faceCounts"]).astype(np.int32)
    indices = client.array(ref["faceIndices"]).astype(np.int32)
    mesh = bpy.data.meshes.new(name)
    mesh.vertices.add(len(points))
    mesh.vertices.foreach_set("co", points.ravel())
    mesh.loops.add(len(indices))
    mesh.loops.foreach_set("vertex_index", indices)
    mesh.polygons.add(len(counts))
    starts = np.zeros(len(counts), np.int32)
    if len(counts):
        starts[1:] = np.cumsum(counts)[:-1]
    mesh.polygons.foreach_set("loop_start", starts)
    mesh.update(calc_edges=True)
    if "uvs" in ref:
        layer = mesh.uv_layers.new(name="UVMap")
        layer.uv.foreach_set("vector", client.array(ref["uvs"]).astype(np.float32).ravel())
    for set_name, uv in (ref.get("uvSets") or {}).items():
        layer = mesh.uv_layers.new(name=set_name)
        layer.uv.foreach_set("vector", client.array(uv).astype(np.float32).ravel())
    if mesh.uv_layers:
        mesh.uv_layers.active_index = 0
    for color_name, colors in (ref.get("colors") or {}).items():
        attribute = mesh.color_attributes.new(name=color_name, type="FLOAT_COLOR", domain="CORNER")
        attribute.data.foreach_set("color", client.array(colors).astype(np.float32).ravel())
    if "normals" in ref:
        normals = client.array(ref["normals"]).astype(np.float32).reshape(-1, 3)
        mesh.normals_split_custom_set(normals.tolist())
    return mesh


def _material(name, base_color=None):
    """A material for an FBX (Unity's: its BaseColor map as color, its alpha as alpha)."""
    material = bpy.data.materials.new(name)
    material.use_nodes = True
    if base_color and os.path.isfile(base_color):
        nodes = material.node_tree.nodes
        bsdf = next((n for n in nodes if n.type == "BSDF_PRINCIPLED"), None)
        if bsdf is not None:
            texture = nodes.new("ShaderNodeTexImage")
            texture.image = bpy.data.images.load(base_color, check_existing=True)
            material.node_tree.links.new(texture.outputs["Color"], bsdf.inputs["Base Color"])
            material.node_tree.links.new(texture.outputs["Alpha"], bsdf.inputs["Alpha"])
    return material


def write_fbx(meshes, fbx_settings=None, scene=None, materials=None):
    """Each mesh answered (`meshes`: {key: ref with "fbx"}) written to its "fbx" file with Blender's
    FBX exporter, as a temporary object removed after. `fbx_settings` {"upAxis": "Y", "units": "m"}
    (Unity's: meters, Y up) or the scene's; `materials` {key: (name, base color map)}. Returns the
    files written."""
    scene = scene or bpy.context.scene
    fbx_settings = fbx_settings or {}
    materials = materials or {}
    written = []
    view_layer = bpy.context.view_layer
    selected = [o for o in view_layer.objects if o is not None and o.select_get()]
    active = view_layer.objects.active
    made = []
    try:
        for key, ref in meshes.items():
            path = ref.get("fbx")
            if not path:
                continue
            mesh = mesh_from_arrays(key, ref)
            obj = bpy.data.objects.new(os.path.splitext(os.path.basename(path))[0], mesh)
            scene.collection.objects.link(obj)
            made.append(obj)
            if key in materials or ref.get("material"):
                name, base = materials.get(key, (ref.get("material"), None))
                mesh.materials.append(_material(name, base))
            for o in view_layer.objects:
                if o is not None:
                    o.select_set(False)
            obj.select_set(True)
            view_layer.objects.active = obj
            directory = os.path.dirname(os.path.abspath(path))
            if not os.path.isdir(directory):
                os.makedirs(directory)
            options = dict(filepath=path, use_selection=True, object_types={"MESH"}, mesh_smooth_type="OFF",
                           use_mesh_modifiers=False, path_mode="RELATIVE", axis_forward="-Z", axis_up="Y")
            if fbx_settings.get("units") == "m":
                # Meters in the file (Unity's convention, Maya's FBXExportConvertUnitString m).
                options.update(apply_unit_scale=True, apply_scale_options="FBX_SCALE_UNITS",
                               global_scale=1.0)
            bpy.ops.export_scene.fbx(**options)
            written.append(path)
    finally:
        for obj in made:
            mesh = obj.data
            bpy.data.objects.remove(obj)
            for material in list(mesh.materials):
                if material is not None and material.users <= 1:
                    bpy.data.materials.remove(material)
            bpy.data.meshes.remove(mesh)
        for o in view_layer.objects:
            if o is not None:
                o.select_set(o in selected)
        if active is None or active.name in view_layer.objects:
            view_layer.objects.active = active
    return written


# ---- Exports ------------------------------------------------------------------------------------------

def export(scalp, fmt, path=None, scene=None, first=None, last=None, step=1.0, density=1.0, write_meshes=True, **options):
    """Export the groom (export's formats, docs/BLENDER.md). Strand formats ("alembic", "usd",
    "scalesUsd", "unrealGroom", "unityStrands") over frames `first`..`last` (the current one by
    default; a deforming scalp is played frame by frame); "gltfCards" a .glb or .gltf at `path`;
    "unrealCards", "unityCards", "unityFeathers" into `directory` (options), "scalesFbx" at `path`:
    the maps, manifests and .abc the helper writes, the FBX meshes written here unless
    `write_meshes` is off. Options as the helper takes them (name, groups, lod, resolution...).
    Returns the helper's answer (with "fbxWritten" for the FBX files)."""
    scene = scene or groom.scene_of(scalp)
    if fmt in STRAND_FORMATS:
        frame = float(scene.frame_current)
        first = frame if first is None else float(first)
        last = first if last is None else float(last)
        return groom.export(scalp, scene, fmt, path, first, last, step=step, density=density, **options)
    rt = _session(scalp, scene)
    args = dict(options)
    if path is not None:
        args["path"] = path
    r = process.call("export", session=rt.session, format=fmt, **args)
    if fmt in MESH_FORMATS and write_meshes and r.get("meshes"):
        materials = {}
        if fmt == "unityCards":
            base = {os.path.basename(p): p for p in r.get("maps") or []}
            name = r.get("name", "groom")
            for key, map_name in (("cards", "BaseColor"), ("scalpCap", "ScalpBaseColor")):
                ref = r["meshes"].get(key)
                if ref and ref.get("material"):
                    materials[key] = (ref["material"], base.get("%s_%s.png" % (name, map_name)))
        r["fbxWritten"] = write_fbx(r["meshes"], r.get("fbxSettings"), scene, materials)
    return r


def bake_scale_maps(scalp, directory, name="groom", resolution=2048, max_height=0.0, padding=8):
    """The groom's scales baked onto its scalp's UVs (Maya's bake_scale_maps): <name>_ScaleNormal,
    _ScaleHeight (16-bit) and _ScaleColor PNGs, a UDIM tile set when the UVs leave 0-1. Returns
    {files, maps, pattern, maxHeight, udim, tiles, covered}."""
    return call(scalp, "bake_scale_maps", directory=directory, name=name, resolution=int(resolution),
                maxHeight=float(max_height), padding=int(padding))


def bake_follicle_map(scalp, directory, name="groom", resolution=2048, radius=0.0, padding=8):
    """A linear gradient round every root baked onto the scalp's UVs (Maya's bake_follicle_map):
    <name>_FollicleMap.png (16-bit gray: 1 - distance / `radius`, white at a root, black past it; 0
    from the roots' spacing), a UDIM tile set when the UVs leave 0-1. Returns {files, pattern,
    radius, udim, tiles, follicles, touched}."""
    return call(scalp, "bake_follicle_map", directory=directory, name=name, resolution=int(resolution),
                radius=float(radius), padding=int(padding))


def follicle_auto_radius(scalp):
    """The follicle map's radius from the roots' spacing (Maya's follicle_auto_radius)."""
    return float(call(scalp, "bake_follicle_map", directory="", measure=True)["radius"])


def scale_mesh(scalp, name=None):
    """The groom's scales at the current frame as a mesh object parented to the scalp (Maya's
    scale_mesh): UV maps UVMap, scaleUV and scaleData, color attributes scaleColor and
    scaleRootColor, the scales' own normals. Returns the object."""
    r = call(scalp, "scale_mesh")
    return _mesh_object(scalp, name or scalp.name + "_scales", r["meshes"]["scales"])


def to_mesh(scalp, make="auto", style="tube", sides=4, width_scale=1.0, max_strands=20000, density=1.0,
            strand_uvs=False, name=None):
    """The groom as one mesh object (Maya's to_mesh): `make` "strands" (tubes of `sides` sides or
    ribbons along the scalp, UVs root to tip, at most `max_strands`, thinned by strand ID),
    "scales" (their plates), "feathers" (barbs and rachis), "cards", "instances" or "auto" (the
    scales when there are some, else instances, else cards, else feathers, else the strands).
    Returns (object, the helper's answer)."""
    r = call(scalp, "strand_mesh", make=make, style=style, sides=int(sides), widthScale=float(width_scale),
             maxStrands=int(max_strands), density=float(density), strandUVs=bool(strand_uvs))
    return _mesh_object(scalp, name or scalp.name + "_mesh", r["meshes"]["strands"]), r


def _mesh_object(scalp, name, ref):
    mesh = mesh_from_arrays(name, ref)
    obj = bpy.data.objects.new(name, mesh)
    scene = groom.scene_of(scalp) or bpy.context.scene
    for collection in scalp.users_collection or [scene.collection]:
        collection.objects.link(obj)
        break
    obj.parent = scalp
    obj.matrix_parent_inverse.identity()
    return obj


# ---- Simulation -----------------------------------------------------------------------------------------

def send_scalp_frames(scalp, first, last, scene=None):
    """The scalp's pose at every frame first..last (its modifiers, shape keys, armature) handed to the
    helper, which feeds the Simulate nodes the frames they step through. Nothing for a scalp that
    does not deform (the helper's frames dropped). Returns the frames sent."""
    scene = scene or groom.scene_of(scalp)
    rt = groom.ensure(scalp, scene)
    if not groom.deforms(scalp):
        process.call("set_scalp_frames", session=rt.session)
        return 0
    rest = groom.rest_points(scalp)
    current = scene.frame_current
    frames = []
    try:
        for f in range(int(first), int(last) + 1):
            scene.frame_set(f)
            posed = groom.deformed_points(scalp, bpy.context.evaluated_depsgraph_get(), len(rest))
            frames.append(rest if posed is None else posed)
    finally:
        scene.frame_set(current)
    if not frames:
        return 0
    points = np.concatenate(frames)
    process.call("set_scalp_frames", session=rt.session, first=int(first),
                 **process.client().put(points=points, restPoints=np.tile(rest, (len(frames), 1))))
    return len(frames)


def simulate_range(scalp, last=None, budget_ms=100.0, feed=True, scene=None):
    """Simulate Range: every Simulate node stepped on to frame `last` (the scene's end frame), in
    steps of at most `budget_ms` per request so Blender stays responsive; poll with simulate_poll
    until "running" is false. With `feed` the scalp's frames from the scene's start go first."""
    scene = scene or groom.scene_of(scalp)
    last = scene.frame_end if last is None else int(last)
    if feed:
        send_scalp_frames(scalp, scene.frame_start, last, scene)
    r = call(scalp, "simulate_range", last=int(last), budgetMs=float(budget_ms))
    if not r.get("running"):
        groom.mark(scalp, "eval")
    return r


def simulate_poll(scalp, budget_ms=None):
    """The next step of a Simulate Range: {running, done, frame, target, progress, frames, errors, status}."""
    args = {} if budget_ms is None else {"budgetMs": float(budget_ms)}
    r = call(scalp, "simulate_poll", **args)
    if not r.get("running"):
        groom.mark(scalp, "eval")
    return r


def simulate_cancel(scalp):
    """Stop a Simulate Range; the frames stepped stay."""
    return call(scalp, "simulate_cancel")


def simulation_status(scalp):
    """{nodes, status [{node, startFrame, ranges, frames, live, baked, bakeStale...}], bakes, scalpFrames, running}."""
    return call(scalp, "simulate_status")


def simulate_bake(scalp, last=None, directory=None, name=None, node=None, path=None, first=None):
    """Bake Simulation (Maya's bake_simulation): the Simulate nodes (or `node`) simulated to `last` and
    their frames written as Alembic guide caches (into `directory`, default beside the groom's file,
    else the temp folder), which renders, exports and the groom file then read. One undo step (the
    files stay). Returns {written: {node: path}, frames, status, undo}."""
    scene = groom.scene_of(scalp)
    args = {"last": int(scene.frame_end if last is None else last), "name": name or scalp.name}
    for key, value in (("directory", directory), ("node", node), ("path", path), ("first", first)):
        if value is not None:
            args[key] = value
    if directory is None and bpy.data.filepath:
        # The groom's own folder in caches, as its maps and card bakes (untitled: the helper's temp
        # folder, moved on save).
        args["directory"] = groom.asset_folder("caches") + "/" + groom._file_safe(scalp.name)
    return _after_edit(scalp, call(scalp, "simulate_bake", **args))


def simulate_clear(scalp, node=None):
    """Clear Simulation: the Simulate nodes' frames dropped, and their bakes (one undo step)."""
    return _after_edit(scalp, call(scalp, "simulate_clear", **({"node": node} if node else {})))


# ---- Colliders, instance prototypes, other scalps -----------------------------------------------------

def _corner_uvs(mesh):
    layer = mesh.uv_layers.active
    if layer is None or not len(mesh.loops):
        return None
    uvs = np.empty(len(mesh.loops) * 2, np.float32)
    layer.uv.foreach_get("vector", uvs)
    return uvs.reshape(-1, 2)


def mesh_arrays(obj, scalp=None, depsgraph=None, rest=True, uvs=True):
    """An object's mesh for the helper: its evaluated points (the frame's pose) in the scalp object's
    local space (`scalp` None: the object's own space), its faces, corner UVs and, with `rest`, the
    points before modifiers as the rest pose."""
    depsgraph = depsgraph or bpy.context.evaluated_depsgraph_get()
    if scalp is not None:
        matrix = np.array(scalp.matrix_world.inverted() @ obj.matrix_world, np.float64)
    else:
        matrix = np.identity(4)

    def place(p):
        return (p @ matrix[:3, :3].T + matrix[:3, 3]).astype(np.float32)

    evaluated = obj.evaluated_get(depsgraph)
    mesh = evaluated.to_mesh()
    try:
        n = len(mesh.vertices)
        points = np.empty(n * 3, np.float32)
        mesh.vertices.foreach_get("co", points)
        counts = np.empty(len(mesh.polygons), np.int32)
        mesh.polygons.foreach_get("loop_total", counts)
        indices = np.empty(len(mesh.loops), np.int32)
        mesh.loops.foreach_get("vertex_index", indices)
        arrays = dict(points=place(points.reshape(-1, 3)), faceCounts=counts, faceIndices=indices)
        corner = _corner_uvs(mesh) if uvs else None
        if corner is not None:
            arrays["uvs"] = corner
    finally:
        evaluated.to_mesh_clear()
    if rest and len(obj.data.vertices) == n:
        base = np.empty(n * 3, np.float32)
        obj.data.vertices.foreach_get("co", base)
        arrays["restPoints"] = place(base.reshape(-1, 3))
    return arrays


def _named(objects):
    if isinstance(objects, dict):
        return list(objects.items())
    return [(o.name.replace(".", "_").replace(":", "_"), o) for o in objects]


def set_colliders(scalp, objects, replace=True):
    """Meshes the groom's ColliderMesh nodes read by name ({name: object} or objects, named after
    them), in the scalp's space as they are posed now (Maya's add_collider without the graph wiring:
    add_collider wires them, and keeps them posed frame by frame). Returns meshes_info."""
    rt = _session(scalp)
    client = process.client()
    meshes = {name: client.put(**mesh_arrays(obj, scalp)) for name, obj in _named(objects)}
    return process.call("set_meshes", session=rt.session, kind="collider", replace=bool(replace), meshes=meshes)


def collider_name(obj):
    """What Add > Collider calls an object's mesh in the graph (letters, digits and _)."""
    name = "".join(c if c.isalnum() or c == "_" else "_" for c in obj.name) or "collider"
    return "collider_" + name if name == "scalp" or name[0].isdigit() else name


def kept_colliders(scalp):
    """{name: object} of the groom's colliders still in the file (Add > Collider's)."""
    return {c.name: c.object for c in scalp.groomlab.colliders if c.object is not None and c.object.type == "MESH"}


def sync_colliders(scalp, rt, depsgraph=None, force=False, read_pose=True):
    """groom.sync's input hook: the groom's colliders sent when they moved or deformed (a frame, an
    edit), each in the scalp's space as it is posed now, as Maya's colliderMeshes follow their meshes.
    True when sent."""
    kept = kept_colliders(scalp)
    if not kept and "colliders" not in rt.keys:
        return False
    if not read_pose and "colliders" in rt.keys:
        return False  # a render on another thread: the colliders as they were sent last
    arrays = {name: mesh_arrays(obj, scalp, depsgraph) for name, obj in sorted(kept.items())}
    key = groom._key(*[x for name in sorted(arrays) for x in (name, *[arrays[name][k] for k in sorted(arrays[name])])])
    if not force and rt.keys.get("colliders") == key:
        return False
    client = process.client()
    process.call("set_meshes", session=rt.session, kind="collider", replace=True,
                 meshes={name: client.put(**a) for name, a in arrays.items()})
    rt.keys["colliders"] = key
    return True


groom.input_hooks.append(sync_colliders)


def kept_scalps(scalp):
    """[(name, object)] of the groom's other scalps still in the file (Add > Scalp's), in the order
    they join."""
    return [(s.name, s.object) for s in scalp.groomlab.extra_scalps if s.object is not None and s.object.type == "MESH"]


def sync_extra_scalps(scalp, rt, depsgraph=None, force=False, read_pose=True):
    """groom.sync's input hook: the groom's other scalps sent when they moved or deformed, each in the
    scalp's space as posed now (Maya's extraScalps follow their meshes). True when sent."""
    kept = kept_scalps(scalp)
    if not kept and "extraScalps" not in rt.keys:
        return False
    if not read_pose and "extraScalps" in rt.keys:
        return False
    arrays = [(name, mesh_arrays(obj, scalp, depsgraph)) for name, obj in kept]
    key = groom._key(*[x for name, a in arrays for x in (name, *[a[k] for k in sorted(a)])])
    if not force and rt.keys.get("extraScalps") == key:
        return False
    client = process.client()
    scalps = []
    for name, a in arrays:
        entry = dict(client.put(**a))
        entry["name"] = name
        scalps.append(entry)
    process.call("set_scalps", session=rt.session, scalps=scalps)
    rt.keys["extraScalps"] = key
    return True


groom.input_hooks.append(sync_extra_scalps)


# ---- Driver curves (DriveGuides) ------------------------------------------------------------------

DRIVER_SAMPLES = 24  # points along a driver, by arc length (as Maya samples its curves)
TWIST = "twist"      # a driver curve object's twist about its own length, degrees at its tip


def kept_drivers(scalp):
    """[(ID, object)] of the groom's driver curves still in the file."""
    return [(d.index, d.object) for d in scalp.groomlab.drivers
            if d.object is not None and d.object.type == "CURVE" and d.index >= 0]


def _resampled(points, count):
    points = np.asarray(points, np.float64)
    if len(points) < 2:
        return np.repeat(points[:1], count, axis=0)
    lengths = np.concatenate([[0.0], np.cumsum(np.linalg.norm(np.diff(points, axis=0), axis=1))])
    if lengths[-1] <= 0.0:
        return np.repeat(points[:1], count, axis=0)
    at = np.linspace(0.0, lengths[-1], count)
    return np.stack([np.interp(at, lengths, points[:, k]) for k in range(3)], axis=1)


def driver_points(obj, scalp, depsgraph=None, count=DRIVER_SAMPLES):
    """A driver curve as posed now: `count` points along its first spline, evenly by length, in
    the scalp object's space (its evaluated shape: hooks, armatures, modifiers)."""
    depsgraph = depsgraph or bpy.context.evaluated_depsgraph_get()
    evaluated = obj.evaluated_get(depsgraph)
    scalp_eval = scalp.evaluated_get(depsgraph)
    matrix = np.array(scalp_eval.matrix_world.inverted() @ evaluated.matrix_world, np.float64)
    mesh = evaluated.to_mesh()
    try:
        n = len(mesh.vertices)
        pts = np.empty(n * 3, np.float32)
        mesh.vertices.foreach_get("co", pts)
        pts = pts.reshape(-1, 3).astype(np.float64)
        # The first spline's points in order (a curve's mesh: each spline's points, then the next).
        if len(mesh.edges):
            edges = np.empty(len(mesh.edges) * 2, np.int32)
            mesh.edges.foreach_get("vertices", edges)
            edges = edges.reshape(-1, 2)
            run = [0]
            for a, b in edges:
                if a == run[-1] and b == run[-1] + 1:
                    run.append(int(b))
                elif a > run[-1]:
                    break
            pts = pts[run]
    finally:
        evaluated.to_mesh_clear()
    pts = pts @ matrix[:3, :3].T + matrix[:3, 3]
    return _resampled(pts, count).astype(np.float32)


CURVE_TYPES = ("CURVE", "CURVES")


def curve_point_runs(obj, scalp, depsgraph=None):
    """Each spline (or hair curve) of a curve object as posed now, its points in order (as Blender
    resolves it), in the scalp object's space (its evaluated shape: hooks, armatures, modifiers)."""
    depsgraph = depsgraph or bpy.context.evaluated_depsgraph_get()
    evaluated = obj.evaluated_get(depsgraph)
    scalp_eval = scalp.evaluated_get(depsgraph)
    matrix = np.array(scalp_eval.matrix_world.inverted() @ evaluated.matrix_world, np.float64)
    mesh = evaluated.to_mesh()
    try:
        n = len(mesh.vertices)
        pts = np.empty(n * 3, np.float32)
        mesh.vertices.foreach_get("co", pts)
        pts = pts.reshape(-1, 3).astype(np.float64)
        edges = np.empty(len(mesh.edges) * 2, np.int32)
        mesh.edges.foreach_get("vertices", edges)
    finally:
        evaluated.to_mesh_clear()
    # A curve's mesh: each spline's points in a row, an edge from each to the next (a cyclic one's
    # last back to its first, left out).
    following = {int(a): int(b) for a, b in edges.reshape(-1, 2) if b == a + 1}
    runs, v = [], 0
    while v < n:
        run = [v]
        while run[-1] in following:
            run.append(following[run[-1]])
        if len(run) >= 2:
            runs.append(pts[run] @ matrix[:3, :3].T + matrix[:3, 3])
        v = run[-1] + 1
    return runs


def kept_scene_curves(scalp):
    """{name: [objects]} of the groom's scene curves still in the file (set_scene_curves'), in order."""
    out = {}
    for entry in scalp.groomlab.scene_curves:
        if entry.object is not None and entry.object.type in CURVE_TYPES:
            out.setdefault(entry.name, []).append(entry.object)
    return out


def sync_scene_curves(scalp, rt, depsgraph=None, force=False, read_pose=True):
    """groom.sync's input hook: the groom's scene curves sent when they moved or were reshaped (a
    frame, an edit), each spline in the scalp's space as posed now, as Maya's sceneCurves follow their
    curves. True when sent."""
    kept = kept_scene_curves(scalp)
    if not kept and "sceneCurves" not in rt.keys:
        return False
    if not read_pose and "sceneCurves" in rt.keys:
        return False
    runs = {name: [r for obj in objs for r in curve_point_runs(obj, scalp, depsgraph)] for name, objs in kept.items()}
    key = groom._key(*[x for name in sorted(runs) for x in (name, *runs[name])])
    if not force and rt.keys.get("sceneCurves") == key:
        return False
    curves = {name: [{"id": i, "points": [float(v) for v in r.ravel()]} for i, r in enumerate(rs)]
              for name, rs in runs.items()}
    process.call("set_scene_curves", session=rt.session, curves=curves)
    rt.keys["sceneCurves"] = key
    return True


groom.input_hooks.append(sync_scene_curves)


def set_scene_curves(scalp, objects, name="curves"):
    """Curve objects (each spline a curve) the groom's ImportCurves nodes of source "scene" read under
    `name`, in place of those it had (Maya's set_scene_curves): kept posed frame by frame. Returns
    their names."""
    objs = [o for o in (objects if isinstance(objects, (list, tuple)) else [objects])
            if o is not None and o.type in CURVE_TYPES and o != scalp]
    if not objs:
        raise HelperError("bad_request", "select curve objects")
    if not name or not name.strip() or ":" in name:
        raise HelperError("bad_request", "pick another name for the curves than %r" % name)
    kept = scalp.groomlab.scene_curves
    for i in reversed(range(len(kept))):
        if kept[i].name == name:
            kept.remove(i)
    for o in objs:
        entry = kept.add()
        entry.name = name
        entry.object = o
    sync_scene_curves(scalp, _session(scalp), force=True)
    groom.mark(scalp, "eval")
    return [o.name for o in objs]


def clear_scene_curves(scalp, name="curves"):
    """The groom's scene curves named `name` dropped. Returns whether it had any."""
    kept = scalp.groomlab.scene_curves
    found = [i for i in range(len(kept)) if kept[i].name == name]
    for i in reversed(found):
        kept.remove(i)
    sync_scene_curves(scalp, _session(scalp), force=True)
    groom.mark(scalp, "eval")
    return bool(found)


def curves_from_selection(scalp, node, objects):
    """An ImportCurves node's Curves from Selection: the curve objects its scene curves (its `curves`
    name), the node switched to them. Returns their names."""
    g = GraphEdits(scalp)
    if g.node_type(node) != "ImportCurves":
        raise HelperError("bad_request", "%s is not an ImportCurves node" % node)
    names = set_scene_curves(scalp, objects, g.param(node, "curves", "curves") or "curves")
    if g.param(node, "source", "file") != "scene":
        g.set_param(node, "source", "scene")
        g.finish()
    return names


def driver_twist(obj, depsgraph=None):
    """A driver curve object's twist (degrees at its tip), as animated at this frame."""
    evaluated = obj.evaluated_get(depsgraph) if depsgraph is not None else obj
    try:
        return float(evaluated.get(TWIST, obj.get(TWIST, 0.0)) or 0.0)
    except (TypeError, ValueError):
        return 0.0


def sync_drivers(scalp, rt, depsgraph=None, force=False, read_pose=True):
    """groom.sync's input hook: the driver curves sent when they moved (a frame, a rig, an edit),
    each in the scalp's space as posed now with its twist, and the bind when it changed (Maya's
    driverCurves, driverTwist and driverBind). True when sent."""
    kept = kept_drivers(scalp)
    bind = scalp.groomlab.driver_bind
    sent = False
    if "driverBind" not in rt.keys and not bind:
        # A new session: a groom opened from a file has its bind in it; it is kept here from then on.
        bind = process.call("driver_bind", session=rt.session).get("bind") or ""
        if bind:
            try:
                scalp.groomlab.driver_bind = bind
            except (AttributeError, RuntimeError):  # (a context that cannot write: kept next time)
                pass
        rt.keys["driverBind"] = bind
    if rt.keys.get("driverBind") != bind or force:
        process.call("set_driver_bind", session=rt.session, bind=bind)
        rt.keys["driverBind"] = bind
        sent = True
    if not kept and "drivers" not in rt.keys:
        return sent
    if not read_pose and "drivers" in rt.keys:
        return sent
    drivers = [{"id": int(i), "points": [float(v) for v in driver_points(obj, scalp, depsgraph).ravel()],
                "twist": driver_twist(obj, depsgraph)} for i, obj in kept]
    key = groom._key(json.dumps(drivers, sort_keys=True))
    if not force and rt.keys.get("drivers") == key:
        return sent
    process.call("set_drivers", session=rt.session, drivers=drivers)
    rt.keys["drivers"] = key
    return True


groom.input_hooks.append(sync_drivers)


def _keep_bind(scalp, r):
    scalp.groomlab.driver_bind = r.get("bind") or ""
    rt = groom.runtime(scalp)
    rt.keys["driverBind"] = scalp.groomlab.driver_bind
    groom.mark(scalp, "eval")
    return r


def driver_bind(scalp):
    """The bind as the helper has it: {"bind" (JSON text), "frame", "drivers", "attached"}."""
    return call(scalp, "driver_bind")


def add_drivers(scalp, objects, wire=True):
    """The curve objects as the groom's driver curves (each with a "twist" to key), each by the next
    free ID; ones there already are skipped. With `wire`, a DriveGuides node right after the Guides
    node (every host's insertDriveGuides). Returns {object name: ID}."""
    kept = scalp.groomlab.drivers
    used = set(d.index for d in kept)
    out = {}
    for obj in objects:
        if obj is None or obj.type != "CURVE":
            raise HelperError("bad_request", "a driver is a curve object")
        entry = next((d for d in kept if d.object == obj), None)
        if entry is None:
            index = 0
            while index in used:
                index += 1
            entry = kept.add()
            entry.object = obj
            entry.index = index
            used.add(index)
        if TWIST not in obj.keys():
            obj[TWIST] = 0.0
            try:
                obj.id_properties_ui(TWIST).update(description="The driver's twist about its own length, degrees at "
                                                               "its tip (none at its root): the guides round it turn "
                                                               "with it", subtype="NONE")
            except (AttributeError, TypeError):
                pass
        out[obj.name] = entry.index
    rt = _session(scalp)
    sync_drivers(scalp, rt, force=True)
    if wire:
        g = GraphEdits(scalp)
        g.edit(op="insert_drive_guides")
        g.finish()
    return out


def bind_drivers(scalp, frame=0):
    """Bind the driver curves as they are at `frame` (the scalp then too): the attached guides keep
    their place round their drivers as they were there; the attachments stay. The scene goes to
    that frame and back."""
    scene = groom.scene_of(scalp)
    now = scene.frame_current
    if now != frame:
        scene.frame_set(int(frame))
    try:
        rt = groom.ensure(scalp, scene)
        groom.sync(scalp, scene=scene, evaluate_now=False, force_inputs=True)
        r = process.call("bind_drivers", session=rt.session, frame=int(frame))
    finally:
        if now != frame:
            scene.frame_set(now)
    _keep_bind(scalp, r)
    return r


def attach_guides(scalp, obj, guides=None, frame=None):
    """Attach guides (IDs; default: the selected ones) to the driver curve `obj`: they (and their
    children) follow it. The curve is added as a driver and the drivers bound at the bind's frame
    (`frame`, else 0). Returns the guide IDs."""
    from . import tools
    ids = sorted(set(int(g) for g in (guides if guides is not None else tools.selected_guides(scalp))))
    if not ids:
        raise HelperError("bad_request", "no guides to attach: select some with the GroomLab select tool")
    index = add_drivers(scalp, [obj])[obj.name]
    _keep_bind(scalp, call(scalp, "attach_guides", driver=index, guides=ids))
    bound = driver_bind(scalp)
    bind_drivers(scalp, frame=bound.get("frame", 0) if frame is None else frame)
    return ids


def detach_guides(scalp, guides=None, obj=None):
    """Detach guides (default: the selected ones) from `obj`, or from every driver: they stay as
    groomed again. Returns how many were detached."""
    from . import tools
    ids = sorted(set(int(g) for g in (guides if guides is not None else tools.selected_guides(scalp))))
    args = {"guides": ids}
    if obj is not None:
        entry = next((d for d in scalp.groomlab.drivers if d.object == obj), None)
        if entry is None:
            return 0
        args["driver"] = entry.index
    r = _keep_bind(scalp, call(scalp, "detach_guides", **args))
    return int(r.get("detached", 0))


def remove_drivers(scalp, objects=None):
    """Forget the driver curves (`objects`, or every one): the guides attached to them stay as bound
    (as groomed). Returns how many were removed."""
    kept = scalp.groomlab.drivers
    count = 0
    for i in reversed(range(len(kept))):
        if objects is None or kept[i].object in objects:
            kept.remove(i)
            count += 1
    rt = _session(scalp)
    sync_drivers(scalp, rt, force=True)
    groom.mark(scalp, "eval")
    return count


def _guide_shapes(scalp, ids, frame=0):
    """{guide ID: its points in the scalp's space} of the guides as groomed (not posed), on the scalp
    as it is at `frame` (Maya's create_drivers: the bind frame), from the helper: the hierarchy's
    guides or the Guides object's, whichever the groom edits. The scene goes there and back."""
    scene = groom.scene_of(scalp)
    now = scene.frame_current
    if now != frame:
        scene.frame_set(int(frame))
    try:
        rt = _session(scalp, scene)
        r = process.call("get_guides", session=rt.session, source=rt.target or "auto", pose="rest")
    finally:
        if now != frame:
            scene.frame_set(now)
    a = r.get("arrays") or {}
    if not r.get("guides"):
        return {}
    client = process.client()
    points = client.array(a["points"]).astype(np.float64).reshape(-1, 3)
    counts = client.array(a["counts"]).astype(np.int64).ravel()
    gids = client.array(a["ids"]).astype(np.int64).ravel()
    out, start = {}, 0
    wanted = set(ids)
    for n, gid in zip(counts, gids):
        if int(gid) in wanted and n >= 2:
            out[int(gid)] = points[start:start + n]
        start += int(n)
    return out


def create_drivers(scalp, guides=None, per_guide=False, frame=None):
    """Driver curves made from guides (IDs; default: the selected ones), attached and bound: one
    down the middle of them all (the mean of their shapes, root to tip), or with `per_guide` one on
    each guide exactly (the guide then follows it as if bound to it directly). Each is a poly curve
    object beside the scalp, its origin at its root. Returns the curve objects."""
    from . import tools
    ids = sorted(set(int(g) for g in (guides if guides is not None else tools.selected_guides(scalp))))
    if not ids:
        raise HelperError("bad_request", "no guides to make drivers from: select some with the GroomLab select tool")
    if frame is None:
        frame = driver_bind(scalp).get("frame", 0)
    shapes = _guide_shapes(scalp, ids, frame)
    if not shapes:
        raise HelperError("state", "the guides %s have no points" % ids)
    count = max(len(p) for p in shapes.values())
    world = np.array(scalp.matrix_world, np.float64)
    lines = {}
    if per_guide:
        for gid, p in sorted(shapes.items()):
            lines[gid] = [gid], p
    else:
        mean = np.mean([_resampled(p, count) for p in shapes.values()], axis=0) if len(shapes) > 1 else list(shapes.values())[0]
        lines[min(shapes)] = sorted(shapes), mean
    scene = groom.scene_of(scalp)
    made = []
    for key, (attached, local) in lines.items():
        pts = np.asarray(local, np.float64) @ world[:3, :3].T + world[:3, 3]
        name = "%s_driver_%d" % (scalp.name, key) if per_guide else "%s_driver" % scalp.name
        data = bpy.data.curves.new(name, "CURVE")
        data.dimensions = "3D"
        spline = data.splines.new("POLY")
        spline.points.add(len(pts) - 1)
        root = pts[0]
        for k, p in enumerate(pts):
            spline.points[k].co = (float(p[0] - root[0]), float(p[1] - root[1]), float(p[2] - root[2]), 1.0)
        obj = bpy.data.objects.new(name, data)
        obj.location = tuple(float(v) for v in root)  # the origin at the root: rotating it swings it from there
        (scalp.users_collection[0] if scalp.users_collection else scene.collection).objects.link(obj)
        made.append((obj, attached))
    bpy.context.view_layer.update()
    add_drivers(scalp, [obj for obj, _ in made])
    for obj, attached in made:
        entry = next(d for d in scalp.groomlab.drivers if d.object == obj)
        _keep_bind(scalp, call(scalp, "attach_guides", driver=entry.index, guides=attached))
    bind_drivers(scalp, frame=frame)
    return [obj for obj, _ in made]


def add_scalp(scalp, obj, name=None, wire=True):
    """Add > Scalp (Maya's add_scalp): `obj`'s mesh another scalp of the groom, joined after its own:
    hair grows on it too. Kept posed frame by frame; with `wire`, a Scalp node reading it, a Scatter
    (the groom's own Scatter's settings, a seed of its own) and an Interpolate (the groom's guides)
    grow its hair, merged into the strands right after the groom's own Interpolate. Returns its name."""
    if obj is None or obj.type != "MESH":
        raise HelperError("bad_request", "a scalp is a mesh object")
    if obj == scalp:
        raise HelperError("bad_request", "%s is the groom's scalp already" % obj.name)
    name = name or "".join(c if c.isalnum() or c == "_" else "_" for c in obj.name)
    if not name or name == "scalp" or name[0].isdigit():
        name = "scalp_" + name
    kept = scalp.groomlab.extra_scalps
    taken = next((s for s in kept if s.object == obj), None)
    if taken is not None and taken.name != name:
        raise HelperError("bad_request", "%s is a scalp of the groom already (%s)" % (obj.name, taken.name))
    entry = kept.get(name)
    existing = entry is not None
    if entry is None:
        entry = kept.add()
        entry.name = name
    entry.object = obj
    sync_extra_scalps(scalp, _session(scalp), force=True)
    if existing or not wire:
        groom.mark(scalp, "eval")
        return name
    # Every host's graph (graph_inserts.h insertScalp): a Scalp node reading it, a Scatter and an
    # Interpolate as the groom's own, merged with the hair; a Scalp node reading it already: the graph stays.
    g = GraphEdits(scalp)
    if g.edit(op="insert_scalp", mesh=name)["merge"] is None:
        groom.mark(scalp, "eval")
        return name
    g.finish()
    return name


def add_motion(scalp, kind, params=None):
    """Add > Wind / Jiggle (Maya's add_wind, add_jiggle): a node of `kind` with `params` over its
    spec's defaults, just before the output but before a Collide or Cards ending the chain: every
    host's (graph_inserts.h insertMotion). Returns its name."""
    if kind not in ("Wind", "Jiggle"):
        raise HelperError("bad_request", "a motion node is Wind or Jiggle, not %s" % kind)
    g = GraphEdits(scalp)
    name = g.edit(op="insert_motion", type=kind, params=dict(params or {}))["name"]
    g.finish()
    return name


def remove_scalp(scalp, name):
    """A scalp of the groom's dropped (Maya's remove_scalp): its mesh, and in the graph its Scalp
    nodes with what they alone feed (its Scatter, its Interpolate; the Merge joining them passes the
    rest through): every host's (graph_inserts.h removeScalpNodes)."""
    kept = scalp.groomlab.extra_scalps
    i = kept.find(name)
    if i >= 0:
        kept.remove(i)
    sync_extra_scalps(scalp, _session(scalp), force=True)
    g = GraphEdits(scalp)
    if g.edit(op="remove_scalp_nodes", mesh=name).get("changed"):
        g.finish()
    groom.mark(scalp, "eval")


def prototype_from_selection(scalp, node, obj):
    """An Instance or Scales node's Object(s): `obj`'s mesh, or each of a list of them (variants, one
    per instance; Maya's Object(s) from Selection), sent as the graph's meshes of their names and
    named by the node, separated by commas; hidden, so only their instances show and render.
    Returns the param's text."""
    objs = list(obj) if isinstance(obj, (list, tuple)) else [obj]
    if not objs or any(o is None or o.type != "MESH" for o in objs):
        raise HelperError("bad_request", "select the mesh(es) to instance")
    g = GraphEdits(scalp)
    if g.node_type(node) not in ("Instance", "Scales"):
        raise HelperError("bad_request", "%s is not an Instance or Scales node" % node)
    set_prototypes(scalp, objs, replace=False)
    text = process.call("prototype_text", names=[o.name for o in objs])["text"]  # (the core's rule)
    g.set_param(node, "prototype", text)
    g.finish()
    for o in objs:
        o.hide_set(True)
        o.hide_render = True
    return text


# ---- Graph inserts: Maya's add_simulate, add_collider, create_cards, add_feathers, add_braid ------------

class GraphEdits(object):
    """Edits of a groom's graph as Maya's GraphModel makes them, through the helper's edit_graph (each
    node's defaults fitted to the scalp): the graph read again after each, kept here. finish() hands
    the result to the panels, the Graph Editor and the groom (one Blender undo step: the graph kept
    on the scalp object, graph_tree.after_undo)."""

    def __init__(self, scalp):
        from . import graph as graph_mod
        self.scalp = scalp
        self.rt = graph_mod._ensure(scalp)
        self.reload()

    def reload(self):
        self.graph = process.call("get_graph", session=self.rt.session)["graph"]
        self.graph.setdefault("nodes", [])
        self.graph.setdefault("connections", [])

    def edit(self, **args):
        r = process.call("edit_graph", session=self.rt.session, **args)
        self.reload()
        return r

    @property
    def output(self):
        return self.graph.get("output") or "output"

    def names(self):
        return [n["name"] for n in self.graph["nodes"]]

    def of_type(self, kind):
        return [n["name"] for n in self.graph["nodes"] if n.get("type") == kind]

    def node(self, name):
        return next((n for n in self.graph["nodes"] if n["name"] == name), None)

    def node_type(self, name):
        n = self.node(name)
        return n.get("type") if n else None

    def param(self, name, param, default=None):
        n = self.node(name) or {}
        return (n.get("params") or {}).get(param, default)

    def set_param(self, name, param, value):
        process.call("set_param", session=self.rt.session, node=name, param=param, value=value)
        self.reload()

    def unique_name(self, base):
        """The core's rule (GraphEdit::uniqueName): graph_tree.unique_name, the add-on's one copy."""
        from . import graph_tree
        return graph_tree.unique_name(base, set(self.names()))

    def source_of(self, node, input_name):
        c = next((c for c in self.graph["connections"] if c["to"] == node and c["input"] == input_name), None)
        return c["from"] if c else None

    def downstream_of(self, node):
        return [(c["to"], c["input"]) for c in self.graph["connections"] if c["from"] == node]

    def position(self, name):
        ui = (self.node(name) or {}).get("ui") or {}
        return float(ui.get("x", 0.0)), float(ui.get("y", 0.0))

    def add(self, kind, base=None, params=None, at=None):
        args = {"op": "add_node", "type": kind, "name": self.unique_name(base or kind), "params": params or {}}
        if at is not None:
            args["x"], args["y"] = float(at[0]), float(at[1])
        return self.edit(**args)["name"]

    def connect(self, src, dst, input_name, output=None):
        args = {"op": "connect", "from": src, "to": dst, "input": input_name}
        if output:
            args["output"] = output
        return self.edit(**args)

    def set_positions(self, positions):
        if positions:
            self.edit(op="set_positions", positions={k: [float(v[0]), float(v[1])] for k, v in positions.items()})

    # A node into the flow, every host's (graph_inserts.h insertBetween, insertBefore, insertAfter).

    def insert_between(self, src, dst, node, node_input="strands"):
        """src -> node -> dst in place of every src -> dst link."""
        self.edit(op="insert_between", node=node, nodeInput=node_input, **{"from": src, "to": dst})

    def insert_before(self, anchor, node, input_name="strands", node_input="strands"):
        """`node` between what feeds anchor's input and anchor, a row below it."""
        self.edit(op="insert_before", anchor=anchor, node=node, input=input_name, nodeInput=node_input)

    def insert_after(self, anchor, node, node_input="strands"):
        """`node` right after anchor in its chain, half a column right of and a row below it."""
        self.edit(op="insert_after", anchor=anchor, node=node, nodeInput=node_input)

    def finish(self):
        from . import graph as graph_mod
        graph_mod._changed(self.scalp, self.rt)
        return self.graph


def add_simulate(scalp, params=None):
    """Add Simulate Node (Maya's add_simulate): a Simulate node between the guides and every
    Interpolate they feed, so the strands follow the simulated guides; bypass or delete it and the
    groom is as it was. Returns the node's name."""
    g = GraphEdits(scalp)
    node = g.edit(op="insert_simulate", params=params or {})["name"]  # every host's (graph_inserts.h)
    g.finish()
    return node


def add_guide_cache(scalp, path, object_name=""):
    """Load Guide Cache (every host's): a GuideCache node reading `path` (Alembic curves simulated
    elsewhere, each with its guide's ID as strandId) right after the Guides node, feeding all it
    fed, so the guides take the cache's poses and the groom stays. A GuideCache already there
    reads the new file. Returns the node's name."""
    g = GraphEdits(scalp)
    node = g.edit(op="insert_guide_cache", path=path, object=object_name or "")["name"]  # every host's (graph_inserts.h)
    g.finish()
    return node


def add_collider(scalp, obj, name=None, wire=True):
    """Add > Collider (Maya's add_collider): `obj`'s mesh kept off by the strands. It is sent as the
    graph's mesh `name` (the object's name by default) and kept posed frame by frame; a ColliderMesh
    node reads it and, with `wire`, a Collide node goes just before the output (off the scalp too).
    An existing collider of that name takes the new object, the graph left alone. Returns the
    ColliderMesh node's name."""
    if obj is None or obj.type != "MESH":
        raise HelperError("bad_request", "a collider is a mesh object")
    if obj == scalp:
        raise HelperError("bad_request", "the groom's own scalp is not a collider: pick another mesh")
    name = name or collider_name(obj)
    kept = scalp.groomlab.colliders
    entry = kept.get(name)
    existing = entry is not None
    if entry is None:
        entry = kept.add()
        entry.name = name
    entry.object = obj
    rt = _session(scalp)
    sync_colliders(scalp, rt, force=True)
    g = GraphEdits(scalp)
    node = next((n for n in g.of_type("ColliderMesh") if g.param(n, "name") == name), None)
    if existing and node is not None:
        groom.mark(scalp, "eval")
        return node
    node = g.edit(op="insert_collider", mesh=name, wire=bool(wire))["name"]  # every host's (graph_inserts.h)
    g.finish()
    return node


def remove_collider(scalp, name):
    """A collider dropped (Maya's remove_collider): its mesh, and in the graph its ColliderMesh nodes
    with the Collide nodes they feed passing their strands through: every host's (graph_inserts.h
    removeColliderNodes)."""
    kept = scalp.groomlab.colliders
    i = kept.find(name)
    if i >= 0:
        kept.remove(i)
    sync_colliders(scalp, _session(scalp), force=True)
    g = GraphEdits(scalp)
    if g.edit(op="remove_collider_nodes", mesh=name).get("changed"):
        g.finish()
    groom.mark(scalp, "eval")


def add_cards(scalp, lod="mid"):
    """Add > Cards > Hero / Mid / Low (Maya's create_cards with lod): a Cards node before the output
    when the graph has none, then every Cards node set for that level of detail, each by what it cards
    (hair, feathers or both: the core's card presets). Returns the first Cards node."""
    g = GraphEdits(scalp)
    node = g.edit(op="insert_cards")["name"]  # every host's (graph_inserts.h insertCards): one only when there is none
    process.call("cards_preset", session=g.rt.session, lod=lod)
    g.reload()
    g.finish()
    return node


def feather_designs():
    """The feather designs there are: the presets named feathers_<design>."""
    from . import graph as graph_mod
    return [p[0][len("feathers_"):] for p in graph_mod.presets() if p[0].startswith("feathers_")]


def bake_to_guides(scalp, node="", group="baked", density=1.0):
    """Bake Node to Guides (Maya's bake.bake_guides): node `node`'s strands or guides ("" the groom's
    output), as they are now at `density`, become primary guides of root group `group` (made when
    new, added to otherwise) the Groom Tools brush, one GroomLab undo step. Returns the helper's
    answer (node, group, guides, ids)."""
    from . import tools
    if not tools.is_hierarchy(scalp):
        raise HelperError("state", "this groom's guides are Blender curves: Bake Node to Guides needs a groom made "
                                   "with GroomLab's tools")
    r = tools.call(scalp, "bake_to_guides", node=node or "", group=group or "baked", density=float(density))
    tools.after_edit(scalp, groom.scene_of(scalp), r.get("undo"), refresh=True)
    return r


def bakeable_nodes(scalp):
    """The graph's nodes Bake Node to Guides takes (its choices): the core's GraphEdit::bakeable."""
    rt = groom.ensure(scalp)
    facts = process.call("graph_nodes", session=rt.session)["nodes"]
    return [name for name, f in facts.items() if f.get("bakeable")]


def import_alembic_curves(scalp, path, object_name="", samples=24):
    """An Alembic file's curves as the groom's guides (Maya's import_guides_from_alembic): the graph's
    guides node becomes an ImportCurves node reading `path`, rooted on the scalp. The curves are read
    as GroomLab's and Maya's Alembic files have them (Y up, centimeters). Returns the helper's answer
    (curves)."""
    from . import graph as graph_mod, graph_tree
    rt = graph_mod._ensure(scalp)
    r = process.call("import_alembic_curves", session=rt.session, path=path, object=object_name or "",
                     samples=int(samples))
    graph_mod._changed(scalp, rt)
    graph_tree.graph_changed(scalp)
    return r


def feather_guide_groups(scalp):
    """The guide groups whose guides grow one feather each (Maya's feather_guide_groups): the groups
    of the Guides nodes feeding a feather design (a Propagate, or a Compound with one), in the
    graph's order (every host's: graph_inserts.h); a "feathers" group the graph does not read yet too."""
    from . import tools
    rt = groom.ensure(scalp)
    found = list(process.call("feather_groups", session=rt.session).get("guideGroups") or [])
    if "feathers" not in found and tools.is_hierarchy(scalp) and \
            "feathers" in [g.get("name") for g in (tools.call(scalp, "guides_info").get("groups") or [])]:
        found.append("feathers")
    return found


def _ensure_group(scalp, group):
    from . import tools
    names = [x.get("name") for x in (tools.call(scalp, "guides_info").get("groups") or [])]
    if group not in names:
        tools.call(scalp, "guides_edit", op="add_group", name=group)


def curve_points(obj, scalp):
    """A curve object's curves as point lists in the scalp object's space: hair Curves (each curve)
    or a Curve (each spline's points; a Bezier spline's control points), first point the root."""
    m = np.array(scalp.matrix_world.inverted() @ obj.matrix_world, np.float64)
    out = []
    if obj.type == "CURVES":
        c = obj.data
        if not len(c.points):
            return out
        pos = np.empty(len(c.points) * 3, np.float32)
        c.attributes["position"].data.foreach_get("vector", pos)
        offsets = np.empty(len(c.curves) + 1, np.int32)
        c.curve_offset_data.foreach_get("value", offsets)
        pos = pos.reshape(-1, 3)
        out = [pos[offsets[i]:offsets[i + 1]] for i in range(len(c.curves))]
    elif obj.type == "CURVE":
        for spline in obj.data.splines:
            if spline.type == "BEZIER":
                out.append(np.array([tuple(p.co) for p in spline.bezier_points], np.float32))
            else:
                out.append(np.array([tuple(p.co)[:3] for p in spline.points], np.float32))
    return [(p @ m[:3, :3].T + m[:3, 3]).astype(np.float32) for p in out if len(p) >= 2]


GUIDE_CURVES_OF = "groomlab_guides_of"  # a Guides to Curves object: the groom (scalp name) it came from


def guides_to_curves(scalp, context=None, selected_only=True):
    """Guides to Curves (Maya's guides_to_curves): a hair Curves object per guide group (the selected
    guides, else every primary guide), each curve tagged with its guide's ID (groomlab_id), placed as
    the scalp is, to edit with Blender's tools and bring back with Curves to Guides. Returns the objects."""
    from . import tools
    if not tools.is_hierarchy(scalp):
        raise HelperError("state", "this groom's guides are Blender curves already")
    context = context or bpy.context
    rt = _session(scalp)
    r = process.call("get_guides", session=rt.session, source="hierarchy")
    client = process.client()
    a = r.get("arrays") or {}
    if not r.get("guides"):
        raise HelperError("state", "the groom has no guides")
    points = client.array(a["points"]).astype(np.float32).reshape(-1, 3)
    counts = client.array(a["counts"]).astype(np.int64).ravel()
    ids = client.array(a["ids"]).astype(np.int64).ravel()
    groups = r.get("groups") or [""] * len(ids)
    wanted = None
    if selected_only:
        sel = set(int(i) for i in (tools.call(scalp, "selection_get").get("selection") or []))
        wanted = sel or None
    starts = np.concatenate([[0], np.cumsum(counts)])
    by_group = {}
    for i, gid in enumerate(ids):
        if wanted is not None and int(gid) not in wanted:
            continue
        by_group.setdefault(groups[i] or "guides", []).append(i)
    made = []
    for group, members in sorted(by_group.items()):
        curves = bpy.data.hair_curves.new("%s_%s_curves" % (scalp.name, group))
        curves.add_curves([int(counts[i]) for i in members])
        pts = np.concatenate([points[starts[i]:starts[i + 1]] for i in members]).astype(np.float32)
        curves.attributes["position"].data.foreach_set("vector", pts.ravel())
        groom._ids_attribute(curves).data.foreach_set("value", ids[members].astype(np.int32))
        obj = bpy.data.objects.new(curves.name, curves)
        obj.matrix_world = scalp.matrix_world.copy()
        obj[GUIDE_CURVES_OF] = scalp.name
        obj["groomlab_group"] = group
        (context.collection or context.scene.collection).objects.link(obj)
        made.append(obj)
    return made


def curves_to_guides(scalp, objects):
    """Curves to Guides (Maya's curves_to_guides): curves from Guides to Curves reshape their guides in
    place (the same IDs), any other curve becomes a new guide (in the group picked). One undo step a
    kind. Returns {"changed": n, "added": n}."""
    from . import tools
    if not tools.is_hierarchy(scalp):
        raise HelperError("state", "this groom's guides are Blender curves: sculpt them directly")
    tagged = [o for o in objects if o.get(GUIDE_CURVES_OF) == scalp.name and o.type == "CURVES"]
    others = [o for o in objects if o not in tagged]
    out = {"changed": 0, "added": 0}
    if tagged:
        rt = _session(scalp)
        client = process.client()
        pts, counts, ids = [], [], []
        for obj in tagged:
            c = obj.data
            m = np.array(scalp.matrix_world.inverted() @ obj.matrix_world, np.float64)
            pos = np.empty(len(c.points) * 3, np.float32)
            c.attributes["position"].data.foreach_get("vector", pos)
            pos = pos.reshape(-1, 3).astype(np.float64) @ m[:3, :3].T + m[:3, 3]
            offsets = np.empty(len(c.curves) + 1, np.int32)
            c.curve_offset_data.foreach_get("value", offsets)
            a = c.attributes.get(groom.GUIDE_ID)
            tags = np.zeros(len(c.curves), np.int32)
            if a is not None and a.domain == "CURVE":
                a.data.foreach_get("value", tags)
            for k in range(len(c.curves)):
                pts.append(pos[offsets[k]:offsets[k + 1]].astype(np.float32))
                counts.append(offsets[k + 1] - offsets[k])
                ids.append(int(tags[k]))
        _level, group = tools.group_target(bpy.context.scene)
        r = process.call("set_guides", session=rt.session, target="hierarchy", keepMissing=True, group=group,
                         **client.put(points=np.concatenate(pts), counts=np.asarray(counts, np.int32),
                                      ids=np.asarray(ids, np.uint64)))
        out["changed"] += int(r.get("changed") or 0)
        out["added"] += len(r.get("added") or [])
        tools.keep_state(scalp)
    if others:
        _level, group = tools.group_target(bpy.context.scene)
        out["added"] += guides_from_curves(scalp, others, group or "primary")
    groom.mark(scalp, "eval")
    return out


def strands_to_curves(scalp, context=None):
    """Strands to Curves (Maya's strands_to_curves): the groom's strands as they show (the hair object:
    the preview's strands, with their widths and channels as attributes) copied into a standalone
    hair Curves object of their own. Returns it."""
    context = context or bpy.context
    hair = scalp.groomlab.hair
    if hair is None or hair.type != "CURVES" or not len(hair.data.curves):
        raise HelperError("state", "the groom shows no strands yet")
    data = hair.data.copy()
    data.name = "%s_strands" % scalp.name
    obj = bpy.data.objects.new(data.name, data)
    obj.matrix_world = hair.matrix_world.copy()
    if hasattr(obj, "groomlab"):
        obj.groomlab.role = "NONE"
    (context.collection or context.scene.collection).objects.link(obj)
    return obj


def guides_from_curves(scalp, objects, group):
    """Curve objects (drawn from the scalp: each curve's first point its root) as new guides of guide
    group `group`, made when missing (Maya's guides_from_curves). Returns the guides added."""
    from . import tools
    curves = [p for obj in objects for p in curve_points(obj, scalp)]
    if not curves:
        return 0
    if not tools.is_hierarchy(scalp):
        raise HelperError("state", "this groom's guides are Blender curves: sculpt them, or make a groom with "
                                   "GroomLab's tools for guide groups")
    rt = _session(scalp)
    client = process.client()
    points = np.concatenate(curves).astype(np.float32)
    counts = np.array([len(p) for p in curves], np.int32)
    r = process.call("set_guides", session=rt.session, target="hierarchy", keepMissing=True, group=group,
                     **client.put(points=points, counts=counts, ids=np.zeros(len(curves), np.uint64)))
    tools.keep_state(scalp)
    return len(r.get("added") or [])


def add_feathers(scalp, design="contour", source="scatter", weights=None, curves=None, group="feathers",
                 keep_hair=True, density=None):
    """Add > Feathers (Maya's add_feathers): barbs on shafts, a design from the preset feathers_<design>
    (or several sharing the shafts, a Feather Design node each wired into one Grow Feathers node,
    `weights` their shares). `source` "scatter": a new
    Scatter shaped by the guides; "guides": the guide group `group` (curve objects `curves` join it
    first), each guide a hand-placed feather; "node" or "node.output": what a node of the graph gives.
    Merged with the hair before the output (`keep_hair`). Every host's graph edit (graph_inserts.h
    insertFeathers). Returns {"shafts", "split" (None), "designs" ([the Grow Feathers node]), "merge"}."""
    designs = [design] if isinstance(design, str) else list(design)
    if source == "guides":  # the guides before the graph reads them
        _ensure_group(scalp, group)
        if curves:
            guides_from_curves(scalp, curves, group)
    g = GraphEdits(scalp)
    args = {"op": "insert_feathers", "designs": designs, "source": source, "group": group, "keepHair": bool(keep_hair)}
    if weights:
        args["weights"] = [float(w) for w in weights]
    if density is not None:
        args["density"] = float(density)
    r = g.edit(**args)
    g.finish()
    return {k: r.get(k) for k in ("shafts", "split", "designs", "merge")}


# ---- The Feather Designer (issue 178): a Grow Feathers node's designs, every host's edits ----------

def feather_designs_nodes(scalp):
    """The graph's Grow Feathers nodes (Add > Feathers makes one), in the graph's order."""
    return list(call(scalp, "feather_designs").get("nodes") or [])


def feather_design_grower(scalp, design):
    """The Grow Feathers node Feather Design node `design` is wired into ("" none)."""
    return str((call(scalp, "feather_designs").get("growers") or {}).get(design) or "")


def feather_designs_in(scalp, node=""):
    """Node `node`'s designs ("" the first Grow Feathers node's): dicts of name (its Feather Design
    node), id (its input), weight, params (that node's, JSON text), mapParam (the node's param saying
    where it grows) and shape (its drawn shape's text, "" none)."""
    return list(call(scalp, "feather_designs", node=node or "").get("designs") or [])


def feather_designs_pick_by(scalp, node=""):
    """How node `node` ("" the first Grow Feathers node) shares its shafts out: "random", "map",
    "maps" or "channel" ("" no such node)."""
    return str(call(scalp, "feather_designs", node=node or "").get("pickBy") or "")


def feather_shaft_length(scalp, node=""):
    """How long node `node`'s shafts are (the Feather Designer grows its preview on a shaft this long:
    graph_inserts.h featherShaftLength)."""
    return float(call(scalp, "feather_designs", node=node or "").get("shaftLength") or 1.0)


def _edit_designs(scalp, **args):
    g = GraphEdits(scalp)
    r = g.edit(**args)
    g.finish()
    return r


def set_feather_design_shape(scalp, node, design, shape):
    """Design `design`'s drawn shape (the shape's text, "" none: its params shape it), on each of its
    Propagates. One undo step."""
    _edit_designs(scalp, op="set_feather_design_shape", node=node, design=design, shape=shape or "")


def add_feather_design(scalp, node, preset=None, weight=1.0, name=""):
    """A design from preset feathers_<preset> (fitted to the scalp; None: a plain feather, named
    "feather") joins node `node`, with the next ID and share `weight`. Returns its name (unique in
    the node)."""
    return _edit_designs(scalp, op="add_feather_design", node=node, design=preset or "plain", weight=float(weight),
                         name=name or preset or "feather").get("name")


def set_feather_design_value(scalp, node, design, control, value):
    """A part's control of design `design` (feather_design_controls' name: "count", "pattern",
    "dye"...) set to `value` (a number, True/False, a choice's name, [r, g, b] 0-1, a curve's keys). One undo step."""
    _edit_designs(scalp, op="set_feather_design_value", node=node, design=design, control=control, value=value)


def start_feather_design_from(scalp, node, design, preset):
    """Every part of design `design` set from preset feathers_<preset> (fitted to the scalp): its
    drawing and groom groups kept. One undo step."""
    _edit_designs(scalp, op="start_feather_design_from", node=node, design=design, preset=preset)


def feather_design_controls(params, length=0.0):
    """A design's controls part by part (its params as feather_designs_in gives them; [] for a design
    that is a graph of its own): dicts of group, name, label, description, kind, unit, value, choices,
    min, max, soft_min, soft_max; with `length` (the shafts') the fine lengths' ranges a share of it."""
    return feather_canvas("controls", params=params, length=float(length))["controls"]


def remove_feather_design(scalp, node, design):
    """Design `design` leaves node `node` (its shafts go to the others; the IDs stay)."""
    _edit_designs(scalp, op="remove_feather_design", node=node, design=design)


def rename_feather_design(scalp, node, design, new_name):
    """Design `design` renamed; returns the name it got (unique in the node)."""
    return _edit_designs(scalp, op="rename_feather_design", node=node, design=design, newName=new_name).get("name")


def set_feather_design_weight(scalp, node, design, weight):
    """Design `design`'s share of the shafts."""
    _edit_designs(scalp, op="set_feather_design_weight", node=node, design=design, weight=float(weight))


def feather_canvas(op, **args):
    """The Feather Designer canvas's core work (feather_designer.h, through the helper: it needs no
    groom): op "hit", "outline", "outline_point", "outline_share", "mirrored", "starter", "preview",
    "trace", or one of the shape's edits (move_outline_point, add_outline_point, ...: answers the
    shape's new text, the index made and whether it changed)."""
    return process.call("feather_canvas", op=op, **args)


def add_braid(scalp, curves=None, style="three", group="braids", width=0.25, frequency=1.0, region=0.25,
              dutch=False, feed=None, tightness=None):
    """Add > Braid on Curves (Maya's add_braid): curve objects `curves` (drawn from the scalp along the
    braids) become guide group `group`, else its guides are the paths (draw them with Draw); a Braid
    node after the Interpolate braids the strands along them (cornrows fed along the scalp).
    `tightness`, frequency's name before, is taken too. Every host's graph edit (graph_inserts.h
    insertBraid). Returns the Braid node's name."""
    _ensure_group(scalp, group)  # the guides before the graph reads them
    if curves:
        guides_from_curves(scalp, curves, group)
    if tightness is not None:
        frequency = tightness
    params = {"style": style, "width": float(width), "frequency": float(frequency), "region": float(region),
              "dutch": bool(dutch)}
    if feed is not None:
        params["feed"] = bool(feed)  # (left out: on for a cornrow)
    g = GraphEdits(scalp)
    braid = g.edit(op="insert_braid", group=group, params=params)["name"]
    g.finish()
    return braid


def add_bun(scalp, curves=None, style="three", shape="coil", group="buns"):
    """Add > Bun (Maya's add_bun): curve objects `curves` (drawn from the scalp the way each bun
    stands) become guide group `group`, one bun each, else its guides place them (draw them with
    Draw); a Bun node coils a path round each stem (shape coil or flat) and a Braid after the
    Interpolate gathers the hair into them. Every host's graph edit (graph_inserts.h insertBun).
    Returns {"bun", "braid"}."""
    _ensure_group(scalp, group)  # the guides before the graph reads them
    if curves:
        guides_from_curves(scalp, curves, group)
    g = GraphEdits(scalp)
    r = g.edit(op="insert_bun", group=group, style=style, params={"style": shape})
    g.finish()
    return {"bun": r["bun"], "braid": r["braid"]}


def sculpt_braid_sections(scalp, braid):
    """Sculpt Sections on Braid node `braid` (Maya's sculpt_braid_sections): a Sculpt node of its
    sections and a FollowGuides after it carrying its hair along them (every host's graph edit,
    graph_inserts.h insertBraidSculpt; a Braid that has them keeps them), then the brushes shape that
    Sculpt node's guides. Returns {"sculpt", "follow", "made"}."""
    from . import tools
    g = GraphEdits(scalp)
    r = g.edit(op="insert_braid_sculpt", braid=braid)
    g.finish()
    tools.sculpt_target(scalp, node=r["sculpt"])
    return {k: r.get(k) for k in ("sculpt", "follow", "made")}


def done_sculpt_sections(scalp):
    """Done Sculpting Sections (and Esc in the brush tool while the brushes shape a Sculpt node):
    the brushes shape the guides again, the braid's path among them; the sections' strokes stay in
    their Sculpt node. Returns {"node": the Sculpt node left, "braid": the Braid whose sections it
    brushed} (None each when the brushes shaped no Sculpt node)."""
    from . import tools
    target = tools.sculpt_target(scalp).get("target") or {}
    if target.get("kind") != "node":
        return {"node": None, "braid": None}
    tools.sculpt_target(scalp, base=True)
    return {"node": target.get("name"), "braid": target.get("braid")}


def set_prototypes(scalp, objects, replace=True):
    """Meshes the groom's Instance nodes (scales' plates of your own) name, in their own object space
    (their up is the prototype's +Y, its long axis), with per-corner normals and UVs."""
    rt = _session(scalp)
    client = process.client()
    meshes = {}
    for name, obj in _named(objects):
        mesh = obj.data
        n = len(mesh.vertices)
        points = np.empty(n * 3, np.float32)
        mesh.vertices.foreach_get("co", points)
        counts = np.empty(len(mesh.polygons), np.int32)
        mesh.polygons.foreach_get("loop_total", counts)
        indices = np.empty(len(mesh.loops), np.int32)
        mesh.loops.foreach_get("vertex_index", indices)
        arrays = dict(points=points.reshape(-1, 3), faceCounts=counts, faceIndices=indices)
        normals = np.empty(len(mesh.loops) * 3, np.float32)
        mesh.corner_normals.foreach_get("vector", normals)
        arrays["normals"] = normals.reshape(-1, 3)
        corner = _corner_uvs(mesh)
        if corner is not None:
            arrays["uvs"] = corner
        meshes[name] = client.put(**arrays)
    return process.call("set_meshes", session=rt.session, kind="prototype", replace=bool(replace), meshes=meshes)


def set_other_scalps(scalp, objects):
    """The groom's other scalps in the order they join ({name: object} or objects, named after them;
    letters, digits and _): hair grows on them too where a Scalp node names them (Maya's add_scalp
    without the graph wiring). Returns meshes_info."""
    rt = _session(scalp)
    client = process.client()
    scalps = []
    for name, obj in _named(objects):
        entry = dict(client.put(**mesh_arrays(obj, scalp)))
        entry["name"] = name
        scalps.append(entry)
    return process.call("set_scalps", session=rt.session, scalps=scalps)


def meshes_info(scalp):
    return call(scalp, "meshes_info")


# ---- Transfer Groom to Scalp ------------------------------------------------------------------------

def transfer(scalp, target, method=None, fit=False, maps=True, markers=None, keep_lengths=False, fit_size=False,
             own=False):
    """Move the groom onto `target`'s mesh (Maya's transfer_groom): guides, parts and flow re-rooted
    by `method` (TRANSFER_METHODS; "bounds" when only `fit`), painted maps projected, the scale kept
    (or fitted to the new scalp's size with `fit_size`). `markers`: pairs [(old point, new point)] in
    the scalp object's space (None: the stored ones). The target is read in the scalp object's space,
    as it shows; the groom stays on this scalp object (the helper's session now holds the target's
    mesh). With `own` the target object owns the groom after (move_groom: its hair and guides objects
    go to it): the target is read in its own object space then (where the groom lives once it owns
    it), the markers' new points in it too. One undo step; undo answers scalpChanged (and with `own`
    the groom goes back to its scalp: undo_moves). Returns the helper's answer."""
    args = dict(maps=bool(maps), keepLengths=bool(keep_lengths), fitSize=bool(fit_size), fit=bool(fit))
    if method:
        args["method"] = method
    if markers is not None:
        args["markers"] = [{"old": list(map(float, a)), "new": list(map(float, b))} for a, b in markers]
    rt = _session(scalp)
    arrays = mesh_arrays(target, None if own else scalp)
    arrays.pop("restPoints", None)
    from . import library_links
    link = library_links.transferred(scalp, arrays, args)  # a linked groom: each update moves it so again
    with library_links.editable(scalp):
        r = process.call("transfer", session=rt.session, **args, **process.client().put(**arrays))
    if link:
        library_links.set_link(scalp, link)
    if not own:
        return _after_edit(scalp, r)
    move_groom(scalp, target)
    _moves[rt.uid] = {"old": scalp.name, "new": target.name, "on": "new",
                      "depth": int((r.get("undo") or {}).get("undoDepth", 0))}
    return _after_edit(target, r)


# ---- The groom's owner: the scalp object holding it ----------------------------------------------------

_moves = {}  # uid -> {"old", "new": object names, "on": "old"|"new"}: transfers that moved the groom (undo_moves)


def _copy_props(src, dst):
    """A PropertyGroup's values onto another of its kind (nested groups and collections too)."""
    for p in src.bl_rna.properties:
        k = p.identifier
        if k == "rna_type":
            continue
        if p.type == "COLLECTION":
            items_src, items_dst = getattr(src, k), getattr(dst, k)
            items_dst.clear()
            for item in items_src:
                _copy_props(item, items_dst.add())
        elif p.type == "POINTER" and not isinstance(getattr(src, k), bpy.types.ID) and \
                isinstance(getattr(src, k), bpy.types.PropertyGroup):
            _copy_props(getattr(src, k), getattr(dst, k))
        elif not p.is_readonly:
            value = getattr(src, k)
            try:
                setattr(dst, k, value[:] if getattr(p, "is_array", False) else value)
            except (TypeError, AttributeError, ValueError):
                pass


def move_groom(old, new):
    """`new` (a mesh object) owns `old`'s groom: its settings, graph and kept state, the Graph
    Editor's tree, the hair and guides objects (parented to it), the correctives' weight keys; `old`
    is a plain mesh again. The helper's session stays (the groom's uid moves with it): send `new`'s
    mesh to it in `new`'s own space (transfer's `own`)."""
    from . import graph_tree, props, tools
    if new.type != "MESH" or new.groomlab.role != "NONE":
        raise HelperError("bad_request", "%s cannot take the groom: pick a mesh without a groom" % new.name)
    g_old, g_new = old.groomlab, new.groomlab
    # The keys of what the groom animates on its scalp object: the correctives' weights, the sliders.
    bag = tools._channelbag(old)
    keyed = [(fc.data_path, [(tuple(k.co), k.interpolation) for k in fc.keyframe_points])
             for fc in (bag.fcurves if bag is not None else [])
             if fc.data_path.startswith("groomlab_tools.") or fc.data_path.startswith('["%s' % CONTROL_PREFIX)]
    with props.quiet():
        for k in [k for k in old.keys() if k.startswith(CONTROL_PREFIX)]:
            new[k] = old[k]
            try:
                new.id_properties_ui(k).update(**old.id_properties_ui(k).as_dict())
            except (TypeError, AttributeError):
                pass
        _copy_props(g_old, g_new)
        _copy_props(old.groomlab_tools, new.groomlab_tools)
        new.groomlab_tools.library_holder = False
        layer = groom.uv_layer(new.data)
        g_new.uv_map = layer.name if layer is not None else ""
        g_new.snapshot = ""
        for obj in (g_old.hair, g_old.guides):
            if obj is None:
                continue
            obj.parent = new
            obj.matrix_parent_inverse.identity()
            obj.groomlab.scalp = new
            if obj.name.startswith(old.name):
                obj.name = new.name + obj.name[len(old.name):]
            if obj.type == "CURVES" and obj.groomlab.role == "GUIDES":
                obj.data.surface = new
                if layer is not None:
                    obj.data.surface_uv_map = layer.name
        tree = graph_tree.tree_of(old)
        if tree is not None:
            tree.gl_scalp = new
            tree.name = "%s Graph" % new.name
        for path, keys in keyed:
            old_fc = bag.fcurves.find(path)
            if old_fc is not None:
                bag.fcurves.remove(old_fc)
            for (frame, value), _interp in keys:
                if path.startswith('["'):
                    new[path[2:-2]] = value
                else:
                    new.path_resolve(path.rsplit(".", 1)[0]).weight = value
                new.keyframe_insert(data_path=path, frame=frame)
            new_bag = tools._channelbag(new)
            fc = new_bag.fcurves.find(path) if new_bag is not None else None
            if fc is not None:
                for k, (_co, interp) in zip(fc.keyframe_points, keys):
                    k.interpolation = interp
        for k in [k for k in old.keys() if k.startswith(CONTROL_PREFIX)]:
            del old[k]
        from . import cards_view
        cards_view.remove_objects(old)  # the new groom makes its own
        g_old.role = "NONE"
        g_old.uid = ""
        g_old.hair = None
        g_old.guides = None
        g_old.graph_json = ""
        g_old.snapshot = ""
        g_old.groom_file = ""
        g_old.view_node = ""
        g_old.nodes.clear()
        g_old.params.clear()
        g_old.colliders.clear()
        old.groomlab_tools.state = ""
        old.groomlab_tools.corrective_weights.clear()
    groom.forget_cache()
    rt = groom.runtime(new)
    rt.keys.clear()  # the new owner's mesh, guides and colliders sent again
    rt.serial = None
    scene = groom.scene_of(new) or bpy.context.scene
    if scene.groomlab.groom == old:
        with props.quiet():
            scene.groomlab.groom = new
    return new


def undo_moves(redo=False):
    """Blender's undo or redo put the groom of a transfer back on its old scalp (or on the new one
    again): the helper's transfer is undone (redone) to match, so the session holds the owner's mesh."""
    from . import tools
    groom.forget_cache()  # the objects as undone
    for uid, m in list(_moves.items()):
        owner = groom.find(uid)
        if owner is None:
            continue
        want = "old" if owner.name == m["old"] else "new" if owner.name == m["new"] else None
        if want is None or want == m["on"]:
            continue
        rt = groom.runtime_if_any(owner)
        if rt is None or rt.session is None or not process.running():
            continue
        state = process.call("undo_state", session=rt.session)
        label = state.get("redoLabel" if want == "new" else "undoLabel")
        depth = int(state.get("undoDepth", 0)) + (1 if want == "new" else 0)
        if label != "transfer" or depth != m["depth"]:
            continue  # the helper's stack is elsewhere: that transfer is not the next step
        process.call("redo" if want == "new" else "undo", session=rt.session)
        m["on"] = want
        rt.keys.clear()
        rt.serial = None
        tools.groom_tools(owner).undo = process.call("undo_state", session=rt.session)
        groom.mark(owner, "scalp", "guides", "eval")


def follow_helper_undo(scalp, redo=False):
    """GroomLab's own Undo or Redo took a transfer back (or did it again: the helper's scalpChanged):
    the groom's owner follows, as Blender's undo would have it."""
    rt = groom.runtime_if_any(scalp)
    m = _moves.get(rt.uid) if rt is not None else None
    if m is None:
        return scalp
    state = process.call("undo_state", session=rt.session)
    if int(state.get("undoDepth", 0)) + (0 if redo else 1) != m["depth"]:
        return scalp  # another transfer (one that left the groom on its object)
    want = "new" if redo else "old"
    if m["on"] == want or scalp.name != m["new" if want == "old" else "old"]:
        return scalp
    other = bpy.data.objects.get(m[want])
    if other is None or other.type != "MESH" or other.groomlab.role != "NONE":
        return scalp
    move_groom(scalp, other)
    m["on"] = want
    groom.mark(other, "scalp", "guides", "eval")
    return other


# ---- Copy Graph to Other Grooms -------------------------------------------------------------------------

def graph_maps(graph):
    """Painted maps a graph reads by name ({name: how}, in the graph's order): the core's list, every
    host's (scalp_maps.h graphMapNames, through the helper)."""
    return {p["name"]: p["how"] for p in process.call("graph_map_names", graph=graph or {})["maps"]}


def _map_kinds(scalp):
    """{map name: kind} of the groom's own maps (guides, vertices, texture)."""
    rt = _session(scalp)
    return {m["name"]: m.get("kind") for m in process.call("maps_list", session=rt.session).get("maps") or []}


def _map_names(scalp):
    rt = _session(scalp)
    names = {m["name"] for m in process.call("maps_list", session=rt.session).get("maps") or []}
    return names | {a.name for a in scalp.data.color_attributes}


def copy_graph(source, targets):
    """Copy Graph to Other Grooms (Maya's copy_graph, guides kept): each target's graph becomes a copy
    of source's, with source's slider values (its ctl_ properties; their keys stay on the source).
    Painted maps the graph reads that a target lacks are reported, not copied. Returns {target name:
    {"missing": {map: why}}}."""
    from . import graph as graph_mod
    targets = [t for t in targets if t != source and groom.is_groom(t)]
    if not targets:
        raise HelperError("bad_request", "select the grooms to copy %s's graph to" % source.name)
    from . import library_links
    graph = process.call("get_graph", session=_session(source).session)["graph"]
    wanted = graph_maps(graph)
    source_maps = _map_kinds(source)
    report = {}
    for target in targets:
        rt = _session(target)
        library_links.refuse(target)
        process.call("set_graph", session=rt.session, graph=json.loads(json.dumps(graph)))
        for k in [k for k in source.keys() if k.startswith(CONTROL_PREFIX)]:
            target[k] = source[k]
            try:
                target.id_properties_ui(k).update(**source.id_properties_ui(k).as_dict())
            except (TypeError, AttributeError):
                pass
        from . import graph_tree
        graph_tree.mark_replaced(target)  # the source's layout in the Graph Editor
        graph_mod._changed(target, rt)
        have = _map_names(target)
        missing = {}
        for name, how in sorted(wanted.items()):
            if name in have:
                continue
            if name not in source_maps:
                if how != "colorSet":  # (a color set of the source's mesh is no groom's map)
                    missing[name] = "%s has no map named %s either" % (source.name, name)
            elif source_maps[name] == "guides":
                missing[name] = "a guide layer: paint it on %s's guides" % target.name
            else:
                missing[name] = "a painted map: paint it, or import its image (Groom Tools > Paint)"
        report[target.name] = {"missing": missing}
    return report


# ---- Find Missing Files ----------------------------------------------------------------------------------

CONTROL_PREFIX = "ctl_"  # graph_authoring's: a slider's value on the groom (its scalp object)


def files_there(paths):
    """Which of `paths` are there: a file, or a UDIM tile set when any tile is (the core's check,
    every host's: asset_files.h fileThere, through the helper)."""
    paths = list(paths)
    return process.call("files_there", paths=paths)["there"] if paths else []


def file_exists(path):
    return bool(path) and files_there([path])[0]


def graph_file_params(graph):
    """[(label, path)] of every graph param naming a file (node.param; compound/inner.param): the
    core's list, every host's (asset_files.h graphFileParams)."""
    return [(p["label"], p["path"]) for p in process.call("graph_file_params", graph=graph)["params"]]


def resolve_path(path):
    """A stored path as a file: relative to the .blend (// or a bare relative path), else as it is."""
    if path.startswith("//"):
        return bpy.path.abspath(path)
    if not os.path.isabs(path) and bpy.data.filepath:
        return os.path.join(os.path.dirname(bpy.data.filepath), path)
    return path


def missing_files(scalp):
    """The files a groom names that are not there (Maya's missing_files): {"maps": {map: path} (texture
    maps), "params": {"node.param": path} (graph params naming files), "attributes": {"groom_file": path}
    (its linked groom file)}, paths as stored."""
    rt = _session(scalp)
    entries = []  # (section, key, stored)
    for m in process.call("maps_list", session=rt.session).get("maps") or []:
        if m.get("kind") == "texture" and m.get("texture"):
            entries.append(("maps", m["name"], m["texture"]))
    graph = process.call("get_graph", session=rt.session)["graph"]
    entries += [("params", label, path) for label, path in graph_file_params(graph) if path.strip()]
    if scalp.groomlab.groom_file:
        entries.append(("attributes", "groom_file", scalp.groomlab.groom_file))
    out = {"maps": {}, "params": {}, "attributes": {}}
    for (section, key, stored), there in zip(entries, files_there(resolve_path(e[2]) for e in entries)):
        if not there:
            out[section][key] = stored
    return out


def collect_files(scalps):
    """Collect Files (Maya's collect_files): every file the grooms use from outside the .blend's folder
    copied into its groomlab folders (texture maps and the graph's files into the groom's maps folder,
    masks/<scalp>, as Maya's go into masks/<groom>; card bakes into cards/<scalp>, Simulate bakes into caches, photos into references) and the
    grooms pointed at the copies; a file there already stays, a missing one is reported. Returns
    {"copied": [(what, copy)], "missing": [(what, path)], "inside": n}. Raises HelperError while the
    .blend is untitled."""
    from . import cards_view, photos, tools
    if not bpy.data.filepath:
        raise HelperError("state", "save the .blend first: its files are collected into its folder")
    folder = os.path.dirname(os.path.abspath(bpy.data.filepath)).replace("\\", "/")
    out = {"copied": [], "missing": [], "inside": 0}
    for scalp in scalps:
        r = call(scalp, "files_collect", dir=folder, masks=groom.maps_dir(scalp), cards=cards_view.bake_folder(scalp),
                 caches=groom.asset_folder("caches") + "/" + groom._file_safe(scalp.name))
        out["copied"] += [tuple(c) for c in r.get("copied") or []]
        out["missing"] += [tuple(m) for m in r.get("missing") or []]
        out["inside"] += int(r.get("inside") or 0)
        if r.get("mapsChanged") or r.get("graphChanged"):
            tools.keep_state(scalp)
            groom.mark(scalp, "eval")
    # The photos (Maya's references).
    for cam in photos.list_photos():
        p = cam.groomlab_photo
        path = bpy.path.abspath(p.image_path) if p.image_path else ""
        if not path:
            continue
        if os.path.abspath(path).replace("\\", "/").lower().startswith(folder.lower() + "/"):
            out["inside"] += 1
            continue
        if not os.path.isfile(path):
            out["missing"].append(("photo " + cam.name, path))
            continue
        copy = groom.copy_into("references", path)
        if copy != path:
            p.image_path = copy
            for bg in cam.data.background_images:
                if bg.image is not None and os.path.normcase(bpy.path.abspath(bg.image.filepath)) == os.path.normcase(path):
                    bg.image.filepath = copy
            out["copied"].append(("photo " + cam.name, copy))
    return out


def find_missing_files(scalps, folder, recursive=True):
    """Find Missing Files (Maya's find_missing_files): the files grooms name that are missing relinked
    to files of the same name in `folder` (and its subfolders); several of one name told apart by their
    folders, else reported as ambiguous. Returns {"relinked", "still_missing", "ambiguous"}: {groom
    name: {kind: {key: path or candidates}}}."""
    from . import tools
    if not folder or not os.path.isdir(folder):
        raise HelperError("not_found", "no folder %s" % folder)
    report = {"relinked": {}, "still_missing": {}, "ambiguous": {}}

    def note(section, scalp, kind, key, value):
        report[section].setdefault(scalp.name, {}).setdefault(kind, {})[key] = value

    for scalp in scalps:
        missing = missing_files(scalp)
        stored_all = [p for kind in ("maps", "params", "attributes") for p in missing[kind].values()]
        matches = process.call("files_match", folder=os.path.abspath(folder), recursive=recursive,
                               stored=stored_all)["matches"] if stored_all else []
        matched = {p: (m["found"], m["candidates"]) for p, m in zip(stored_all, matches)}

        def look(kind, key, stored):
            found, candidates = matched.get(stored, ("", []))
            if found:
                return found
            note("ambiguous" if candidates else "still_missing", scalp, kind, key, candidates or stored)
            return None

        for name, stored in sorted(missing["maps"].items()):
            found = look("maps", name, stored)
            if found:
                tools.map_relink(scalp, name, found)
                note("relinked", scalp, "maps", name, found)
        if missing["params"]:
            rt = _session(scalp)
            graph = process.call("get_graph", session=rt.session)["graph"]
            relinked = {}
            for label, stored in graph_file_params(graph):
                if missing["params"].get(label) != stored:
                    continue
                found = look("params", label, stored)
                if found:
                    relinked[label] = found
                    note("relinked", scalp, "params", label, found)
            changed = bool(relinked)
            if changed:
                graph = process.call("with_graph_file_params", graph=graph, paths=relinked)["graph"]
                from . import graph as graph_mod
                process.call("set_graph", session=rt.session, graph=graph)
                graph_mod._changed(scalp, rt)
        for attr, stored in sorted(missing["attributes"].items()):
            found = look("attributes", attr, stored)
            if found:
                scalp.groomlab.groom_file = found
                note("relinked", scalp, "attributes", attr, found)
    return report


def count(section):
    """The entries of a find_missing_files report's section."""
    return sum(len(entries) for kinds in section.values() for entries in kinds.values())


# ---- Review: a turntable ---------------------------------------------------------------------------------

def turntable(context, scalp, frames=120, start=1, elevation=10.0, lights=True, name="groomTurntable"):
    """Review > Turntable (Maya's review.turntable): a camera orbiting the groom once over `frames`
    (an empty at the groom's center turning 360 degrees, linear), and a key, fill and rim sun light;
    the scene's camera and frame range set. Returns {"camera", "orbit", "lights"}."""
    import math
    from mathutils import Vector
    scene = context.scene
    objs = [o for o in (scalp, scalp.groomlab.hair) if o is not None]
    corners = [o.matrix_world @ Vector(c) for o in objs for c in o.bound_box]
    lo = Vector([min(c[i] for c in corners) for i in range(3)])
    hi = Vector([max(c[i] for c in corners) for i in range(3)])
    center = (lo + hi) * 0.5
    radius = max((hi - lo).length * 0.5, 1e-3)
    collection = bpy.data.collections.new(name)
    scene.collection.children.link(collection)
    orbit = bpy.data.objects.new(name + "_orbit", None)
    collection.objects.link(orbit)
    orbit.location = center
    cam_data = bpy.data.cameras.new(name + "_cam")
    cam_data.lens = 50.0
    cam_data.sensor_width = 36.0
    fov = 2.0 * math.atan(0.5 * 36.0 / 50.0)
    distance = radius / math.sin(0.5 * fov) * 1.1
    cam_data.clip_start = distance * 0.01
    cam_data.clip_end = distance * 10.0
    camera = bpy.data.objects.new(name + "_cam", cam_data)
    collection.objects.link(camera)
    camera.parent = orbit
    tilt = math.radians(elevation)
    # Blender's front is -Y, up Z: the camera in front of the groom, looking at it a little from above.
    camera.location = (0.0, -distance * math.cos(tilt), distance * math.sin(tilt))
    camera.rotation_euler = (math.radians(90.0) - tilt, 0.0, 0.0)
    end = start + frames
    orbit.rotation_euler = (0.0, 0.0, 0.0)
    orbit.keyframe_insert("rotation_euler", index=2, frame=start)
    orbit.rotation_euler = (0.0, 0.0, 2.0 * math.pi)
    orbit.keyframe_insert("rotation_euler", index=2, frame=end)
    from . import tools
    bag = tools._channelbag(orbit)
    for fc in (bag.fcurves if bag is not None else []):
        for k in fc.keyframe_points:
            k.interpolation = "LINEAR"
    scene.frame_start, scene.frame_end = start, end - 1
    scene.camera = camera
    rig = []
    if lights:
        # (name, rotate x, rotate z, strength): key high front right, fill low left, rim behind.
        for label, rx, rz, strength in (("key", 55.0, 40.0, 3.0), ("fill", 80.0, -60.0, 1.0),
                                        ("rim", 65.0, 170.0, 3.5)):
            light = bpy.data.lights.new("%s_%s" % (name, label), "SUN")
            light.energy = strength
            light.angle = math.radians(2.0)  # soft shadows
            obj = bpy.data.objects.new(light.name, light)
            collection.objects.link(obj)
            obj.location = center
            obj.rotation_euler = (math.radians(rx), 0.0, math.radians(rz))
            rig.append(obj)
    scene.frame_set(start)
    return {"camera": camera, "orbit": orbit, "lights": rig}


def snap_markers(scalp, target, markers):
    """The marker pairs snapped onto the groom's scalp and `target` (nothing changed)."""
    rt = _session(scalp)
    arrays = mesh_arrays(target, scalp)
    arrays.pop("restPoints", None)
    pairs = [{"old": list(map(float, a)), "new": list(map(float, b))} for a, b in markers]
    return process.call("transfer", session=rt.session, method="markersAlign", markers=pairs, snapMarkers=True,
                        **process.client().put(**arrays))["markers"]


def transfer_markers(scalp, markers=None):
    """The stored marker pairs ([{old, new}] with points in the scalp's space); with `markers` they are
    replaced (one undo step)."""
    if markers is None:
        return call(scalp, "transfer_markers")["markers"]
    pairs = [{"old": list(map(float, a)), "new": list(map(float, b))} for a, b in markers]
    return _after_edit(scalp, call(scalp, "transfer_markers", markers=pairs))["markers"]


# ---- Sample meshes ----------------------------------------------------------------------------------

def sample_meshes():
    """The sample meshes shipped with the helper: [{id, label, file, extentCm, name, part, kind, license}]
    (kind "mesh": an OBJ; "rig": an FBX of an armature and the meshes skinned to it)."""
    return process.call("sample_meshes")["samples"]


def _select_only(context, target):
    for o in context.view_layer.objects:
        if o is not None:
            o.select_set(False)
    target.select_set(True)
    context.view_layer.objects.active = target
    context.view_layer.update()


def _add_rig_sample(context, m):
    """A rig sample (Buddy): Blender's FBX importer brings the armature (Z up, Blender's front facing
    it) with the meshes parented and skinned to it (an Armature modifier each), at rest; the armature,
    named after the sample, is sized for the scene's units (its scale: nothing applied, the rig stays
    posable), the part to groom selected and active. Returns it."""
    before = set(bpy.data.objects)
    if "fbx" in dir(bpy.ops.import_scene):
        bpy.ops.import_scene.fbx(filepath=m["file"], use_anim=False, ignore_leaf_bones=False)
    else:  # Blender's own importer (the add-on left out)
        bpy.ops.wm.fbx_import(filepath=m["file"])
    made = [o for o in bpy.data.objects if o not in before]
    rig = next((o for o in made if o.type == "ARMATURE"), None)
    meshes = [o for o in made if o.type == "MESH"]
    if rig is None or not meshes:
        raise HelperError("io", "the %s sample did not import" % m["id"])
    rig.name = m["name"]
    context.view_layer.update()
    depsgraph = context.evaluated_depsgraph_get()
    points = []
    for o in meshes:
        e = o.evaluated_get(depsgraph)
        world = np.array(e.matrix_world, dtype=np.float64)
        co = np.empty(len(e.data.vertices) * 3)
        e.data.vertices.foreach_get("co", co)
        co = co.reshape(-1, 3)
        points.append(co @ world[:3, :3].T + world[:3, 3])
    points = np.concatenate(points)
    extent = float(np.max(points.max(axis=0) - points.min(axis=0)))
    want = m["extentCm"] / units.cm_per_unit(context.scene)
    if extent > 0 and abs(want / extent - 1.0) > 1e-3:
        rig.scale = rig.scale * (want / extent)
    target = next((o for o in meshes if o.name.split(".")[0] == m["part"]), meshes[0])
    _select_only(context, target)
    return target


def add_sample(context, sample="nika"):
    """A sample mesh in the scene at the origin, its real size in the scene's units, Blender's front
    facing it, the part to groom selected and active (Maya's add_sample: then make a groom on it).
    A sample of several parts comes in under an empty of its name; a rig (Buddy) as its armature,
    its meshes skinned to it. Returns the selected part."""
    samples = {m["id"]: m for m in sample_meshes()}
    if sample not in samples:
        raise HelperError("not_found", "no sample %r (%s)" % (sample, ", ".join(sorted(samples))))
    m = samples[sample]
    if m.get("kind") == "rig":
        return _add_rig_sample(context, m)
    scene = context.scene
    before = set(bpy.data.objects)
    # The OBJ is Y up, facing +Z: Blender's importer turns it Z up, facing -Y (Blender's front).
    bpy.ops.wm.obj_import(filepath=m["file"], forward_axis="NEGATIVE_Z", up_axis="Y")
    made = [o for o in bpy.data.objects if o not in before and o.type == "MESH"]
    if not made:
        raise HelperError("io", "the %s sample did not import" % sample)
    # Its real size in the scene's units, whatever the importer read the numbers in.
    lo = np.min([np.min(np.array([o.matrix_world @ v.co for v in o.data.vertices]), axis=0) for o in made], axis=0)
    hi = np.max([np.max(np.array([o.matrix_world @ v.co for v in o.data.vertices]), axis=0) for o in made], axis=0)
    extent = float(np.max(hi - lo))
    want = m["extentCm"] / units.cm_per_unit(scene)
    factor = want / extent if extent > 0 else 1.0
    for o in made:
        o.data.transform(o.matrix_world)
        o.matrix_world.identity()
        if abs(factor - 1.0) > 1e-3:
            from mathutils import Matrix
            o.data.transform(Matrix.Scale(factor, 4))
        o.data.update()
    if len(made) == 1:
        made[0].name = m["name"]
        target = made[0]
    else:
        top = bpy.data.objects.new(m["name"], None)
        scene.collection.objects.link(top)
        for o in made:
            o.parent = top
        target = next((o for o in made if o.name.split(".")[0] == m["part"]), made[0]) if m["part"] else made[0]
    _select_only(context, target)
    return target
