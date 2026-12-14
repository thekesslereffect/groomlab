# SPDX-License-Identifier: GPL-3.0-or-later
"""The GroomLab window: Groom Tools drawn over the 3D view in the app's look (uikit.py).

Its content is the sidebar's Groom Tools panel (palette.py) and its sub-panels, run against
drawn.DrawnLayout and laid out as the window's widgets: the same sections, settings and actions as
the sidebar, from the same code.

Input comes through a gizmo, not an operator left running: the gizmo's test_select says whether the
pointer is over the window (and tracks what it is over, for hover and tooltips); a press there starts
GROOMLAB_OT_window_interact, which runs only for that press, drag or typing. Blender skips autosave
while a modal operator runs, so none is kept running. The gizmo group's keymap adds the right-click
and the wheel (scroll the window, or the list under the pointer). With the viewport's Gizmos overlay
off the same operators come from the 3D view's keymap (each passes on what is not over the window):
the window still works, without hover or tooltips."""

import json
import os
import time

import bpy

from . import drawn, groom, palette, process, uikit

TITLE = "GroomLab"
state = uikit.WindowState()
DEBUG = bool(os.environ.get("GROOMLAB_WINDOW_DEBUG"))
_draw_handle = [None]
_list_areas = {}       # the lists drawn last: id -> (rect, rows they can scroll)
_color_target = [None]  # (owner, property) the color picker edits
_cache = {}            # region -> (time, Window): what test_select reuses between mouse moves
CACHE_SECONDS = 0.1
TOGGLE_KEY = ("G", {"ctrl": True, "shift": True})  # Ctrl+Shift+G over a 3D view (Preferences rebinds it)
_keymaps = []


# ---- Kept between sessions -------------------------------------------------------------------
# Whether the window shows, where, and its folds, in the extension's user folder (as updates.py keeps
# its state): it opens again where it was after Blender restarts.

def _settings_path():
    try:
        folder = bpy.utils.extension_path_user(__package__, path="", create=True)
    except (ValueError, RuntimeError, AttributeError):
        return ""
    return os.path.join(folder, "window.json")


def save_settings():
    path = _settings_path()
    if not path:
        return
    try:
        with open(path, "w", encoding="utf-8") as f:
            json.dump({"shown": state.shown, "right": state.right, "top": state.top, "folds": state.folds}, f)
    except OSError:
        pass


def load_settings():
    path = _settings_path()
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError):
        return
    state.right = max(0.0, float(data.get("right", 0.0)))
    state.top = max(0.0, float(data.get("top", 0.0)))
    state.folds.update({str(k): bool(v) for k, v in (data.get("folds") or {}).items()})
    if data.get("shown") and not bpy.app.background:
        state.shown, state.area = True, 0  # (the first 3D view that draws takes it)


# ---- Content ---------------------------------------------------------------------------------

def _pointer_choice(data, name, label, rna):
    """A dropdown for a pointer property: the grooms for the current groom, else the objects its
    definition accepts."""
    if getattr(rna, "fixed_type", None) is None or rna.fixed_type.identifier != "Object":
        return None
    if name == "groom":
        objects = groom.scalps()
    else:
        deferred = getattr(type(data), "__annotations__", {}).get(name)
        accepts = getattr(deferred, "keywords", {}).get("poll")
        objects = [o for o in bpy.data.objects if accepts is None or accepts(data, o)]
    current = getattr(data, name)

    def set_(obj_name):
        obj = bpy.data.objects.get(obj_name)
        if obj is not None:
            setattr(data, name, obj)
            uikit.changed.append(label or name)

    return uikit.Choice(label, [(o.name, o.name, "") for o in objects], lambda: current.name if current else "", set_,
                        rna.description, placeholder="No groom" if name == "groom" else "None")


def _preview_of(icon_value):
    """The add-on's preview with this icon_value (an alpha's thumbnail, a tool's icon), or None."""
    from . import alphas, icons
    for collection in (alphas._previews[0], icons._previews[0]):
        if collection is None:
            continue
        for preview in collection.values():
            if preview.icon_id == icon_value:
                return preview
    return None


