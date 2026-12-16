# SPDX-License-Identifier: Apache-2.0
"""GUI test of the Groom Library (needs a Maya UI session): a groom and a scalp saved from the window
with pictures of them alone, the viewport back as it was; found by words, tags and kind; added on the
selected mesh, and on one of another shape through the Transfer Groom window; an eyebrow placed by hand with the mouse
(its events through Maya's own tool handling), mirrored. The library is a folder
of the test's own. With GROOMLAB_PICTURES_OUT set, the window and the assets' pictures are kept there
to look at. A suite of the GUI session (gui_runner.py, ctest maya.gui; harness: gui_support.py).
"""

import os
import shutil
import tempfile

from maya import cmds

from gui_support import check, finish, guarded, persp_panel, process_events, soon

state = {}


def start():
    state.clear()
    state["env"] = os.environ.get("GROOMLAB_USER_GROOMS")
    state["folder"] = tempfile.mkdtemp(prefix="groomlab_gui_library_")
    os.environ["GROOMLAB_USER_GROOMS"] = state["folder"]
    soon(save)


def _done():
    from groomlab.ui import library_window, transfer_window
    for w in (library_window.window(), transfer_window.window()):
        if w is not None:
            w.close()
    if state["env"] is None:
        os.environ.pop("GROOMLAB_USER_GROOMS", None)
    else:
        os.environ["GROOMLAB_USER_GROOMS"] = state["env"]
    shutil.rmtree(state["folder"], ignore_errors=True)
    finish()


def _keep(name, widget=None, path=None):
    out = os.environ.get("GROOMLAB_PICTURES_OUT")
    if not out:
        return
    if not os.path.isdir(out):
        os.makedirs(out)
    target = os.path.join(out, name + ".png")
    if widget is not None:
        widget.grab().save(target)
    elif path:
        shutil.copyfile(path, target)


def _colors(path):
    """How many colors a picture has, and its size."""
    from groomlab.ui.qt import QtGui
    image = QtGui.QImage(path)
    seen = set(image.pixel(x, y) for x in range(0, image.width(), 8) for y in range(0, image.height(), 8))
    return len(seen), (image.width(), image.height())


def _changed(a, b):
    """How many pixels (every other one each way) differ clearly between two QImages."""
    channels = (24, 16, 8, 0)
    return sum(1 for x in range(0, a.width(), 2) for y in range(0, a.height(), 2)
               if max(abs(((a.pixel(x, y) >> c) & 0xff) - ((b.pixel(x, y) >> c) & 0xff)) for c in channels) > 40)


def _brown(path):
    """How many of a picture's pixels are the hair's brown (the meshes are grey)."""
    from groomlab.ui.qt import QtGui
    image = QtGui.QImage(path)
    colors = (QtGui.QColor(image.pixel(x, y)) for x in range(0, image.width(), 4) for y in range(0, image.height(), 4))
    return sum(1 for c in colors if c.red() > c.blue() + 12)


def _soft(path):
    """How many pixels of a picture are partly covered (a strand's smooth edge: neither clear nor solid)."""
    from groomlab.ui.qt import QtGui
    image = QtGui.QImage(path)
    return sum(1 for x in range(image.width()) for y in range(image.height()) if 16 < QtGui.qAlpha(image.pixel(x, y)) < 240)


