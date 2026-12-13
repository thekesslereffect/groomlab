# SPDX-License-Identifier: Apache-2.0
"""Scales placed by hand (the Scales node's Manual Placement, issue 181): the Place Scales tool
(groomLabPlaceScalesCtx, the core's ScalePlacingTool) and what it keeps, the node's `placed` param
(scale_placement.h): every placed scale saves with the graph, in Maya, Blender, the app and the groom
file alike."""

import json

from maya import cmds

from groomlab.base import undo_chunk

CONTEXT = "groomLabPlaceScalesContext"


def count(text):
    """How many scales a `placed` param's text holds."""
    try:
        data = json.loads(text or "[]")
    except ValueError:
        return 0
    scales = data.get("scales", []) if isinstance(data, dict) else data
    return len(scales) if isinstance(scales, list) else 0


def placed(groom, node):
    """The scales placed on Scales node `node`: a list of [face, u, v, angle, length, mesh, id, x, y, z]."""
    from groomlab import params
    graph = params.get_graph(groom, expand_default=True)
    for n in graph.get("nodes", []):
        if n.get("name") == node:
            text = (n.get("params") or {}).get("placed") or "[]"
            try:
                data = json.loads(text)
            except ValueError:
                return []
            return data.get("scales", []) if isinstance(data, dict) else data if isinstance(data, list) else []
    raise ValueError("graph has no node named %r" % node)


def set_placed(groom, node, text, removed=False):
    """Store `text` (the `placed` param the tool made) on Scales node `node`: one undo step."""
    from groomlab import params
    with undo_chunk("Remove Placed Scales" if removed else "Place Scale"):
        params.set_param(groom, node, "placed", text)
    _redraw_soon()


def _redraw_soon():
    """The viewport drawn again once Maya is idle (an undo of a placement redraws too: undo_chunk's
    setAttr alone waits for the next camera move)."""
    try:
        cmds.evalDeferred("from maya import cmds\ncmds.refresh(force=True)", lowestPriority=True)
    except RuntimeError:
        pass


def clear(groom, node):
    """Remove every scale placed on Scales node `node` (one undo step). Returns how many went."""
    from groomlab import params
    gone = len(placed(groom, node))
    if gone:
        with undo_chunk("Clear Placed Scales"):
            params.set_param(groom, node, "placed", "[]")
        _redraw_soon()
    return gone


def _context():
    if not cmds.contextInfo(CONTEXT, exists=True):
        cmds.groomLabPlaceScalesCtx(CONTEXT)
    return CONTEXT


def start(groom, node):
    """The Place Scales tool on Scales node `node` of `groom` (its shape): the crosshair over the skin."""
    shape = (cmds.listRelatives(groom, shapes=True, fullPath=True, type="groomLabShape") or [groom])[0]
    ctx = _context()
    cmds.groomLabPlaceScalesCtx(ctx, edit=True, groom=shape, node=node)
    cmds.setToolTo(ctx)
    tool_changed()
    return ctx


def stop():
    """Back to the Select tool when Place Scales is on."""
    if placing():
        cmds.setToolTo("selectSuperContext")
    tool_changed()


def placing(node=None):
    """Whether the Place Scales tool is on (for Scales node `node` when given)."""
    try:
        if cmds.currentCtx() != CONTEXT:
            return False
        return node is None or cmds.groomLabPlaceScalesCtx(CONTEXT, query=True, node=True) == node
    except RuntimeError:
        return False


def tool_changed():
    """The Graph Editor's Scales panel shows whether the tool is on (its Place Scales button)."""
    try:
        from groomlab.ui import graph_editor
        editor = getattr(graph_editor, "_window", None)
    except Exception:  # noqa: BLE001 (no UI: batch)
        return
    if editor is None:
        return
    try:
        cmds.evalDeferred(lambda: _refresh(editor), lowestPriority=True)
    except RuntimeError:
        pass


def _refresh(editor):
    try:
        from groomlab.ui import widgets
        if widgets.alive(editor) and getattr(editor.params, "node", None):
            editor.params.refresh_place_button()
    except Exception:  # noqa: BLE001 (a stale panel)
        pass
