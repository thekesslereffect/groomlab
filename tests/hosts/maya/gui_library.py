# SPDX-License-Identifier: Apache-2.0
"""GUI test of the Groom Library (needs a Maya UI session): a groom and a scalp saved from the window
with pictures of them alone, the viewport back as it was; found by words, tags and kind; added on the
selected mesh, and on one of another shape through the Transfer Groom window. The library is a folder
of the test's own. With GROOMLAB_PICTURES_OUT set, the window and the assets' pictures are kept there
to look at. A suite of the GUI session (gui_runner.py, ctest maya.gui; harness: gui_support.py).
"""

import os
import shutil
import tempfile

from maya import cmds

from gui_support import check, finish, persp_panel, process_events, soon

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
    w.set_tag("long")
    check("a tag", names() == ["Long Hair"])
    w.set_tag("")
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
    made = w.add()
    process_events(50)
    check("added on the selected mesh (%s)" % w.status.text(), bool(made) and made["placement"] == "same")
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
    check("removed from the library", [w.by_path[p].name for p in w.shown_paths()] == ["Base Head"])
    job = w._job
    w.close()
    process_events(50)
    check("closed, it stops watching the selection", not cmds.scriptJob(exists=job))
    _done()