def save():
    import groomlab
    from groomlab.ui import library_window
    panel = persp_panel()
    head = cmds.rename(groomlab.add_sample("manny"), "libHead")
    groom = groomlab.create_groom(head, name="long_hair", fit=True)
    from groomlab import presets
    presets.apply_preset(groom, "cinematic_hair")  # (colored hair, told from the grey meshes)
    # A mesh and another groom in front of it: in no picture.
    cmds.polyCube(name="inTheWay", width=100, height=100, depth=1)
    cmds.move(0, 0, 60, "inTheWay")
    groomlab.create_groom("inTheWay", name="inTheWayToo", fit=True)
    state["groom"], state["head"] = groom, head
    cmds.select(groom)
    camera = cmds.modelEditor(panel, query=True, camera=True)
    grid = cmds.modelEditor(panel, query=True, grid=True)
    cameras = cmds.ls(type="camera")
    lit = cmds.modelEditor(panel, query=True, displayLights=True)
    look = [cmds.getAttr(p) for p in ("hardwareRenderingGlobals.multiSampleEnable", "hardwareRenderingGlobals.multiSampleCount",
                                      groom + ".renderView", groom + ".displayHairShading", groom + ".displayLighting")]

    w = library_window.show()
    process_events(50)
    check("the window is open and not modal", w.isVisible() and not w.isModal())
    check("an empty library says what to do", w.empty.isVisible() and "Save Groom" in w.empty.text.text())
    check("the groom selected can be saved, no mesh can", w.save_groom.isEnabled() and not w.save_scalp.isEnabled())
    w.save_groom.click()
    process_events(50)
    check("the card has the groom's name", w.card.isVisible() and w.card.name.text() == "long hair")
    _keep("library_save", w)
    w.card.name.setText("Long Hair")
    w.card.tags.setText("Long, Female")
    w.card.ok.click()
    process_events(50)
    check("saved and picked (%s)" % w.status.text(), w.current() is not None and w.current().name == "Long Hair")
    check("the card is closed", not w.card.isVisible())
    asset = w.current()
    colors, size = _colors(asset.picture) if asset and asset.picture else (0, None)
    check("its picture shows the hair (%d colors, %s)" % (colors, size), colors > 50 and size == (512, 512))
    check("the viewport is as it was", cmds.modelEditor(panel, query=True, camera=True) == camera
          and cmds.modelEditor(panel, query=True, grid=True) == grid and cmds.ls(type="camera") == cameras
          and not cmds.ls(type="light") and cmds.modelEditor(panel, query=True, displayLights=True) == lit
          and not cmds.isolateSelect(panel, query=True, state=True) and cmds.getAttr(groom + ".displayGuides")
          and look == [cmds.getAttr(p) for p in ("hardwareRenderingGlobals.multiSampleEnable",
                                                 "hardwareRenderingGlobals.multiSampleCount", groom + ".renderView",
                                                 groom + ".displayHairShading", groom + ".displayLighting")]
          and all(cmds.getAttr(g + ".displayHair") for g in cmds.ls(type="groomLabShape")))
    if asset and asset.picture:
        _keep("asset_long_hair", path=asset.picture)

    if os.environ.get("GROOMLAB_PICTURES_OUT"):  # (more looks, to judge the pictures by)
        from groomlab import library
        for preset in ("curly", "agouti_fur", "coily", "white_wool", "two_tone_tips"):
            presets.apply_preset(groom, preset)
            library.take_picture(os.path.join(os.environ["GROOMLAB_PICTURES_OUT"], "look_%s.png" % preset), [groom])

    cmds.select(head)
    process_events(50)
    w.refresh_target()
    check("the mesh selected can be saved", w.save_scalp.isEnabled())
    check("it says where the groom goes", "libHead" in w.where.text())
    w.save_scalp.click()
    process_events(50)
    w.card.name.setText("Base Head")
    w.card.tags.setText("female")
    w.card.ok.click()
    process_events(50)
    check("the scalp is saved (%s)" % w.status.text(), w.current() is not None and w.current().kind == "scalp")
    if w.current() is not None and w.current().picture:
        _keep("asset_scalp", path=w.current().picture)
        brown = _brown(w.current().picture)
        check("its picture is the mesh alone (%d hair colored pixels)" % brown, brown == 0)
        check("the groom's shows hair", _brown(asset.picture) > 100)
        soft = _soft(asset.picture)
        check("its hair is anti-aliased (%d partly covered pixels)" % soft, soft > 1000)
    soon(find)


