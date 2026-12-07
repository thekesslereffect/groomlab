# SPDX-License-Identifier: GPL-3.0-or-later
"""Groom Tools > Photos: Maya's reference cameras (hosts/maya/scripts/groomlab/reference.py and the
palette's ReferenceTab) in Blender. Each photo is a Blender camera with the photo as its background
image (shown while looking through it), under the "GroomLab References" collection. Look through
it, line it up with the mesh by eye or by pairs of points (a feature clicked on the photo in the
camera view, the same feature clicked on the mesh in any other view), Solve for the camera's
position, rotation and focal length (the helper's solve_camera, Maya's groomLabCameraSolve), lock
it, and set how the photo shows (its opacity, in front of the mesh or behind it).

Align Photo (Maya's and the app's Photos window, its Align stage) puts the photo and the mesh side
by side: the 3D view splits in two, the photo through its camera on the left and the mesh in
perspective on the right, and Pick Points runs with the camera solving live as the pairs come (4
complete pairs: the focal length kept; 6 or more solve it too, unless Keep focal length). Esc (or
Align Photo again) ends it and the view joins back.

The Photos page lists them one line each (Maya's Simple): a click looks through a photo's camera, a
click again goes back; its settings (opacity, focal length), in front / behind, eye, lock and menu
are icons on its row. guides_from_photos (the helper's: the core's guidesFromReference) is kept as a
function; the page and the menu no longer offer it (Guides from Photos left the redesign).

The photos travel with the groom: after every change they are sent to the helper
(set_reference_photos), which keeps them in the groom's file ("referencePhotos", the standalone
app's Reference window's form, in groom space), so a .groom saved here opens with its photos in the
app; a groom file opened with photos and no cameras for them gets its cameras back
(restore_from_groom).

The camera model is Maya's and the core's: the photo fills the camera's frame (the sensor fit
horizontal, so the focal length in pixels is lens / sensor width x the photo's width); Look Through
sets the scene's render size to the photo's, so the frame has the photo's shape. Points on the mesh
are kept in the scalp object's space (they move with it), as everything crossing the pipe is."""

import math
import os

import bpy
from bpy.props import (BoolProperty, CollectionProperty, EnumProperty, FloatVectorProperty, FloatProperty,
                       IntProperty, PointerProperty, StringProperty)
from bpy_extras.io_utils import ImportHelper
from mathutils import Euler, Matrix, Vector

from . import actions, groom, process
from .helper_client import HelperError
from .ops import _fail, active_groom
from .ui import _wrap

COLLECTION = "GroomLab References"
SENSOR_WIDTH = 36.0     # mm: a full-frame film back, as Maya's references
DEFAULT_LENS = 35.0
DEFAULT_OPACITY = 0.6
MIN_PAIRS = 6           # pairs to solve the focal length too
MIN_PAIRS_FIXED = 4     # pairs with the focal length kept
GROUP = "fromReference"
IMAGES = "*.png;*.jpg;*.jpeg;*.tif;*.tiff;*.tga;*.bmp;*.exr;*.webp"

_previous = {}   # scene name -> the camera it showed before looking through a photo
_picking = [False]
_align = {}      # Align Photo's split view while it is open: {"window", "area" (the half it added)}
_draw_handle = [None]


# ---- Data ----------------------------------------------------------------------------------------

class GroomLabPhotoPair(bpy.types.PropertyGroup):
    image: FloatVectorProperty(size=2, description="The point on the photo: pixels from its top-left, v down")
    has_image: BoolProperty()
    mesh: FloatVectorProperty(size=3, description="The point on the mesh, in the scalp object's space: on its "
                                                   "rest shape (the shape keys' Basis), whatever shape it shows")
    has_mesh: BoolProperty()
    # Where on the surface the mesh point is (a triangle of the mesh's and the point's weights in it):
    # the same spot on the rest shape and on a morph, so a pin picked on a morphed head stays a point
    # of the rest shape (morphs never stack) and draws on the shape shown. -1: a point alone.
    tri: IntProperty(default=-1)
    bary: FloatVectorProperty(size=3)
    error: FloatProperty(default=-1.0, description="The last solve's reprojection error, pixels (-1: none)")


def _lock_changed(self, context):
    obj = self.id_data
    obj.lock_location = (self.locked,) * 3
    obj.lock_rotation = (self.locked,) * 3
    obj.lock_scale = (self.locked,) * 3


class GroomLabPhoto(bpy.types.PropertyGroup):
    """A camera's photo (Maya's glRef* attributes)."""
    is_photo: BoolProperty()
    image_path: StringProperty(subtype="FILE_PATH")
    width: IntProperty()
    height: IntProperty()
    rms: FloatProperty(default=-1.0, description="The last solve's error in pixels (-1: none yet)")
    pairs: CollectionProperty(type=GroomLabPhotoPair)
    pair_index: IntProperty(default=-1)
    locked: BoolProperty(name="Lock", update=_lock_changed,
                         description="Lock the camera where it is: its position and rotation (a solve leaves it alone)")


def _photo_index_get(self):
    obj = self.photo
    if obj is None:
        return -1
    for i, o in enumerate(bpy.data.objects):
        if o == obj:
            return i
    return -1


def _photo_index_set(self, value):
    """A photo's row clicked: looking through its camera (Maya's Simple: picking a photo is for
    looking through it); its row clicked again while looking through it: back to the view and the
    camera before, no photo picked (no row falls back to being picked)."""
    if 0 <= value < len(bpy.data.objects) and is_photo(bpy.data.objects[value]):
        self.photo = bpy.data.objects[value]
        try:
            if not look_through(bpy.context, self.photo):
                self.photo = None  # (left: no row picked)
        except (AttributeError, ReferenceError, RuntimeError):  # (no 3D view: picked only)
            pass


def _is_photo_poll(self, obj):
    return is_photo(obj)


class GroomLabPhotos(bpy.types.PropertyGroup):
    """The Photos page's settings (the scene's)."""
    photo: PointerProperty(type=bpy.types.Object, poll=_is_photo_poll, name="Photo")
    photo_index: IntProperty(get=_photo_index_get, set=_photo_index_set)
    keep_focal: BoolProperty(name="Keep focal length", default=False,
                             description="Solve the position and rotation only, keeping the camera's focal length (4 pairs "
                                         "are enough; else 6, and the focal length is solved too)")
    result: StringProperty()
    morph_stiffness: FloatProperty(name="Stiffness", default=0.0, min=0.0, max=0.95, subtype="FACTOR",
                                   description="How much the morph gives way: 0 lands every pin exactly, higher keeps "
                                               "the mesh's shape and lets the pins fall short")
    morph_symmetry: BoolProperty(name="Symmetry", default=True,
                                 description="Morph both sides alike: each pin mirrored across the mesh's middle (its "
                                             "local X); a pin on the middle stays on it, a side with pins of its own "
                                             "keeps them")


# ---- Finding photos ------------------------------------------------------------------------------

def is_photo(obj):
    return obj is not None and obj.type == "CAMERA" and obj.groomlab_photo.is_photo


def list_photos(scene=None):
    """The scene's photo cameras, by name."""
    scene = scene or bpy.context.scene
    return sorted((o for o in scene.objects if is_photo(o)), key=lambda o: o.name)


def current(scene=None):
    """The picked photo camera, or None."""
    scene = scene or bpy.context.scene
    obj = scene.groomlab_photos.photo
    return obj if is_photo(obj) and obj.name in scene.objects else None


def image_path(cam):
    p = cam.groomlab_photo.image_path
    return bpy.path.abspath(p) if p else ""


def background(cam):
    """The camera's background image slot showing the photo, or None."""
    bgs = cam.data.background_images
    return bgs[0] if len(bgs) else None


def complete_pairs(cam):
    return [(i, p) for i, p in enumerate(cam.groomlab_photo.pairs) if p.has_image and p.has_mesh]


# ---- Making and removing ---------------------------------------------------------------------------

def _collection(scene):
    coll = bpy.data.collections.get(COLLECTION)
    if coll is None:
        coll = bpy.data.collections.new(COLLECTION)
    if coll.name not in scene.collection.children:
        try:
            scene.collection.children.link(coll)
        except RuntimeError:
            pass
    return coll


def _load_image(path):
    image = bpy.data.images.load(path, check_existing=True)
    if not image.size[0] or not image.size[1]:
        raise ValueError("cannot read the image %s" % path)
    return image


def _subject(scalp=None, scene=None):
    """(center, radius) of what the photos show, in world space: the groom's scalp, else every visible mesh."""
    scene = scene or bpy.context.scene
    objs = [scalp] if scalp is not None else [o for o in scene.objects if o.type == "MESH" and o.visible_get()]
    pts = [o.matrix_world @ Vector(c) for o in objs for c in o.bound_box]
    if not pts:
        return Vector((0.0, 0.0, 0.0)), 1.0
    lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
    hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
    return (lo + hi) * 0.5, max((hi - lo).length * 0.5, 1e-3)


def _place(cam, scalp=None):
    """In front (-Y, Blender's front view) of the subject, far enough for it to fill most of the
    photo's short side, aimed at it (Maya's references start in front of the face, +Z there)."""
    center, radius = _subject(scalp)
    d = cam.data
    p = cam.groomlab_photo
    aspect = p.height / float(p.width) if p.width else 1.0
    half = min(math.atan(0.5 * SENSOR_WIDTH / d.lens), math.atan(0.5 * SENSOR_WIDTH * aspect / d.lens))
    distance = radius / math.sin(half) * 1.05
    cam.rotation_mode = "XYZ"
    # The world matrix set (not only location and rotation): it is what the helper is sent, now.
    cam.matrix_world = Matrix.LocRotScale(center + Vector((0.0, -distance, 0.0)),
                                          Euler((math.pi / 2.0, 0.0, 0.0)).to_quaternion(), Vector((1.0, 1.0, 1.0)))
    d.clip_start = max(0.001, 0.001 * distance)
    d.clip_end = max(1000.0, 50.0 * distance)


