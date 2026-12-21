# SPDX-License-Identifier: GPL-3.0-or-later
"""The Groom Tools' properties: the palette's tool settings (Scene.groomlab_tools, saved with the
.blend, as Maya keeps the palette's in its preferences), each groom's display settings and its
kept state (Object.groomlab_tools, as Maya keeps them on the groom node), and the add-on's
preferences (the pie menu's key)."""

import zlib

import bpy
from bpy.props import (BoolProperty, CollectionProperty, EnumProperty, FloatProperty, FloatVectorProperty,
                       IntProperty, PointerProperty, StringProperty)

from . import alphas
from . import definitions as defs
from . import props


def _push(*keys):
    """An update callback sending these settings to the active tool."""
    def update(self, context):
        if props.is_quiet():
            return
        from . import tools
        tools.push_safely(context)
    return update


def _agent_link():
    from . import agent_link
    return agent_link


def _tube_lock_get(self):
    """Lock view: a level's tubes kept in view (the one setting, tube_view_group)."""
    return bool(self.tube_view_group)


def _tube_lock_set(self, on):
    """Lock view on: the level shown now kept in view (its tubes stay drawn); off: let go."""
    levels = [x for x in self.tube_levels.split(",") if x]
    self.tube_view_group = levels[self.tube_level - 1] if on and 0 < self.tube_level <= len(levels) else ""


def _tube_view(self, context):
    """The level kept in view changed (a Guide groups row's tube, the
    Roots card's Lock view): pinned with no tube tool up, the groom's Tubes switch goes on so it is
    seen; the display asks the helper again."""
    if props.is_quiet():
        return
    from . import tools
    scalp = tools.active(context)
    if self.tube_view_group and self.tool not in ("shape", "roots") and scalp is not None:
        d = scalp.groomlab_tools
        if not d.show_tubes:
            d.show_tubes = True  # (its update redraws)
    _tube_display(self, context)


def tube_hierarchy(t, group):
    """The levels' groups (the base first) of the tube hierarchy holding `group`, from the Guide
    groups rows (the helper's tubeLevel), or [] when it is in none."""
    rows = {g.name: g for g in t.groups}
    row = rows.get(group)
    if row is None or not row.tube_level:
        return []
    top = row
    while top.parent and top.parent in rows:
        top = rows[top.parent]
    levels = {}
    for g in t.groups:
        if not g.tube_level:
            continue
        up = g
        while up.parent and up.parent in rows:
            up = rows[up.parent]
        if up.name == top.name:
            levels[g.tube_level] = g.name
    return [levels[k] for k in sorted(levels)]


def _tube_display(self, context):
    """The Tube brush's tubes shown otherwise: the display asks the helper again."""
    if props.is_quiet():
        return
    from . import display, tools
    scalp = tools.active(context)
    if scalp is not None:
        display.mark(scalp)


def _root_settings(self, context):
    """The Tube roots block's settings to the helper's root tool."""
    if props.is_quiet():
        return
    from . import tools
    from .helper_client import HelperError
    scalp = tools.active(context)
    if scalp is None or not tools.is_hierarchy(scalp):
        return
    try:
        tools.root_edit(scalp, None)
    except HelperError as e:
        self.status = e.message


def _redraw_views(self, context):
    from . import groom
    groom._redraw(viewport_only=True)


def _strength(self, context):
    if props.is_quiet():
        return
    from . import tools
    tools.set_strength(context.scene, self.strength)
    tools.push_safely(context)


def _strand_sources(self, context, edit_text):
    """The Source's choices: the strands' channels (Attribute), the scalp's color sets (Color Set), as
    the colors last shown had them."""
    from . import display
    scalp = self.id_data if isinstance(self.id_data, bpy.types.Object) else None
    if scalp is None:
        return []
    gd = display.state(scalp)
    names = gd.strand_color_sets if self.strand_color == "colorSet" else gd.strand_channels
    return [n for n in names if edit_text.lower() in n.lower()]


def _display(self, context):
    if props.is_quiet():
        return
    from . import display
    scalp = self.id_data if isinstance(self.id_data, bpy.types.Object) else None
    if scalp is not None:
        display.apply_strand_visibility(scalp)
        display.mark(scalp)
    else:
        display.mark_all()
    display.redraw()


def _cards_view(self, context):
    if props.is_quiet():
        return
    from . import cards_view
    scalp = self.id_data if isinstance(self.id_data, bpy.types.Object) else None
    if scalp is not None and scalp.groomlab.role == "SCALP":
        cards_view.refresh_safely(scalp)
        from . import groom
        groom._redraw()


def _number(name):
    """A group's enum value from its name: the choice stays on the group as others come and go
    (Blender keeps a dynamic enum's number, not its name)."""
    return zlib.crc32(name.encode("utf-8")) & 0x3FFFFFFF


def _group_items(self, context):
    from . import tools
    items = [(tools.ALL_GROUPS, "All groups", "Every guide: brushes edit every group", "NONE", _number(tools.ALL_GROUPS))]
    names = [g for g in self.groups]
    for g in names:
        items.append((g.name, "    " * g.depth + g.name,
                      "%s: level %d, %d guides%s" % (g.name, g.level, g.guides, " (hidden)" if g.hidden else ""), "NONE",
                      _number(g.name)))
    if not names:
        items.append((tools.FIRST_GROUP, tools.FIRST_GROUP, "Place starts this group on a groom without guides", "NONE",
                      _number(tools.FIRST_GROUP)))
    _group_cache[:] = items
    return _group_cache


_group_cache = []


def _group_changed(self, context):
    if props.is_quiet():
        return
    with props.quiet():
        self.group_index = next((i for i, g in enumerate(self.groups) if g.name == self.group), -1)
    from . import display, tools
    tools.push_safely(context)
    scalp = tools.active(context)
    if scalp is not None and tools.is_hierarchy(scalp):
        # (A level of a tube hierarchy picked, the list or Page Up / Down: its guides alone through
        # the level view, display.settings_for's mixedView; the groups' eyes untouched.)
        try:
            tools.refresh_segments(scalp, context.scene)  # Segments works on the picked group
        except tools.HelperError:
            pass
    display.mark_all()
    display.redraw()


def _group_index_changed(self, context):
    if props.is_quiet():
        return
    if 0 <= self.group_index < len(self.groups):
        self.group = self.groups[self.group_index].name


def _map_index_changed(self, context):
    if props.is_quiet():
        return
    if 0 <= self.map_index < len(self.maps):
        with props.quiet():
            m = self.maps[self.map_index]
            self.paint_map = m.name
            # Shown where it is painted, alone (Maya's show_painted_map): a guide map on the guides
            # (each point its gray), a vertex or texture map on the scalp; the strands keep their
            # colors (Strands turns them on).
            self.show_on_guides = m.kind == "guides"
            self.show_on_scalp = m.kind != "guides"
            self.show_on_strands = False
        from . import display, tools
        tools.push_safely(context)
        scalp = tools.active(context)
        if scalp is not None and tools.is_hierarchy(scalp):
            try:
                tools.refresh_map_users(scalp, context.scene)
            except Exception as e:  # noqa: BLE001 - shown in the palette
                tools.status(context.scene, str(e))
        display.mark_all()
        display.redraw()