def find():
    from groomlab.ui import library_window
    from groomlab.ui.qt import QtWidgets
    w = library_window.window()

    def names():
        return [w.by_path[p].name for p in w.shown_paths()]
    check("both show", names() == ["Base Head", "Long Hair"])
    w.search.setText("hair long")
    check("found by words", names() == ["Long Hair"])
    w.search.setText("nothing like it")
    check("nothing found says so", w.empty.isVisible() and w.empty.title.text() == "Nothing found")
    w.search.clear()
    w.set_kind("scalp")
    check("the scalps alone", names() == ["Base Head"])
    w.set_kind("")
    pills = dict((p.text(), p) for p in w.tag_row.pills)
    pills["long"].click()
    check("a tag pressed", names() == ["Long Hair"] and pills["long"].isChecked())
    pills["female"].click()
    check("another tag instead", len(names()) == 2 and w.tag == "female" and not pills["long"].isChecked())
    pills["female"].click()
    check("the tag pressed again shows everything", len(names()) == 2 and not w.tag)
    w.pick(w.shown_paths()[1])
    w.favorite()
    w.set_kind("favorites")
    check("the favorites", names() == ["Long Hair"])
    w.set_kind("")
    menu = QtWidgets.QMenu(w)
    w.fill_asset_menu(menu)
    texts = [a.text() for a in menu.actions() if a.text()]
    check("the picture's menu: %s" % texts, texts[0] == "Add to Scene" and texts[-1] == "Remove from Library")
    process_events(50)
    _keep("library", w)
    soon(add)


def add():
    from groomlab.ui import library_window, transfer_window
    w = library_window.window()
    cmds.select(state["head"])
    from groomlab import library_placing
    w.add()
    process_events(50)
    placing = library_placing.active()
    check("its own mesh: placed by hand too, in its place from the start (%s)" % w.place_card.hint.text(),
          placing is not None and placing.in_place and w.place_card.isVisible() and w.place_card.done.isEnabled())
    if placing is None:
        _done()
        return
    check("a head of hair has no other side", not w.place_card.mirror.isVisible())
    _view("add_0_in_place")
    w.place_card.done.click()
    process_events(50)
    made = cmds.ls(selection=True, long=True)
    check("Done at once: added as it was (%s)" % w.status.text(), len(made) == 1 and library_placing.active() is None)
    # Taken hold of at its front with the mouse and pulled aside: it goes round the head with it.
    cmds.delete(made)
    cmds.select(state["head"])
    persp_panel()
    cmds.viewFit(state["head"])
    process_events(50)
    w.add()
    process_events(50)
    placing = library_placing.active()
    box = cmds.exactWorldBoundingBox(state["head"])
    x, y = _pixel([(box[k] + box[k + 3]) / 2 for k in range(3)])
    _mouse("press", x, y)
    check("a click leaves it in its place", placing.in_place)
    for k in range(1, 6):
        _mouse("move", x + 8 * k, y, held=True)
    _mouse("release", x + 40, y)
    check("a drag moves it (%.1f degrees; %s)" % (placing.placer.turn, w.place_card.hint.text()), not placing.in_place)
    _view("add_1_dragged")
    w.place_card.done.click()
    process_events(50)
    check("added where it was put (%s)" % w.status.text(), library_placing.active() is None and len(cmds.ls(selection=True)) == 1)
    check("beside the groom there", len(cmds.ls(type="groomLabShape")) == 3)
    body = cmds.polyCube(name="body", width=60, height=180, depth=30)[0]
    cmds.select(body)
    made = w.add()
    process_events(100)
    t = transfer_window.window()
    check("another shape opens the Transfer Groom window (%s)" % w.status.text(),
          bool(made) and made["placement"] == "markers" and t is not None and t.groom == made["grooms"][0])
    if t is not None:
        t.close()
    w.pick(next(p for p in w.shown_paths() if w.by_path[p].name == "Long Hair"))
    w.remove()
    soon(place)


