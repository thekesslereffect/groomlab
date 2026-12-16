# SPDX-License-Identifier: Apache-2.0
"""The groom library in Blender (hosts/blender/addon/groomlab/library.py), headless: a groom and a
scalp saved, found and brought into other scenes: on the mesh it was made on, on one that has hair
already, on another head; an eyebrow set down by hand and mirrored; nothing left behind. The library
is a folder of the test's own."""

import importlib
import os
import shutil
import sys
import tempfile
import unittest

import bpy
import numpy as np

os.environ["GROOMLAB_USER_GROOMS"] = os.path.join(
    os.environ.get("GROOMLAB_TEST_TMP") or tempfile.mkdtemp(prefix="groomlab_library_"), "grooms")
os.environ["GROOMLAB_LIBRARY_PATH"] = ""
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import blender_util as bu  # noqa: E402

pkg, mods = bu.enable()
groom, process = mods["groom"], mods["process"]
library = importlib.import_module(bu.MODULE + ".library")
links = importlib.import_module(bu.MODULE + ".library_links")
pipeline = importlib.import_module(bu.MODULE + ".pipeline")
HelperError = importlib.import_module(bu.MODULE + ".helper_client").HelperError


def new_scene():
    bpy.ops.wm.read_homefile(use_empty=True)
    return bpy.context


def names():
    return sorted(o.name for o in bpy.data.objects)


def roots(scalp):
    """The hair's roots in the world."""
    hair = scalp.groomlab.hair
    pos, counts, _radius, _ids = bu.hair_arrays(hair)
    first = np.concatenate([[0], np.cumsum(counts)[:-1]]).astype(int)
    return library._world(pos[first], hair.matrix_world)


def spread(points):
    return float(np.linalg.norm(points.max(axis=0) - points.min(axis=0)))


