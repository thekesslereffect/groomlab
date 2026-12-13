"""A groom renamed (the Outliner, rename, a parent renamed: its asset name changes): its own
folders in the scene's groomlab folder (masks/<groom>, cards/<groom>, caches/<groom>...) take the
new name, the files named after it with them (cards/<groom>/<groom>_Color.tga), and every path
kept for it follows: its texture maps, card bake, guide cache, Simulate bakes, the files its graph
reads, and the scene's file and aiImage nodes reading them (issue #184). Where a path goes is the
core's rule, every host's (asset_files.h renamedGroomPath). Undoing the rename moves them back."""

import json
import os

from maya import cmds
import maya.api.OpenMaya as om2

import groomlab_core

from groomlab.base import GROOM_TYPE, no_undo

_known = {}  # a groom shape's UUID -> its asset name when last seen
_callbacks = []
_pending = [False]


def _asset(groom):
    from groomlab import paths
    return paths.asset_name(groom)


def _grooms():
    """The scene's own grooms (referenced ones keep their own file's folders), long names."""
    return [g for g in cmds.ls(type=GROOM_TYPE, long=True) or []
            if not cmds.referenceQuery(g, isNodeReferenced=True)]


def remember(*_):
    """Every groom's asset name now (after a scene is opened or made, and at start)."""
    _known.clear()
    for groom in _grooms():
        try:
            _known[cmds.ls(groom, uuid=True)[0]] = _asset(groom)
        except RuntimeError:
            pass


def _renamed(*_):
    if not _pending[0]:
        _pending[0] = True
        cmds.evalDeferred(_check, lowestPriority=True)  # (once the rename, or its undo, is done)


def _check():
    _pending[0] = False
    for groom in _grooms():
        try:
            uuid = cmds.ls(groom, uuid=True)[0]
            now = _asset(groom)
        except RuntimeError:
            continue
        was = _known.get(uuid)
        _known[uuid] = now
        if was and was != now:
            try:
                rename_groom_files(groom, was, now)
            except Exception as e:  # noqa: BLE001 (a rename never fails on its files)
                cmds.warning("GroomLab: %s's files not renamed with it: %s" % (groom.split("|")[-1], e))


def rename_groom_files(groom, old, new):
    """Groom `groom`'s own folders and files from asset name `old` to `new`, and every path kept for
    it repointed. A folder whose new name is taken by other content stays (a warning says so), and
    so do the paths into it. Returns the folders moved."""
    from groomlab import paths
    root = paths.asset_folder(create=False)
    moved = []
    for kind in groomlab_core.groom_asset_kinds():
        source, target = os.path.join(root, kind, old), os.path.join(root, kind, new)
        if not os.path.isdir(source):
            continue
        if os.path.isdir(target) and os.listdir(target):
            cmds.warning("GroomLab: %s/%s is already there with other files: %s's %s stay in %s/%s"
                         % (kind, new, new, kind, kind, old))
            continue
        try:
            if os.path.isdir(target):
                os.rmdir(target)
            os.rename(source, target)
        except OSError as e:
            cmds.warning("GroomLab: %s/%s not renamed (%s): its files stay where they are" % (kind, old, e))
            continue
        for name in os.listdir(target):
            renamed = groomlab_core.renamed_groom_file_name(name, old, new)
            if renamed != name and not os.path.exists(os.path.join(target, renamed)):
                try:
                    os.rename(os.path.join(target, name), os.path.join(target, renamed))
                except OSError as e:
                    cmds.warning("GroomLab: %s not renamed (%s)" % (name, e))
        moved.append(kind)
    if not moved:
        return moved
    moved_roots = [os.path.normcase(os.path.normpath(os.path.join(root, k, new))) for k in moved]

    def follow(stored):
        """A stored path's new value, or None: into a folder that moved (its file there)."""
        if not stored:
            return None
        value = groomlab_core.renamed_groom_path(stored, old, new)
        if not value:
            return None
        full = paths.resolve_path(value)
        folder = os.path.normcase(os.path.normpath(os.path.dirname(full)))
        if not any(folder == r or folder.startswith(r + os.sep) for r in moved_roots):
            return None
        return value

    with no_undo():  # (undoing the rename brings the files and paths back through this again)
        _repoint(groom, follow)
        # The scene's textures reading them (the card mesh's materials, shaders made for the groom).
        types = set(cmds.allNodeTypes() or [])
        for node_type, attr in (("file", "fileTextureName"), ("aiImage", "filename")):
            if node_type not in types:
                continue
            for node in cmds.ls(type=node_type) or []:
                if cmds.referenceQuery(node, isNodeReferenced=True):
                    continue
                value = cmds.getAttr(node + "." + attr) or ""
                new_value = follow(value)
                if new_value:
                    cmds.setAttr(node + "." + attr, new_value, type="string")
    paths._bump(groom)
    print("GroomLab: %s's folders renamed with it: %s" % (new, ", ".join("%s/%s" % (k, new) for k in moved)))
    return moved


def _repoint(groom, follow):
    """Every path groom `groom` keeps, through `follow` (None: it stays)."""
    from groomlab.params import get_graph, set_graph
    text = cmds.getAttr(groom + ".scalpMaps") or ""
    data = json.loads(text) if text.strip() else {}
    touched = False
    for entry in data.values() if isinstance(data, dict) else []:
        if isinstance(entry, dict) and entry.get("texture"):
            value = follow(entry["texture"])
            if value:
                entry["texture"] = value
                touched = True
    if touched:
        cmds.setAttr(groom + ".scalpMaps", json.dumps(data), type="string")
    cards = cmds.getAttr(groom + ".cardMaps") or ""
    prefix = groomlab_core.card_maps_prefix(cards)
    value = follow(prefix) if prefix else None  # (<folder>/<groom>_: the bake's files' shared prefix)
    if value:
        cmds.setAttr(groom + ".cardMaps", groomlab_core.with_card_maps_prefix(cards, value), type="string")
    value = follow(cmds.getAttr(groom + ".guideCache") or "")
    if value:
        cmds.setAttr(groom + ".guideCache", value, type="string")
    text = cmds.getAttr(groom + ".simCaches") or ""
    bakes = json.loads(text) if text.strip() else {}
    touched = False
    for bake in bakes.values() if isinstance(bakes, dict) else []:
        if isinstance(bake, dict) and bake.get("file"):
            value = follow(bake["file"])
            if value:
                bake["file"] = value
                touched = True
    if touched:
        cmds.setAttr(groom + ".simCaches", json.dumps(bakes), type="string")
    graph_text, touched = groomlab_core.follow_graph_files(json.dumps(get_graph(groom)),
                                                           lambda stored: follow(stored) or stored)
    if touched:
        set_graph(groom, json.loads(graph_text))


def start():
    """Watch renames (GroomLab's menu installs this)."""
    if _callbacks:
        return
    _callbacks.append(om2.MNodeMessage.addNameChangedCallback(om2.MObject.kNullObj, _renamed))
    for message in (om2.MSceneMessage.kAfterOpen, om2.MSceneMessage.kAfterNew, om2.MSceneMessage.kAfterImport,
                    om2.MSceneMessage.kAfterCreateReference):
        _callbacks.append(om2.MSceneMessage.addCallback(message, remember))
    _callbacks.append(om2.MDGMessage.addNodeAddedCallback(lambda *_: _renamed(), GROOM_TYPE))
    remember()


def stop():
    while _callbacks:
        try:
            om2.MMessage.removeCallback(_callbacks.pop())
        except RuntimeError:
            pass