def _view(name):
    """The viewport, its hair as it renders, kept to look at."""
    from groomlab import hardware2_render
    out = os.environ.get("GROOMLAB_PICTURES_OUT")
    if out:
        for g in cmds.ls(type="groomLabShape"):
            for attr, value in hardware2_render.GROOM_DISPLAY:
                cmds.setAttr(g + "." + attr, value, **({"type": "string"} if isinstance(value, str) else {}))
        cmds.refresh(force=True)
        cmds.playblast(frame=[1], format="image", compression="png", viewer=False, showOrnaments=False, percent=100,
                       widthHeight=(900, 700), offScreen=True, forceOverwrite=True,
                       completeFilename=os.path.join(out, name + ".png").replace("\\", "/"))


def _pixel(point):
    from maya.api import OpenMaya as om
    from maya.api import OpenMayaUI as omui
    x, y, _clipped = omui.M3dView.active3dView().worldToView(om.MPoint(*point))
    return int(x), int(y)


def _middle(groom):
    b = cmds.exactWorldBoundingBox(groom)
    return [(b[i] + b[i + 3]) / 2 for i in range(3)]


def _roots(groom):
    """The guides' roots, as stored."""
    from groomlab.guides import get_hierarchy
    return [g["points"][:3] for g in get_hierarchy(groom)["guides"]]


def _mouse(kind, x, y, held=False, keys=None):
    """The mouse itself over the viewport (pixels, y up), as Qt hands it to Maya: "move", "press" or
    "release", the left button `held` on a move. Maya then calls the tool as for a hand."""
    from maya import OpenMayaUI as omui1
    from maya.api import OpenMayaUI as omui
    from groomlab.ui.qt import QtCore, QtGui, QtWidgets, wrap_instance
    widget = wrap_instance(int(omui1.M3dView.active3dView().widget()), QtWidgets.QWidget)
    ratio = widget.devicePixelRatioF()
    at = QtCore.QPointF(x / ratio, (omui.M3dView.active3dView().portHeight() - 1 - y) / ratio)
    types = {"move": QtCore.QEvent.MouseMove, "press": QtCore.QEvent.MouseButtonPress, "release": QtCore.QEvent.MouseButtonRelease}
    left, none = QtCore.Qt.LeftButton, QtCore.Qt.NoButton
    keys = QtCore.Qt.NoModifier if keys is None else keys
    event = QtGui.QMouseEvent(types[kind], at, widget.mapToGlobal(at.toPoint()), none if kind == "move" else left,
                              left if kind == "press" or held else none, keys)
    QtWidgets.QApplication.sendEvent(widget, event)
    process_events(5)