def import_photo(context, path, scalp=None, name=None):
    """A photo camera for the image at `path` (Maya's import_reference): a camera with the photo as
    its background image (60% opaque, in front of the mesh), its sensor fit to the photo's width, in
    front of the groom's scalp at 35 mm, aimed at it. The photo is copied into the .blend's
    references folder (groomlab/<.blend>/references, as Maya keeps a scene's; an untitled file's
    stays where it is). Picked in the Photos tab. Returns the camera."""
    if not path or not os.path.isfile(path):
        raise ValueError("no image at %s" % path)
    path = groom.copy_into("references", path)
    image = _load_image(path)
    width, height = int(image.size[0]), int(image.size[1])
    scene = context.scene
    base = name or os.path.splitext(os.path.basename(path))[0] + "_ref"
    data = bpy.data.cameras.new(base)
    data.sensor_fit = "HORIZONTAL"
    data.sensor_width = SENSOR_WIDTH
    data.lens = DEFAULT_LENS
    data.show_background_images = True
    bg = data.background_images.new()
    bg.image = image
    bg.alpha = DEFAULT_OPACITY
    bg.display_depth = "FRONT"
    bg.frame_method = "FIT"
    cam = bpy.data.objects.new(base, data)
    _collection(scene).objects.link(cam)
    p = cam.groomlab_photo
    p.is_photo = True
    p.image_path = path
    p.width, p.height = width, height
    _place(cam, scalp)
    scene.groomlab_photos.photo = cam
    sync(scalp)
    return cam


def remove_photo(cam, scene=None):
    """Delete the photo's camera (Maya's remove_reference): its photo file stays on disk."""
    scene = scene or bpy.context.scene
    if scene.camera == cam:
        prev = _previous.pop(scene.name, None)
        scene.camera = prev if prev is not None and prev.name in scene.objects and not is_photo(prev) else None
    image = background(cam).image if background(cam) is not None else None
    data = cam.data
    bpy.data.objects.remove(cam)
    if data is not None and data.users == 0:
        bpy.data.cameras.remove(data)
    if image is not None and image.users == 0:
        bpy.data.images.remove(image)
    rest = list_photos(scene)
    scene.groomlab_photos.photo = rest[0] if rest else None


def rename_photo(cam, name):
    if not name.strip():
        raise ValueError("a photo needs a name")
    cam.name = name.strip()
    cam.data.name = cam.name
    return cam.name


# ---- Point pairs (Maya's add_pick, clear_point, remove_pair, clear_pairs) ---------------------------

def add_pick(cam, kind, value, binding=None):
    """A picked point: `kind` "image" ((u, v) pixels from the photo's top-left) or "mesh" ((x, y, z)
    in the scalp object's space) goes into the first pair still missing one, else a new pair.
    Returns the pair's index."""
    if kind not in ("image", "mesh"):
        raise ValueError("a pick is an image or a mesh point")
    value = [float(v) for v in value]
    if len(value) != (2 if kind == "image" else 3):
        raise ValueError("an image point is (u, v), a mesh point (x, y, z)")
    pairs = cam.groomlab_photo.pairs
    index = next((i for i, p in enumerate(pairs) if not getattr(p, "has_" + kind)), len(pairs))
    pair = pairs.add() if index == len(pairs) else pairs[index]
    setattr(pair, kind, value)
    setattr(pair, "has_" + kind, True)
    if kind == "mesh":
        pair.tri, pair.bary = binding if binding else (-1, (0.0, 0.0, 0.0))
    pair.error = -1.0
    cam.groomlab_photo.pair_index = index
    return index


def clear_point(cam, index, kind):
    """Forget pair `index`'s photo or mesh point: the next pick of that kind fills it again."""
    pairs = cam.groomlab_photo.pairs
    if not 0 <= index < len(pairs):
        raise ValueError("no pair %d" % (index + 1))
    setattr(pairs[index], "has_" + kind, False)
    pairs[index].error = -1.0


def remove_pair(cam, index):
    p = cam.groomlab_photo
    if not 0 <= index < len(p.pairs):
        raise ValueError("no pair %d" % (index + 1))
    p.pairs.remove(index)
    p.pair_index = min(index, len(p.pairs) - 1)


def clear_pairs(cam):
    cam.groomlab_photo.pairs.clear()
    cam.groomlab_photo.pair_index = -1
    cam.groomlab_photo.rms = -1.0


# ---- The camera between Blender and the helper ------------------------------------------------------

def focal_px(cam):
    """The camera's focal length in the photo's pixels."""
    d, p = cam.data, cam.groomlab_photo
    if d.sensor_fit == "VERTICAL":
        return d.lens / d.sensor_height * p.height
    if d.sensor_fit == "AUTO" and p.height > p.width:
        return d.lens / d.sensor_width * p.height
    return d.lens / d.sensor_width * p.width


def set_focal_px(cam, value):
    d, p = cam.data, cam.groomlab_photo
    if d.sensor_fit == "VERTICAL":
        d.lens = value * d.sensor_height / p.height
    elif d.sensor_fit == "AUTO" and p.height > p.width:
        d.lens = value * d.sensor_width / p.height
    else:
        d.lens = value * d.sensor_width / p.width


def _space(scalp):
    return scalp.matrix_world if scalp is not None else Matrix.Identity(4)


def camera_pose(cam, scalp=None):
    """The camera as the helper takes it, in the scalp object's space: {"rotation" (rows; its columns
    the camera's axes), "position", "focalPx"}."""
    m = _space(scalp).inverted() @ cam.matrix_world
    r = m.to_3x3()
    cols = [Vector((r[0][j], r[1][j], r[2][j])).normalized() for j in range(3)]
    rows = [[cols[j][i] for j in range(3)] for i in range(3)]
    return {"rotation": rows, "position": list(m.translation), "focalPx": focal_px(cam)}


def apply_pose(cam, scalp, rotation, position, focal=None):
    """A pose in the scalp object's space (rows of a rotation, the eye) onto the camera (its scale kept at 1)."""
    m = Matrix(((rotation[0][0], rotation[0][1], rotation[0][2], position[0]),
                (rotation[1][0], rotation[1][1], rotation[1][2], position[1]),
                (rotation[2][0], rotation[2][1], rotation[2][2], position[2]),
                (0.0, 0.0, 0.0, 1.0)))
    loc, rot, _scale = (_space(scalp) @ m).decompose()
    cam.rotation_mode = "XYZ"
    cam.matrix_world = Matrix.LocRotScale(loc, rot, Vector((1.0, 1.0, 1.0)))
    if focal:
        set_focal_px(cam, focal)


def photo_record(cam, scalp=None):
    """The photo as the helper keeps it with the groom (set_reference_photos)."""
    p = cam.groomlab_photo
    pairs = []
    for pair in p.pairs:
        entry = {"image": list(pair.image) if pair.has_image else None, "mesh": list(pair.mesh) if pair.has_mesh else None}
        if pair.error >= 0.0 and pair.has_image and pair.has_mesh:
            entry["error"] = pair.error
        pairs.append(entry)
    return {"name": cam.name, "image": image_path(cam).replace("\\", "/"), "width": p.width, "height": p.height,
            "camera": camera_pose(cam, scalp), "pairs": pairs, "rms": p.rms if p.rms >= 0.0 else None}


def sync(scalp, scene=None):
    """The scene's photos into the groom (kept in its file and its state). Nothing without a groom
    whose session runs."""
    if scalp is None or not process.running():
        return False
    scene = scene or groom.scene_of(scalp)
    try:
        rt = groom.ensure(scalp, scene)
        process.call("set_reference_photos", session=rt.session,
                     photos=[photo_record(c, scalp) for c in list_photos(scene)])
    except HelperError as e:
        print("GroomLab: the photos were not kept with %s: %s" % (scalp.name, e))
        return False
    from . import tools
    if tools.is_hierarchy(scalp):
        tools.mark_state(scalp)
    return True


def restore_from_groom(scalp, scene=None):
    """The groom's photos (a groom file from the app, or saved elsewhere) as cameras where the scene
    has none of their names. Returns the cameras made."""
    scene = scene or groom.scene_of(scalp) or bpy.context.scene
    rt = groom.ensure(scalp, scene)
    stored = process.call("reference_photos", session=rt.session)["photos"]
    have = {c.name for c in list_photos(scene)}
    made = []
    for s in stored:
        if not s.get("name") or s["name"] in have:
            continue
        data = bpy.data.cameras.new(s["name"])
        data.sensor_fit = "HORIZONTAL"
        data.sensor_width = SENSOR_WIDTH
        data.lens = DEFAULT_LENS
        data.show_background_images = True
        bg = data.background_images.new()
        bg.alpha = DEFAULT_OPACITY
        bg.display_depth = "FRONT"
        bg.frame_method = "FIT"
        if s.get("image") and os.path.isfile(s["image"]):
            try:
                bg.image = _load_image(s["image"])
            except (RuntimeError, ValueError):
                pass
        cam = bpy.data.objects.new(s["name"], data)
        _collection(scene).objects.link(cam)
        p = cam.groomlab_photo
        p.is_photo = True
        p.image_path = s.get("image") or ""
        p.width, p.height = int(s.get("width") or 1), int(s.get("height") or 1)
        p.rms = s["rms"] if s.get("rms") is not None else -1.0
        for pair in s.get("pairs") or []:
            item = p.pairs.add()
            if pair.get("image"):
                item.image, item.has_image = pair["image"], True
            if pair.get("mesh"):
                item.mesh, item.has_mesh = pair["mesh"], True
            item.error = pair["error"] if pair.get("error") is not None else -1.0
        if s.get("camera"):
            apply_pose(cam, scalp, s["camera"]["rotation"], s["camera"]["position"], s["camera"].get("focalPx"))
        else:
            _place(cam, scalp)
        made.append(cam)
    if made and current(scene) is None:
        scene.groomlab_photos.photo = made[0]
    return made