def _soft_radius(self, context):
    if props.is_quiet():
        return
    from . import tools
    scalp = tools.active(context)
    if scalp is not None and tools.is_hierarchy(scalp):
        try:
            tools.selection_set(scalp, softSelectRadius=float(self.soft_radius), mode="replace",
                                ids=_selected_ids(scalp))
        except Exception as e:  # noqa: BLE001 - shown in the palette
            tools.status(context.scene, str(e))


def _selected_ids(scalp):
    from . import tools
    info = tools.groom_tools(scalp).info
    return list((info.get("selection") or {}).get("selection") or [])


def _tab_changed(self, context):
    """Another page (Tools, Paint, Photos). The Paint page is painting: opening it starts Paint on
    the picked map (the brush before kept); leaving it gives that brush back (none before: no tool),
    and the strands and scalp stop showing the map, as Maya's palette does."""
    if props.is_quiet():
        return
    from . import display, tool_ops, tools
    from .helper_client import HelperError
    scalp = tools.active(context)
    if self.tab == "PAINT" and self.tool != "paint" and scalp is not None and tools.is_hierarchy(scalp) \
            and tools.current_map(context.scene) is not None:
        with props.quiet():
            self.paint_before = self.tool
        try:
            tools.pick(context, "paint")
            tool_ops.start_modal(context)
        except (HelperError, RuntimeError) as e:
            tools.status(context.scene, str(getattr(e, "message", e)))
    elif self.tab != "PAINT" and self.tool == "paint":
        before = self.paint_before
        with props.quiet():
            self.paint_before = ""
        if before and before != "paint" and tools.tool_info(before):
            try:
                tools.pick(context, before)
                tool_ops.start_modal(context)
            except (HelperError, RuntimeError) as e:
                tools.status(context.scene, str(getattr(e, "message", e)))
                tool_ops.stop_tool(context)
        else:
            tool_ops.stop_tool(context)
    display.mark(scalp)  # the paint view follows the tab
    if scalp is not None and tools.is_hierarchy(scalp):
        try:
            tools.refresh_info(scalp, context.scene)
        except Exception as e:  # noqa: BLE001 - shown in the palette
            tools.status(context.scene, str(e))


def _corrective_index_changed(self, context):
    """A row of the Correctives list picked: what brushes edit (the base groom, a corrective, a
    Sculpt node's guides). The row brushes edit clicked again: the base groom again (Maya's). On a
    corrective or a Sculpt node, a tool that can't edit one stops (its tile greys)."""
    if props.is_quiet() or not (0 <= self.corrective_index < len(self.correctives)):
        return
    from . import tools
    scalp = tools.active(context)
    if scalp is None or not tools.is_hierarchy(scalp):
        return
    row = self.correctives[self.corrective_index]
    again = row.kind in ("layer", "node") and self.corrective_picked == "%s:%s" % (row.kind, row.name)
    try:
        if again or row.kind == "base":
            tools.sculpt_target(scalp, base=True)
        elif row.kind == "node":
            tools.sculpt_target(scalp, node=row.name)
        else:
            tools.sculpt_target(scalp, corrective=row.name)
        tools.refresh_correctives(scalp, context.scene)
    except Exception as e:  # noqa: BLE001
        tools.status(context.scene, str(e))
    stop_off_layer(context)


def stop_off_layer(context):
    """On a corrective or a Sculpt node, the active tool stops when it can't edit one (Maya's
    show_layer_tools: its tile greys)."""
    from . import tool_ops, tools
    t = context.scene.groomlab_tools
    kind, _name = tools.picked_corrective(context.scene)
    if kind in ("layer", "node") and t.tool and not (tools.edits_sculpt_nodes(t.tool) if kind == "node"
                                                     else tools.edits_layers(t.tool)):
        tool_ops.stop_tool(context)


def _tube_profile_picked(self, context):
    """Root, Mid or Tip picked for the editor: the library row and the Smooth pill follow its shape."""
    if props.is_quiet():
        return
    from . import tools
    tools.follow_profile(self)


def _segments(self, context):
    if props.is_quiet():
        return
    from . import tools
    tools.segments_changed(context, int(self.resample_segments))


def _segments_by_length(self, context):
    if props.is_quiet():
        return
    from . import tools
    tools.segments_changed(context, int(self.resample_segments))


def _tube_shape(self, context):
    if props.is_quiet():
        return
    from . import tools
    tools.tube_changed(context, "shape")


def _tube_section(key):
    def update(self, context):
        if props.is_quiet():
            return
        from . import tools
        tools.tube_changed(context, key)
    return update


def _tube_fill(self, context):
    if props.is_quiet():
        return
    from . import tools
    tools.tube_fill_changed(context)


def _tube_shape_items(self, context):
    """The Tubes section's shape picker: Mixed while the targets differ, the built-ins (choices.json
    tubeShape), then the groom's library."""
    items = []
    if self.tube_mixed:
        items.append((MIXED, "Mixed", "The targeted guides have different shapes: pick one to give them all", "NONE",
                      _number(MIXED)))
    if self.tube_root_targets or self.tube_drawn:  # (root tubes: their root is their own drawn outline)
        items.append((DRAWN, "Drawn root", "The root tube's own outline, drawn on the scalp: the Roots brush reshapes "
                                           "it; a Root profile picked goes to the other guides", "NONE", _number(DRAWN)))
    for c in defs.choices("tubeShape"):
        items.append((c["value"], c["label"], c.get("tip", ""), "NONE", _number(c["value"])))
    for s in self.tube_shapes:
        items.append((s.name, s.name, "A custom shape of this groom's library (%d guide%s)" %
                      (s.users, "" if s.users == 1 else "s"), "NONE", _number("library:" + s.name)))
    _tube_cache[:] = items
    return _tube_cache


_tube_cache = []
MIXED = "__mixed__"
DRAWN = "__drawn__"  # the root picker's "Drawn root": a root tube's own outline (no library shape is named so)
UNSET = "__unset__"  # a mid or tip profile not set (Between, As root)


def _profile_items(profile):
    """The mid's or the tip's picker (Maya's): unset first (Between, As root), Mixed while the
    targets differ, the built-ins, the groom's library."""
    cache = []

    def items(self, context):
        out = []
        if getattr(self, "tube_%s_mixed" % profile):
            out.append((MIXED, "Mixed", "The targeted guides have different %s profiles: pick one to give them all" % profile,
                        "NONE", _number(MIXED)))
        label, tip = ("Between", "Halfway between the root's profile and the tip's") if profile == "mid" else \
            ("As root", "The root's profile again at the tip")
        out.append((UNSET, label, tip, "NONE", _number(UNSET)))
        for c in defs.choices("tubeShape"):
            out.append((c["value"], c["label"], c.get("tip", ""), "NONE", _number(c["value"])))
        for s in self.tube_shapes:
            out.append((s.name, s.name, "A custom shape of this groom's library", "NONE", _number("library:" + s.name)))
        cache[:] = out
        return cache
    return items


def _tube_profile(profile):
    def update(self, context):
        if props.is_quiet():
            return
        from . import tools
        tools.tube_changed(context, profile + "Shape")
    return update


def _tube_hold(profile):
    def update(self, context):
        if props.is_quiet():
            return
        from . import tools
        tools.tube_changed(context, profile + "Hold")
    return update



