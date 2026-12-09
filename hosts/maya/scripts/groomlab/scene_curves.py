# SPDX-License-Identifier: Apache-2.0
"""Scene curves: curves in the scene the graph reads by name (ImportCurves nodes of source "scene")."""

import json

from maya import cmds

from groomlab.base import undoable


def _valid_name(name):
    return bool(name) and bool(name.strip()) and ":" not in name


def _curve_shapes(nodes):
    """The nurbsCurve shapes of `nodes` (curves, their transforms, or groups above them), long names,
    in Outliner order, each once; intermediate shapes left out."""
    out = []
    for node in nodes:
        if not cmds.objExists(node):
            raise ValueError("%s does not exist" % node)
        if cmds.nodeType(node) == "nurbsCurve":
            found = cmds.ls(node, long=True)
        else:
            found = list(reversed(cmds.listRelatives(node, allDescendents=True, type="nurbsCurve", fullPath=True) or []))
        for shape in found:
            if not cmds.getAttr(shape + ".intermediateObject") and shape not in out:
                out.append(shape)
    return out


def scene_curves(groom, name=None):
    """The curves connected to the groom for ImportCurves nodes: {name: [curve shapes]} in connection
    order, or, given `name`, that name's list (empty when it has none)."""
    out = {}
    for index in cmds.getAttr(groom + ".sceneCurves", multiIndices=True) or []:
        element = "%s.sceneCurves[%d]" % (groom, index)
        sources = cmds.listConnections(element + ".sceneCurve", source=True, destination=False, shapes=True) or []
        if not sources:
            continue
        shape = cmds.ls(sources[0], long=True)[0]
        if cmds.nodeType(shape) != "nurbsCurve":
            shape = (cmds.listRelatives(shape, shapes=True, type="nurbsCurve", fullPath=True) or [shape])[0]
        out.setdefault(cmds.getAttr(element + ".sceneCurveName") or "", []).append(shape)
    return out if name is None else out.get(name, [])


def _clear(groom, name):
    """Disconnects and removes every sceneCurves element named `name`; returns how many."""
    count = 0
    for index in cmds.getAttr(groom + ".sceneCurves", multiIndices=True) or []:
        element = "%s.sceneCurves[%d]" % (groom, index)
        if (cmds.getAttr(element + ".sceneCurveName") or "") != name:
            continue
        for source in cmds.listConnections(element + ".sceneCurve", source=True, destination=False, plugs=True) or []:
            cmds.disconnectAttr(source, element + ".sceneCurve")
        cmds.removeMultiInstance(element, b=True)
        count += 1
    return count


@undoable("set scene curves")
def set_scene_curves(groom, curves, name="curves"):
    """Connect `curves` (curves, their transforms, or groups of them) to the groom under `name`, in
    place of the curves it had: ImportCurves nodes of source "scene" reading `name` take them as
    guides, live (reshape or animate them and the guides follow; Bake Node to Guides... makes them
    brushable). Groom files keep a copy. Returns the curve shapes."""
    if not _valid_name(name):
        raise ValueError("pick another name for the curves than %r" % name)
    shapes = _curve_shapes([curves] if isinstance(curves, str) else list(curves))
    if not shapes:
        raise ValueError("no curves in %s: select curves, or a group of them" % ", ".join(
            n.split("|")[-1] for n in ([curves] if isinstance(curves, str) else curves)) or "the selection")
    _clear(groom, name)
    used = set(cmds.getAttr(groom + ".sceneCurves", multiIndices=True) or [])
    index = 0
    for shape in shapes:
        while index in used:
            index += 1
        element = "%s.sceneCurves[%d]" % (groom, index)
        cmds.connectAttr(shape + ".worldSpace[0]", element + ".sceneCurve", force=True)
        cmds.setAttr(element + ".sceneCurveName", name, type="string")
        used.add(index)
    return shapes


@undoable("clear scene curves")
def clear_scene_curves(groom, name="curves"):
    """Disconnect the groom's curves named `name`. Returns whether it had any."""
    return _clear(groom, name) > 0


@undoable("import scene curves")
def import_guides_from_scene_curves(groom, curves, name="curves", samples=24):
    """Take the groom's guides from curves in the scene: `curves` connected under `name`
    (set_scene_curves), and the graph's "guides" node replaced by an ImportCurves node of source
    "scene" reading them, rooted on the scalp (as Import > Alembic Curves... does for a file).
    Returns the curve shapes."""
    import groomlab_core
    from groomlab.params import get_graph, set_graph
    shapes = set_scene_curves(groom, curves, name)
    graph = json.loads(groomlab_core.with_imported_curves(json.dumps(get_graph(groom, expand_default=True)), "", "",
                                                         int(samples)))
    for node in graph.get("nodes", []):
        if node.get("name") == "guides" and node.get("type") == "ImportCurves":
            params = node.setdefault("params", {})
            params.pop("path", None)
            params.update({"source": "scene", "curves": name})
    set_graph(groom, graph)
    return shapes