_shapes = {"at": 0.0, "scalp": None, "list": []}


NOTES = {"drawn": "Drawn root: the Roots brush reshapes it", "builtin": "Built in: Duplicate it to edit a copy"}


def _tube_shape(t, profile=None):
    """The shape a Tube card profile shows (`profile` ROOT, MID or TIP; default the one the editor
    shows): {name, points, smooth, builtin, editable (a library shape), note (a read-only one's)}, or
    None (Mixed). The library is asked again at most twice a second (the window lays out on every
    mouse move)."""
    from . import tools
    from .ops import active_groom
    scalp = active_groom(bpy.context)
    if scalp is None:
        return None
    name, kind = tools.profile_choice(t, profile)
    if kind == "mixed":
        return None
    if _shapes["scalp"] != scalp.name or time.time() - _shapes["at"] > 0.5:
        try:
            _shapes["list"] = tools.tube_shapes(scalp)
        except Exception:  # noqa: BLE001 - no helper yet: no editor
            _shapes["list"] = []
        _shapes["at"], _shapes["scalp"] = time.time(), scalp.name
    shape = next((dict(s) for s in _shapes["list"] if s.get("name") == name), None)
    if shape is not None:
        shape["scalp"] = scalp
        shape["editable"] = kind == "library"
        shape["unset"] = kind == "unset"
        shape["note"] = (("Between the root's and the tip's" if (profile or t.tube_profile) == "MID" else
                          "The root's again") if kind == "unset" else NOTES.get(kind, ""))
    return shape


def _tube_preview(t, shape, points):
    from . import tools
    if shape:
        try:
            tools.preview_tube_shape(shape["scalp"], shape["name"], points, shape.get("smooth", True))
        except Exception as e:  # noqa: BLE001 - a shape the core refuses mid-drag (crossing): no preview
            if DEBUG:
                print("tube preview:", e)


def make_tube_shape_symmetric(t):
    """The picked custom shape made symmetric (Mirror turned on); a built-in one is left alone."""
    shape = _tube_shape(t)
    if not shape or not shape.get("editable"):
        return False
    points = [list(p) for p in shape.get("points") or []]
    made = process.call("tube_shape_symmetric", points=points)["points"]
    if [list(p) for p in made] == points:
        return False
    _tube_commit(t, shape, made)
    return True


def _tube_commit(t, shape, points):
    """An edit settled: the points stored (one undo step), or (None) the preview dropped."""
    from . import tools
    if not shape or not shape.get("editable"):
        return
    scalp = shape["scalp"]
    try:
        if points is None:
            tools.end_preview(scalp)
        else:
            tools.set_tube_shape_points(scalp, shape["name"], points)
    except Exception as e:  # noqa: BLE001 - the core refuses a crossing outline: say why, keep the old
        tools.end_preview(scalp)
        tools.status(bpy.context.scene, str(getattr(e, "message", e)))
    _shapes["at"] = 0.0  # read the library again


def _open_color_picker(context, prop):
    _color_target[0] = (prop.owner, prop.name)
    bpy.ops.wm.call_panel(name=GROOMLAB_PT_window_color.__name__, keep_open=True)


ACTIONS = {
    "color": _open_color_picker,
    "pointer": _pointer_choice,
    "list_scroll": lambda list_id: state.lists.get(list_id, 0),
    "list_area": lambda list_id, rect, overflow: _list_areas.__setitem__(list_id, (rect, overflow)),
    "preview": _preview_of,
    "tube_shape": _tube_shape,
    "tube_preview": _tube_preview,
    "tube_commit": _tube_commit,
}