def _shape_smooth(t):
    """The Smooth pill: the library shape the editor shows takes it (one undo step)."""
    if props.is_quiet():
        return
    from . import tools
    tools.set_profile_smooth(bpy.context, bool(t.tube_shape_smooth))


def _mirror_on(t):
    """Mirror turned on: the picked library shape made symmetric from its right side when it is not
    (every host's: tube.h mirroredSectionPoints, as Maya's and the app's editors do)."""
    if not t.tube_shape_mirror:
        return
    from . import window
    try:
        window.make_tube_shape_symmetric(t)
    except Exception:  # noqa: BLE001 - no helper or shape yet: nothing to make symmetric
        pass

class GroomLabGroupItem(bpy.types.PropertyGroup):
    # name: the group's
    parent: StringProperty()
    level: IntProperty()
    guides: IntProperty()
    hidden: BoolProperty()
    depth: IntProperty()
    segment_length: FloatProperty()  # above 0: its guides go by length (issue #98)
    segments: IntProperty()     # the group's segments (its new guides'): the row's segments button
    tube_level: IntProperty()   # its level in a tube hierarchy (1: the base; 0: in none): the row's tube
    has_color: BoolProperty()   # its own viewport color (else `color` is its automatic one)
    color: FloatVectorProperty(size=3, subtype="COLOR_GAMMA", min=0.0, max=1.0, default=(0.5, 0.5, 0.5))


class GroomLabMapItem(bpy.types.PropertyGroup):
    # name: the map's
    kind: StringProperty()      # guides, vertices, texture
    channels: IntProperty(default=1)
    texture: StringProperty()


class GroomLabPartItem(bpy.types.PropertyGroup):
    # name: the part's
    points: IntProperty()


class GroomLabTubeShapeItem(bpy.types.PropertyGroup):
    # name: the library shape's
    users: IntProperty()
    smooth: BoolProperty(default=True)


class GroomLabCorrectiveItem(bpy.types.PropertyGroup):
    """A row of the Correctives list: a corrective (a layer), a Sculpt node, or the base groom."""
    # name: the corrective's or the node's
    kind: StringProperty()      # layer, node, base
    enabled: BoolProperty()
    weight_now: FloatProperty()
    keyed: BoolProperty()
    keys: IntProperty()
    frame: FloatProperty()
    has_frame: BoolProperty()
    guides: IntProperty()


def _weight_changed(self, context):
    if props.is_quiet():
        return
    from . import tools
    scalp = self.id_data if isinstance(self.id_data, bpy.types.Object) else None
    if scalp is not None:
        tools.corrective_weight_changed(scalp, self.name, float(self.weight))


class GroomLabCorrectiveWeight(bpy.types.PropertyGroup):
    """A corrective's weight on the groom (its scalp object): keyed with Blender's keyframes, the
    fcurve sampled into the helper's keys (corrective_set)."""
    # name: the corrective's
    weight: FloatProperty(name="Weight", default=1.0, min=0.0, soft_max=1.0, update=_weight_changed,
                          description="The corrective's weight on this frame (above 1 exaggerates). A keyed weight is "
                                      "keyed here as you change it")


# Option lists from the shared definitions (engine/ui/choices.json).
FLOW_ITEMS = defs.enum_items("flowSink", empty="ARROWS")
# Strands dimmed (Maya's default) is not in Blender: the hair object has no dimmed display.
SCULPT_DISPLAY = [i for i in defs.enum_items("sculptDisplay") if i[0] != "dimStrands"]


# The brush's curves (the catalog's falloffProfile and strengthProfile) as presets: each a ramp the
# helper takes ([[position, value], ...]), or None (the slider's falloff; the same all along).
FALLOFF_CURVES = [("SLIDER", "Slider", "The Falloff slider's smooth falloff", None),
                  ("LINEAR", "Linear", "Straight down from the center to the edge", [[0, 1], [1, 0]]),
                  ("SMOOTH", "Smooth", "An S from the center to the edge", {"keys": [[0, 1], [0.5, 0.5], [1, 0]]}),
                  ("SPHERE", "Sphere", "Full most of the way, falling at the edge", [[0, 1], [0.6, 0.9], [1, 0]]),
                  ("SHARP", "Sharp", "Falling fast from the center", [[0, 1], [0.25, 0.25], [1, 0]]),
                  ("CONSTANT", "Constant", "Full to the edge", [[0, 1], [1, 1]])]
STRENGTH_PROFILES = [("FLAT", "Flat", "The whole guide alike", None),
                     ("TIPS", "Tips", "Tips more than roots", [[0, 0], [1, 1]]),
                     ("TIPS_ONLY", "Tips only", "The outer part of each guide", [[0, 0], [0.5, 0], [1, 1]]),
                     ("ROOTS", "Roots", "Roots more than tips", [[0, 1], [1, 0]]),
                     ("MIDDLE", "Middle", "The middle of each guide most", [[0, 0], [0.5, 1], [1, 0]])]


def curve_of(items, key):
    """The ramp of preset `key` in `items` (None for none)."""
    return next((c for k, _, _, c in items if k == key), None)


def _length_edit(edit, value_of):
    """A Keys box field edited by hand: the edit sent to the helper (not while the box is filled)."""
    def update(self, context):
        from . import tools
        if tools.length_syncing():
            return
        from .ops import active_groom
        scalp = active_groom(context)
        if scalp is None:
            return
        try:
            tools.length_edit(scalp, edit, **value_of(self))
        except Exception as e:  # (HelperError: said in the status line)
            self.status = getattr(e, "message", str(e))
    return update


TAB_NUMBERS = {"tools": 0, "paint": 1, "photos": 3}