# ---- The solve -----------------------------------------------------------------------------------

def solve(cam, scalp, keep_focal=False, apply=True):
    """Line the camera up with its pairs (Maya's solve): the position, rotation and (unless
    `keep_focal`) focal length that put every pair's mesh point on its photo point (6 complete pairs,
    4 with the focal length kept). With `apply` the camera takes them and each pair keeps its error.
    Returns the helper's answer (rotation, position, focalPx, rms, errors, bad)."""
    p = cam.groomlab_photo
    if apply and p.locked:
        raise ValueError("%s is locked: unlock it to align it again" % cam.name)
    complete = complete_pairs(cam)
    need = MIN_PAIRS_FIXED if keep_focal else MIN_PAIRS
    if len(complete) < need:
        raise ValueError("a solve needs %d complete pairs%s; %s has %d" % (
            need, " with the focal length kept" if keep_focal else " (4 with the focal length kept)", cam.name,
            len(complete)))
    pose = camera_pose(cam, scalp)
    rt = groom.ensure(scalp)
    pairs = [{"image": list(x.image) if x.has_image else None, "mesh": list(x.mesh) if x.has_mesh else None}
             for x in p.pairs]
    r = process.call("solve_camera", session=rt.session, pairs=pairs, width=p.width, height=p.height,
                     focalPx=pose["focalPx"], keepFocal=bool(keep_focal),
                     initial={"rotation": pose["rotation"], "position": pose["position"]})
    if apply:
        apply_pose(cam, scalp, r["rotation"], r["position"], r["focalPx"])
        for pair, error in zip(p.pairs, r["errors"]):
            pair.error = error if error is not None else -1.0
        p.rms = r["rms"]
        sync(scalp)
    return r


def solve_text(cam, r):
    """What a solve says: its error, the lens, the pairs that stand out (to pick again)."""
    bad = [str(i + 1) for i, b in enumerate(r.get("bad") or []) if b]
    text = "%s lined up: %.2f px off on average, %.1f mm" % (cam.name, r["rms"], cam.data.lens)
    if bad:
        text += "; pair%s %s stand%s out: pick them again" % ("s" if len(bad) > 1 else "", ", ".join(bad),
                                                               "" if len(bad) > 1 else "s")
    return text, bool(bad)


def live_solve(cam, scalp, keep_focal=False):
    """Align Photo's solve as the pairs come (Maya's Photos window): with 4 complete pairs the camera
    lines up keeping its focal length, with 6 or more (unless `keep_focal`) solving it too. A locked
    camera, too few pairs or a solve that fails leave it as it is. Returns the solve, or None."""
    if cam is None or scalp is None or cam.groomlab_photo.locked:
        return None
    count = len(complete_pairs(cam))
    if count < MIN_PAIRS_FIXED:
        return None
    try:
        return solve(cam, scalp, keep_focal=keep_focal or count < MIN_PAIRS)
    except (ValueError, HelperError):
        return None


# ---- Morph to the photos -------------------------------------------------------------------------------

MORPH_KEY = "GroomLab Photo Morph"


def morph_pins(scene, scalp):
    """The pins every lined-up photo gives (its complete pairs), in the scalp object's space: pairs on
    the same mesh point in several photos make one pin seen from each. (views, pins) as morph_mesh
    takes them."""
    views, pins = [], []
    size = max(scalp.dimensions) or 1.0
    for cam in list_photos(scene):
        p = cam.groomlab_photo
        complete = complete_pairs(cam)
        if p.rms < 0.0 or not complete or not p.width or not p.height:
            continue  # not lined up yet: its pairs say nothing about the mesh's shape
        pose = camera_pose(cam, scalp)
        views.append({"rotation": pose["rotation"], "position": pose["position"], "focalPx": pose["focalPx"],
                      "width": p.width, "height": p.height})
        view = len(views) - 1
        for _i, pair in complete:
            mesh = Vector(pair.mesh)
            pin = next((q for q in pins if (Vector(q["mesh"]) - mesh).length <= 1e-4 * size), None)
            if pin is None:
                pin = {"mesh": list(mesh), "sights": []}
                pins.append(pin)
            pin["sights"].append({"view": view, "image": list(pair.image)})
    return views, pins


def morph(scene, scalp, stiffness=0.0, symmetric=True):
    """The scalp morphed to the photos (Pins: each lined-up photo's pairs) as a shape key, MORPH_KEY at 1:
    the mesh itself is left as it is (the key's value fades it, deleting it undoes it). Returns the
    helper's answer (targets, rmsBefore, rmsAfter in pixels)."""
    views, pins = morph_pins(scene, scalp)
    if not pins:
        raise ValueError("no lined-up photo has pairs: pick pairs on a photo and Solve it first")
    mesh = scalp.data
    if mesh.shape_keys is None:
        scalp.shape_key_add(name="Basis", from_mix=False)
    basis = mesh.shape_keys.reference_key
    points = [0.0] * (len(mesh.vertices) * 3)
    basis.data.foreach_get("co", points)
    r = process.call("morph_mesh", points=points, pins=pins, views=views, stiffness=float(stiffness),
                     symmetric=bool(symmetric), axis=0)
    key = mesh.shape_keys.key_blocks.get(MORPH_KEY) or scalp.shape_key_add(name=MORPH_KEY, from_mix=False)
    key.data.foreach_set("co", r["points"])
    key.value = 1.0
    mesh.update()
    return r


# ---- Looking through --------------------------------------------------------------------------------

def _view3d(context):
    """(area, rv3d) of the 3D view a Look Through acts on: the one worked in, else the largest."""
    area = context.area if context.area is not None and context.area.type == "VIEW_3D" else None
    if area is None and context.screen is not None:
        views = [a for a in context.screen.areas if a.type == "VIEW_3D"]
        area = max(views, key=lambda a: a.width * a.height) if views else None
    return (area, area.spaces.active.region_3d) if area is not None else (None, None)


def looking_through(context, cam):
    _area, rv3d = _view3d(context)
    return rv3d is not None and rv3d.view_perspective == "CAMERA" and context.scene.camera == cam


def look_through(context, cam):
    """Show the photo's camera in the 3D view (the scene's camera, its render size the photo's);
    again: back to the view and the camera before. Returns True when looking through it now."""
    scene = context.scene
    area, rv3d = _view3d(context)
    if looking_through(context, cam):
        rv3d.view_perspective = "PERSP"
        prev = _previous.pop(scene.name, None)
        if prev is not None and prev.name in scene.objects:
            scene.camera = prev
        area.tag_redraw()
        return False
    if scene.camera is not None and not is_photo(scene.camera):
        _previous[scene.name] = scene.camera
    scene.camera = cam
    p = cam.groomlab_photo
    scene.render.resolution_x, scene.render.resolution_y = p.width, p.height
    scene.render.pixel_aspect_x = scene.render.pixel_aspect_y = 1.0
    if rv3d is not None:
        rv3d.view_perspective = "CAMERA"
        area.tag_redraw()
    return True


# ---- Align Photo: the photo and the mesh side by side ------------------------------------------------

def _window_region(area):
    return next((r for r in area.regions if r.type == "WINDOW"), None)


def _frame_scalp(rv3d, scalp):
    """A perspective view of the scalp, framed (its bounds' center, from where the view looks)."""
    corners = [scalp.matrix_world @ Vector(c) for c in scalp.bound_box]
    center = sum(corners, Vector()) / 8.0
    size = max((c - center).length for c in corners)
    rv3d.view_perspective = "PERSP"
    rv3d.view_location = center
    rv3d.view_distance = max(size * 6.0, 1e-3)


def _show_hair(area, show):
    """The hair and guide curves in a 3D view shown or hidden (Align Photo shows the mesh alone, as
    Maya's Photos window does: its features are what gets clicked). Returns what it was."""
    space = area.spaces.active
    was = getattr(space, "show_object_viewport_curves", True)
    if hasattr(space, "show_object_viewport_curves"):
        space.show_object_viewport_curves = show
    return was


def aligning():
    """Whether Align Photo's split view is open."""
    return bool(_align)