def content(layout, context):
    """Groom Tools (palette.py) and its sub-panels, drawn into the window."""
    rec = drawn.DrawnLayout("column")
    space = context.space_data
    if space is not None and not space.show_gizmo:
        rec.label(text="Viewport Gizmos are off: no hover or tooltips", icon="INFO")
    drawn.set_folds(state.folds)
    # Wrapped hints at the width of a card's rows (components.card's padding inside the column).
    inner = layout.w - 2 * layout.win.theme.size("card", "padding", 12) * layout.s
    palette.CHARS[0] = max(20, int(inner / (6.1 * layout.s)))
    try:
        drawn.draw_panel(palette.VIEW3D_PT_groomlab_tools, rec, context)
        for cls in (palette.VIEW3D_PT_groomlab_tools_display,):
            if cls.poll(context):
                card = palette.look(rec, "card")  # (the sub-panels: folding sections on their cards)
                head, body = card.panel("sub:" + cls.__name__, default_closed=True)
                head.label(text=cls.bl_label)
                if body is not None:
                    drawn.draw_panel(cls, body, context)
    finally:
        palette.CHARS[0] = None
    _list_areas.clear()
    drawn.place(rec, layout, context, ACTIONS)


def _rail(context):
    """The window's rail: the groom picker and its buttons (palette.header_buttons: the eyes, how
    the guides draw, the Graph Editor, Find Command, More), in view however far the window scrolls
    (issue 73). The pages (Tools, Paint, Photos) are labeled, at the top of the content, as the
    sidebar's (Maya's Simple: the groom first, then the pages)."""
    t = getattr(context.scene, "groomlab_tools", None)
    if t is None:
        return None
    return uikit.Rail([], lambda: bpy.context.scene.groomlab_tools.tab,
                      lambda ident: uikit.Prop(bpy.context.scene.groomlab_tools, "tab").set(ident), extras=_rail_extras)


def rail_content(context):
    """What the rail holds, recorded: the current groom (its picker) and palette.header_buttons."""
    rec = drawn.DrawnLayout("column")
    row = rec.row(align=True)
    row.prop(context.scene.groomlab, "groom", text="")
    palette.header_buttons(row, context)
    return rec


def _rail_extras(layout, context):
    """The rail's content laid out across it."""
    drawn.place(rail_content(context), layout, context, ACTIONS)


def _window(context, region=None, reuse=False):
    """This frame's window in `region` (the context's); reuse: the one built a moment ago, while the
    pointer only moves (test_select runs on every mouse move)."""
    region = region or context.region
    key = region.as_pointer()
    if reuse:
        hit = _cache.get(key)
        if hit is not None and time.time() - hit[0] < CACHE_SECONDS and state.interaction is None:
            return hit[1]
    win = uikit.Window(state, context, region, TITLE, "logo", content, rail=_rail(context))
    _cache[key] = (time.time(), win)
    return win


def _shows_here(context):
    area = context.area
    return state.shown and area is not None and area.type == "VIEW_3D" and area.as_pointer() == state.area


def _adopt_area(context):
    """The window's 3D view: the one it was opened in while it exists, else this one."""
    if state.area and any(a.as_pointer() == state.area for a in context.screen.areas):
        return
    if context.area is not None and context.area.type == "VIEW_3D":
        state.area = context.area.as_pointer()


def _draw():
    context = bpy.context
    if not state.shown:
        return
    _adopt_area(context)
    if not _shows_here(context):
        return
    try:
        _window(context).draw()
    except Exception as e:  # a draw callback that raises is called again every redraw: say it once
        if getattr(_draw, "_last", None) != str(e):
            _draw._last = str(e)
            import traceback
            print("GroomLab window:", e)
            traceback.print_exc()


def over(context, event):
    """Whether the event's pointer is over the GroomLab window (or the Feather Designer:
    feather_window.over), or a press in it is still going on: the GroomLab brush (a modal operator,
    ahead of the gizmo) passes such events on to it."""
    from . import feather_window
    if feather_window.over(context, event):
        return True
    if not state.shown:
        return False
    if state.interaction is not None:
        return True
    window = context.window
    if window is None:
        return False
    for area in window.screen.areas:
        if area.as_pointer() != state.area:
            continue
        for region in area.regions:
            if region.type == "WINDOW" and uikit.contains((region.x, region.y, region.width, region.height),
                                                          event.mouse_x, event.mouse_y):
                with context.temp_override(window=window, area=area, region=region):
                    rect = _window(bpy.context, region, reuse=True).rect
                return uikit.contains(rect, event.mouse_x - region.x, event.mouse_y - region.y)
    return False


