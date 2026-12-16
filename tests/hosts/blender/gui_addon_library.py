# SPDX-License-Identifier: Apache-2.0
"""The Groom Library in a Blender with its window, driven by simulated mouse and keys: a groom saved
with Save Groom..., found, added by a double-click on another mesh; an eyebrow placed by hand
(hover, click, drag, Ctrl+drag, Mirror, Enter) and canceled with Esc; undo taking each back;
a linked groom, its original changed and saved back, updated (undone, redone), made local. Run by
run_blender_test.py (a gui_ test). The library is a folder of the test's own; with
GROOMLAB_PICTURES_OUT set, pictures of the window are kept there.

It drives itself from a timer, a yield per step (Blender's event loop runs between them)."""

import importlib
import os
import sys
import time
import traceback

import bpy
import numpy as np
from bpy_extras import view3d_utils

os.environ["GROOMLAB_USER_GROOMS"] = os.path.join(os.environ["GROOMLAB_TEST_TMP"], "grooms")
os.environ["GROOMLAB_LIBRARY_PATH"] = ""
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import blender_util as bu  # noqa: E402

TIMEOUT = 400.0
OUT = os.environ.get("GROOMLAB_PICTURES_OUT")
failures = []


def check(ok, what):
    print("%s %s" % ("PASS" if ok else "FAIL", what))
    sys.stdout.flush()
    if not ok:
        failures.append(what)


def view():
    window = bpy.context.window_manager.windows[0]
    area = next(a for a in window.screen.areas if a.type == "VIEW_3D")
    return window, area, next(r for r in area.regions if r.type == "WINDOW")


def in_view():
    window, area, region = view()
    return bpy.context.temp_override(window=window, screen=window.screen, area=area, region=region)


def send(kind, value, at, unicode=None, **keys):
    window, _area, region = view()
    args = {"type": kind, "value": value, "x": int(region.x + at[0]), "y": int(region.y + at[1])}
    if unicode:
        args["unicode"] = unicode
    window.event_simulate(**args, **keys)


def shot(name):
    if OUT:
        with in_view():
            bpy.ops.screen.screenshot_area(filepath=os.path.join(OUT, name + ".png"), check_existing=False)


def move(at, **keys):
    """The pointer moved there, in two steps (a gizmo lights up on a move)."""
    send("MOUSEMOVE", "NOTHING", (at[0] - 2, at[1] - 1), **keys)
    yield 0.05
    send("MOUSEMOVE", "NOTHING", at, **keys)
    yield 0.1


def click(at, kind="LEFTMOUSE", **keys):
    yield from move(at, **keys)
    send(kind, "PRESS", at, **keys)
    yield 0.05
    send(kind, "RELEASE", at, **keys)
    yield 0.15


def drag(a, b, **keys):
    yield from move(a, **keys)
    send("LEFTMOUSE", "PRESS", a, **keys)
    yield 0.05
    for k in range(1, 7):
        send("MOUSEMOVE", "NOTHING", (a[0] + (b[0] - a[0]) * k / 6, a[1] + (b[1] - a[1]) * k / 6), **keys)
        yield 0.05
    send("LEFTMOUSE", "RELEASE", b, **keys)
    yield 0.15


KEYS = {" ": "SPACE", ",": "COMMA"}


def type_text(text, at):
    for c in text:
        key = KEYS.get(c, c.upper())
        send(key, "PRESS", at, unicode=c)
        send(key, "RELEASE", at)
        yield 0.02


