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
from groomlab import library  # noqa: E402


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

    def test_a_patch_is_placed_by_hand(self):
        from groomlab import library_placing
        new_scene("patch")
        groom = self.brow()
        count, box = strands(groom), cmds.exactWorldBoundingBox(groom)
        path = library.save(groom, "Brow").path
        self.assertIsNone(library_placing.by_hand(path, "browHead"))  # (its own mesh: as it was)
        new_scene("patch2")
        target = cmds.polySphere(name="body", radius=30.0, subdivisionsX=60, subdivisionsY=40)[0]
        anchor = library_placing.by_hand(path, target)
        self.assertIsNotNone(anchor)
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
        self.assertIsNotNone(library_placing.by_hand(path, target))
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

    def test_a_groom_without_a_scalp_is_refused(self):
        new_scene("bare")
        groom = groomlab.create_groom(name="bare")
        with self.assertRaises(ValueError):
            library.save(groom, "Bare")
        self.assertEqual(groomlab_core.library_assets(), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