def place():
    """An eyebrow groomed on one head set down on another with the mouse, mirrored."""
    import time

    import groomlab
    import groomlab_core
    from groomlab import library, library_placing
    from groomlab.ui import library_window
    from groomlab.ui.qt import QtCore
    cmds.file(new=True, force=True)
    persp_panel()
    w = library_window.window()
    surface = library.target_surface(groomlab.add_sample("manny"))
    head = cmds.ls(selection=True, long=True)[0]
    box = cmds.exactWorldBoundingBox(head)
    tall, middle = box[4] - box[1], (box[0] + box[3]) / 2

    def skin(x, y):  # (the front of the face, from before it)
        hit = surface.intersect_ray((middle + x * tall, box[1] + y * tall, box[5] + tall), (0, 0, -1))
        return hit[0]
    groom = groomlab.create_groom(head, name="brow_L", fit=True)
    guides = []
    for i in range(9):
        for j in range(3):
            t = i / 8.0
            at = skin(0.045 + 0.1 * t, 0.625 + 0.02 * t + 0.008 * j)
            p, n = at.position, at.normal
            way = (0.8, 0.5 - 0.7 * t, 0.0)
            guides.append([[p[k] + (n[k] * 0.12 * (s / 4.0) ** 0.5 + way[k] * 0.25 * s / 4.0) * tall * 0.12 for k in range(3)] for s in range(5)])
    groomlab.guides_from_points(groom, guides)
    groomlab.set_param(groom, "scatter", "guideRadius", tall * 0.012)
    model_graph = groomlab.get_graph(groom, expand_default=True)
    if not any(c["to"] == "scatter" and c.get("input") == "guides" for c in model_graph["connections"]):
        model_graph["connections"].append({"from": "guides", "to": "scatter", "input": "guides"})
        groomlab.set_graph(groom, model_graph)
    cmds.setAttr(groom + ".previewDensity", 1.0)
    count = cmds.getAttr(groom + ".outStrandCount")
    check("an eyebrow of %d hairs (%s)" % (count, groomlab.errors(groom)), count > 100)
    path = library.save(groom, "Eyebrow").path
    cmds.file(new=True, force=True)
    panel = persp_panel()
    other = cmds.ls(groomlab.add_sample("nika"), long=True)[0]
    box = cmds.exactWorldBoundingBox(other)
    camera = cmds.modelEditor(panel, query=True, camera=True)
    center = [(box[i] + box[i + 3]) / 2 for i in range(3)]
    cmds.viewPlace(camera, eyePoint=(center[0], box[1] + (box[4] - box[1]) * 0.65, box[5] + 22), lookAt=(center[0], box[1] + (box[4] - box[1]) * 0.65, center[2]))
    cmds.modelEditor(panel, edit=True, displayAppearance="smoothShaded")
    w.reload(path)
    cmds.select(other)
    process_events(50)
    w.add()
    process_events(100)
    placing = library_placing.active()
    check("a patch is placed by hand (%s)" % w.status.text(), placing is not None and w.place_card.isVisible())
    if placing is None:
        _done()
        return
    check("its tool is on", cmds.currentCtx() == library_placing.CONTEXT)
    check("it can't be added twice", not w.add_button.isEnabled())
    _view("place_0_start")

    surface = library.target_surface(other)
    tall, middle = box[4] - box[1], center[0]

    def on_face(x, y):
        return surface.intersect_ray((middle + x * tall, box[1] + y * tall, box[5] + tall), (0, 0, -1))[0].position

    def send(kind, x, y, how=""):
        """By the mouse, through Maya's own tool handling: what a hand does."""
        keys = {"turn": QtCore.Qt.ControlModifier, "size": QtCore.Qt.ShiftModifier}.get(how, QtCore.Qt.NoModifier)
        _mouse({"hover": "move", "drag": "move"}.get(kind, kind), x, y, held=kind == "drag", keys=keys)
    placing.placer.down = False  # (as on a mesh of another shape: it follows the pointer)
    x, y = _pixel(on_face(0.1, 0.715))
    began = time.time()
    for k in range(10):
        send("hover", x - 20 + 2 * k, y)
    took = (time.time() - began) * 100.0
    check("a move takes %.0f ms, shown at %.2f" % (took, placing._share), took < 500.0)
    send("hover", x, y)
    shown = placing.sides[0].grooms[0]
    near = _middle(shown)
    want = on_face(0.1, 0.715)
    check("it follows the pointer (%s, the pointer's %s)" % (near, [want[i] for i in range(3)]),
          sum((near[i] - want[i]) ** 2 for i in range(3)) ** 0.5 < 0.06 * tall)
    send("press", x, y)
    send("release", x, y)
    check("a click sets it down", placing.placer.down)
    for step, (dx, dy) in enumerate(((0.02, -0.04), (-0.1, -0.1), (0.0, 0.0))):  # (a drag, and the one after it)
        was = _pixel([placing.spots()[0].point[k] for k in range(3)])
        to = _pixel(on_face(0.1 + dx, 0.715 + dy))
        send("press", *was)
        for k in range(1, 6):
            send("drag", was[0] + (to[0] - was[0]) * k // 5, was[1] + (to[1] - was[1]) * k // 5)
        want, now = on_face(0.1 + dx, 0.715 + dy), [placing.spots()[0].point[k] for k in range(3)]
        check("drag %d moves it with the pointer (%s, the pointer's %s)" % (step + 1, now, [want[i] for i in range(3)]),
              sum((now[i] - want[i]) ** 2 for i in range(3)) ** 0.5 < 0.03 * tall)
        send("release", *to)
        check("the tool stays on through it", cmds.currentCtx() == library_placing.CONTEXT and placing.tool_on)
    send("press", x, y, "turn")
    send("drag", x - 20, y, "turn")
    send("release", x - 20, y, "turn")
    check("Ctrl+drag turns it, the card follows (%.1f)" % w.place_card.turn.value(), abs(w.place_card.turn.value() - 10.0) < 0.1)
    size = placing.placer.size
    send("press", x, y, "size")
    send("drag", x + 20, y, "size")
    send("release", x + 20, y, "size")
    check("Shift+drag sizes it", placing.placer.size > size * 1.05)
    w.place_card._set("set_turn", 0.0)
    w.place_card._set("set_size", size)
    w.place_card.mirror.setChecked(True)
    process_events(50)
    check("the tool is still on", placing.tool_on and not w.place_card.again.isVisible())
    check("its mirrored copy shows", len(placing.sides) == 2)
    a, b = [_middle(s.grooms[0]) for s in placing.sides]
    check("on the other side (%s, %s)" % (a, b), abs((a[0] - middle) + (b[0] - middle)) < 0.02 * tall and a[0] * b[0] < 0)
    _view("place_1_mirrored")
    _keep("library_place", w)
    roots = [[[p[i] for i in range(3)] for p in map(pose.apply, _roots(s.grooms[0]))] for s, pose in zip(placing.sides, [spot.pose for spot in placing.spots()])]
    w.place_card.done.click()
    process_events(100)
    grooms = cmds.ls(type="groomLabShape", long=True)
    check("done: both brows (%s; %s)" % (grooms, w.status.text()), [g.split("|")[1] for g in grooms] == ["brow_L", "brow_R"])
    check("the card is closed, the tool away", not w.place_card.isVisible() and cmds.currentCtx() != library_placing.CONTEXT)
    for g in grooms:
        cmds.setAttr(g + ".previewDensity", 1.0)
        n = cmds.getAttr(g + ".outStrandCount")
        check("%s grows about as many hairs (%d, %d saved; %s)" % (g.split("|")[1], n, count, groomlab.errors(g)),
              abs(n - count) < 0.4 * count and not groomlab.errors(g))
    for g, shown in zip(grooms, roots):
        off = [sum((a[i] - b[i]) ** 2 for i in range(2)) ** 0.5 for a, b in zip(_roots(g), shown)]
        check("%s: every guide seen from before it stands where it was shown (%.3f at most)" % (g.split("|")[1], max(off)),
              len(off) == 27 and max(off) < 0.015 * tall)
    for g, was in zip(grooms, (a, b)):
        now = _middle(g)
        check("it lies where it was shown (%s, %s)" % (now, was), sum((now[i] - was[i]) ** 2 for i in range(3)) ** 0.5 < 0.04 * tall)
    cmds.select(clear=True)
    _view("place_2_done")
    cmds.select(other)
    w.pick(path)
    w.add()
    process_events(50)
    placing = library_placing.active()
    check("placing again", placing is not None)
    library_placing.event("cancel")
    cmds.evalDeferred(guarded(canceled), lowestPriority=True)  # (after the cancel, itself deferred: the tool's callback ends first)


def canceled():
    from groomlab import library_placing
    from groomlab.ui import library_window
    w = library_window.window()
    shown = cmds.ls(type="groomLabShape")
    check("Esc cancels: nothing left (%s)" % shown, library_placing.active() is None and not w.place_card.isVisible()
          and len(shown) == 2)
    soon(end)


def end():
    from groomlab.ui import library_window
    w = library_window.window()
    w.pick(next(p for p in w.shown_paths() if w.by_path[p].name == "Eyebrow"))
    w.remove()
    check("removed from the library", [w.by_path[p].name for p in w.shown_paths()] == ["Base Head"])
    soon(link)


def link():
    """A linked groom: added so, its original changed and saved back, updated, made local."""
    from groomlab import library, library_links
    from groomlab.ui import library_window
    from groomlab.groom import create_groom
    w = library_window.window()
    cmds.file(new=True, force=True)
    process_events(50)
    head = cmds.polySphere(name="linkHead", radius=10)[0]
    path = library.save(create_groom(head, name="curls", fit=True), "Long Curls").path
    cmds.delete(cmds.ls(type="groomLabShape"))
    w.reload(path)
    cmds.select(head)
    check("no card without links", not w.link_card.isVisible() and not w.linked.isChecked())
    w.linked.setChecked(True)
    made = w.add().finish()
    process_events(50)
    groom = cmds.ls(made["grooms"], long=True)[0]
    check("added linked (%s)" % w.status.text(), library_links.info(groom)["state"] == "current" and w.link_card.isVisible())
    check("its buttons", w.link_card.buttons["library.makeLocal"].isEnabled() and not w.link_card.buttons["library.update"].isEnabled())
    w.link_card.buttons["library.editOriginal"].click()
    process_events(50)
    check("its original is open: %s" % sorted(w.link_card.buttons), "library.saveOriginal" in w.link_card.buttons and len(library_links.original_grooms(path)) == 1)
    _keep("library_editing", w)
    import groomlab
    from groomlab.ui.qt import QtCore, QtGui, QtTest, QtWidgets
    original = library_links.original_grooms(path)[0]
    node = next(n["name"] for n in groomlab.get_graph(original, expand_default=True)["nodes"] if n["type"] == "Length")
    _keep("original_1_before", path=w.by_path[path].picture)
    before = QtGui.QImage(w.by_path[path].picture)
    groomlab.set_param(original, node, "keep", 0.35)
    # Clicked from the viewport: the window is activated, and its card filled, between press and release.
    button = w.link_card.buttons["library.saveOriginal"]
    test = QtTest().QTest
    test.mousePress(button, QtCore.Qt.LeftButton)
    QtWidgets.QApplication.sendEvent(w, QtCore.QEvent(QtCore.QEvent.ActivationChange))
    w.refresh_links()
    check("the button pressed is still there", w.link_card.buttons["library.saveOriginal"] is button)
    test.mouseRelease(button, QtCore.Qt.LeftButton)
    process_events(100)
    check("one click saves", w.by_path[path].previous)
    _keep("original_2_after", path=w.by_path[path].picture)
    after = QtGui.QImage(w.by_path[path].picture)
    w.link_card.buttons["library.saveOriginal"].click()
    process_events(100)
    again = QtGui.QImage(w.by_path[path].picture)
    moved, still = _changed(before, after), _changed(after, again)
    check("its picture is of the hair as it is now, at once (%d pixels changed, %d when saved again)" % (moved, still), moved > 1500 and still < 0.2 * moved)
    shown = w.pixmap(w.by_path[path]).toImage()
    off, old = [_changed(shown, image.convertToFormat(shown.format())) for image in (again, before)]
    check("the window shows it (%d pixels off it, %d off the old one)" % (off, old), off < 0.02 * old)
    check("saved back (%s)" % w.status.text(), w.by_path[path].previous and path in w.behind)
    w.link_card.buttons["library.closeOriginal"].click()
    process_events(50)
    check("closed again", cmds.ls(type="groomLabShape", long=True) == [groom])
    check("with nothing picked it says how many are behind", "library.updateAll" in w.link_card.buttons)
    _keep("library_behind", w)
    cmds.select(cmds.listRelatives(groom, parent=True, fullPath=True))
    w.refresh_target()  # (the selection's script job runs once Maya is idle)
    process_events(50)
    check("the groom can be updated", w.link_card.buttons["library.update"].isEnabled())
    _keep("library_update", w)
    w.link_card.buttons["library.update"].click()
    process_events(50)
    check("updated (%s)" % w.status.text(), library_links.info(groom)["state"] == "current" and not w.behind)
    w.link_card.buttons["library.makeLocal"].click()
    process_events(50)
    check("its own again", library_links.info(groom)["state"] == "" and not w.link_card.isVisible())
    soon(close)


def close():
    from groomlab.ui import library_window
    w = library_window.window()
    job = w._job
    w.close()
    process_events(50)
    check("closed, it stops watching the selection", not cmds.scriptJob(exists=job))
    _done()