class GroomLabTools(bpy.types.PropertyGroup):
    """Maya's Groom Tools palette, its settings by the catalog's labels and hints (brush_catalog.h)."""
    tool: StringProperty(description="The active GroomLab tool (a catalog id)")
    # The pages (palette.json's tabs: Tools, Paint, Photos; Correctives is a section of Tools). Their
    # numbers are the ones they had with Correctives a page (a .blend keeps the number): an old
    # Correctives page opens as Tools (palette.current_tab).
    tab: EnumProperty(name="Page", items=[(t["id"].upper(), t["label"], t.get("tip", ""), TAB_NUMBERS[t["id"]])
                                          for t in defs.tabs() if t["id"] in TAB_NUMBERS],
                      default="TOOLS", update=_tab_changed)
    paint_before: StringProperty()  # the brush before the Paint page started Paint (given back on leaving)
    corrective_picked: StringProperty()  # "kind:name" of the Correctives row brushes edit (clicked again: base)
    # The Tube card's Profile: which profile (Root, Mid, Tip) the editor shows, with its picker,
    # Apply and Hold beside it.
    tube_profile: EnumProperty(name="Profile", items=[
        ("ROOT", "Root", "Show the root profile's shape in the editor"),
        ("MID", "Mid", "Show the mid profile's shape in the editor"),
        ("TIP", "Tip", "Show the tip profile's shape in the editor")],
        default="ROOT", update=_tube_profile_picked, description="The profile the shape editor shows")
    status: StringProperty()
    strengths: StringProperty()  # {tool: strength}: each tool keeps its own, as in Maya
    brushes: StringProperty()  # {tool: {radius, falloff, falloff_curve, strength_profile}}: each brush's own
    # The brush values' defaults and limits are the core's (brush_catalog.h, the helper's tool_catalog
    # "settings"), written out here because Blender declares properties before the helper runs: a
    # length in meters (the catalog's centimeters / 100), the stamp spacing in percent. Change one
    # in the catalog and here: ToolsTest.test_2b_brush_values_are_the_catalogs fails when they differ.
    radius: IntProperty(name="Radius", default=60, min=1, max=2000, soft_min=5, soft_max=400, subtype="PIXEL",
                        description="The brush circle (B held + drag sets it)", update=_push("radius"))
    strength: FloatProperty(name="Strength", default=1.0, min=-10.0, max=10.0, soft_min=-1.0, soft_max=1.0, update=_strength,
                            description="How much each stamp does (Comb: the fraction of the drag); negative reverses "
                                        "the tools that work both ways (M held + drag sets it)")
    falloff: FloatProperty(name="Falloff", default=1.0, min=0.0, max=1.0, subtype="FACTOR", update=_push(),
                           description="How the brush fades toward its edge: 0 not at all (hard to the edge), 1 from "
                                       "the center out (soft)")
    falloff_curve: EnumProperty(name="Falloff curve", items=[(k, l, d) for k, l, d, _ in FALLOFF_CURVES], default="SLIDER",
                                update=_push(),
                                description="The falloff drawn as a curve instead: the weight from the brush's center to "
                                            "its edge; Slider: the Falloff slider's")
    strength_profile: EnumProperty(name="Root to tip", items=[(k, l, d) for k, l, d, _ in STRENGTH_PROFILES], default="FLAT",
                                   update=_push(),
                                   description="How much of the strength each part of a guide gets, root to tip: tips "
                                               "more than roots, or the reverse; Flat: the whole guide alike")
    smooth_strength: FloatProperty(name="Smooth", default=1.0, min=0.0, max=100.0, soft_max=3.0, update=_push(),
                                   description="How much Shift+drag smooths a map per stamp (past 1: several passes)")
    symmetry: BoolProperty(name="Symmetry", default=False, update=_push(),
                           description="Mirror every stroke: across world X, or across the scalp's own topology")
    symmetry_mode: EnumProperty(name=defs.get("choices/symmetry")["label"], items=defs.enum_items("symmetry"),
                                default=defs.enum_default("symmetry"), update=_push(),
                                description="What symmetry mirrors across")
    selected_only: BoolProperty(name="Selected only", default=False, update=_push(),
                                description="Only the selected guides, scaled by the soft selection")
    pressure: BoolProperty(name="Pen pressure", default=True, update=_push(),
                           description="A tablet's pressure scales the strength")
    collide: BoolProperty(name="Keep off scalp", default=True, update=_push(), description="Guides never dip into the scalp")
    front_facing: BoolProperty(name="Front facing only", default=True, update=_push(),
                               description="What the scalp hides from the camera gets no weight: a stroke never reaches "
                                           "guides, parts, flow arrows or paint on the far side of the head")
    stretch: BoolProperty(name="Stretch", default=False, update=_push(),
                          description="On: guides get longer (or shorter) as you pull them. Off: they keep their length")
    stretch_adds_points: BoolProperty(name="Add points", default=True, update=_push(),
                                      description="With Stretch on. On: a guide gains points as it grows and loses them as "
                                                  "it shrinks, its segments keeping their length (Snake Hook). Off: it keeps "
                                                  "the points it has, its segments growing or shrinking evenly")
    straighten: BoolProperty(name="Straighten", default=False, update=_push(),
                             description="On: guides relax toward the straight line along their root direction. "
                                         "Off: only their kinks are taken out")
    target_guides: BoolProperty(name="Guides", default=True, update=_push(), description="The brush shapes guides")
    target_parts: BoolProperty(name="Parts", default=False, update=_push(), description="The brush shapes part lines")
    target_flow: BoolProperty(name="Flow", default=False, update=_push(), description="The brush shapes flow arrows and sinks")
    erase_guides: BoolProperty(name="Guides", default=True, update=_push(), description="Erase removes guides (with their children)")
    erase_parts: BoolProperty(name="Parts", default=True, update=_push(), description="Erase removes parts")
    erase_flow: BoolProperty(name="Flow", default=True, update=_push(), description="Erase removes flow arrows")
    match_neighbors: BoolProperty(name="Match nearby guides", default=True, update=_push(),
                                  description="New guides take the shape, length and painted maps of the nearest guides: "
                                              "the group's own, or the groups around it while it has none. Draw takes the "
                                              "maps. Off: they stand straight up, with no maps")
    solo_new_guides: BoolProperty(name="Solo new guides", default=False, update=_push(),
                                  description="New guides stay unfrozen and every other guide is frozen, so the brushes "
                                              "work on the new ones at once (Ctrl+click guides with a brush to "
                                              "select them, Unfreeze All to free them all)")
    clone_replace: BoolProperty(name="Replace", default=False, update=_push(),
                                description="Clone: the guides of the copied levels already in the circle where the "
                                            "copies land are removed first (frozen ones stay). Off: the copies are "
                                            "added among them")
    # Clone's source as the helper last said (cloneSourceSize, clonePickSource): what the card shows.
    clone_source_size: IntProperty(name="Source", default=0, min=0, options={"SKIP_SAVE"})
    clone_pick_source: BoolProperty(name="Pick Source", default=False, options={"SKIP_SAVE"})
    length: FloatProperty(name="Length", default=0.005, min=1e-5, max=100.0, soft_min=1e-4, soft_max=0.5, subtype="DISTANCE",
                          unit="LENGTH", precision=4, update=_push(), description="A standing new guide's length")
    segments: IntProperty(name="Segments", default=12, min=1, max=256, soft_max=32, update=_push(),
                          description="A new guide's segments")
    spacing: FloatProperty(name="Spacing", default=0.001, min=0.0, max=100.0, soft_max=0.1, subtype="DISTANCE", unit="LENGTH",
                           precision=4, update=_push(), description="The distance between the guides a drag places")
    part_name: StringProperty(name="Name", default="part", update=_push(), description="Name for the next part (made unique)")
    flow_sink_item: EnumProperty(name=defs.get("choices/flowSink")["label"], items=FLOW_ITEMS,
                                 default=defs.enum_default("flowSink", empty="ARROWS"), update=_push(),
                                 description=defs.get("choices/flowSink")["tip"])
    # Paint
    paint_map: StringProperty(name="Map")
    map_index: IntProperty(update=_map_index_changed)
    maps: CollectionProperty(type=GroomLabMapItem)
    value: FloatProperty(name="Value", default=1.0, min=0.0, max=1.0, subtype="FACTOR", update=_push(),
                         description="What the Paint brush paints toward, and what Fill sets")
    # Paint on a scalp map through an alpha (Maya's Alpha picker): its file ("" none), shown and
    # picked in the library's grid (alpha_choice), its rotation, angle, spacing and invert.
    alpha: StringProperty(name="Alpha", update=_push(), description="The image stamped inside the brush (a file)")
    tube_shape_mirror: BoolProperty(name="Mirror", default=True, update=lambda self, context: _mirror_on(self),
                                    description="The cross-section editor keeps the left and right sides alike: a "
                                                "point and its mirror image move, come and go together")
    alpha_choice: EnumProperty(name="Alpha", items=alphas.enum_items, get=alphas.choice_get, set=alphas.choice_set,
                               description="An image stamped inside the brush on scalp maps (speckles, noise, "
                                           "streaks): white paints, black does not")
    alpha_rotation: EnumProperty(name="Rotation", items=[("FIXED", "Fixed", "Every stamp at the angle"),
                                                         ("STROKE", "Follow Stroke",
                                                          "Each stamp turned the way the stroke goes, plus the angle"),
                                                         ("RANDOM", "Random", "Each stamp at a random angle")],
                                 default="FIXED", update=_push())
    alpha_angle: FloatProperty(name="Angle", default=0.0, min=-360.0, max=360.0, soft_min=0.0, soft_max=360.0,
                               update=_push(), description="The alpha's angle in degrees, counterclockwise "
                                                           "(Follow Stroke: added to the stroke's way)")
    alpha_spacing: IntProperty(name="Spacing", default=25, min=2, max=400, soft_min=5, soft_max=100,
                               subtype="PERCENTAGE", update=_push(),
                               description="How far apart the stamps fall along a stroke, in percent of the brush's "
                                           "diameter: low for a smooth trail, 100 and up for separate stamps")
    alpha_invert: BoolProperty(name="Invert", default=False, update=_push(),
                               description="Paint where the alpha is black instead")
    paint_mode: EnumProperty(name=defs.get("choices/paintMode")["label"], items=defs.enum_items("paintMode"),
                             default=defs.enum_default("paintMode"), update=_push(),
                             description=defs.get("choices/paintMode")["tip"])
    paint_whole_faces: BoolProperty(name="Whole Faces", default=False, update=_push(),
                                    description="The brush fills the scalp's faces under it all the way, no falloff: "
                                                "masks by face (on a guide map, Whole guides: each guide it reaches, "
                                                "root to tip; Shift+drag still smooths)")
    paint_color: FloatVectorProperty(name="Color", size=4, default=(1.0, 1.0, 1.0, 1.0), min=0.0, max=1.0,
                                     subtype="COLOR_GAMMA", update=_push(),
                                     description="The color the Paint brush paints on a color map (Ctrl: its inverse)")
    channel_r: BoolProperty(name="R", default=True, update=_push(), description=defs.choice("paintChannel", "r")["tip"])
    channel_g: BoolProperty(name="G", default=True, update=_push(), description=defs.choice("paintChannel", "g")["tip"])
    channel_b: BoolProperty(name="B", default=True, update=_push(), description=defs.choice("paintChannel", "b")["tip"])
    channel_a: BoolProperty(name="A", default=True, update=_push(), description=defs.choice("paintChannel", "a")["tip"])
    show_on_guides: BoolProperty(name="Guides", default=False, update=_display, description="Color the guides by the map")
    show_on_strands: BoolProperty(name="Strands", default=False, update=_display,
                                  description="Color the strands by the map while painting, black 0 to white 1 (off: the map "
                                              "shows where it is painted alone); they go back to their own colors when painting ends")
    show_on_scalp: BoolProperty(name="Scalp", default=True, update=_display,
                                description="Show the map on the scalp (black to white), whatever its kind")
    scalp_channel: EnumProperty(name=defs.get("choices/scalpChannel")["label"], items=defs.enum_items("scalpChannel"),
                                default=defs.enum_default("scalpChannel"), update=_display,
                                description=defs.get("choices/scalpChannel")["tip"])
    map_delete_files: BoolProperty(name=defs.label("map.deleteFiles"), default=True, description=defs.tip("map.deleteFiles"))
    map_read_by: StringProperty()  # who reads the picked map ("node.param, ...")
    # Groom Tools > More > Agent Link (agent_link.py): whether the link is on, not stored (the link's own state)
    agent_link: BoolProperty(name=defs.label("agent.link"),
                             description=defs.action("agent.link").get("tips", {}).get("blender", defs.tip("agent.link")),
                             get=lambda self: _agent_link().get_on(self), set=lambda self, on: _agent_link().set_on(self, on))
    # Review > Strand Count HUD (pipeline_ops.draw_hud)
    show_hud: BoolProperty(name=defs.label("review.hud"), default=False, description=defs.tip("review.hud"),
                           update=_redraw_views)
    # The Part tool's parts
    parts: CollectionProperty(type=GroomLabPartItem)
    part_index: IntProperty()
    # Correctives: the stack, top first, then the Sculpt nodes and the base groom
    correctives: CollectionProperty(type=GroomLabCorrectiveItem)
    corrective_index: IntProperty(update=_corrective_index_changed)
    # Tubes (the Tubes section; what Place and Draw give new guides, the Shape brush's channel)
    tube_channel: EnumProperty(name=defs.get("choices/tubeChannel")["label"], items=defs.enum_items("tubeChannel"),
                               default=defs.enum_default("tubeChannel"), update=_push(),
                               description="What the Tube brush paints on the tubes")
    tube_shape: EnumProperty(name=defs.get("choices/tubeShape")["label"], items=_tube_shape_items, update=_tube_shape,
                             description="The tube shape: picked, it goes to the targeted guides and to the guides Place "
                                         "and Draw make. The built-ins, then the groom's library of custom shapes")
    tube_choice: StringProperty(default="round")  # the shape picked (the targets', else the last picked)
    tube_mixed: BoolProperty()
    # The targets' drawn root (an owned shape, the core's isOwnedTubeShape: "Drawn root" in the root
    # picker), "" when they take a library or built-in shape; how many targets are root tubes (their
    # Root profile stays their drawn root) and how many are in split levels (no Mid or Tip there).
    tube_drawn: StringProperty()
    tube_root_targets: IntProperty()
    tube_split_targets: IntProperty()
    tube_in_use: StringProperty()  # no targets: the profiles the groom's guides take, "name (n), ..."
    tube_shape_smooth: BoolProperty(name="Smooth", default=True, update=lambda self, context: _shape_smooth(self),
                                    description="A smooth curve through the points; off: straight edges and sharp "
                                                "corners")
    # The mid and tip profiles (tube.h: the outline changes smoothly root to mid to tip) and how
    # much of the tube each keeps its exact shape (Maya's Tubes panel rows and Length sliders).
    tube_mid_shape: EnumProperty(name="Mid", items=_profile_items("mid"), update=_tube_profile("mid"),
                                 description="The tube's profile at its middle: picked, it goes to the targeted guides")
    tube_tip_shape: EnumProperty(name="Tip", items=_profile_items("tip"), update=_tube_profile("tip"),
                                 description="The tube's profile at its tip: picked, it goes to the targeted guides")
    tube_mid_choice: StringProperty(default="")  # "" unset
    tube_tip_choice: StringProperty(default="")
    tube_mid_mixed: BoolProperty()
    tube_tip_mixed: BoolProperty()
    tube_root_hold: FloatProperty(name="Length", default=0.0, min=0.0, max=100.0, subtype="PERCENTAGE", precision=0,
                                  update=_tube_hold("root"),
                                  description="How much of the tube is exactly the root profile's shape, from the root (0%: "
                                              "only at the root); between the held stretches the shape changes smoothly")
    tube_mid_hold: FloatProperty(name="Length", default=0.0, min=0.0, max=100.0, subtype="PERCENTAGE", precision=0,
                                 update=_tube_hold("mid"),
                                 description="How much of the tube is exactly the mid profile's shape, centered on the "
                                             "middle")
    tube_tip_hold: FloatProperty(name="Length", default=0.0, min=0.0, max=100.0, subtype="PERCENTAGE", precision=0,
                                 update=_tube_hold("tip"),
                                 description="How much of the tube is exactly the tip profile's shape, up to the tip")
    # The Tube brush's tubes in the viewport (Maya's Tube card switches): shaded surfaces, wires.
    tube_shaded: BoolProperty(name="Shaded", default=False, update=_tube_display,
                              description="Draw the brush's tubes as shaded surfaces")
    tube_wireframe: BoolProperty(name="Wireframe", default=True, update=_tube_display,
                                 description="Draw the brush's tubes as wires (the selected guides' warm)")
    tube_colors: BoolProperty(name="Colors", default=True, update=_tube_display,
                              description="Color each tube as the root tube it comes from (its split tubes and "
                                          "children in its color), a color of its own without one")
    tube_level_colors: BoolProperty(name="Colors (Tube levels)", default=False, update=_tube_display,
                                    description="Each tube of a tube hierarchy's levels (a split tube) in a shade of "
                                                "its own on top of its root tube's color, so the tubes of a level "
                                                "tell apart")
    # The Tube card's Tube roots block (the core's root tool, root_tube_tool.h): the mode the
    # helper's tool is in ("": not on; place, draw, edit, select, duplicate), what it holds, and the
    # settings new root tubes take.
    root_mode: StringProperty()
    root_selected: IntProperty()
    # Subdividing roots (issue 85): painting the density map (the paint brush beside Subdivide), and
    # the Subdivision multiplier Subdivide and Apply cut at.
    root_painting: BoolProperty()
    # The groom's density map (the helper's maps_list densityMap: the one map, else an older
    # numbered one; "" none yet: Subdivide makes it).
    root_density_map: StringProperty()
    root_multiplier: FloatProperty(name="Multiplier", default=1.0, min=0.05, max=20.0, soft_min=0.25, soft_max=4.0,
                                   description="Subdivision multiplier: how dense the cuts are overall, with the "
                                               "painted density: 1 as painted, 2 about twice the roots (each "
                                               "smaller), 0.5 half. Apply cuts again at it")
    root_cvs: IntProperty()
    root_snap: BoolProperty(name="Snap to neighbours", default=True, update=_root_settings,
                            description="A CV near a neighbouring root's CV or edge snaps onto it, so the tubes "
                                        "meet with no gap")
    root_draw_path: BoolProperty(name="Draw guide before extrude", default=True, update=_root_settings,
                                 description="Once the outline closes, drag from its middle out to draw the tube's "
                                             "guide. Off: the tube goes straight off the scalp, Length long, in "
                                             "Segments")
    root_density: FloatProperty(name="Point density", default=1.0, min=0.05, max=20.0, soft_min=0.25, soft_max=4.0,
                                update=_root_settings,
                                description="How many points a drawn guide gets: 1, about one per root width along "
                                            "it; 2, twice as many")
    root_length: FloatProperty(name="Length", default=0.01, min=1e-6, soft_max=1.0, subtype="DISTANCE", unit="LENGTH",
                               update=_root_settings,
                               description="A tube's length when it goes straight off the scalp")
    root_segments: IntProperty(name="Segments", default=12, min=2, max=256, soft_max=32, update=_root_settings,
                               description="A straight tube guide's segments")
    root_taper: FloatProperty(name="Tip width", default=0.5, min=0.0, max=4.0, soft_max=1.0, update=_root_settings,
                              description="The tube's width at its tip, as a share of its root's")
    # The Tube hierarchy block: its base group, its levels' groups (comma separated), the level shown.
    tube_base: StringProperty()
    tube_levels: StringProperty()
    tube_level: IntProperty(default=1)
    # Tubes made braids (issue 129): the graph's tube Braid ("" none) and whether the brushes shape
    # its sections (the level row's Braid, Sculpt Sections on it).
    tube_braid: StringProperty()
    tube_has_tubes: BoolProperty()  # tube levels or root tubes: Comb's levels' row (#132)
    tube_braid_sculpting: BoolProperty()
    # The Tube brush's Fill (issue #135): the value each channel's Fill sets (width in scene units,
    # twist in degrees as the card shows it).
    tube_fill_width: FloatProperty(name="Value", default=0.1, min=0.0, soft_max=1.0, subtype="DISTANCE",
                                   description="The width Fill gives the tubes: each scaled so its widest section is "
                                               "this half-width, its taper and what the brush painted kept")
    tube_fill_flatness: FloatProperty(name="Value", default=0.0, min=0.0, max=0.99,
                                      description="The flatness Fill gives the tubes root to tip: 0 as the shape is "
                                                  "drawn, toward 1 a ribbon")
    tube_fill_twist: FloatProperty(name="Value", default=0.0, min=-3.14159265, max=3.14159265, subtype="ANGLE",
                                   description="The twist Fill gives the tubes root to tip")
    # The level whose tubes stay in view while others' guides are picked (its group; "": the tubes
    # follow their guides): one setting, read and written by the Roots card's Lock view and a Guide
    # groups row's tube. Mixed view: working on a level (the level view), the levels above show
    # their tubes where no level below continues them (off: the level alone, ":solo").
    tube_view_group: StringProperty(update=_tube_view)
    tube_lock_view: BoolProperty(name="Lock view", get=_tube_lock_get, set=_tube_lock_set,
                                 description="Keep the tubes of the level shown now in view while you pick other "
                                             "levels to work on, whose guides show. Only the tubes' view")
    tube_mixed_view: BoolProperty(name="Mixed view", default=True, update=_tube_display,
                                  description="Working on a level, also show the tubes (not the guides) of the "
                                              "levels above where no level below continues them, and their roots in "
                                              "Select root and Edit roots")
    tube_shapes: CollectionProperty(type=GroomLabTubeShapeItem)
    tube_shape_index: IntProperty()
    tube_width: FloatProperty(name="Width", default=0.001, min=0.0, soft_max=0.01, subtype="DISTANCE", unit="LENGTH",
                              precision=4, update=_tube_section("width"),
                              description="The widest section's half-width (a round tube's radius): the targeted tubes "
                                          "scaled to it, their taper and what the brush painted kept; new guides' where "
                                          "none are near")
    tube_flatness: FloatProperty(name="Flatness", default=0.0, min=0.0, max=0.99, subtype="FACTOR",
                                 update=_tube_section("flatness"),
                                 description="0: as the shape is drawn; toward 1 a flat ribbon (the sections' aspect 1 - "
                                             "this, the same root to tip)")
    tube_twist: FloatProperty(name="Twist", default=0.0, min=-3.14159265, max=3.14159265, subtype="ANGLE",
                              update=_tube_section("twist"),
                              description="The sections turned about the guide from lying flat on the scalp, the same "
                                          "root to tip (the brush's Twist paints it along the guide)")
    tube_reference: FloatProperty()  # the first target's widest section (scene units)
    tube_smooth_what: EnumProperty(name="Smooth", items=defs.enum_items("tubeSmooth"),
                                   default=defs.enum_default("tubeSmooth"), description=defs.get("choices/tubeSmooth")["tip"])
    tube_source: StringProperty(default="none")  # selection, solo, none
    tube_targets: IntProperty()
    tube_has_fill: BoolProperty()  # the graph has an Interpolate node (Fill Tubes, Tube Blend)
    tube_fill: BoolProperty(name="Fill Tubes", default=False, update=_tube_fill,
                            description="Strands rooted inside a guide's tube ride it to the tip, flattening, twisting and "
                                        "tapering with it (the Interpolate nodes' fillTubes; the tubes of every guide "
                                        "level fill, the deepest winning)")
    tube_blend: FloatProperty(name="Tube Blend", default=0.25, min=0.0, max=1.0, subtype="FACTOR", update=_tube_fill,
                              description="The tubes' soft edge, a share of each tube's half-width. Strands rooted just "
                                          "outside a tube lean toward riding it, so no seam shows round it (0: a hard edge)")
    # Edit Guides' Segments: the targets' segment count, resampled live, committed as one undo step
    resample_segments: IntProperty(name="Segments", default=12, min=1, max=256, soft_min=2, soft_max=64, update=_segments,
                                   description="Points along the guides, kept on their smooth curve: the selected guides "
                                               "(their own count from then on, kept when the group's changes; the group's "
                                               "count makes them follow it again), else the picked group's (its new guides "
                                               "get as many too). Frozen guides keep theirs. More segments let a guide curl tighter")
    segments_scope: StringProperty()  # "3 selected" / "bangs: 12" / "all 40" (", mixed")
    # Segments by Length (issue #98): toggled, the targets resampled at the slider's count by length
    segments_by_length: BoolProperty(name="Segments by Length", default=False, update=_segments_by_length,
                                     description=defs.text("segmentsByLengthTip"))
    # Selection
    soft_radius: FloatProperty(name="Soft radius", default=0.0, min=0.0, soft_max=0.1, subtype="DISTANCE", unit="LENGTH",
                               update=_soft_radius,
                               description="Soft selection radius: guides near the selection are partly selected; brushes "
                                           "with Selected only fade out over it")
    select_shape: EnumProperty(name="Shape", items=[("LASSO", "Lasso", "Drag a lasso around guides"),
                                                    ("BOX", "Box", "Drag a box over guides")], default="LASSO")
    # The group brushes edit and Place and Draw add to
    group: EnumProperty(name="Group", items=_group_items, update=_group_changed,
                        description="The guide group brushes edit and new guides go into; All groups: every guide")
    group_index: IntProperty(update=_group_index_changed)
    groups: CollectionProperty(type=GroomLabGroupItem)
    isolate: BoolProperty(name="Isolate", default=False, update=_display,
                          description="Show the group (and its child groups) at full color and dim the others")
    guide_count: IntProperty()
    selected_count: IntProperty()
    frozen_count: IntProperty()
    # The flow arrows and sinks the groom keeps (the Flow card's count; refresh_parts fills them)
    flow_arrows: IntProperty()
    flow_sinks: IntProperty()
    # The Length Keys tool's Keys box: the helper's state (JSON) and the selected key's fields
    length_state: StringProperty()
    length_scale: FloatProperty(name="Key scale", min=0.001, max=1000.0, soft_max=10.0, precision=2, step=10,
                                description="The selected key's scale: guides at it take their length times this (1: "
                                            "kept as they are, a hold), blending smoothly toward the other keys "
                                            "(right-drag the key up or down in the viewport to set it there)",
                                update=_length_edit("scale", lambda t: {"value": t.length_scale}))
    length_key: FloatProperty(name="Key length", min=0.0001, subtype="DISTANCE", unit="LENGTH", precision=3,
                              description="The length the selected key gives the guide nearest it (its scale set to "
                                          "match)",
                              update=_length_edit("length", lambda t: {"value": t.length_key}))
    # engine/ui/choices.json's lengthChange (identifiers its values: scale, trim).
    length_change: EnumProperty(name=defs.get("choices/lengthChange")["label"], default=defs.enum_default("lengthChange"),
                                items=defs.enum_items("lengthChange"),
                                description=defs.get("choices/lengthChange")["tip"],
                                update=_length_edit("change", lambda t: {"name": t.length_change}))
    children_count: IntProperty(name="Children", default=5, min=1, max=500,
                                description="Children per guide for Edit Guides > Children (the selected guides, else the "
                                            "picked group)")
    # While sculpting
    sculpt_display: EnumProperty(name=defs.get("choices/sculptDisplay")["label"], items=SCULPT_DISPLAY, default="normal",
                                 description=defs.get("choices/sculptDisplay")["tip"])
    auto_density: BoolProperty(name=defs.get("choices/sculptDensity")["items"][0]["label"], default=False,
                               description=defs.get("choices/sculptDensity")["tip"])
    full_density: BoolProperty(name="Full density", default=True,
                               description="Keep every strand of the preview up while a stroke is live, instead of a "
                                           "lighter share of them (slower on heavy grooms, but nothing pops)")
    sculpt_segments: IntProperty(name="Strand points", default=32, min=0, soft_max=64, max=1024,
                                 description="The most segments each strand carries while a stroke is live, so dabs "
                                             "evaluate faster (every point comes back when it ends; 0: all of them)")

    @property
    def flow_sink(self):
        return "" if self.flow_sink_item == "ARROWS" else self.flow_sink_item