def open_align(context, cam, scalp):
    """Split the 3D view in two (Maya's Photos window): the photo through its camera on the left, the
    mesh in perspective on the right. Returns (photo area, mesh area); raises ValueError without a
    3D view to split."""
    area, _rv3d = _view3d(context)
    window = context.window
    if area is None or window is None:
        raise ValueError("no 3D view to align the photo in")
    before = {a.as_pointer() for a in window.screen.areas}
    with context.temp_override(window=window, area=area, region=_window_region(area)):
        bpy.ops.screen.area_split(direction="VERTICAL", factor=0.5)
    added = next((a for a in window.screen.areas if a.as_pointer() not in before), None)
    if added is None:
        raise ValueError("the 3D view is too small to split")
    photo_area, mesh_area = sorted((area, added), key=lambda a: a.x)
    _align.update(window=window, area=added, kept=area, hair=_show_hair(area, False))
    _show_hair(added, False)
    scene = context.scene
    if scene.camera is not None and not is_photo(scene.camera):
        _previous[scene.name] = scene.camera
    scene.camera = cam
    p = cam.groomlab_photo
    scene.render.resolution_x, scene.render.resolution_y = p.width, p.height
    scene.render.pixel_aspect_x = scene.render.pixel_aspect_y = 1.0
    photo_area.spaces.active.region_3d.view_perspective = "CAMERA"
    _frame_scalp(mesh_area.spaces.active.region_3d, scalp)
    for a in (photo_area, mesh_area):
        a.tag_redraw()
    return photo_area, mesh_area


def close_align(defer=True):
    """The split view joined back (the half Align Photo added closed). `defer` (from the pick's modal):
    after the event, so the modal operator does not lose its area underneath it."""
    window, area = _align.get("window"), _align.get("area")
    kept, hair = _align.get("kept"), _align.get("hair", True)
    _align.clear()
    try:
        if kept is not None:
            _show_hair(kept, hair)  # the view that stays shows the hair as it did
    except (ReferenceError, AttributeError):
        pass
    if window is None or area is None or bpy.app.background:
        return  # (background mode lays no areas out: closing one there never returns)

    def close():
        try:
            if any(a.as_pointer() == area.as_pointer() for a in window.screen.areas):
                with bpy.context.temp_override(window=window, screen=window.screen, area=area,
                                               region=_window_region(area)):
                    bpy.ops.screen.area_close()
        except (RuntimeError, ReferenceError, AttributeError):
            pass
        return None
    if defer:
        bpy.app.timers.register(close, first_interval=0.01)
    else:
        close()


# ---- Picking on the photo and the mesh --------------------------------------------------------------

def photo_rect(scene, region, rv3d, cam):
    """(left, bottom, right, top) of the photo in the region's pixels, in the camera view: the camera's
    frame, the photo fit inside it (its background image's Fit)."""
    from bpy_extras import view3d_utils
    frame = [cam.matrix_world @ v for v in cam.data.view_frame(scene=scene)]
    pts = [view3d_utils.location_3d_to_region_2d(region, rv3d, v) for v in frame]
    if any(q is None for q in pts):
        return None
    left, right = min(q.x for q in pts), max(q.x for q in pts)
    bottom, top = min(q.y for q in pts), max(q.y for q in pts)
    p = cam.groomlab_photo
    fw, fh = right - left, top - bottom
    if fw <= 0 or fh <= 0 or not p.width or not p.height:
        return None
    aspect = p.width / float(p.height)
    if aspect > fw / fh:
        h = fw / aspect
        bottom, top = bottom + 0.5 * (fh - h), bottom + 0.5 * (fh + h)
    else:
        w = fh * aspect
        left, right = left + 0.5 * (fw - w), left + 0.5 * (fw + w)
    return left, bottom, right, top


def photo_pixel(scene, region, rv3d, cam, x, y):
    """The photo's pixel (u, v from its top-left) under region pixel (x, y), or None off the photo."""
    rect = photo_rect(scene, region, rv3d, cam)
    if rect is None:
        return None
    left, bottom, right, top = rect
    p = cam.groomlab_photo
    u = (x - left) / (right - left) * p.width
    v = (top - y) / (top - bottom) * p.height
    if not (0.0 <= u <= p.width and 0.0 <= v <= p.height):
        return None
    return u, v


def region_of_pixel(scene, region, rv3d, cam, u, v):
    rect = photo_rect(scene, region, rv3d, cam)
    if rect is None:
        return None
    left, bottom, right, top = rect
    p = cam.groomlab_photo
    return left + u / p.width * (right - left), top - v / p.height * (top - bottom)


def _rest_coords(scalp):
    """The scalp's rest shape (the shape keys' Basis, else its vertices), object space."""
    mesh = scalp.data
    coords = [0.0] * (len(mesh.vertices) * 3)
    if mesh.shape_keys is not None:
        mesh.shape_keys.reference_key.data.foreach_get("co", coords)
    else:
        mesh.vertices.foreach_get("co", coords)
    return coords


def mesh_bind(context, region, rv3d, scalp, x, y):
    """The surface under region pixel (x, y) on the shape shown: (rest point, (triangle, weights)),
    the point on the rest shape at the same spot of the surface, or None off the mesh."""
    from mathutils import geometry
    from bpy_extras import view3d_utils
    origin = view3d_utils.region_2d_to_origin_3d(region, rv3d, (x, y))
    direction = view3d_utils.region_2d_to_vector_3d(region, rv3d, (x, y))
    inv = scalp.matrix_world.inverted()
    o = inv @ origin
    d = (inv.to_3x3() @ direction).normalized()
    ev = scalp.evaluated_get(context.evaluated_depsgraph_get())
    hit, location, _normal, poly = ev.ray_cast(o, d)
    if not hit:
        return None
    shown = ev.data
    if len(shown.vertices) != len(scalp.data.vertices):  # a modifier changed the topology: the point alone
        return tuple(location), None
    shown.calc_loop_triangles()
    rest = _rest_coords(scalp)
    best = None
    for t in shown.loop_triangles:
        if t.polygon_index != poly:
            continue
        a, b, c = (shown.vertices[i].co for i in t.vertices)
        w = geometry.barycentric_transform(location, a, b, c, Vector((1, 0, 0)), Vector((0, 1, 0)), Vector((0, 0, 1)))
        worst = min(w)
        if best is None or worst > best[0]:
            best = (worst, t, w)
    if best is None:
        return tuple(location), None
    _worst, t, w = best
    point = Vector((0.0, 0.0, 0.0))
    for k, i in enumerate(t.vertices):
        point += w[k] * Vector(rest[3 * i:3 * i + 3])
    return tuple(point), (t.index, tuple(w))


def pair_position(context, scalp, pair):
    """A pair's mesh point on the shape shown (a morph's), object space: its surface spot, else its point."""
    if pair.tri >= 0:
        ev = scalp.evaluated_get(context.evaluated_depsgraph_get()).data
        if len(ev.vertices) == len(scalp.data.vertices):
            ev.calc_loop_triangles()
            if pair.tri < len(ev.loop_triangles):
                t = ev.loop_triangles[pair.tri]
                return sum((pair.bary[k] * ev.vertices[i].co for k, i in enumerate(t.vertices)), Vector((0.0, 0.0, 0.0)))
    return Vector(pair.mesh)


def _draw_pairs():
    """The picked photo's pairs, numbered: photo points in its camera view, mesh points in any view."""
    import blf
    import gpu
    from bpy_extras import view3d_utils
    from gpu_extras.batch import batch_for_shader
    context = bpy.context
    scene = context.scene
    cam = current(scene)
    region, rv3d = context.region, context.region_data
    if cam is None or region is None or rv3d is None:
        return
    scalp = active_groom(context)
    through = rv3d.view_perspective == "CAMERA" and scene.camera == cam
    marks = []
    for i, pair in enumerate(cam.groomlab_photo.pairs):
        if through and pair.has_image:
            q = region_of_pixel(scene, region, rv3d, cam, pair.image[0], pair.image[1])
            if q is not None:
                marks.append((q, i, pair.has_mesh))
        if not through and pair.has_mesh:
            world = _space(scalp) @ pair_position(context, scalp, pair)
            q = view3d_utils.location_3d_to_region_2d(region, rv3d, world)
            if q is not None:
                marks.append(((q.x, q.y), i, pair.has_image))
    if not marks:
        return
    shader = gpu.shader.from_builtin("UNIFORM_COLOR")
    gpu.state.point_size_set(8.0)
    for done in (True, False):
        pts = [m[0] for m in marks if m[2] == done]
        if pts:
            batch = batch_for_shader(shader, "POINTS", {"pos": [(x, y, 0.0) for x, y in pts]})
            shader.uniform_float("color", (1.0, 0.85, 0.1, 1.0) if done else (1.0, 0.3, 0.2, 1.0))
            batch.draw(shader)
    gpu.state.point_size_set(1.0)
    blf.size(0, 13)
    for (x, y), i, _done in marks:
        blf.position(0, x + 7, y + 5, 0)
        blf.color(0, 1.0, 1.0, 1.0, 1.0)
        blf.draw(0, str(i + 1))


def _show_pairs(on):
    if on and _draw_handle[0] is None:
        _draw_handle[0] = bpy.types.SpaceView3D.draw_handler_add(_draw_pairs, (), "WINDOW", "POST_PIXEL")
    elif not on and _draw_handle[0] is not None:
        bpy.types.SpaceView3D.draw_handler_remove(_draw_handle[0], "WINDOW")
        _draw_handle[0] = None
    for window in bpy.context.window_manager.windows:
        for area in window.screen.areas:
            if area.type == "VIEW_3D":
                area.tag_redraw()


# ---- Guides from Photos -----------------------------------------------------------------------------