def _redraw():
    for window in bpy.context.window_manager.windows:
        for area in window.screen.areas:
            if area.type == "VIEW_3D":
                area.tag_redraw()


def _tooltip_due():
    _redraw()
    return None


# ---- Input -----------------------------------------------------------------------------------

class GROOMLAB_GT_window(bpy.types.Gizmo):
    """The whole window as one gizmo: test_select is the hit test (and tracks what is under the
    pointer); a press starts groomlab.window_interact."""
    bl_idname = "GROOMLAB_GT_window"

    def draw(self, context):
        pass

    def test_select(self, context, location):
        x, y = location
        try:
            win = _window(context, reuse=True)
        except Exception:
            return -1
        over_window = uikit.contains(win.rect, x, y)
        widget = win.widget_at(x, y) if over_window else None
        hover = widget.id if widget is not None else None
        if hover != state.hover:
            state.hover_since = time.time()
            if hover is not None:  # its tooltip after a moment, without the pointer moving
                bpy.app.timers.register(_tooltip_due, first_interval=uikit.TOOLTIP_DELAY + 0.05)
            context.region.tag_redraw()
        state.hover, state.mouse = hover, (x, y)
        return 0 if over_window else -1

    def setup(self):
        self.target_set_operator("groomlab.window_interact")


class GROOMLAB_GGT_window(bpy.types.GizmoGroup):
    bl_idname = "GROOMLAB_GGT_window"
    bl_label = "GroomLab Window"
    bl_space_type = "VIEW_3D"
    bl_region_type = "WINDOW"
    bl_options = {"PERSISTENT", "SCALE"}

    @classmethod
    def poll(cls, context):
        return _shows_here(context)

    @classmethod
    def setup_keymap(cls, keyconfig):
        km = keyconfig.keymaps.new(name="GroomLab Window", space_type="VIEW_3D", region_type="WINDOW")
        km.keymap_items.new("gizmogroup.gizmo_tweak", "LEFTMOUSE", "PRESS", any=True)
        km.keymap_items.new("groomlab.window_context", "RIGHTMOUSE", "PRESS", any=True)
        for key, delta in (("WHEELUPMOUSE", -1), ("WHEELDOWNMOUSE", 1)):
            km.keymap_items.new("groomlab.window_scroll", key, "PRESS", any=True).properties.delta = delta
        return km

    def setup(self, context):
        gz = self.gizmos.new(GROOMLAB_GT_window.bl_idname)
        gz.use_tooltip = False  # (the operator's description otherwise; the widgets have their own)

    def refresh(self, context):
        if state.hover is not None and not _shows_here(context):
            state.hover = None


class GROOMLAB_OT_window_toggle(bpy.types.Operator):
    """Show or hide the GroomLab window over this 3D view: Groom Tools in the app's look (Ctrl+Shift+G)"""
    bl_idname = "groomlab.window_toggle"
    bl_label = "GroomLab Window"
    bl_options = {"REGISTER"}

    def execute(self, context):
        if state.shown and (context.area is None or context.area.as_pointer() == state.area
                            or context.area.type != "VIEW_3D"):
            uikit.close(state)
            save_settings()
            return {"FINISHED"}
        state.shown = True
        state.area = 0
        if context.area is not None and context.area.type == "VIEW_3D":
            state.area = context.area.as_pointer()
        else:
            views = [a for a in context.screen.areas if a.type == "VIEW_3D"]
            if views:
                state.area = max(views, key=lambda a: a.width * a.height).as_pointer()
        _redraw()
        save_settings()
        return {"FINISHED"}


_RESULTS = {"RUNNING": {"RUNNING_MODAL"}, "FINISHED": {"FINISHED"}, "CANCELLED": {"CANCELLED"},
            "FINISHED_PASS": {"FINISHED", "PASS_THROUGH"}, "CANCELLED_PASS": {"CANCELLED", "PASS_THROUGH"}}