STRAND_COLORS = defs.enum_items("strandColor")


class GroomLabGroomDisplay(bpy.types.PropertyGroup):
    """A groom's viewport display (Maya's groom attributes) and its kept state."""
    show_guides: BoolProperty(name="Guides", default=True, update=_display, description="Draw the guides")
    show_tubes: BoolProperty(name="Tubes", default=False, update=_display,
                             description="Draw each guide's tube with every tool (Comb, Select, ...), with the "
                                         "tubes' look; the Tube and Roots tools show them either way")
    show_flow: BoolProperty(name="Flow", default=True, update=_display, description="Draw parts and flow arrows")
    show_parts: BoolProperty(name="Parts", default=True, update=_display, description="Draw the part lines the Part tool draws")
    show_strands: BoolProperty(name="Strands", default=True, update=_display, description="Show the hair in the viewport")
    # The cards view (Maya's displayCards and displayCardTextures; cards_view.py).
    show_cards: BoolProperty(name=defs.label("cards.show"), default=False, update=_cards_view,
                             description=defs.tip("cards.show"))
    card_textures: BoolProperty(name=defs.label("cards.textures"), default=True, update=_cards_view,
                                description=defs.tip("cards.textures"))
    # Coverage error (Maya's displayCardCoverage, the app's Coverage; card_coverage.h): each card in
    # its error's color, the numbers under the Cards node's actions.
    card_coverage: BoolProperty(name=defs.label("cards.coverage"), default=False, update=_cards_view,
                                description=defs.tip("cards.coverage"))
    scalp_bake: StringProperty(subtype="FILE_PATH",  # <folder>/<name>_ of the last Bake Scalp: the hair cap's maps
                               description="The prefix of the groom's last scalp bake (<prefix>ScalpColor.tga, "
                                           "<prefix>ScalpCoverage.tga)")
    guide_points: EnumProperty(name="Points", items=[("off", "Off", "No dots"),
                                                     ("ends", "Ends", "A dot at each guide's root and tip"),
                                                     ("all", "All", "A dot at every point (thinned out on grooms "
                                                                    "with many guides)")],
                               default="all", update=_display, description="The guides' points drawn as dots")
    guide_color_mode: EnumProperty(name="Guide Color", items=[("group", "Group", "Each guide group's own color"),
                                                              ("layer", "Layer",
                                                               "A painted guide layer from black to white")],
                                   default="group", update=_display)
    guide_color_layer: StringProperty(name="Layer", update=_display, description="The painted layer the guides show")
    # The rest of the guides' display (Maya's Attribute Editor had them; the Groom Tools' guides menu now).
    guide_width: FloatProperty(name="Width", default=2.0, min=0.5, max=20.0, soft_min=1.0, soft_max=6.0, update=_display,
                               description="The guides' width in pixels (selected guides one more)")
    guide_highlight: BoolProperty(name="Highlight", default=True, update=_display,
                                  description="Before you press, the guides a brush would touch are outlined under the "
                                              "cursor (none while the guides are hidden)")
    guides_smoothed: BoolProperty(name="Smoothed", default=True, update=_display,
                                  description="Guides draw as a smooth curve through their points (off: straight "
                                              "segments)")
    strand_color: EnumProperty(name=defs.get("choices/strandColor")["label"], items=STRAND_COLORS,
                               default=defs.enum_default("strandColor"), update=_display,
                               description=defs.get("choices/strandColor")["tip"])
    strand_color_source: StringProperty(name="Source", default="clumpId", update=_display, search=_strand_sources,
                                        description="The color set or channel the strands show")
    strand_color_min: FloatProperty(name="Min", default=0.0, update=_display)
    # Show Tubes (the Graph Editor's button on a Braid node): the Braid nodes whose section tubes the
    # viewport draws, their names one a line (the core's rules, through the helper's braid_tubes).
    braid_tubes: StringProperty(name="Show Tubes", update=_display,
                                description="The Braid nodes whose section tubes the viewport draws")
    library_link: StringProperty(name="Library Link", options={"HIDDEN"},
                                 description="The groom library's asset it follows (library_links.py)")
    library_holder: BoolProperty(name="Stands for Its Parent", default=False, options={"HIDDEN"},
                                 description="A copy of its parent's mesh that carries one more groom (library.py)")
    # Shaded (the Maps header's toggle, issue #179): the map on the scalp lit by a light from its
    # normals, as Maya and the app draw it; saved with the groom ("scalpMapShaded").
    scalp_map_shaded: BoolProperty(name=defs.label("map.shaded"), default=False, update=_display,
                                   description=defs.tip("map.shaded"))
    # Show on Scalp (the Graph Editor's eye on a Layers or ColorLayers node, issue #124): the node
    # whose maps combined the scalp shows, locked there while other maps are picked and painted.
    scalp_view_node: StringProperty(name="Show on Scalp", update=_display,
                                    description="The Layers node whose maps combined the scalp shows")
    strand_color_max: FloatProperty(name="Max", default=1.0, update=_display)
    state: StringProperty()  # the groom's state (get_state) kept in the .blend: guides, maps, selection
    # Where GroomLab's own undo history stood after the groom's last edit (the helper's undoDepth):
    # Blender's undo puts it back as it was at each of its steps, and the helper undoes or redoes to
    # match (tools.sync_undo), so Ctrl+Z and Edit > Undo take groom edits back too. -1: not known.
    undo_depth: IntProperty(default=-1)
    corrective_weights: CollectionProperty(type=GroomLabCorrectiveWeight)  # keyed with Blender's keyframes