def guides_from_photos(scalp, guide_count=300, symmetry="auto", max_length=0.0, photos=None, bake_curls=False):
    """Guides grown from the photos (every photo camera, or `photos`: names) into guide group
    fromReference (replaced), one GroomLab undo step. With `bake_curls`, on curly or wavy hair each
    guide follows its lock's curls (else every guide is its lock's smooth middle). Returns the
    helper's answer (guides, symmetry, roots tried, unseen and bald, the measured look)."""
    from . import tools
    if not tools.is_hierarchy(scalp):
        raise HelperError("state", "this groom's guides are Blender curves: Guides from Photos needs a groom made "
                                   "with GroomLab's tools")
    scene = groom.scene_of(scalp)
    if not list_photos(scene):
        raise HelperError("state", "no photos: import one in Groom Tools > Photos, line it up, then Guides from Photos")
    sync(scalp, scene)
    args = {"guideCount": int(guide_count), "symmetry": symmetry, "maxLength": float(max_length),
            "bakeCurls": bool(bake_curls)}
    if photos:
        args["photos"] = list(photos)
    r = tools.call(scalp, "guides_from_photos", **args)
    tools.after_edit(scalp, scene, r.get("undo"), refresh=True)
    return r


def photo_directions(scalp, cam):
    """A photo's strand directions from another tool, as the groom keeps them: (path, format), path
    None when the photo's own filters read them."""
    for p in process.call("reference_photos", session=groom.ensure(scalp, groom.scene_of(scalp)).session)["photos"]:
        if p.get("name") == cam.name:
            return p.get("orientation") or None, p.get("orientationFormat") or "doubled_angle"
    return None, "doubled_angle"


def set_photo_directions(scalp, cam, path, orientation_format="doubled_angle", mask=False):
    """Keep another tool's strand directions for a photo with the groom (an image in
    `orientation_format`: "doubled_angle", SynthHair's 2d_orientation, or "direction"); None: the
    photo's own filters. `mask` (a path, or None for none) sets the photo's hair mask too; False
    leaves it. Returns the photo as the helper keeps it."""
    scene = groom.scene_of(scalp)
    sync(scalp, scene)
    args = {"name": cam.name, "orientation": path or None, "format": orientation_format}
    if mask is not False:
        args["mask"] = mask or None
    r = process.call("set_photo_directions", session=groom.ensure(scalp, scene).session, **args)
    from . import tools
    if tools.is_hierarchy(scalp):
        tools.mark_state(scalp)
    return r