def _push_undo():
    """One undo step for the settings a press changed (the operators a press runs push their own)."""
    if uikit.changed:
        label = uikit.changed[-1]
        del uikit.changed[:]
        from . import tools
        tools.push_undo_step(label)


class _PressModal(object):
    """What a press in the window runs until it settles: its interaction fed the events (a drag,
    typing, an open menu). Shared by the left press and the right-click operators."""

    def modal(self, context, event):
        interaction = state.interaction
        if interaction is None:
            return {"CANCELLED"}
        win = _window(context)
        state.mouse = (event.mouse_region_x, event.mouse_region_y)
        result = interaction.event(win, context, event)
        if DEBUG:
            print("window event", event.type, event.value, type(interaction).__name__, result)
        if win.interaction is not interaction:  # a slider's click became typing
            state.interaction = win.interaction
            result = "RUNNING"
        if result != "RUNNING":
            state.interaction = None
            if result.startswith("FINISHED"):
                _push_undo()
            else:
                del uikit.changed[:]
            if isinstance(interaction, uikit.MoveInteraction) or not state.shown:
                save_settings()  # where it was moved to, or closed by its ✕
        _redraw()
        return _RESULTS[result]

    def cancel(self, context):
        state.interaction = None


class GROOMLAB_OT_window_interact(_PressModal, bpy.types.Operator):
    """A press in the GroomLab window: a button, a slider's drag or typing, a menu, the title's drag"""
    bl_idname = "groomlab.window_interact"
    bl_label = "GroomLab Window"
    bl_options = {"INTERNAL"}  # (no undo of its own: _push_undo, or the operators it runs)

    @classmethod
    def poll(cls, context):
        return _shows_here(context)

    def invoke(self, context, event):
        win = _window(context)
        x, y = event.mouse_region_x, event.mouse_region_y
        widget = win.widget_at(x, y)
        if widget is None:  # its padding: nothing under the window gets the press; outside it: Blender's
            return {"FINISHED"} if uikit.contains(win.rect, x, y) else {"PASS_THROUGH"}
        state.hover_since = time.time() + 3600.0  # no tooltip over a press
        if widget.disabled:
            return {"FINISHED"}
        del uikit.changed[:]
        interaction = widget.press(win, context, event)
        if DEBUG:
            print("window press", widget.id, event.type, event.value, type(interaction).__name__)
        _redraw()
        if interaction is None:
            _push_undo()
            if not state.shown or isinstance(widget, uikit.PanelHeader):
                save_settings()  # closed by its ✕, or a section folded
            return {"FINISHED"}
        state.interaction = interaction
        context.window_manager.modal_handler_add(self)
        return {"RUNNING_MODAL"}

class GROOMLAB_OT_window_context(_PressModal, bpy.types.Operator):
    """A right-click in the GroomLab window: a list row's menu, an editor's point removed (the
    viewport's own menu never opens under the window)"""
    bl_idname = "groomlab.window_context"
    bl_label = "GroomLab Window Menu"
    bl_options = {"INTERNAL"}

    @classmethod
    def poll(cls, context):
        return _shows_here(context)

    def invoke(self, context, event):
        win = _window(context)
        x, y = event.mouse_region_x, event.mouse_region_y
        widget = win.widget_at(x, y)
        open_menu = getattr(widget, "context_menu", None)
        right_press = getattr(widget, "right_press", None)
        if widget is not None and not widget.disabled:
            del uikit.changed[:]
            if open_menu is not None:
                interaction = open_menu(context, win, event)
                if interaction is not None:
                    state.interaction = interaction
                    context.window_manager.modal_handler_add(self)
                    _redraw()
                    return {"RUNNING_MODAL"}
            elif right_press is not None:  # an editor's: a point removed
                right_press(win, context, event)
                _push_undo()
            _redraw()
        return {"FINISHED"} if uikit.contains(win.rect, x, y) else {"PASS_THROUGH"}