def steps():
    _pkg, m = bu.enable()
    groom, process = m["groom"], m["process"]
    library = importlib.import_module(bu.MODULE + ".library")
    lw = importlib.import_module(bu.MODULE + ".library_window")
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    window, area, region = view()
    for at in ((300, 300), (320, 300)):  # (away from the splash screen: it closes)
        send("MOUSEMOVE", "NOTHING", at)
        yield 0.2
    send("ESC", "PRESS", (320, 300))
    send("ESC", "RELEASE", (320, 300))
    yield 0.5

    def widget(wid):
        with in_view():
            win = lw._window(bpy.context, view()[2])
        return next((w for w in win.widgets if w.id == wid), None)

    def middle(wid):
        w = widget(wid)
        if w is None:
            raise RuntimeError("no widget %s (status: %s)" % (wid, lw.model.status))
        x, y, ww, h = w.rect
        return (x + ww * 0.5, y + h * 0.5)

    def tile(name):
        grid = widget("library:grid")
        x, y, w, h = grid.tile([a["name"] for a in lw.model.assets].index(name))
        return (x + w * 0.5, y + h * 0.5)

    def screen(point):
        return tuple(view3d_utils.location_3d_to_region_2d(region, area.spaces.active.region_3d, point))

    def look(target, distance):
        """The front view (from -Y) of `target`."""
        from mathutils import Quaternion
        rv3d = area.spaces.active.region_3d
        rv3d.view_perspective = "PERSP"
        rv3d.view_rotation = Quaternion((1, 0, 0), 1.45)
        rv3d.view_location, rv3d.view_distance = target, distance

    # A groom of the head's hair and one of a brow, the window opened on them.
    head = bu.head_object()
    groom.create_groom(bpy.context, head, preset="cinematic_hair")
    look((0.1, 0, 0.0), 0.6)
    yield 1.0
    with in_view():
        bpy.ops.groomlab.library()
    yield 0.8
    check(lw.state.shown and not lw.model.assets, "the library opens empty")
    shot("window_0_empty")

    # Save Groom...: the card, a name and tags typed, Enter.
    yield from click(middle("library:saveGroom"))
    yield 0.5
    check(lw.model.card is not None and os.path.isfile(lw.model.card["picture"]), "Save Groom... opens the card with its picture")
    at = middle("library:card:name")
    yield from click(at)
    yield from type_text("Long Hair", at)
    at = middle("library:card:tags")
    yield from click(at)
    yield from type_text("female, long", at)
    yield 0.2
    shot("window_1_save")
    send("RET", "PRESS", at)
    send("RET", "RELEASE", at)
    yield 1.0
    saved = lw.model.asset()
    check(saved is not None and (saved["name"], saved["tags"]) == ("Long Hair", ["female", "long"]), "saved: %s" % saved)
    check(lw.model.card is None, "the card closes")

    # Save Scalp..., with the card's button.
    yield from click(middle("library:saveScalp"))
    yield 0.4
    yield from click(middle("library:card:ok"))
    yield 1.0
    check([a["name"] for a in lw.model.assets] == ["Head", "Long Hair"], "the scalp too: %s" % [a["name"] for a in lw.model.assets])

    # A search, a tag, the kinds.
    at = middle("library:search")
    yield from click(at)
    yield from type_text("fem", at)
    yield 0.3
    check([a["name"] for a in lw.model.assets] == ["Long Hair"], "the search finds as it is typed")
    for _ in range(3):
        send("BACK_SPACE", "PRESS", at)
        send("BACK_SPACE", "RELEASE", at)
        yield 0.05
    send("RET", "PRESS", at)
    send("RET", "RELEASE", at)
    yield 0.3
    yield from click(middle("library:kind:scalps"))
    yield 0.2
    check([a["name"] for a in lw.model.assets] == ["Head"], "Scalps")
    yield from click(middle("library:kind:all"))
    yield 0.2
    yield from click(middle("library:tag:long"))
    yield 0.2
    check([a["name"] for a in lw.model.assets] == ["Long Hair"] and lw.model.tag == "long", "a tag")
    yield from click(middle("library:tag:long"))
    yield 0.2
    check(len(lw.model.assets) == 2, "the tag off again")

    # A double-click: on the selected mesh, one undo step.
    with in_view():
        bpy.ops.object.select_all(action="DESELECT")
    bare = bu.head_object("Bare", (0.3, 0, 0))
    with in_view():
        bpy.ops.ed.undo_push(message="the bare head")
    yield 0.3
    for _ in range(2):
        send("LEFTMOUSE", "PRESS", tile("Long Hair"))
        send("LEFTMOUSE", "RELEASE", tile("Long Hair"))
        yield 0.05
    yield 1.0
    check(library.active() is not None, "a double-click shows it on the selected mesh (%s)" % lw.model.status)
    yield from click(middle("library:place:done"))
    yield 1.0
    check(groom.is_groom(bpy.data.objects["Bare"]), "Done adds it on the selected mesh (%s)" % lw.model.status)
    shot("window_2_added")
    with in_view():
        bpy.ops.ed.undo()
    yield 0.5
    check(not groom.is_groom(bpy.data.objects["Bare"]), "undo takes it back")

    # The right-click menu's actions.
    with in_view():
        bpy.ops.groomlab.library_do(what="favorite")
    yield 0.3
    check(lw.model.asset()["favorite"], "a favorite")
    send("RIGHTMOUSE", "PRESS", tile("Long Hair"))
    send("RIGHTMOUSE", "RELEASE", tile("Long Hair"))
    yield 0.5
    shot("window_3_menu")
    send("ESC", "PRESS", (5, 5))
    send("ESC", "RELEASE", (5, 5))
    yield 0.3

    # A brow: a few guides on the front of a head, saved, then placed by hand on a ball.
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    groom.forget_cache()
    browed = bu.head_object("BrowHead")
    groom.create_groom(bpy.context, browed)
    rt = groom.runtime(browed)
    p = np.array([v.co for v in browed.data.vertices])
    front = p[p[:, 1] < np.median(p[:, 1])]
    at = front[np.argmin((front[:, 0] - 0.03) ** 2 + (front[:, 2] - p[:, 2].mean()) ** 2)]
    curves = [at + np.array([0.004 * i, 0, 0.003 * j]) + np.array([0.002, -0.002, 0.0]) * k
              for i in range(8) for j in range(2) for k in range(4)]
    process.call("set_guides", session=rt.session, target="hierarchy", **process.client().put(
        points=np.array(curves, np.float32), counts=np.full(16, 4, np.int32), ids=np.arange(1, 17, dtype=np.int64)))
    graph = process.call("get_graph", session=rt.session)["graph"]
    scatter = next(n for n in graph["nodes"] if n["name"] == "scatter")["params"]
    scatter["guideRadius"] = 0.5
    graph["connections"].append({"from": "guides", "to": "scatter", "input": "guides"})
    process.call("set_graph", session=rt.session, graph=graph)
    groom.evaluate(browed, rt)
    library.save([browed], "Eyebrow", tags=["brow"])
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    groom.forget_cache()
    with in_view():
        bpy.ops.mesh.primitive_uv_sphere_add(segments=96, ring_count=64, radius=0.1, location=(0, 0, 0))
        bpy.ops.object.shade_smooth()
        ball = bpy.context.active_object
        ball.name = "Ball"
        ball.scale.z = 2.0  # (not a head's shape: the brow waits for the pointer)
        bpy.ops.object.transform_apply(location=False, rotation=False)
        look((0.05, 0, 0), 0.35)
        bpy.ops.ed.undo_push(message="the ball")
        bpy.ops.groomlab.library_do(what="refresh")
    yield 0.5
    yield from click(tile("Eyebrow"))
    yield from click(middle("library:add"))
    yield 0.8
    placing = library.active()
    check(placing is not None and not placing.state["spots"], "Add to Scene starts placing the brow (%s)" % lw.model.status)
    spot = screen((0.035, -0.09, 0.03))
    yield from move(spot)
    yield 0.2
    check(len(placing.state["spots"]) == 1 and not placing.state["down"], "it follows the pointer")
    shot("place_0_hover")
    yield from click(spot)
    check(placing.state["down"], "a click sets it down")
    before = placing.state["spots"][0]["point"]
    yield from drag(spot, (spot[0] + 90, spot[1] - 60))
    after = placing.state["spots"][0]["point"]
    check(after[0] > before[0] + 0.003 and after[2] < before[2], "a drag moves it (%s to %s)" % (before, after))
    spot = screen(after)
    yield from drag((spot[0] + 60, spot[1]), (spot[0] + 40, spot[1] + 60), ctrl=True)
    check(5 < abs(placing.state["turn"]) < 60, "Ctrl+drag turns it (%.1f)" % placing.state["turn"])
    yield from drag((spot[0] + 60, spot[1]), (spot[0] + 100, spot[1]), shift=True)
    check(placing.state["size"] > 1.05, "Shift+drag sizes it (%.2f)" % placing.state["size"])
    yield from click(middle("library:place:mirror"))
    yield 0.5
    check(len(placing.state["spots"]) == 2, "Mirror shows the other side too")
    shot("place_1_mirrored")
    send("RET", "PRESS", spot)
    send("RET", "RELEASE", spot)
    yield 1.5
    check(library.active() is None, "Enter is done (%s)" % lw.model.status)
    grooms = [s.name for s in groom.scalps()]
    check(len(grooms) == 2 and "Ball" in grooms, "two grooms on the ball: %s" % grooms)
    check(not [o.name for o in bpy.data.objects if "placing" in o.name], "nothing of the placing is left")
    shot("place_2_done")
    with in_view():
        bpy.ops.ed.undo()
    yield 0.5
    check([o.name for o in bpy.data.objects] == ["Ball"], "one undo takes both back: %s" % [o.name for o in bpy.data.objects])

    # Esc leaves nothing.
    bpy.data.objects["Ball"].select_set(True)
    bpy.context.view_layer.objects.active = bpy.data.objects["Ball"]
    yield from click(middle("library:add"))
    yield 0.8
    check(library.active() is not None, "placing again")
    yield from move(spot)
    send("ESC", "PRESS", spot)
    send("ESC", "RELEASE", spot)
    yield 0.5
    check(library.active() is None and [o.name for o in bpy.data.objects] == ["Ball"], "Esc cancels, nothing left")

    # Linked: added so, its original saved again, updated, undone and redone, made local.
    links = importlib.import_module(bu.MODULE + ".library_links")
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    groom.forget_cache()
    bare = bu.head_object("Bare")
    look((0.12, 0, 0.0), 0.75)
    yield 0.5

    def graph_param(scalp):
        graph = process.call("get_graph", session=groom.ensure(scalp).session)["graph"]
        return next(n for n in graph["nodes"] if n["type"] == "Clump").get("params", {}).get("strength")
    yield from click(tile("Long Hair"))
    check(widget("library:link") is None and not lw.model.linked, "no card without links")
    yield from click(middle("library:linked"))
    check(lw.model.linked, "Linked is on")
    yield from click(middle("library:add"))
    yield 1.0
    placing = library.active()
    check(placing is not None and placing.state["way"] != "hand" and widget("library:place:mirror") is None,
          "a head of hair starts in its place, to be adjusted (%s)" % lw.model.status)
    shot("link_00_in_place")
    front = screen((0.0, -0.08, 0.0))
    yield from drag(front, (front[0] + 40, front[1]))
    check(placing.state["way"] == "hand", "a drag slides it round the head (%.1f degrees)" % placing.state["turn"])
    shot("link_01_dragged")
    yield from click(middle("library:place:cancel"))
    yield 0.5
    yield from click(middle("library:add"))
    yield 1.0
    yield from click(middle("library:place:done"))
    yield 1.5
    bare = bpy.data.objects["Bare"]
    path = lw.model.path
    check(links.info(bare)["state"] == "current" and widget("library:link") is not None, "added linked (%s)" % lw.model.status)
    check(widget("library:link:library.update").disabled and not widget("library:link:library.makeLocal").disabled, "its buttons")
    shot("link_0_current")
    was = graph_param(bare)
    yield from click(middle("library:link:library.editOriginal"))
    yield 1.0
    originals = links.original_grooms(path)
    check(len(originals) == 1 and widget("library:editing0") is not None, "its original is open (%s)" % lw.model.status)
    graph = process.call("get_graph", session=groom.ensure(originals[0]).session)["graph"]
    clump = next(n["name"] for n in graph["nodes"] if n["type"] == "Clump")
    process.call("set_param", session=groom.ensure(originals[0]).session, node=clump, param="strength", value=0.123)
    groom.mark(originals[0], "eval")
    yield 0.5
    shot("link_1_editing")
    yield from click(middle("library:editing0:library.saveOriginal"))
    yield 1.5
    check(lw.model.asset()["previous"] and path in lw.model.behind(), "saved back (%s)" % lw.model.status)
    yield from click(middle("library:editing0:library.closeOriginal"))
    yield 0.8
    check([o.name for o in bpy.data.objects if o.type == "MESH"] == ["Bare"], "closed again: %s" % [o.name for o in bpy.data.objects])
    check(widget("library:links") is not None, "with nothing picked it says how many are behind")
    shot("link_2_behind")
    bpy.data.objects["Bare"].select_set(True)
    bpy.context.view_layer.objects.active = bpy.data.objects["Bare"]
    with in_view():
        bpy.ops.ed.undo_push(message="select")
    yield 0.3
    check(graph_param(bpy.data.objects["Bare"]) == was, "nothing changes until Update")
    shot("link_3_update")
    yield from click(middle("library:link:library.update"))
    yield 1.5
    bare = bpy.data.objects["Bare"]
    check(links.info(bare)["state"] == "current" and graph_param(bare) == 0.123 and not lw.model.behind(), "updated (%s)" % lw.model.status)
    for op, state, strength in (("undo", "update", was), ("redo", "current", 0.123)):
        with in_view():
            getattr(bpy.ops.ed, op)()
        yield 1.0
        bare = bpy.data.objects["Bare"]
        check(links.info(bare)["state"] == state and graph_param(bare) == strength,
              "%s: %s, %s" % (op, links.info(bare)["state"], graph_param(bare)))
    yield from click(middle("library:link:library.makeLocal"))
    yield 0.5
    check(links.link_text(bpy.data.objects["Bare"]) == "" and widget("library:link") is None, "its own again (%s)" % lw.model.status)
    yield from click(middle("library:linked"))

    # The size slider; the window's close button.
    was = lw.model.tile
    at = middle("library:size")
    yield from drag(at, (at[0] + 25, at[1]))
    check(lw.model.tile > was + 20, "larger pictures (%d to %d)" % (was, lw.model.tile))
    yield 0.3
    shot("window_4_large")
    yield from click(middle("close"))
    check(not lw.state.shown, "closed")


def run():
    gen = steps()
    started = time.monotonic()

    def tick():
        try:
            wait = next(gen)
            if time.monotonic() - started > TIMEOUT:
                raise RuntimeError("the test took too long")
            return wait
        except StopIteration:
            finish()
        except Exception:  # noqa: BLE001
            traceback.print_exc()
            failures.append("an exception")
            finish()
        return None
    bpy.app.timers.register(tick, first_interval=1.0)


def finish():
    try:
        importlib.import_module(bu.MODULE + ".process").shutdown()
    except Exception:  # noqa: BLE001
        pass
    print("RESULT: %s" % ("OK" if not failures else "FAILED: " + "; ".join(failures)))
    sys.stdout.flush()
    os._exit(1 if failures else 0)


run()