class LibraryTest(unittest.TestCase):
    def setUp(self):
        shutil.rmtree(os.environ["GROOMLAB_USER_GROOMS"], ignore_errors=True)

    def hair(self, name="Head"):
        head = bu.head_object(name)
        groom.create_groom(bpy.context, head, preset="hair_basics")
        return head

    def brow(self):
        """A groom of a few guides close together on the front of the head, hair round them alone."""
        head = bu.head_object("BrowHead")
        groom.create_groom(bpy.context, head)
        rt = groom.runtime(head)
        p = np.array([v.co for v in head.data.vertices])
        front = p[p[:, 1] < np.median(p[:, 1])]
        at = front[np.argmin((front[:, 0] - 0.03) ** 2 + (front[:, 2] - p[:, 2].mean()) ** 2)]
        curves = [at + np.array([0.004 * i, 0, 0.003 * j]) + np.array([0.002, -0.002, 0.0]) * k
                  for i in range(5) for j in range(2) for k in range(4)]
        process.call("set_guides", session=rt.session, target="hierarchy", **process.client().put(
            points=np.array(curves, np.float32), counts=np.full(10, 4, np.int32), ids=np.arange(1, 11, dtype=np.int64)))
        graph = process.call("get_graph", session=rt.session)["graph"]
        next(n for n in graph["nodes"] if n["name"] == "scatter")["params"]["guideRadius"] = 0.5
        graph["connections"].append({"from": "guides", "to": "scatter", "input": "guides"})
        process.call("set_graph", session=rt.session, graph=graph)
        groom.evaluate(head, rt)
        self.assertLess(spread(roots(head)), 0.05)
        return head, at

    def assertPicture(self, asset, soft=0.001):
        self.assertTrue(os.path.isfile(asset["picture"]), asset)
        if os.environ.get("GROOMLAB_PICTURES_OUT"):
            shutil.copyfile(asset["picture"], os.path.join(os.environ["GROOMLAB_PICTURES_OUT"], asset["name"] + ".png"))
        image = bpy.data.images.load(asset["picture"])
        w, h = image.size
        a = np.array(image.pixels, np.float32).reshape(h, w, 4)[:, :, 3]
        bpy.data.images.remove(image)
        self.assertEqual((w, h), (512, 512))
        self.assertTrue(0.1 < (a > 0.5).mean() < 1.0, (a > 0.5).mean())
        self.assertGreater(((a > 0.1) & (a < 0.9)).mean(), soft)  # (soft edges)

    def test_saved_found_and_added(self):
        context = new_scene()
        head = self.hair()
        count = len(roots(head))
        report = []
        saved = library.save([head], "Long Curls", tags=["Curly"], report=report)
        self.assertEqual((saved["name"], saved["tags"], saved["grooms"], report), ("Long Curls", ["curly"], ["Head"], []))
        self.assertEqual(len(bpy.data.scenes), 1)
        self.assertEqual(names(), ["Head", "Head_hair"])
        scalp = library.save_scalp(head, "Base Head")
        for a in (saved, scalp):  # a square, smooth picture of it on nothing
            self.assertPicture(a)
        found = library.assets()
        self.assertEqual([a["name"] for a in found["assets"]], ["Base Head", "Long Curls"])
        self.assertEqual([a["name"] for a in library.assets(text="curl")["assets"]], ["Long Curls"])

        # On its own scalp, in an empty scene.
        context = new_scene()
        made = library.add(context, saved["path"])
        self.assertEqual((made["placement"], names()), ("own", ["Head", "Head_hair"]))
        self.assertLess(abs(len(roots(made["grooms"][0])) - count), 0.02 * count)
        self.assertEqual(made["grooms"][0].groomlab.groom_file, "")
        self.assertEqual(context.scene.groomlab.groom, made["grooms"][0])

        # A scalp: the mesh alone, which the groom then goes on exactly.
        context = new_scene()
        mesh = library.add(context, found["assets"][0]["path"])["meshes"][0]
        self.assertEqual((names(), mesh.name), (["Base Head"], "Base Head"))
        self.assertEqual(library.target_mesh(context), mesh)
        self.assertEqual(library.plan(saved["path"], mesh, by_hand=False)["way"], "same")
        self.assertEqual(library.plan(saved["path"], mesh)["way"], "hand")
        placing = library.start(context, saved["path"], mesh)  # (in its place from the start: Done leaves it there)
        self.assertEqual((placing.state["way"], placing.state["patch"]), ("same", False))
        made = placing.finish(context)
        self.assertEqual((made["placement"], made["grooms"]), ("same", [mesh]))
        self.assertLess(abs(len(roots(mesh)) - count), 0.02 * count)

        # Again: the mesh has hair already, the second groom goes on a copy of it that follows it.
        again = library.add(context, saved["path"], mesh)["grooms"][0]
        self.assertNotEqual(again, mesh)
        self.assertEqual((again.parent, again.hide_render, again.hide_select), (mesh, True, True))
        self.assertNotEqual(again.groomlab.uid, mesh.groomlab.uid)
        self.assertNotEqual(again.data, mesh.data)
        # Turned first: it goes where it was put, as much hair.
        placing = library.start(context, saved["path"], mesh)
        placing.set(turn=25.0)
        self.assertEqual(placing.state["way"], "hand")
        turned = placing.finish(context)
        self.assertEqual(turned["placement"], "hand")
        self.assertLess(abs(len(roots(turned["grooms"][0])) - count), 0.1 * count)
        mesh.location.x = 2.0
        context.view_layer.update()
        self.assertAlmostEqual(float(roots(again)[:, 0].mean()), float(roots(mesh)[:, 0].mean()), places=4)
        mesh.select_set(False)

    def test_fitted_to_another_head(self):
        new_scene()
        head = self.hair()
        was = roots(head).mean(axis=0)
        path = library.save([head], "Hair")["path"]
        context = new_scene()
        other = bu.head_object("Other")
        # Another mesh, half as big again, turned as an importer turns a Y up one, stood aside.
        turn = np.array([[1, 0, 0], [0, 0, 1], [0, -1, 0]], np.float32)  # (its own space Y up)
        p = np.array([v.co for v in other.data.vertices]) @ turn.T * 1.5
        mesh = bpy.data.meshes.new("Other")
        n = len(p)
        mesh.from_pydata(p[::-1].tolist(), [], [[n - 1 - i for i in f.vertices] for f in other.data.polygons])
        other.data = mesh
        other.rotation_euler.x = np.pi / 2
        other.location = (1.0, 0.0, 0.0)
        context.view_layer.update()
        world = library._world(np.array([v.co for v in mesh.vertices]), other.matrix_world)
        self.assertGreater(np.ptp(world[:, 2]), 0.2)
        made = library.add(context, path, other)
        self.assertEqual((made["placement"], made["grooms"]), ("bounds", [other]))
        r = roots(other)
        self.assertGreater(len(r), 100)
        # Where it was on the head it was made on, in the world's up.
        self.assertLess(np.linalg.norm(r.mean(axis=0) - (was * 1.5 + [1, 0, 0])), 0.01)
        near = min(np.linalg.norm(world - q, axis=1).min() for q in r[:50])
        self.assertLess(near, 0.02)

    def test_a_patch_is_placed_by_hand(self):
        new_scene()
        head, at = self.brow()
        size, count = spread(roots(head)), len(roots(head))
        saved = library.save([head], "Brow_L")
        self.assertPicture(saved, soft=0.0001)  # (close to: the skin fills it)
        path = saved["path"]
        context = new_scene()
        bpy.ops.mesh.primitive_uv_sphere_add(segments=64, ring_count=48, radius=0.15, location=(1.0, 0.0, 0.3))
        ball = context.active_object
        self.assertEqual(library.plan(path, ball)["way"], "hand")
        before = names()
        made = library.place(context, path, ball, point=(1.05, -0.13, 0.33), size=1.5, mirror=True)
        self.assertEqual((made["placement"], len(made["grooms"])), ("hand", 2))
        left, right = made["grooms"]
        self.assertEqual(left, ball)
        self.assertEqual(right.parent, ball)
        a, b = roots(left), roots(right)
        self.assertLess(np.linalg.norm(a.mean(axis=0) - [1.05, -0.13, 0.33]), 0.03)
        self.assertAlmostEqual(float(a[:, 0].mean() - 1.0), float(1.0 - b[:, 0].mean()), places=2)
        self.assertAlmostEqual(float(a[:, 2].mean()), float(b[:, 2].mean()), places=2)
        self.assertTrue(1.1 < spread(a) / size < 2.0, (spread(a), size))
        self.assertLess(abs(len(a) - count), 0.5 * count)
        self.assertFalse([n for n in names() if "placing" in n])
        self.assertEqual(len(names()), len(before) + 3)  # (the ball's hair, the copy and its hair)

    def test_placing_shows_it_and_leaves_nothing(self):
        new_scene()
        path = library.save([self.brow()[0]], "Brow")["path"]
        context = new_scene()
        ball = bu.head_object("Ball")
        for v in ball.data.vertices:
            v.co *= 1.2
        before, ended = names(), []
        placing = library.start(context, path, ball, ended=ended.append)
        self.assertEqual(library.active(), placing)
        self.assertTrue(placing.state["down"])
        shown = placing.sides[0].scalps()[0]
        context.view_layer.update()
        was = roots(shown).mean(axis=0)
        placing.event("press", 0, 0, (-0.03, -2.0, 0.03), (0, 1, 0))
        self.assertTrue(placing.event("drag", 10, 0, (-0.03, -2.0, 0.03), (0, 1, 0)))
        placing.event("release")
        context.view_layer.update()
        now = roots(shown).mean(axis=0)
        self.assertLess(now[0], was[0] - 0.02)
        placing.set(mirror=True)
        self.assertEqual(len(placing.sides), 2)
        placing.cancel()
        self.assertEqual((ended, library.active(), names()), ([None], None, before))


    # ---- Linked grooms (library_links.py)

    def graph(self, scalp):
        return process.call("get_graph", session=groom.runtime(scalp).session)["graph"]

    def param(self, scalp, kind, name):
        return next(n for n in self.graph(scalp)["nodes"] if n["type"] == kind).get("params", {}).get(name)

    @staticmethod
    def pixels(path):
        import numpy
        image = bpy.data.images.load(path, check_existing=False)
        out = numpy.array(image.pixels[:])
        bpy.data.images.remove(image)
        return out

    def changed(self, path):
        """The asset's hair clumped less through Edit Original and Save to Library."""
        context = new_scene()
        shown = bu.head_object("Shown")
        scalps = links.edit_original(context, path)
        self.assertGreater(links._world_box(scalps)[0][0], links._world_box([shown])[1][0])  # (beside it)
        self.assertEqual(links.edit_original(context, path), scalps)  # (once)
        for s in scalps:
            self.assertEqual(links.info(s)["state"], "editing")
            node = next(n["name"] for n in self.graph(s)["nodes"] if n["type"] == "Clump")
            process.call("set_param", session=groom.runtime(s).session, node=node, param="strength", value=0.25)
            groom.mark(s, "eval")  # (as every edit in the add-on does)
        before = self.pixels(process.call("library_asset", path=path)["picture"])
        done = links.save_original(path)
        self.assertEqual((done["path"], done["previous"]), (path, True))
        # Its picture is of the hair as it is now, at once; saved again as it is, it stays.
        after = self.pixels(done["picture"])
        again = self.pixels(links.save_original(path)["picture"])
        moved, still = [int((abs(a - b) > 0.15).sum()) for a, b in ((before, after), (after, again))]
        print("picture: %d values changed, %d when saved again" % (moved, still))
        self.assertGreater(moved, 2000)
        self.assertLess(still, 0.2 * moved)
        links.close_original(path)
        self.assertEqual(names(), ["Shown"])
        return done

    def test_a_linked_groom_is_updated(self):
        new_scene()
        path = library.save([self.hair()], "Long Curls")["path"]
        context = new_scene()
        other = bu.head_object("Other")
        # Another mesh, lying in its own space as an importer leaves a Y up one: fitted upright.
        turn = np.array([[1, 0, 0], [0, 0, 1], [0, -1, 0]], np.float32)
        p = np.array([v.co for v in other.data.vertices]) @ turn.T * 1.5
        mesh = bpy.data.meshes.new("Other")
        n = len(p)
        mesh.from_pydata(p[::-1].tolist(), [], [[n - 1 - i for i in f.vertices] for f in other.data.polygons])
        other.data = mesh
        other.rotation_euler.x = np.pi / 2
        context.view_layer.update()
        made = library.add(context, path, other, linked=True)
        self.assertEqual((made["placement"], made["grooms"]), ("bounds", [other]))
        found = links.info(other)
        self.assertEqual((found["state"], found["name"], found["asset"]), ("current", "Long Curls", path))
        was = roots(other)
        blend = os.path.join(tempfile.mkdtemp(prefix="groomlab_links_"), "shot.blend")
        bpy.ops.wm.save_as_mainfile(filepath=blend)

        self.changed(path)
        bpy.ops.wm.open_mainfile(filepath=blend)
        context, other = bpy.context, bpy.data.objects["Other"]
        groom.ensure(other)
        self.assertEqual([s for s, _ in links.linked_grooms("update")], [other])
        self.assertNotEqual(self.param(other, "Clump", "strength"), 0.25)  # (nothing changes until it is asked for)
        old = links.link_text(other)
        other.rotation_euler.z = 0.5  # (turned since)
        context.view_layer.update()
        report = []
        self.assertEqual((links.update(context, report=report), report), ([other], []))
        self.assertEqual(links.info(other)["state"], "current")
        self.assertEqual(self.param(other, "Clump", "strength"), 0.25)
        other.rotation_euler.z = 0.0
        context.view_layer.update()
        now = roots(other)
        self.assertLess(abs(len(now) - len(was)), 0.02 * len(was))
        self.assertLess(np.linalg.norm(now.mean(axis=0) - was.mean(axis=0)), 0.003)  # in the same place
        # Blender's undo and redo put the link back: the groom goes with it.
        new = links.link_text(other)
        for link, state, fraction in ((old, "update", None), (new, "current", 0.25)):
            other.groomlab_tools.library_link = link
            links._after_undo()
            self.assertEqual(links.info(other)["state"], state)
            (self.assertEqual if fraction else self.assertNotEqual)(self.param(other, "Clump", "strength"), 0.25)

    def test_a_linked_grooms_hair_is_not_edited_here(self):
        new_scene()
        path = library.save([self.hair()], "Hair")["path"]
        scalp = library.add(new_scene(), path, linked=True)["grooms"][0]
        node = next(n["name"] for n in self.graph(scalp)["nodes"] if n["type"] == "Clump")

        def edit():
            process.call("set_param", session=groom.ensure(scalp).session, node=node, param="strength", value=0.5)
        with self.assertRaisesRegex(HelperError, "follows Hair in the library"):
            edit()
        links.make_local(scalp)
        edit()
        self.assertEqual((links.info(scalp)["state"], self.param(scalp, "Clump", "strength")), ("", 0.5))

    def test_a_patch_set_down_by_hand_is_updated_there(self):
        new_scene()
        path = library.save([self.brow()[0]], "Brow_L")["path"]
        context = new_scene()
        bpy.ops.mesh.primitive_uv_sphere_add(segments=64, ring_count=48, radius=0.15, location=(1.0, 0.0, 0.3))
        ball = context.active_object
        made = library.place(context, path, ball, point=(1.05, -0.13, 0.33), size=1.5, mirror=True, linked=True)["grooms"]
        self.assertEqual([links.info(s)["state"] for s in made], ["current", "current"])
        was = [roots(s) for s in made]
        library.save(library.add(context, path)["grooms"], over=path)
        self.assertEqual(len(links.update(context)), 2)
        for s, before in zip(made, was):
            now = roots(s)
            self.assertLess(np.linalg.norm(now.mean(axis=0) - before.mean(axis=0)), 0.003)
            self.assertLess(abs(spread(now) / spread(before) - 1.0), 0.05)
            self.assertLess(abs(len(now) - len(before)), 0.05 * len(before))

    def test_a_transfer_moves_the_link_along(self):
        new_scene()
        path = library.save([self.hair()], "Hair")["path"]
        context = new_scene()
        scalp = library.add(context, path, linked=True)["grooms"][0]
        bpy.ops.mesh.primitive_uv_sphere_add(segments=48, ring_count=32, radius=0.2)
        ball = context.active_object
        pipeline.transfer(scalp, ball, method="bounds", fit_size=True, own=True)
        self.assertEqual(links.info(ball)["state"], "current")
        groom.evaluate(ball, groom.ensure(ball))
        was = roots(ball)
        library.save(library.add(context, path)["grooms"], over=path)
        self.assertEqual(links.update(context), [ball])
        now = roots(ball)
        self.assertLess(np.linalg.norm(now.mean(axis=0) - was.mean(axis=0)), 0.005)
        with self.assertRaisesRegex(HelperError, "local"):
            pipeline.transfer(ball, bu.head_object("Third"), method="bounds", own=True)
        self.assertEqual(links.info(ball)["state"], "current")


if __name__ == "__main__":
    bu.run(LibraryTest)