class GROOMLAB_OT_window_scroll(bpy.types.Operator):
    """Scroll the GroomLab window, or the list under the pointer"""
    bl_idname = "groomlab.window_scroll"
    bl_label = "Scroll GroomLab Window"
    bl_options = {"INTERNAL"}

    delta: bpy.props.IntProperty()

    @classmethod
    def poll(cls, context):
        return _shows_here(context)

    def invoke(self, context, event):
        win = _window(context, reuse=True)
        x, y = event.mouse_region_x, event.mouse_region_y
        if not uikit.contains(win.rect, x, y):  # the viewport's own wheel (zoom)
            return {"PASS_THROUGH"}
        for list_id, (rect, overflow) in _list_areas.items():
            if overflow > 0 and uikit.contains(rect, x, y):
                state.lists[list_id] = min(max(state.lists.get(list_id, 0) + self.delta, 0), overflow)
                _redraw()
                return {"FINISHED"}
        if win.overflow <= 0:
            return {"PASS_THROUGH"}
        state.scroll = min(max(state.scroll + self.delta * 40.0, 0.0), win.overflow)
        _redraw()
        return {"FINISHED"}


class GROOMLAB_PT_window_color(bpy.types.Panel):
    """A color swatch's picker (Blender's), opened from the window"""
    bl_space_type = "VIEW_3D"
    bl_region_type = "HEADER"
    bl_label = "Color"
    bl_ui_units_x = 10

    def draw(self, context):
        target = _color_target[0]
        if target is None:
            return
        owner, name = target
        try:
            self.layout.template_color_picker(owner, name, value_slider=True)
            self.layout.prop(owner, name, text="")
        except (ReferenceError, TypeError, KeyError):
            _color_target[0] = None


CLASSES = (GROOMLAB_GT_window, GROOMLAB_GGT_window, GROOMLAB_OT_window_toggle, GROOMLAB_OT_window_interact,
           GROOMLAB_OT_window_context, GROOMLAB_OT_window_scroll, GROOMLAB_PT_window_color)


@bpy.app.handlers.persistent
def _on_load_post(*args):
    uikit.forget_font()
    _cache.clear()


def register():
    bpy.app.handlers.load_post.append(_on_load_post)
    for c in CLASSES:
        bpy.utils.register_class(c)
    _draw_handle[0] = bpy.types.SpaceView3D.draw_handler_add(_draw, (), "WINDOW", "POST_PIXEL")
    kc = bpy.context.window_manager.keyconfigs.addon if bpy.context.window_manager else None
    if kc is not None:
        km = kc.keymaps.new(name="3D View", space_type="VIEW_3D")
        key, mods = TOGGLE_KEY
        _keymaps.append((km, km.keymap_items.new(GROOMLAB_OT_window_toggle.bl_idname, key, "PRESS", **mods)))
        # The window's input without the gizmo (the viewport's Gizmos overlay off): the same operators
        # from the 3D view's keymap; each passes on what is not over the window (the gizmo, when on,
        # takes the window's presses before these).
        for idname, event_type in (("groomlab.window_interact", "LEFTMOUSE"), ("groomlab.window_context", "RIGHTMOUSE")):
            _keymaps.append((km, km.keymap_items.new(idname, event_type, "PRESS", any=True)))
        for event_type, delta in (("WHEELUPMOUSE", -1), ("WHEELDOWNMOUSE", 1)):
            kmi = km.keymap_items.new("groomlab.window_scroll", event_type, "PRESS", any=True)
            kmi.properties.delta = delta
            _keymaps.append((km, kmi))
    load_settings()


def unregister():
    if _on_load_post in bpy.app.handlers.load_post:
        bpy.app.handlers.load_post.remove(_on_load_post)
    if _draw_handle[0] is not None:
        bpy.types.SpaceView3D.draw_handler_remove(_draw_handle[0], "WINDOW")
        _draw_handle[0] = None
    for km, kmi in _keymaps:
        try:
            km.keymap_items.remove(kmi)
        except (ReferenceError, RuntimeError):
            pass
    _keymaps.clear()
    if bpy.app.timers.is_registered(_tooltip_due):
        bpy.app.timers.unregister(_tooltip_due)
    for c in reversed(CLASSES):
        bpy.utils.unregister_class(c)
    state.shown = False
    _cache.clear()
    from . import editors
    editors.release()
    uikit.release()