class SynthHairJob(object):
    """SynthHair's commands (a run's or the setup's steps: {label, argv, cwd}) one after another
    without blocking: poll() starts the next when one is done and says whether any is still going.
    `env` is added to Blender's (its own Python settings left out: SynthHair's Python finds its own
    packages). After: `failure` "" when every step ran, else the failing step's label and last lines."""

    def __init__(self, steps, env=None):
        self.steps = list(steps)
        self.env = {k: v for k, v in os.environ.items() if k not in ("PYTHONHOME", "PYTHONPATH", "PYTHONSTARTUP")}
        self.env.update(env or {})
        self.step = -1
        self.failure = ""
        self._p = self._log = None

    @property
    def label(self):
        return self.steps[self.step]["label"] if 0 <= self.step < len(self.steps) else ""

    def _tail(self):
        self._log.seek(0)
        out = self._log.read().decode("utf-8", "replace")
        self._log.close()
        self._p = self._log = None
        return "\n".join(out.strip().splitlines()[-8:])

    def poll(self):
        import subprocess
        import tempfile
        if self._p is not None:
            if self._p.poll() is None:
                return True
            code = self._p.returncode
            tail = self._tail()
            if code != 0:
                self.failure = "%s failed:\n%s" % (self.label, tail)
                return False
        if self.failure or self.step + 1 >= len(self.steps):
            self.step = len(self.steps)
            return False
        self.step += 1
        step = self.steps[self.step]
        self._log = tempfile.TemporaryFile()
        try:
            self._p = subprocess.Popen(step["argv"], cwd=step["cwd"], env=self.env, stdout=self._log,
                                       stderr=subprocess.STDOUT, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        except OSError as e:
            self._log.close()
            self._p = self._log = None
            self.failure = "%s failed: %s" % (step["label"], e)
            return False
        return True

    def cancel(self):
        if self._p is not None:
            self._p.kill()
            self._p.wait()
            self._tail()
        self.failure = self.failure or "stopped"

    def wait(self, progress=None):
        """Run to the end here (blocking); `progress(step, count, label)` while it runs."""
        import time
        while self.poll():
            if progress:
                progress(self.step, len(self.steps), self.label)
            time.sleep(0.05)
        return not self.failure


def synthhair_licence():
    """What the artist agrees to before Install SynthHair downloads anything."""
    return process.call("synthhair_licence")["text"]


def synthhair_problem():
    """"" when SynthHair can run (the preferences' clone, else GroomLab's own install), else why not."""
    prefs = _prefs()
    repo = prefs.synthhair_repo if prefs else ""
    return process.call("synthhair_install", repo=bpy.path.abspath(repo) if repo else "")["problem"]


def prepare_synthhair_setup():
    """Install SynthHair's steps (GroomLab's own folder for it: an earlier setup there cleared)."""
    return process.call("prepare_synthhair_setup")


def finish_synthhair_setup(setup):
    """After the setup's steps: the install checked and marked done, the preferences set to use it
    (their clone folder cleared). Raises HelperError when it cannot run."""
    problem = process.call("finish_synthhair_setup", folder=setup["folder"], repo=setup["repo"],
                           device=setup.get("device", ""))["problem"]
    if problem:
        raise HelperError("io", problem)
    prefs = _prefs()
    if prefs is not None:
        prefs.synthhair_repo = ""
    return setup["repo"]


def install_synthhair(setup=None, progress=None):
    """Install SynthHair into GroomLab's own folder for it, from its authors' pages, blocking (minutes:
    about 3 GB to download); run only once the artist agreed to synthhair_licence(). `setup`: a prepared setup
    (prepare_synthhair_setup's) instead of a new one. The Install SynthHair button in the add-on's
    preferences does the same in the background. Raises HelperError with the failing step's message."""
    setup = setup or prepare_synthhair_setup()
    job = SynthHairJob(setup["steps"], setup["env"])
    if not job.wait(progress):
        raise HelperError("io", job.failure)
    return finish_synthhair_setup(setup)


def run_synthhair(scalp, cam, repo=None, device=None, use_matte=True, python=None):
    """Run SynthHair (GroomLab's own install, or the artist's clone; GroomLab ships none of it: it is
    for non-commercial use) on a photo and keep what it writes with the groom: its strand
    directions, and with `use_matte` its hair matte as the photo's mask. `repo`, `device`: the
    add-on's preferences' unless given ("": GroomLab's own install, its device); `python`: the
    install's environment's unless given. Blocks until it is done. Returns {"orientation",
    "matte"}; raises HelperError with SynthHair's own message when it fails."""
    prefs = _prefs()
    repo = (prefs.synthhair_repo if prefs else "") if repo is None else repo
    device = device or (prefs.synthhair_device if prefs else "") or ""
    photo = image_path(cam)
    if not photo or not os.path.isfile(photo):
        raise HelperError("io", "%s's photo is missing: %s" % (cam.name, photo))
    run = process.call("prepare_synthhair_run", repo=bpy.path.abspath(repo) if repo else "", photo=photo, device=device,
                       python=python or "")
    job = SynthHairJob([{"label": "SynthHair (%s)" % argv[7], "argv": argv, "cwd": run["cwd"]} for argv in run["commands"]],
                       run["env"])
    if not job.wait():
        raise HelperError("io", job.failure)
    problem = process.call("synthhair_run_problem", orientation=run["orientation"], matte=run["matte"])["problem"]
    if problem:
        raise HelperError("io", problem)
    set_photo_directions(scalp, cam, run["orientation"], "doubled_angle", run["matte"] if use_matte else False)
    return {"orientation": run["orientation"], "matte": run["matte"]}


def _prefs():
    addon = bpy.context.preferences.addons.get(__package__)
    return addon.preferences if addon else None


# ---- Operators -------------------------------------------------------------------------------------

class _Tipped(object):
    @classmethod
    def description(cls, context, properties):
        return actions.tip_for(cls.bl_idname, properties, cls.__doc__ or "")


class GROOMLAB_OT_install_synthhair(bpy.types.Operator):
    """Download and set up SynthHair (strand directions and hair mattes from photos) for GroomLab, once you agree to its non-commercial licence"""
    bl_idname = "groomlab.install_synthhair"
    bl_label = "Install SynthHair"

    def invoke(self, context, event):
        try:
            self._licence = synthhair_licence()
        except HelperError as e:
            self.report({"ERROR"}, str(e))
            return {"CANCELLED"}
        return context.window_manager.invoke_props_dialog(self, width=520, confirm_text="Agree and Install")

    def draw(self, context):
        import textwrap
        col = self.layout.column(align=True)
        for paragraph in getattr(self, "_licence", "").split("\n"):
            for line in textwrap.wrap(paragraph, 88) or [""]:
                col.label(text=line)

    def execute(self, context):
        try:
            self._setup = prepare_synthhair_setup()
        except HelperError as e:
            self.report({"ERROR"}, str(e))
            return {"CANCELLED"}
        self._job = SynthHairJob(self._setup["steps"], self._setup["env"])
        wm = context.window_manager
        self._timer = wm.event_timer_add(0.25, window=context.window)
        wm.modal_handler_add(self)
        return {"RUNNING_MODAL"}

    def _stop(self, context):
        context.window_manager.event_timer_remove(self._timer)
        if context.workspace is not None:
            context.workspace.status_text_set(None)

    def modal(self, context, event):
        if event.type == "ESC":
            self._job.cancel()
            self._stop(context)
            self.report({"WARNING"}, "Install SynthHair stopped")
            return {"CANCELLED"}
        if event.type != "TIMER":
            return {"PASS_THROUGH"}
        if self._job.poll():
            if context.workspace is not None:
                context.workspace.status_text_set("GroomLab: installing SynthHair (%d/%d): %s... Esc stops"
                                                  % (self._job.step + 1, len(self._job.steps), self._job.label))
            return {"PASS_THROUGH"}
        self._stop(context)
        try:
            if self._job.failure:
                raise HelperError("io", self._job.failure)
            finish_synthhair_setup(self._setup)
        except HelperError as e:
            self.report({"ERROR"}, "Install SynthHair: %s" % e)
            return {"CANCELLED"}
        self.report({"INFO"}, "SynthHair installed: photos.run_synthhair reads a photo with it")
        return {"FINISHED"}


def _photo_op_poll(context):
    return current(context.scene) is not None


def _say(op, text, level="INFO"):
    op.report({level}, "GroomLab: " + text)


class GROOMLAB_OT_photo_import(_Tipped, bpy.types.Operator, ImportHelper):
    """A photo as a camera aimed at the groom"""
    bl_idname = "groomlab.photo_import"
    bl_label = "Import Photo"
    bl_options = {"REGISTER", "UNDO"}
    filter_glob: StringProperty(default=IMAGES, options={"HIDDEN"})

    def execute(self, context):
        try:
            cam = import_photo(context, bpy.path.abspath(self.filepath), active_groom(context))
        except (ValueError, RuntimeError, HelperError) as e:
            return _fail(self, e)
        _say(self, "%s imported: Look Through it, then line it up by eye or with Pick Points" % cam.name)
        return {"FINISHED"}


class GROOMLAB_OT_photo_look_through(_Tipped, bpy.types.Operator):
    """Show the photo's camera in the viewport (again: back to the view before)"""
    bl_idname = "groomlab.photo_look_through"
    bl_label = "Look Through"

    @classmethod
    def poll(cls, context):
        return _photo_op_poll(context)

    def execute(self, context):
        look_through(context, current(context.scene))
        return {"FINISHED"}


class GROOMLAB_OT_photo_select_camera(_Tipped, bpy.types.Operator):
    """Select the photo's camera (the active object)"""
    bl_idname = "groomlab.photo_select_camera"
    bl_label = "Select Camera"
    bl_options = {"REGISTER", "UNDO"}

    @classmethod
    def poll(cls, context):
        return _photo_op_poll(context)

    def execute(self, context):
        cam = current(context.scene)
        for o in context.selected_objects:
            o.select_set(False)
        cam.select_set(True)
        context.view_layer.objects.active = cam
        return {"FINISHED"}


def add_view(context, cam, scalp=None):
    """Add Camera (Maya's Add View from Camera): a camera that already shows a photo as its background
    image becomes a reference photo where it stands (its lens and placement kept). Returns it."""
    if cam is None or cam.type != "CAMERA":
        raise ValueError("select a camera that shows a photo as its background image")
    if is_photo(cam):
        raise ValueError("%s is a photo already" % cam.name)
    images = [bg.image for bg in cam.data.background_images if bg.image is not None]
    if not images:
        raise ValueError("%s shows no background image: add one (Camera > Background Images), or Import Photo" % cam.name)
    image = images[0]
    path = bpy.path.abspath(image.filepath)
    p = cam.groomlab_photo
    p.is_photo = True
    p.image_path = groom.copy_into("references", path) if os.path.isfile(path) else path
    p.width, p.height = int(image.size[0]), int(image.size[1])
    cam.data.show_background_images = True
    context.scene.groomlab_photos.photo = cam
    sync(scalp)
    return cam


class GROOMLAB_OT_photo_add_view(_Tipped, bpy.types.Operator):
    """Add View from Camera: the selected camera, already showing a photo as its background image, becomes a reference photo where it stands"""
    bl_idname = "groomlab.photo_add_view"
    bl_label = "Add Camera"
    bl_options = {"REGISTER", "UNDO"}

    @classmethod
    def poll(cls, context):
        obj = context.active_object
        return obj is not None and obj.type == "CAMERA" and not is_photo(obj)

    def execute(self, context):
        try:
            add_view(context, context.active_object, active_groom(context))
        except (ValueError, HelperError) as e:
            self.report({"ERROR"}, str(e))
            return {"CANCELLED"}
        return {"FINISHED"}


class GROOMLAB_OT_photo_rename(_Tipped, bpy.types.Operator):
    """Rename the photo's camera"""
    bl_idname = "groomlab.photo_rename"
    bl_label = "Rename Photo"
    bl_options = {"REGISTER", "UNDO"}
    new_name: StringProperty(name="Name")

    @classmethod
    def poll(cls, context):
        return _photo_op_poll(context)

    def invoke(self, context, event):
        self.new_name = current(context.scene).name
        return context.window_manager.invoke_props_dialog(self)

    def execute(self, context):
        try:
            rename_photo(current(context.scene), self.new_name)
        except ValueError as e:
            return _fail(self, e)
        sync(active_groom(context))
        return {"FINISHED"}


class GROOMLAB_OT_photo_remove(_Tipped, bpy.types.Operator):
    """Remove the photo's camera (its photo file stays on disk)"""
    bl_idname = "groomlab.photo_remove"
    bl_label = "Remove Photo"
    bl_options = {"REGISTER", "UNDO"}

    @classmethod
    def poll(cls, context):
        return _photo_op_poll(context)

    def execute(self, context):
        remove_photo(current(context.scene), context.scene)
        sync(active_groom(context))
        return {"FINISHED"}


PICK_GRAB_PX = 10.0  # a press this near a pair's point drags it instead of picking a new one


def _push_undo(message):
    """A Blender undo step for a change made inside a modal operator (they record none of their own)."""
    from . import tools
    tools.push_undo_step(message)


def _restart_pick(window, area):
    """Pick Points again after Ctrl+Z / Ctrl+Shift+Z ended it for Blender's undo (none runs while a
    modal operator does): picking goes on over the undone state."""
    def again():
        try:
            region = next((r for r in area.regions if r.type == "WINDOW"), None)
            with bpy.context.temp_override(window=window, area=area, region=region):
                bpy.ops.groomlab.photo_pick("INVOKE_DEFAULT")
        except (RuntimeError, ReferenceError, AttributeError):
            pass
        return None
    bpy.app.timers.register(again, first_interval=0.05)


class GROOMLAB_OT_photo_pick(bpy.types.Operator):
    """Looking through the photo's camera, click a feature on the photo; in another view, click the same feature on the mesh. Pairs fill in order and draw numbered; drag a point to move it; Ctrl+Z undoes (Esc or the button again: done)"""
    bl_idname = "groomlab.photo_pick"
    bl_label = "Pick Points"

    @classmethod
    def poll(cls, context):
        return _photo_op_poll(context) and active_groom(context) is not None

    def invoke(self, context, event):
        if _picking[0]:
            _picking[0] = False  # the running pick ends on its next event
            return {"FINISHED"}
        _picking[0] = True
        self.drag = None  # (pair index, "image" | "mesh") while a point is dragged
        _show_pairs(True)
        context.window_manager.modal_handler_add(self)
        _say(self, "Pick Points: click the photo through its camera, the mesh in another view; drag a point to move "
                   "it; Esc when done")
        return {"RUNNING_MODAL"}

    def finish(self, keep_align=False):
        _picking[0] = False
        _show_pairs(False)
        if not keep_align and _align:
            close_align()
        return {"FINISHED"}

    def solve_live(self, context, cam, scalp):
        """Align Photo: the camera lines up as the pairs come (live_solve)."""
        if not _align:
            return
        r = live_solve(cam, scalp, context.scene.groomlab_photos.keep_focal)
        if r is not None:
            context.scene.groomlab_photos.result = solve_text(cam, r)[0]

    def grab(self, scene, region, rv3d, cam, scalp, x, y, through):
        """The pair whose point (the photo's through its camera, else the mesh's) is under (x, y)."""
        from bpy_extras import view3d_utils
        best, kind = None, "image" if through else "mesh"
        for i, pair in enumerate(cam.groomlab_photo.pairs):
            if through and pair.has_image:
                q = region_of_pixel(scene, region, rv3d, cam, pair.image[0], pair.image[1])
            elif not through and pair.has_mesh:
                q = view3d_utils.location_3d_to_region_2d(region, rv3d,
                                                          _space(scalp) @ pair_position(bpy.context, scalp, pair))
            else:
                continue
            if q is None:
                continue
            d = math.hypot(q[0] - x, q[1] - y)
            if d <= PICK_GRAB_PX and (best is None or d < best[0]):
                best = (d, i)
        return (best[1], kind) if best else None

    def place(self, context, scene, region, rv3d, cam, scalp, x, y, index, kind):
        """Pair `index`'s point of `kind` to region pixel (x, y): False off the photo or the mesh."""
        if kind == "image":
            uv = photo_pixel(scene, region, rv3d, cam, x, y)
            if uv is None:
                return False
            cam.groomlab_photo.pairs[index].image = uv
        else:
            bound = mesh_bind(context, region, rv3d, scalp, x, y)
            if bound is None:
                return False
            pair = cam.groomlab_photo.pairs[index]
            pair.mesh = bound[0]
            pair.tri, pair.bary = bound[1] if bound[1] else (-1, (0.0, 0.0, 0.0))
        cam.groomlab_photo.pairs[index].error = -1.0
        return True

    def redraw(self, context):
        for a in context.window.screen.areas:
            a.tag_redraw()

    def modal(self, context, event):
        scene = context.scene
        cam, scalp = current(scene), active_groom(context)
        if not _picking[0] or cam is None or scalp is None:
            return self.finish()
        if event.type == "ESC" and event.value == "PRESS":
            return self.finish()
        if event.type == "Z" and event.value == "PRESS" and (event.ctrl or event.oskey):
            # Blender's undo runs only once no modal operator does: end, let it, pick on after.
            _restart_pick(context.window, context.area)
            self.finish(keep_align=True)
            return {"FINISHED", "PASS_THROUGH"}
        from . import tool_ops, window
        if self.drag is not None:
            index, kind = self.drag
            where = tool_ops.locate(context, event)
            if event.type == "MOUSEMOVE" and where is not None:
                region, rv3d, x, y = where
                if index < len(cam.groomlab_photo.pairs):
                    self.place(context, scene, region, rv3d, cam, scalp, x, y, index, kind)
                    self.redraw(context)
                return {"RUNNING_MODAL"}
            if event.type == "LEFTMOUSE" and event.value == "RELEASE":
                self.drag = None
                self.solve_live(context, cam, scalp)
                sync(scalp, scene)
                _push_undo("Move Point")
                self.redraw(context)
                return {"RUNNING_MODAL"}
            return {"RUNNING_MODAL"}
        if event.type != "LEFTMOUSE" or event.value != "PRESS" or event.ctrl or event.alt:
            return {"PASS_THROUGH"}
        if window.over(context, event):  # a click in the GroomLab window is the window's, not a pick
            return {"PASS_THROUGH"}
        where = tool_ops.locate(context, event)  # a 3D view's region, not its header, toolbar or sidebar
        if where is None:
            return {"PASS_THROUGH"}
        region, rv3d, x, y = where
        through = rv3d.view_perspective == "CAMERA" and scene.camera == cam
        grabbed = self.grab(scene, region, rv3d, cam, scalp, x, y, through)
        if grabbed is not None:  # on a point: drag it
            self.drag = grabbed
            cam.groomlab_photo.pair_index = grabbed[0]
            return {"RUNNING_MODAL"}
        if through:
            uv = photo_pixel(scene, region, rv3d, cam, x, y)
            if uv is not None:
                add_pick(cam, "image", uv)
        else:
            bound = mesh_bind(context, region, rv3d, scalp, x, y)
            if bound is not None:
                add_pick(cam, "mesh", bound[0], bound[1])
        self.solve_live(context, cam, scalp)
        sync(scalp, scene)
        _push_undo("Pick Point")
        self.redraw(context)
        return {"RUNNING_MODAL"}


class GROOMLAB_OT_pairs_solve(_Tipped, bpy.types.Operator):
    """Line the camera up with the pairs: its position, rotation and focal length"""
    bl_idname = "groomlab.pairs_solve"
    bl_label = "Solve"
    bl_options = {"REGISTER", "UNDO"}

    @classmethod
    def poll(cls, context):
        return _photo_op_poll(context) and active_groom(context) is not None

    def execute(self, context):
        cam, scalp = current(context.scene), active_groom(context)
        keep = context.scene.groomlab_photos.keep_focal
        try:
            r = solve(cam, scalp, keep_focal=keep)
        except (ValueError, HelperError) as e:
            return _fail(self, e)
        text, bad = solve_text(cam, r)
        context.scene.groomlab_photos.result = text
        _say(self, text, "WARNING" if bad else "INFO")
        return {"FINISHED"}


class GROOMLAB_OT_photo_align(_Tipped, bpy.types.Operator):
    """The photo and the mesh side by side: click a feature on each (numbered pairs) and the camera lines up as they come, its focal length too (Esc: done)"""
    bl_idname = "groomlab.photo_align"
    bl_label = "Align Photo"

    @classmethod
    def poll(cls, context):
        return _photo_op_poll(context) and active_groom(context) is not None

    def execute(self, context):
        if _align:  # again: done
            _picking[0] = False
            _show_pairs(False)
            close_align(defer=False)
            return {"FINISHED"}
        cam, scalp = current(context.scene), active_groom(context)
        try:
            photo_area, _mesh_area = open_align(context, cam, scalp)
        except (ValueError, RuntimeError) as e:
            return _fail(self, e)
        if not _picking[0]:
            with context.temp_override(area=photo_area, region=_window_region(photo_area)):
                bpy.ops.groomlab.photo_pick("INVOKE_DEFAULT")
        r = live_solve(cam, scalp, context.scene.groomlab_photos.keep_focal)
        if r is not None:
            context.scene.groomlab_photos.result = solve_text(cam, r)[0]
        _say(self, "Align Photo: click a feature on the photo (left), the same one on the mesh (right); the camera "
                   "lines up from 4 pairs. Esc when done")
        return {"FINISHED"}


class GROOMLAB_OT_photos_morph(_Tipped, bpy.types.Operator):
    """Morph the scalp so its pinned points land on the photos (every lined-up photo's pairs), as a
    shape key: two photos of a pin set its depth too"""
    bl_idname = "groomlab.photos_morph"
    bl_label = "Morph to Photos"
    bl_options = {"REGISTER", "UNDO"}

    @classmethod
    def poll(cls, context):
        return active_groom(context) is not None and bool(list_photos(context.scene))

    def execute(self, context):
        scalp = active_groom(context)
        try:
            s = context.scene.groomlab_photos
            r = morph(context.scene, scalp, s.morph_stiffness, s.morph_symmetry)
        except (ValueError, HelperError) as e:
            return _fail(self, e)
        text = "%s morphed to %d pin%s: %.1f px off before, %.1f px after (shape key %s)" % (
            scalp.name, len(r["targets"]), "" if len(r["targets"]) == 1 else "s", r["rmsBefore"], r["rmsAfter"], MORPH_KEY)
        context.scene.groomlab_photos.result = text
        _say(self, text)
        return {"FINISHED"}


class GROOMLAB_OT_pairs_clear(_Tipped, bpy.types.Operator):
    """Forget every pair"""
    bl_idname = "groomlab.pairs_clear"
    bl_label = "Clear Pairs"
    bl_options = {"REGISTER", "UNDO"}

    @classmethod
    def poll(cls, context):
        return _photo_op_poll(context)

    def execute(self, context):
        clear_pairs(current(context.scene))
        context.scene.groomlab_photos.result = ""
        sync(active_groom(context))
        return {"FINISHED"}


class GROOMLAB_OT_pairs_delete(_Tipped, bpy.types.Operator):
    """Delete the picked pair"""
    bl_idname = "groomlab.pairs_delete"
    bl_label = "Delete Pair"
    bl_options = {"REGISTER", "UNDO"}

    @classmethod
    def poll(cls, context):
        cam = current(context.scene)
        return cam is not None and 0 <= cam.groomlab_photo.pair_index < len(cam.groomlab_photo.pairs)

    def execute(self, context):
        cam = current(context.scene)
        remove_pair(cam, cam.groomlab_photo.pair_index)
        sync(active_groom(context))
        return {"FINISHED"}


class GROOMLAB_OT_pairs_repick(_Tipped, bpy.types.Operator):
    """Clear the pair's point, to pick it again"""
    bl_idname = "groomlab.pairs_repick"
    bl_label = "Pick Again"
    bl_options = {"REGISTER", "UNDO"}
    kind: EnumProperty(items=(("image", "Photo", ""), ("mesh", "Mesh", "")), default="image")

    @classmethod
    def poll(cls, context):
        return GROOMLAB_OT_pairs_delete.poll(context)

    def execute(self, context):
        cam = current(context.scene)
        clear_point(cam, cam.groomlab_photo.pair_index, self.kind)
        sync(active_groom(context))
        return {"FINISHED"}


class GROOMLAB_OT_photo_toggle(_Tipped, bpy.types.Operator):
    """A photo row's switch: in front of the mesh or behind it, shown or hidden, locked or not"""
    bl_idname = "groomlab.photo_toggle"
    bl_label = "Photo"
    bl_options = {"REGISTER", "UNDO"}

    photo: StringProperty(name="Photo", options={"SKIP_SAVE"})
    what: EnumProperty(items=(("DEPTH", "In Front / Behind", "Draw the photo in front of the mesh, or behind it"),
                              ("VISIBLE", "Show / Hide", "Show or hide the photo (the camera stays)"),
                              ("LOCK", "Lock", "Lock the camera where it is: its position, rotation, focal length "
                                               "and the photo on it")), options={"SKIP_SAVE"})

    @classmethod
    def description(cls, context, properties):
        cam = bpy.data.objects.get(properties.photo)
        if cam is None or not is_photo(cam):
            return ""
        bg = background(cam)
        if properties.what == "DEPTH":
            return ("Behind the mesh: click to draw it in front" if bg is not None and bg.display_depth == "BACK" else
                    "In front of the mesh: click to draw it behind")
        if properties.what == "VISIBLE":
            return "Show or hide the photo (the camera stays)"
        return ("Locked: the camera can not move. Click to unlock" if cam.groomlab_photo.locked else
                "Lock the camera: its position, rotation, focal length and the photo on it")

    def execute(self, context):
        cam = bpy.data.objects.get(self.photo)
        if cam is None or not is_photo(cam):
            return {"CANCELLED"}
        bg = background(cam)
        if self.what == "LOCK":
            cam.groomlab_photo.locked = not cam.groomlab_photo.locked
        elif bg is None:
            return {"CANCELLED"}
        elif self.what == "DEPTH":
            bg.display_depth = "FRONT" if bg.display_depth == "BACK" else "BACK"
        else:
            bg.show_background_image = not bg.show_background_image
        sync(active_groom(context))
        return {"FINISHED"}


class GROOMLAB_PT_photo_settings(bpy.types.Panel):
    """A photo's settings (its row's sliders): how opaque it is, its focal length (a locked camera
    keeps its own) and where its alignment stands."""
    bl_space_type = "VIEW_3D"
    bl_region_type = "HEADER"
    bl_label = "Photo"
    bl_ui_units_x = 11

    def draw(self, context):
        layout = self.layout
        cam = current(context.scene)
        if cam is None:
            layout.label(text="Import a photo to start.")
            return
        p = cam.groomlab_photo
        layout.label(text=cam.name)
        bg = background(cam)
        col = layout.column(align=True)
        if bg is not None:
            col.prop(bg, "alpha", text="Opacity", slider=True)
        lens = col.row(align=True)
        lens.enabled = not p.locked
        lens.prop(cam.data, "lens", text="Focal Length")
        if p.locked:
            layout.label(text="Locked: unlock to change the lens or align.")
        elif p.rms >= 0.0:
            layout.label(text="Lined up: %.2f px off (the last solve)" % p.rms)
        else:
            layout.label(text="Not lined up yet: Align Photo (its menu)")


# ---- The Photos tab --------------------------------------------------------------------------------

class GROOMLAB_UL_photos(bpy.types.UIList):
    """The scene's photo cameras (bpy.data.objects, only the photos shown), one line each: the camera
    mark while looking through it, its name, then (ROW_ORDER) its settings, in front / behind, eye,
    lock and menu."""

    def draw_item(self, context, layout, data, item, icon, active_data, active_propname, index=0):
        from . import palette
        if not is_photo(item):  # (filter_items shows the photos alone)
            return
        p = item.groomlab_photo
        bg = background(item)
        row = layout.row(align=True)
        try:
            through = looking_through(context, item)
        except (AttributeError, ReferenceError):
            through = False
        row.label(text=item.name, icon="VIEW_CAMERA" if through else "BLANK1")
        sub = row.row(align=True)
        sub.alignment = "RIGHT"
        palette.row_button(sub, "PHOTOS", index, icon="OPTIONS", panel=GROOMLAB_PT_photo_settings.__name__)
        for what, on, icon_on, icon_off in (("DEPTH", bg is None or bg.display_depth != "BACK", "TRIA_UP_BAR",
                                             "TRIA_DOWN_BAR"),
                                            ("VISIBLE", bg is None or bg.show_background_image, "HIDE_OFF", "HIDE_ON"),
                                            ("LOCK", not p.locked, "UNLOCKED", "LOCKED")):
            op = sub.operator("groomlab.photo_toggle", text="", icon=icon_on if on else icon_off, emboss=False)
            op.photo, op.what = item.name, what
        palette.row_button(sub, "PHOTOS", index, menu_name="GROOMLAB_MT_photo_context")

    def filter_items(self, context, data, propname):
        objs = getattr(data, propname)
        scene = context.scene
        flags = [self.bitflag_filter_item if is_photo(o) and o.name in scene.objects else 0 for o in objs]
        return flags, []


class GROOMLAB_UL_photo_pairs(bpy.types.UIList):
    def draw_item(self, context, layout, data, item, icon, active_data, active_propname, index=0):
        row = layout.row(align=True)
        row.label(text="%d" % (index + 1))
        row.label(text="%.0f, %.0f" % tuple(item.image) if item.has_image else "pick on the photo")
        row.label(text="%.3f, %.3f, %.3f" % tuple(item.mesh) if item.has_mesh else "pick on the mesh")
        sub = row.row()
        sub.alignment = "RIGHT"
        sub.label(text="%.1f px" % item.error if item.error >= 0.0 else "")


def _follow_view(context):
    """A photo looked through elsewhere (the camera view, the scene's camera set some other way)
    gets picked: on a timer, drawing cannot set it."""
    try:
        area, rv3d = _view3d(context)
    except (AttributeError, ReferenceError):
        return
    cam = context.scene.camera
    if rv3d is None or rv3d.view_perspective != "CAMERA" or not is_photo(cam) or cam == current(context.scene):
        return
    _to_pick[0] = (context.scene.name, cam.name)
    if not bpy.app.timers.is_registered(_pick_followed):
        bpy.app.timers.register(_pick_followed, first_interval=0.0)


_to_pick = [None]  # (scene, photo) _follow_view picks


def _pick_followed():
    if _to_pick[0] is not None:
        scene, obj = bpy.data.scenes.get(_to_pick[0][0]), bpy.data.objects.get(_to_pick[0][1])
        _to_pick[0] = None
        if scene is not None and is_photo(obj):
            scene.groomlab_photos.photo = obj
    return None


def draw_tab(layout, context, chars):
    """The Photos page (Maya's ReferenceTab, Simple): the photos, one line each (a click looks
    through one, again goes back); Add Camera and Import in the header. Under the list, folded, the
    picked photo's pairs (Align by Points: Blender has no Photos window, so its pairs stay here) and
    the scalp's shape morphed to the pairs."""
    from . import palette
    scene = context.scene
    s = scene.groomlab_photos
    _follow_view(context)
    layout = palette.look(layout, "card")  # (the GroomLab window: the page on a card)
    head = palette.section_header(layout, "Photos", len(list_photos(scene)))
    sub = head.row(align=True)
    sub.alignment = "RIGHT"
    palette.bar_icons(sub, "lists/photos/bar", "photosbar", context, ("photo.addView", "photo.import"))
    shown = bool(list_photos(scene))
    if shown or not palette.in_window(layout):
        layout.template_list("GROOMLAB_UL_photos", "", bpy.data, "objects", s, "photo_index", rows=1)
    else:  # (the GroomLab window: an empty state)
        palette.empty_state(layout, "No photos yet", "Import a photo to start: a camera to groom to.", "IMPORT", chars)
    cam = current(scene)
    if cam is None:
        if shown or not palette.in_window(layout):
            _wrap(layout, "Import a photo to start.", width=chars)
        return
    _wrap(palette.look(layout, "hint"), "Click it again to leave the camera." if looking_through(context, cam) else
          "Click a photo to look through it.", width=chars)
    p = cam.groomlab_photo
    body = palette.fold(layout, "photo_pairs", "Align by points: %s" % cam.name)
    if body is not None:
        _wrap(body, "Pairs: a feature clicked on the photo (looking through its camera) and the same feature on "
                    "the mesh (in another view). 6 pairs solve the focal length too; 4 with it kept.", width=chars)
        row = body.row(align=True)
        row.operator("groomlab.photo_align", text="Align Photo...", depress=bool(_align), icon="WINDOW")
        row.operator("groomlab.photo_pick", text="Pick Points", depress=_picking[0], icon="RESTRICT_SELECT_OFF")
        body.prop(s, "keep_focal")
        palette.list_with_menu(body, "GROOMLAB_UL_photo_pairs", p, "pairs", "pair_index", "GROOMLAB_MT_pair_context",
                               rows=4)
        palette.draw_bar(body, "lists/photos/pairsBar", "pairsbar", context)
        done = len(complete_pairs(cam))
        need = MIN_PAIRS_FIXED if s.keep_focal else MIN_PAIRS
        text = s.result if s.result else "%d complete pair%s: %s" % (
            done, "" if done == 1 else "s", "ready to Solve" if done >= need else "%d more to Solve" % (need - done))
        if p.rms >= 0.0 and not s.result:
            text += " (last solve %.2f px)" % p.rms
        _wrap(body, text, width=chars)
    # Scalp shape: the scalp morphed to the lined-up photos' pairs (KeenTools-style pins), a shape key.
    body = palette.fold(layout, "photo_morph", "Scalp shape")
    if body is not None:
        row = body.row(align=True)
        row.operator("groomlab.photos_morph", icon="SHAPEKEY_DATA")
        row.prop(s, "morph_symmetry", toggle=True)
        body.prop(s, "morph_stiffness", slider=True)


classes = (GroomLabPhotoPair, GroomLabPhoto, GroomLabPhotos, GROOMLAB_OT_install_synthhair, GROOMLAB_OT_photo_import,
           GROOMLAB_OT_photo_look_through,
           GROOMLAB_OT_photo_select_camera, GROOMLAB_OT_photo_add_view,
           GROOMLAB_OT_photo_rename, GROOMLAB_OT_photo_remove, GROOMLAB_OT_photo_pick, GROOMLAB_OT_photo_align,
           GROOMLAB_OT_pairs_solve,
           GROOMLAB_OT_photos_morph, GROOMLAB_OT_pairs_clear, GROOMLAB_OT_pairs_delete, GROOMLAB_OT_pairs_repick,
           GROOMLAB_OT_photo_toggle, GROOMLAB_PT_photo_settings,
           GROOMLAB_UL_photos, GROOMLAB_UL_photo_pairs)


def register():
    for c in classes:
        bpy.utils.register_class(c)
    bpy.types.Object.groomlab_photo = PointerProperty(type=GroomLabPhoto)
    bpy.types.Scene.groomlab_photos = PointerProperty(type=GroomLabPhotos)


def unregister():
    _picking[0] = False
    if bpy.app.timers.is_registered(_pick_followed):
        bpy.app.timers.unregister(_pick_followed)
    _align.clear()
    if _draw_handle[0] is not None:
        bpy.types.SpaceView3D.draw_handler_remove(_draw_handle[0], "WINDOW")
        _draw_handle[0] = None
    del bpy.types.Scene.groomlab_photos
    del bpy.types.Object.groomlab_photo
    for c in reversed(classes):
        bpy.utils.unregister_class(c)
    _previous.clear()
