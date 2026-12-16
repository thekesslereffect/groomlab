# SPDX-License-Identifier: Apache-2.0
"""The groom library in Maya (groomlab.library): grooms and scalps saved as assets and brought into
another scene, on their own scalp, the same mesh, a bigger one and one of another shape.

Usage: mayapy test_library.py <GroomLab.mll> <maya/scripts dir> <work dir>
"""

import glob
import json
import os
import shutil
import sys
import unittest

PLUGIN_PATH = os.path.abspath(sys.argv[1])
SCRIPTS_DIR = os.path.abspath(sys.argv[2])
WORK_DIR = os.path.abspath(sys.argv[3])
sys.argv = sys.argv[:1]
sys.path.insert(0, SCRIPTS_DIR)
os.environ["GROOMLAB_USER_GROOMS"] = os.path.join(WORK_DIR, "library")  # (never the user's)
os.environ["GROOMLAB_LIBRARY_PATH"] = ""

import maya.standalone  # noqa: E402

maya.standalone.initialize(name="python")

from maya import cmds  # noqa: E402

import groomlab  # noqa: E402
import groomlab_core  # noqa: E402
from groomlab import library, library_links  # noqa: E402


def new_scene(name):
    cmds.file(new=True, force=True)
    folder = os.path.join(WORK_DIR, name)
    if not os.path.isdir(folder):
        os.makedirs(folder)
    cmds.file(rename=os.path.join(folder, name + ".ma"))
    return folder


def ball(name="head", radius=10.0, **kwargs):
    return cmds.polySphere(name=name, radius=radius, subdivisionsX=16, subdivisionsY=12, **kwargs)[0]


def groom_on(mesh, name="hair"):
    groom = groomlab.create_groom(mesh, name=name, fit=True)
    cmds.setAttr(groom + ".previewDensity", 1.0)
    return groom


def strands(groom):
    cmds.setAttr(groom + ".previewDensity", 1.0)
    return cmds.getAttr(groom + ".outStrandCount")


class LibraryTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        shutil.rmtree(WORK_DIR, ignore_errors=True)
        os.makedirs(WORK_DIR)
        cmds.loadPlugin(PLUGIN_PATH)
        cmds.undoInfo(state=True, infinity=True)  # (off in mayapy)

    def setUp(self):
        shutil.rmtree(os.environ["GROOMLAB_USER_GROOMS"], ignore_errors=True)

    def test_save_leaves_the_scene_as_it_is(self):
        new_scene("leaves")
        head = ball()
        groom = groom_on(head)
        cmds.select(clear=True)
        cmds.select(head)
        cmds.file(modified=False)
        nodes = set(cmds.ls(long=True))
        asset = library.save(groom, "Long Curls", tags=["Curly"])
        library.save_scalp(head, "Base Head")
        self.assertEqual(set(cmds.ls(long=True)), nodes)
        self.assertEqual(cmds.ls(selection=True), [head])
        self.assertFalse(cmds.file(query=True, modified=True))
        self.assertFalse(cmds.getAttr(groom + ".groomFile"))
        self.assertEqual((asset.name, asset.tags, asset.grooms), ("Long Curls", ["curly"], ["hair"]))
        self.assertEqual([a.name for a in groomlab_core.library_assets()], ["Base Head", "Long Curls"])
        with open(asset.path) as f:
            self.assertNotIn("leaves", f.read())  # (nothing says which scene it came from)
        cmds.undo()  # (the save is no step of its own: the selection undone)
        self.assertEqual(cmds.ls(selection=True), [])

    def test_own_scalp(self):
        new_scene("own")
        groom = groom_on(ball())
        count = strands(groom)
        self.assertGreater(count, 100)
        path = library.save(groom, "Hair").path
        new_scene("own2")
        made = library.add(path)
        self.assertEqual(made["placement"], "own")
        self.assertEqual(len(made["meshes"]), 1)
        self.assertEqual(strands(made["grooms"][0]), count)
        self.assertEqual(groomlab.errors(made["grooms"][0]), [])
        self.assertFalse(cmds.getAttr(made["grooms"][0] + ".groomFile"))  # Save to Groom File can't reach the asset
        new_scene("own3")
        library.add(path)
        cmds.undo()  # one step
        self.assertEqual(cmds.ls(type="groomLabShape"), [])
        self.assertEqual(cmds.ls(type="mesh"), [])

    def test_same_mesh(self):
        new_scene("same")
        head = ball()
        groom = groom_on(head)
        count = strands(groom)
        path = library.save(groom, "Hair").path
        other = library.add(path, head)
        self.assertEqual(other["placement"], "same")
        self.assertEqual(other["meshes"], [])
        self.assertEqual(len(cmds.ls(type="groomLabShape")), 2)  # (beside the one there, which stays)
        self.assertEqual(strands(other["grooms"][0]), count)

    def test_a_bigger_head_is_fitted(self):
        new_scene("bigger")
        groom = groom_on(ball())
        count = strands(groom)
        path = library.save(groom, "Hair").path
        new_scene("bigger2")
        target = cmds.polySphere(name="big", radius=20.0, subdivisionsX=24, subdivisionsY=20)[0]
        cmds.move(100, 5, 0, target)
        made = library.add(path, target)
        self.assertEqual(made["placement"], "bounds")
        self.assertEqual(made["meshes"], [])  # (its own scalp, made to fit from, is gone)
        self.assertEqual(len(cmds.ls(type="mesh", noIntermediate=True)), 1)
        groom = made["grooms"][0]
        self.assertEqual(groomlab.errors(groom), [])
        self.assertLess(abs(strands(groom) - count), 0.1 * count)  # the size came along, not more hair
        box = cmds.exactWorldBoundingBox(groom)
        self.assertGreater(box[0], 70.0)

    def test_another_shape_asks_for_points(self):
        new_scene("body")
        path = library.save(groom_on(ball()), "Hair").path
        body = cmds.polyCube(name="body", width=60, height=180, depth=30)[0]
        made = library.add(path, body)
        self.assertEqual(made["placement"], "markers")
        self.assertEqual(len(made["meshes"]), 1)  # on its own scalp, for the Transfer Groom window

    # ---- Placed by hand

    def brow(self, name="brow_L"):
        """A brow on the front of a ball, to its +x: guides on a patch, the density painted there alone."""
        head = ball("browHead")
        groom = groomlab.create_groom(head, name=name, fit=True)
        guides = []
        for i in range(5):
            for j in range(2):
                p = [2.0 + i * 0.8, 2.5 + j * 0.6, 9.0]
                n = sum(c * c for c in p) ** 0.5
                base = [c / n * 9.75 for c in p]
                guides.append([[base[k] + p[k] / n * 0.15 * t + (0.25 * t if k == 0 else 0.0) for k in range(3)] for t in range(5)])
        groomlab.guides_from_points(groom, guides)
        groomlab.add_map(groom, "area", 0.0, kind="vertices")
        maps = json.loads(cmds.getAttr(groom + ".scalpMaps"))
        points = cmds.xform(head + ".vtx[*]", query=True, translation=True, worldSpace=True)
        entry = maps["area"]
        entry["values"] = [1.0 if points[i * 3] > 0.5 and points[i * 3 + 2] > 4.0 and 0.0 < points[i * 3 + 1] < 6.0 else 0.0
                           for i in range(len(points) // 3)]
        cmds.setAttr(groom + ".scalpMaps", json.dumps(maps), type="string")
        groomlab.use_map(groom, "scatter", "density", "area", kind="vertices")
        self.assertGreater(strands(groom), 50)
        return groom

    def test_guides_on_a_smoothed_scalp_are_placed_with_the_hair(self):
        """A scalp drawn smooth (the 3 key): the guides are rooted on it refined, and were left where the
        groom was made when it was set down somewhere else."""
        from groomlab import library_placing
        from groomlab.guides import get_hierarchy
        new_scene("smooth")
        groom = self.brow()
        cmds.setAttr("browHeadShape.displaySmoothMesh", 2)
        strands(groom)
        groomlab.resample_guides(groom, 6)  # (any edit of them)
        faces = cmds.polyEvaluate("browHead", triangle=True)
        self.assertGreater(max(g["root"][0] for g in get_hierarchy(groom)["guides"]), faces)  # (the refined one's)
        path = library.save(groom, "Smooth Brow").path
        new_scene("smooth2")
        target = cmds.polySphere(name="body", radius=30.0, subdivisionsX=60, subdivisionsY=40)[0]
        cmds.move(0, 200, 0, target)
        cmds.makeIdentity(target, apply=True, translate=True)
        made = library_placing.place(path, target, point=(10, 205, 27))["grooms"][0]
        for guide in get_hierarchy(made)["guides"]:
            self.assertLess(max(abs(a - b) for a, b in zip(guide["points"][:3], (10, 205, 27))), 6.0)
        # Both sides are shown where they are then put: Maya splits the mirrored scalp's quads its own way.
        placing = library_placing.start(path, target)
        placing.put((10, 205, 27))
        placing.set_mirror(True)
        middle = lambda g: [sum(cmds.exactWorldBoundingBox(g)[k::3]) / 2 for k in range(3)]
        shown = [middle(side.grooms[0]) for side in placing.sides]
        self.assertEqual(len(shown), 2)
        for was, groom in zip(shown, placing.finish()["grooms"]):
            self.assertLess(max(abs(a - b) for a, b in zip(was, middle(groom))), 3.0)

    def test_a_patch_is_placed_by_hand(self):
        from groomlab import library_placing
        new_scene("patch")
        groom = self.brow()
        count, box = strands(groom), cmds.exactWorldBoundingBox(groom)
        path = library.save(groom, "Brow").path
        self.assertEqual(library.plan(path, "browHead", by_hand=False).way, "same")
        self.assertEqual(library.plan(path, "browHead").way, "hand")  # (its own mesh too: it starts in its place)
        new_scene("patch2")
        target = cmds.polySphere(name="body", radius=30.0, subdivisionsX=60, subdivisionsY=40)[0]
        self.assertEqual(library.plan(path, target).way, "hand")
        made = library_placing.place(path, target, point=(10, 5, 27), size=1.5, mirror=True)
        self.assertEqual((made["placement"], len(made["grooms"])), ("hand", 2))
        self.assertEqual([g.split("|")[1] for g in cmds.ls(made["grooms"], long=True)], ["brow_L", "brow_R"])
        self.assertEqual(len(cmds.ls(type="mesh", noIntermediate=True)), 1)  # (their own scalps are gone)
        left, right = [cmds.exactWorldBoundingBox(g) for g in made["grooms"]]
        for g in made["grooms"]:
            self.assertEqual(groomlab.errors(g), [])
            self.assertLess(abs(strands(g) - count), 0.35 * count, "%d strands, %d saved" % (strands(g), count))
        # At the point, half as big again, and the other the mirror image of it.
        self.assertLess(abs((left[0] + left[3]) / 2 - 10), 4.0)
        self.assertLess(abs((left[3] - left[0]) / (box[3] - box[0]) - 1.5), 0.5)
        self.assertLess(abs(left[0] + right[3]), 1.0)
        self.assertLess(abs(left[4] - right[4]), 1.0)
        new_scene("patch3")
        target = ball("body2", 30.0)
        nodes = set(cmds.ls(long=True))
        library_placing.place(path, target, point=(10, 5, 27), mirror=True)
        cmds.undo()  # one step
        self.assertEqual(set(cmds.ls(long=True)), nodes)

    def test_its_own_mesh_starts_in_place(self):
        """The mesh it was made on: Done at once puts it back strand for strand, moved it goes where it was put."""
        from groomlab import library_placing
        new_scene("inplace")
        groom = self.brow()
        count, box = strands(groom), cmds.exactWorldBoundingBox(groom)
        path = library.save(groom, "Brow").path
        new_scene("inplace2")
        head = ball("another")
        middle = lambda g: [sum(cmds.exactWorldBoundingBox(g)[k::3]) / 2 for k in range(3)]
        placing = library_placing.start(path, head)
        self.assertTrue(placing.in_place)
        for a, b in zip(cmds.exactWorldBoundingBox(placing.sides[0].grooms[0]), box):
            self.assertAlmostEqual(a, b, places=2)
        nodes = cmds.ls(type="groomLabShape")
        made = placing.finish()
        self.assertEqual((made["placement"], made["meshes"], strands(made["grooms"][0])), ("same", [], count))
        self.assertNotEqual(nodes, cmds.ls(type="groomLabShape"))
        self.assertNotIn("patch", groomlab.list_maps(made["grooms"][0]))
        for a, b in zip(cmds.exactWorldBoundingBox(made["grooms"][0]), box):
            self.assertAlmostEqual(a, b, places=3)
        cmds.delete(cmds.listRelatives(made["grooms"], parent=True, fullPath=True))
        for both in (False, True):
            nodes = set(cmds.ls(long=True))
            placing = library_placing.start(path, head, linked=both)
            placing.set_mirror(both)
            self.assertEqual(len(placing.finish()["grooms"]), 2 if both else 1)
            cmds.undo()  # one step
            self.assertEqual(set(cmds.ls(long=True)), nodes)
        # Its other side: the groom itself exactly, the copy from where it was shown.
        placing = library_placing.start(path, head, linked=True)
        placing.set_mirror(True)
        made = placing.finish()["grooms"]
        self.assertEqual([g.split("|")[1] for g in cmds.ls(made, long=True)], ["brow_L", "brow_R"])
        self.assertEqual(strands(made[0]), count)
        self.assertLess(abs(middle(made[0])[0] + middle(made[1])[0]), 0.5)
        self.assertTrue(all(library_links.info(g)["state"] == "current" for g in made))
        # Moved: where it was put.
        placing = library_placing.start(path, head)
        placing.put((-5, 3, 8))
        self.assertFalse(placing.in_place)
        shown = middle(placing.sides[0].grooms[0])
        self.assertLess(shown[0], -1.0)  # (it was on the other side)
        made = placing.finish()
        self.assertEqual(made["placement"], "hand")
        self.assertLess(max(abs(a - b) for a, b in zip(shown, middle(made["grooms"][0]))), 0.5, (shown, middle(made["grooms"][0])))
        self.assertLess(abs(strands(made["grooms"][0]) - count), 0.35 * count)

    def test_a_head_of_hair_is_turned_on_its_head(self):
        from groomlab import library_placing
        new_scene("turned")
        groom = groom_on(ball())
        count = strands(groom)
        path = library.save(groom, "Hair").path
        for name, target, size in (("same", ball("head2"), 1.0), ("bounds", ball("head3", 12.0), 1.2)):
            placing = library_placing.start(path, target)
            self.assertTrue(placing.in_place)
            self.assertAlmostEqual(placing.placer.size, size, places=2)
            self.assertEqual([placing.spots()[0].facing[k] for k in range(3)], [0, 0, 0])
            placing.set_turn(30)
            made = placing.finish()
            self.assertEqual(made["placement"], "hand")
            groom = made["grooms"][0]
            self.assertEqual(groomlab.errors(groom), [])
            self.assertNotIn("patch", groomlab.list_maps(groom))  # (all over the head, as it was)
            self.assertLess(abs(strands(groom) - count), 0.1 * count, (name, strands(groom), count))

    def test_placing_shows_the_groom_and_leaves_nothing(self):
        from groomlab import library_placing
        new_scene("placing")
        path = library.save(self.brow(), "Brow").path
        new_scene("placing2")
        target = ball("other", 12.0)
        cmds.select(target)
        cmds.file(modified=False)
        nodes = set(cmds.ls(long=True))
        ended = []
        placing = library_placing.start(path, target, ended=ended.append)
        self.assertTrue(placing.placer.down)  # (a head alike: where it lay on its own)
        self.assertAlmostEqual(placing.placer.size, 1.2, places=2)
        shown = placing.sides[0].grooms[0]
        before = cmds.exactWorldBoundingBox(shown)
        placing.put((-6, 8, 6))
        after = cmds.exactWorldBoundingBox(shown)
        self.assertLess(after[0], before[0] - 3.0)
        placing.set_turn(90)
        placing.set_mirror(True)
        self.assertEqual(len(placing.sides), 2)
        placing.cancel()
        self.assertEqual(ended, [None])
        self.assertIsNone(library_placing.active())
        self.assertEqual(set(cmds.ls(long=True)), nodes)
        self.assertEqual(cmds.ls(selection=True), [target])
        self.assertFalse(cmds.file(query=True, modified=True))

    def test_a_piece_of_skin_grows_hair_there_alone(self):
        from groomlab import library_placing
        new_scene("skin")
        skin = cmds.polyPlane(name="skin", width=4, height=2, subdivisionsX=8, subdivisionsY=4)[0]
        groom = groom_on(skin, "tuft")
        count = strands(groom)
        path = library.save(groom, "Tuft").path
        new_scene("skin2")
        target = cmds.polySphere(name="body", radius=30.0, subdivisionsX=80, subdivisionsY=60)[0]
        self.assertEqual(library.plan(path, target).way, "hand")
        made = library_placing.place(path, target, point=(0, 30, 0.5))
        groom = made["grooms"][0]
        self.assertEqual(groomlab.errors(groom), [])
        self.assertIn("patch", groomlab.list_maps(groom))
        box = cmds.exactWorldBoundingBox(groom)
        self.assertLess(box[3] - box[0], 14.0)  # (not all over the ball)
        self.assertGreater(strands(groom), 0.5 * count)

    def test_several_grooms_share_their_scalp(self):
        new_scene("several")
        head = ball()
        group = cmds.group(empty=True, name="charA")
        grooms = [groom_on(head, "hair"), groom_on(head, "brows")]
        cmds.parent(cmds.listRelatives(grooms[0], parent=True)[0], group)
        grooms = cmds.ls(type="groomLabShape", long=True)
        asset = library.save(grooms, "Set")
        self.assertEqual(sorted(asset.grooms), ["brows", "hair"])  # (no group's name)
        new_scene("several2")
        made = library.add(asset.path)
        self.assertEqual(len(made["grooms"]), 2)
        self.assertEqual(len(made["meshes"]), 1)
        self.assertEqual(len(cmds.ls(type="mesh", noIntermediate=True)), 1)

    def test_maps_are_the_scenes_own(self):
        folder = new_scene("maps")
        head = ball()
        groom = groom_on(head)
        from groomlab.ui.qt import QtGui
        image = QtGui.QImage(8, 8, QtGui.QImage.Format_RGB32)
        image.fill(QtGui.QColor(128, 128, 128))
        picture = os.path.join(folder, "density.png").replace("\\", "/")
        self.assertTrue(image.save(picture))
        graph = groomlab.get_graph(groom) or json.loads(cmds.groomLabDefaultGraph())
        scatter = next(n for n in graph["nodes"] if n["type"] == "Scatter")
        scatter.setdefault("params", {})["densityMap"] = {"texture": picture}
        groomlab.set_graph(groom, graph)
        asset = library.save(groom, "Mapped")
        shutil.rmtree(folder)
        self.assertEqual(len(glob.glob(os.path.dirname(asset.path) + "/groomlab/*/*/**/density*.png", recursive=True)), 1)

        new_scene("maps2")
        groom = library.add(asset.path)["grooms"][0]
        from groomlab import presets
        files = [groomlab.resolve_path(p, groom) for _label, p in presets.graph_files(groomlab.get_graph(groom))]
        self.assertEqual(len(files), 1)
        self.assertTrue(os.path.isfile(files[0]), files[0])
        self.assertIn("maps2", files[0].replace("\\", "/"))

    def test_saving_over_keeps_the_version_before(self):
        new_scene("over")
        head = ball()
        asset = library.save(groom_on(head, "first"), "Hair", tags=["a"])
        again = library.save(groom_on(head, "second"), over=asset.path)
        self.assertEqual((again.path, again.name, again.tags, again.grooms, again.previous),
                         (asset.path, "Hair", ["a"], ["second"], True))
        self.assertEqual(groomlab_core.restore_previous_library_asset(asset.path).grooms, ["first"])

    def test_scalp(self):
        new_scene("scalp")
        head = ball()
        asset = library.save_scalp(head, "Head")
        self.assertEqual(asset.kind, "scalp")
        new_scene("scalp2")
        made = library.add(asset.path)
        self.assertEqual(made["grooms"], [])
        self.assertEqual(cmds.ls(type="groomLabShape"), [])
        self.assertEqual(cmds.polyEvaluate(made["meshes"][0], face=True), 16 * 12)  # its quads
        self.assertEqual(cmds.ls(selection=True, long=True), made["meshes"])

    # ---- Linked grooms (library_links)

    def shorter(self, path, by=0.1):
        """The asset's grooms `by` times as long, saved over it as Edit Original and Save to Library do."""
        new_scene("original")
        grooms = library_links.edit_original(path)
        for groom in grooms:
            self.assertEqual(library_links.info(groom)["state"], "editing")
            graph = groomlab.get_graph(groom) or json.loads(cmds.groomLabDefaultGraph())
            length = next(n for n in graph["nodes"] if n["type"] == "Length")
            length.setdefault("params", {})["fraction"] = by * length["params"].get("fraction", 1.0)
            groomlab.set_graph(groom, graph)
        return library_links.save_original(path)

    def fraction(self, groom):
        graph = groomlab.get_graph(groom) or json.loads(cmds.groomLabDefaultGraph())
        return next(n for n in graph["nodes"] if n["type"] == "Length").get("params", {}).get("fraction", 1.0)

    def size(self, groom):
        box = cmds.exactWorldBoundingBox(groom)
        return max(box[k + 3] - box[k] for k in range(3))

    def test_a_linked_groom_is_updated(self):
        new_scene("link")
        head = ball()
        path = library.save(groom_on(head), "Long Curls").path
        folder = new_scene("link2")
        copy = library.add(path)["grooms"][0]
        self.assertEqual(library_links.info(copy)["state"], "")
        target = cmds.polySphere(name="otherHead", radius=15.0, subdivisionsX=24, subdivisionsY=18)[0]
        cmds.move(40, 3, 0, target)
        linked = library.add(path, target, linked=True)
        groom = linked["grooms"][0]
        self.assertEqual(linked["placement"], "bounds")
        self.assertEqual([library_links.info(groom)[k] for k in ("state", "name", "asset")], ["current", "Long Curls", path])
        was, copied = self.size(groom), self.size(copy)
        cmds.file(save=True, type="mayaAscii")
        scene = cmds.file(query=True, sceneName=True)

        self.shorter(path)
        cmds.file(scene, open=True, force=True)
        groom, copy = cmds.ls(groom, long=True)[0], cmds.ls(copy, long=True)[0]
        self.assertEqual([g for g, _ in library_links.linked_grooms("update")], [groom])
        self.assertEqual(self.fraction(groom), 1.0)  # (nothing changes until it is asked for)
        self.assertEqual(library_links.update(), [groom])
        self.assertEqual(library_links.info(groom)["state"], "current")
        self.assertEqual(groomlab.errors(groom), [])
        self.assertAlmostEqual(self.fraction(groom), 0.1)
        self.assertEqual(self.fraction(copy), 1.0)
        self.assertAlmostEqual(self.size(groom), was, delta=0.02 * was)
        self.assertAlmostEqual(self.size(copy), copied, places=2)
        box = cmds.exactWorldBoundingBox(groom)
        self.assertAlmostEqual((box[0] + box[3]) / 2, 40.0, delta=1.5)  # on its own mesh
        cmds.undo()  # one step
        self.assertEqual(library_links.info(groom)["state"], "update")
        self.assertEqual(self.fraction(groom), 1.0)
        self.assertTrue(os.path.isdir(folder))

    def test_a_linked_grooms_hair_is_not_edited_here(self):
        new_scene("locked")
        path = library.save(groom_on(ball()), "Hair").path
        new_scene("locked2")
        groom = library.add(path, linked=True)["grooms"][0]
        graph = groomlab.get_graph(groom) or json.loads(cmds.groomLabDefaultGraph())
        with self.assertRaisesRegex(RuntimeError, "follows Hair in the library"):
            groomlab.set_graph(groom, graph)
        with self.assertRaises(RuntimeError):
            cmds.setAttr(groom + ".guideData", "", type="string")
        library_links.make_local(groom)
        self.assertEqual(library_links.info(groom)["state"], "")
        groomlab.set_graph(groom, graph)
        cmds.undo()
        cmds.undo()
        self.assertEqual(library_links.info(groom)["state"], "current")
        with self.assertRaises(RuntimeError):
            groomlab.set_graph(groom, graph)

    def test_a_patch_set_down_by_hand_is_updated_there(self):
        from groomlab import library_placing
        new_scene("linkPatch")
        path = library.save(self.brow(), "Brow").path
        new_scene("linkPatch2")
        target = cmds.polySphere(name="body", radius=30.0, subdivisionsX=60, subdivisionsY=40)[0]
        made = library_placing.place(path, target, point=(10, 5, 27), size=1.5, mirror=True, linked=True)["grooms"]
        self.assertEqual([library_links.info(g)["state"] for g in made], ["current", "current"])
        before = [cmds.exactWorldBoundingBox(g) for g in made]
        counts = [strands(g) for g in made]
        library.save(next(iter(self.saved_again(path))), over=path)
        cmds.move(0, 50, 0, target)  # (the mesh moved since: the brows stay on it)
        self.assertEqual(len(library_links.update()), 2)
        for g, was, count in zip(made, before, counts):
            self.assertEqual(groomlab.errors(g), [])
            now = cmds.exactWorldBoundingBox(g)
            for k in range(3):
                self.assertAlmostEqual((now[k] + now[k + 3]) / 2, (was[k] + was[k + 3]) / 2 + (50 if k == 1 else 0), delta=0.5)
            self.assertLess(abs(strands(g) - count), 0.05 * count)

    def saved_again(self, path):
        """The asset's grooms, in the scene beside what is there."""
        return library.add(path)["grooms"]

    def test_a_transfer_moves_the_link_along(self):
        new_scene("linkMove")
        path = library.save(groom_on(ball()), "Hair").path
        new_scene("linkMove2")
        groom = library.add(path, linked=True)["grooms"][0]
        other = ball("other", 14.0)
        groomlab.transfer_groom(groom, other, method="bounds", fit_size=True)
        groom = cmds.ls(groom, long=True)[0]
        self.assertEqual(library_links.info(groom)["state"], "current")
        size = self.size(groom)
        library.save(library.add(path)["grooms"], over=path)
        self.assertEqual(library_links.update(), cmds.ls(groom, long=True))
        self.assertEqual(groomlab.errors(groom), [])
        self.assertAlmostEqual(self.size(groom), size, delta=0.02 * size)
        with self.assertRaisesRegex(ValueError, "Make Local|library"):
            groomlab.transfer_groom(groom, ball("third", 9.0), method="closest")
        self.assertEqual(library_links.info(groom)["state"], "current")

    def test_the_original_is_edited_beside_the_scene(self):
        new_scene("edit")
        head = ball()
        asset = library.save([groom_on(head, "hair"), groom_on(head, "brows")], "Set")
        new_scene("edit2")
        shown = ball("scene", 20.0)
        nodes = set(cmds.ls(long=True))
        grooms = library_links.edit_original(asset.path)
        self.assertGreater(cmds.exactWorldBoundingBox(grooms)[0], cmds.exactWorldBoundingBox(shown)[3] - 0.01)
        self.assertEqual(set(library_links.edit_original(asset.path)), set(cmds.ls(grooms, long=True)))  # (once)
        done = library_links.save_original(asset.path)
        self.assertEqual((done.path, sorted(done.grooms), done.previous), (asset.path, ["brows", "hair"], True))
        self.assertEqual(set(library_links.original_grooms(asset.path)), set(cmds.ls(grooms, long=True)))
        library_links.close_original(asset.path)
        self.assertEqual(set(n for n in cmds.ls(long=True) if cmds.nodeType(n) in ("mesh", "groomLabShape", "transform")),
                         set(n for n in nodes if cmds.nodeType(n) in ("mesh", "groomLabShape", "transform")))
        new_scene("edit3")
        box = cmds.exactWorldBoundingBox(library.add(asset.path)["meshes"])
        self.assertAlmostEqual(box[0], -10.0, places=1)  # (saved where its scalp was, not where the scene had it)

    def test_a_groom_without_a_scalp_is_refused(self):
        new_scene("bare")
        groom = groomlab.create_groom(name="bare")
        with self.assertRaises(ValueError):
            library.save(groom, "Bare")
        self.assertEqual(groomlab_core.library_assets(), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