def _keymap_draw(prefs, context):
    import rna_keymap_ui
    from . import tool_ops
    layout = prefs.layout
    layout.label(text="GroomLab's pie menu (Maya's marking menu) and Groom Tools keys:")
    kc = context.window_manager.keyconfigs.user
    for km_name, idname, prop in tool_ops.KEYMAP_ITEMS:
        km = kc.keymaps.get(km_name)
        if km is None:
            continue
        for kmi in km.keymap_items:
            if kmi.idname == idname and (prop is None or getattr(kmi.properties, prop[0], None) == prop[1]):
                col = layout.column()
                col.context_pointer_set("keymap", km)
                rna_keymap_ui.draw_kmi([], kc, km, kmi, col, 0)
    box = layout.box()
    box.label(text="While a GroomLab tool is active (Maya's keys):")
    for keys, what in tool_ops.shortcuts():
        row = box.row()
        row.label(text=keys)
        row.label(text=what)


class GroomLabPreferences(bpy.types.AddonPreferences):
    bl_idname = __package__

    check_updates: BoolProperty(name="Check for updates at startup", default=True,
                                description="Once a day, while Blender's online access is on, look for a newer GroomLab "
                                            "and say so in the Groom Tools (Help > Check for Updates installs it)")

    wire_style: EnumProperty(name="Wire Style", default="smooth",
                             items=(("smooth", "Smooth", "Curves leaving the output and reaching the input level"),
                                    ("square", "Square", "Straight runs with right angles"),
                                    ("rounded", "Rounded", "Straight runs with rounded corners")),
                             description="How the Graph Editor draws links (the app's and Maya's choice too)")

    synthhair_repo: StringProperty(name="SynthHair Folder", subtype="DIR_PATH", default="",
                                   description="Your own clone of SynthHair (github.com/mkarmann/synth-hair, set up as its "
                                               "README says); empty: the one Install SynthHair set up. photos.run_synthhair "
                                               "reads a photo's strand directions and hair matte with it. GroomLab ships "
                                               "none of it (non-commercial use only)")
    synthhair_device: StringProperty(name="SynthHair Device", default="",
                                     description="Where SynthHair runs: cuda:0 (a GPU), mps (Apple) or cpu; empty: the best "
                                                 "found when it was installed")

    def draw(self, context):
        self.layout.prop(self, "check_updates")
        self.layout.prop(self, "wire_style")
        row = self.layout.row()
        row.prop(self, "synthhair_repo")
        row.operator("groomlab.install_synthhair", icon="IMPORT")
        self.layout.prop(self, "synthhair_device")
        row = self.layout.row()
        row.label(text="The Graph Editor in the app's look (Blender's theme; Preferences > Themes switches back):")
        row.operator("groomlab.theme_apply", text="Use GroomLab Charcoal")
        _keymap_draw(self, context)


classes = (GroomLabGroupItem, GroomLabMapItem, GroomLabPartItem, GroomLabTubeShapeItem, GroomLabCorrectiveItem,
           GroomLabCorrectiveWeight, GroomLabTools, GroomLabGroomDisplay, GroomLabPreferences)


def register():
    for c in classes:
        bpy.utils.register_class(c)
    bpy.types.Scene.groomlab_tools = PointerProperty(type=GroomLabTools)
    bpy.types.Object.groomlab_tools = PointerProperty(type=GroomLabGroomDisplay)


def unregister():
    del bpy.types.Object.groomlab_tools
    del bpy.types.Scene.groomlab_tools
    for c in reversed(classes):
        bpy.utils.unregister_class(c)
