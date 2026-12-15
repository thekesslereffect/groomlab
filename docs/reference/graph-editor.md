# Graph editor, presets and menu

The Graph Editor, the Groom Tools window, the shipped presets and the GroomLab menu.

User guide: [Node graph](https://www.getgroomlab.com/docs/node-graph), [Presets](https://www.getgroomlab.com/docs/presets).

## Graph editor, presets and menu

Loading the plugin adds a **GroomLab** menu:
- **Groom Tools** and **Graph Editor**: the two windows.
- **Create Groom from Selection** and **Guides from Photos (experimental)...**.
- **Groom Files** (Import Groom File..., Reload from Groom File, Save to Groom File, Save Groom File
  As...): grooms to and from `.groom` files, the standalone app's too (see [Importing and reloading
  groom files](cli.md#importing-and-reloading-groom-files)).
- **Import** (From XGen..., From Yeti..., Alembic Curves...: an Alembic file's curves as the groom's
  guides through an ImportCurves node, a groom made first on a selected mesh) and **Add** (Feathers..., Braid on Curves..., Cards,
  Collider, Wind, Jiggle).
- **Simulate** (Add Simulate Node, Simulate Range, Bake Simulation, Clear Simulation; nHair under
  **Legacy**), **Review** (Density Heatmap and Strand Count HUD, check items; Turntable, Render
  Turntable...), **Render** (Render from Groom File..., Render as Curves, and Select RenderMan Procedural
  while RenderMan for Maya is loaded: see [Rendering with RenderMan](rendering.md#rendering-with-renderman)) and **Export** (Alembic...,
  USD..., Unreal Groom..., the game cards, the scales).
- **Utilities**: guides and strands to and from Maya curves and meshes, baking a node to guides,
  Bake Scale Maps, transferring to another scalp, copying the graph to other grooms (see [Utilities](pipeline.md#utilities)).
- **Theme**, **Install GroomLab Hotkeys** and **Help** (Docs, Keyboard Shortcuts, Check for
  Updates..., Support GroomLab, About GroomLab).
- Every item's failure is said over the viewport in plain words with what to do next, the
  traceback in the Script Editor; "..." ends the items that open a dialog or window.

The groom's **Attribute Editor** shows what the groom is made of. **Inputs** comes first:
- **Scalp:** the mesh the hair grows on. **Pick** grows the groom on the selected mesh (a groom
  with guides asks **Closest Point** or **Fit and Move**; see [Transfer to a new scalp](pipeline.md#transfer-to-a-new-scalp)), and
  **Select** selects the mesh.
- **Rest pose:** only for a scalp that moves (deformers, a cache): the scalp before it deforms,
  where strands are placed so the same strands stay put on every frame. A groom on a deformed
  scalp takes it on its own ("auto"); **Set** and **Clear** are for other cases (see [Rest mesh](pipeline.md#rest-mesh)).
  A still scalp doesn't show the row.
- **Guides:** what the groom has, e.g. "119 guides in 1 group"; **Edit** opens the Groom Tools.
- **File:** the groom file the groom is linked to (imported from, saved to); **Reload** brings its
  edits back (one undo step), **Save** writes the groom to it.

**Controls** follows, with the keyable attributes that Control nodes and keyed params add (the
`ctl_` attributes; folded while the groom has none),
then the display and render settings. Plumbing the GroomLab tools set (`hiddenGuideGroups`,
`guideColorLayer`, `strandColorSource`, `shotSculpt`, `shotLayer`) is hidden there. The button row opens the **Groom Tools** and the **Graph
Editor**. By script:

```python
groomlab.set_scalp(groom, "newHead", fit=False)   # like Pick
groomlab.scalp_mesh(groom); groomlab.rest_mesh(groom)
groomlab.inputs_summary(groom)                    # scalp, rest, guides, groups, curves, sim, cache
```

The **Groom Tools** (first item in the menu; `groomlab.ui.palette.show(tab=...)` with `"tools"`,
`"paint"`, `"correctives"`, `"photos"` or `"guides"`: Tools with the guide groups open) is the
grooming hub, docked beside the viewport. One model on every tab: **pick a tool, pick what it
works on in the list right under the tool grid, set the tool in its card under the list.**

- **At the top** (the whole panel scrolls: the wheel, the scroll bar, or Alt + middle drag as in
  Maya's Attribute Editor, which works on the node params panel too): the header, the tabs and the tool grid. The
  header picks what the tools work on: the groom (the selected one, or one picked to stay on it),
  its eyes (the hair, the guides), a Graph Editor button and a **...** menu (Create Groom from
  Selection, Theme). With no groom to work on, a **Start a groom** card takes the panel's place:
  select the scalp mesh (and any guide curves) and click **Create Groom from Selection**, or
  **Import** one (XGen, Yeti, Alembic curves, a groom file). Until the groom has guides and a
  look, a **Your first groom** card lists those steps, ticks each off as the groom gets there, and
  takes you to the next one on a click (its close button hides it for good). Then four tabs
  (Tools, Paint, Correctives, Photos; `show(tab=...)` also takes the old ids `"sculpt"` and
  `"reference"`).
- **The tool grid** (Tools and Correctives; on Paint one full-width Paint button over the maps,
  none on Photos): every
  tool as a labeled tile (a 24 px icon over its name, at least 56 x 54 px), in groups (the core's
  brush catalog, `brush_catalog.h`): Create (Place, Draw, Part, Flow), Shape (Comb, Slide, Smooth,
  Lift, Swing, Attract, Tube), Trim (Cut, Length, Length Keys, Erase), Paint (Paint) and Guides
  (Select, Freeze, with the Unfreeze All tile beside Freeze). The panel's width sets how many fit
  in a row (at most four) and the row's width is split evenly between them. The Correctives tab
  shows only the tools that work on a corrective (the catalog's `corrective`): Comb, Slide,
  Smooth, Lift, Swing, Attract, Cut, Length and Select.
  Each tile's tooltip has its name and what it does. Click one and drag in the viewport over the
  groom.
- **The tab's list** (right under the grid), each with a header (its name, how many, add / import
  glyphs) and plain rows, and under it a small box with the picked item's own settings and
  actions:
  - **Guide groups** (Tools tab, always open): each row a color dot (filled for a color of its
    own, `groomlab.set_guide_group_color`; a ring for its automatic hue), its name (indented under
    its parent; double-click to rename, graph params naming it follow), its guide count and an eye
    (show or hide). The name's tooltip gives its level, the graph nodes naming it and its new
    guides' segments. Clicking a row picks the group the brushes edit and Place and Draw add new
    guides to (children follow their parents); clicking the picked row again picks all groups
    (every guide). The header has **Isolate** (an eye: the picked group and its child groups at
    full color, the others dimmed) and **+** (a new group, top-level or a child of another:
    `groomlab.add_guide_group(groom, name, parent=None)`); a **Guides** node in the Graph Editor
    reads it by name. Right-click a row for New Group, Rename, Color, Default Color, Select, Reset
    Segments and Delete. The picked group's box: rename, select its guides, delete; **Segments**
    (the selected guides' point count, else the picked group's, else every guide's; resampled live
    while dragged and applied on release, one undo step); **Edit Guides** (Children..., Mirror ▸
    (Selected to Other Side, Group..., Whole Groom ±X, Select Mirror Guides), Reparent..., Move to Group ▸, Copy and Paste Guides, From
    Curves and Clear Selection) with the children count beside it.
  - **Paint:** Paint's card and the maps of every kind; the picked map's Show on, channel and Read
    by under the list (see Painted maps in [Maps](looks-and-maps.md#maps)).
  - **Correctives:** the layers (see [Correctives](guides-and-brushes.md#correctives-sculpt-layers-and-shot-fixes)).
  - **Photos:** photo cameras to groom to, and Guides from Photos (see [Grooming from reference](guides-and-brushes.md#grooming-from-reference)).
- **The tool's card** (under the tab's list): only the tool's settings (its tile's tooltip has the
  tool's whole hint and the gestures), in blocks, always in
  this order and each only when the tool has rows for it (the catalog's settings for the tool):
  - **Brush:** how the stroke feels. Radius, Strength (signed, "Strength (±)", for tools that work
    both ways), Falloff, Smooth (Paint: how much Shift+drag smooths); the chips Pressure, Keep
    off scalp, Stretch (Comb), Straighten (Smooth), Falloff curve and Root to tip (a curve chip that is on shows its curve
    under the row; right-click it for presets).
  - **The tool's own block**, named after what it sets: Paint (Mode, Value and Fill or the color
    and its channels, the stamp), New guides (Place and Draw: Length, Segments, Spacing, Match
    nearby, Solo new) and Tube (the shape new guides get, a small preview, Width / Flatness /
    Twist), Paints (Tube: Width, Flatness or Twist) with Profile
    (the shape picker and Apply, the cross-section editor, Mirror and Smooth for a library shape;
    the library's new / rename / duplicate / delete glyphs in its header, Duplicate on a built-in
    being how it is edited) and Selected guides (their Width, Flatness, Twist; Smooth in the
    header), Selection (Select: Soft radius), Erases (Guides, Parts, Flow), Keys (Length Keys), Flow (Place arrows or
    a sink, the count, Clear all) and Parts (the next name, the list, From Curves, Remove, Clear
    All).
  - **Applies to:** where the stroke lands. Guides, Parts, Flow (what a shaping brush moves) and
    Mirror (Symmetry: World X or Topology; Alt+Shift+X with the hotkey set). The group a
    stroke works on is not repeated here: it is the picked row of the list above.

  Not in the panel: selected only and mask by scalp (the brushes keep their defaults: off, and
  on, so a stroke never reaches what the head hides from the camera); how the strands draw while
  sculpting (the groom's Attribute Editor > Sculpting); Simulate Range, Export, Render, Studio,
  Transfer and Import (the GroomLab menu); Fill Tubes and Tube Blend (the Interpolate node's
  settings).
- **Staying in sync:** radius, strength and group changed in the viewport (middle-drag,
  B/M-drag, Page Up / Page Down) show up here.
- **Icons:** the SVG icons live in the module's `icons` folder, on Maya's icon path for shelves
  too.

The **Graph Editor** is a dockable node editor for the selected groom:
- **Nodes:** each is a card with a category color (Charcoal fills the header with it; a theme's
  `headerStyle`), its name and type, and ports colored by type. The categories follow the order a groom is built in (the Add Node menu, the same in the app
  and Blender, from the core's `node_catalog.h` and each node's own registration): Sources (Scalp, Guides, ColliderMesh, ImportCurves,
  Linked Groom), Grow (Scatter, Scatter Along, Interpolate, Cull), Shape (Length, Width, Resample, Direction, Flow,
  Part, Smooth, Mirror, Restore Length, Sculpt), Deform (Bend, Transform, Blend Neighbors,
  Gravity, Displace), Collide (Collide, Self Collide, Mesh Cut), Look (Clump, Twist, Braid, Noise,
  Curl, Flyaway, Static, Tangle, Wet, Instance, Scales), Motion (Wind, Jiggle, Simulate), Feathers
  (Propagate, Plume, Split), Color (Hair Color, Bands, Feather Color, Render Data), Convert (To Guides,
  To Strands, Strand Mesh), Fields & Curves, Utility (Value, Group, Blend, Attribute, Merge, Switch,
  Output) and Games (Cards). The menus show these spaced labels, each node's description as its
  tooltip. A port is hollow when free and filled when linked. A short summary shows the params that differ from their defaults.
- **Wiring:** drag from an output port to an input port to connect.
  - **Snapping:** compatible ports light up while you drag, and a drop near one snaps to it.
  - **Moving a link:** drag a linked input to move its link elsewhere, or drop it on empty space
    to remove it.
  - **Cutting links:** Alt+Shift+drag across links (Hypershade's gesture): the ones the line
    crosses turn red, and letting go disconnects them, as one edit. A cut that leaves the output
    unconnected is not applied until it is wired again; Ctrl+Z puts the graph back.
  - **Pins:** double-click a link to put a pin on it (Unreal's reroute nodes): the link runs
    through it, and dragging the pin routes the link, to tidy crossing wires. Links from one output
    can share pins: drop a pin on another pin of the same output and they join, the links running
    through it as a bundle. As in Blueprints, drag from a pin's nub (its right side) to an input
    for another link of the same signal, running through the pins up to it; drop a link from an
    output on a pin and every link through it is fed from that output instead (one undo step); drop
    an input's link end on a pin and that input takes the pin's signal. Delete takes a selected pin
    out (the link straightens there); Alt+click a link puts a pin there too. Pins are
    layout, as node positions are: nothing evaluates again (moving one is a layout undo step), and the groom file keeps
    them (the "pins" of its graph, kept by the core's rules in every host, graph_pins.h): the app draws and edits them the same way (there
    adding, removing, joining and feeding a pin are undo steps, as its backdrops are), and Blender
    shows them as its own reroute nodes.
  - **Refused links:** mismatched types and cycles are refused, with the reason in the status
    bar.
- **Toolbar:** the groom, **Add Node**, **Presets**, **Snap** (nodes and pins you move land on
  the grid's dots; remembered between sessions) and **Live** (with **Apply** while Live is
  off); the **...** menu holds Undo and Redo, Frame, Tidy Layout, Group into Compound (Ctrl+G), Ungroup
  Compound (Ctrl+Shift+G; also on a Compound's right-click menu and in its panel), Delete, Copy
  Graph and Paste Graph (also in the Presets menu: see Sharing a look as text), Units, Theme and
  Reload from Groom.
- **Nodes:** Add Node inserts after the selected node. Delete (the key) removes the selection.
  Tidy Layout re-arranges the graph. The canvas is open: pan (middle-drag or Alt+drag) and zoom (wheel) anywhere, past the nodes. A graph opens at a readable size: all of it when it fits, else Interpolate to Output (where look nodes go), or the output end. **Frame** (F) fits the selected nodes, or the whole graph; A fits everything, zooming out as far as it takes (only the opening view keeps a readable size).
- **Parameters:** the side panel edits the selected node, under its name, its type (in its
  category's color) and a line on what it does. Params read as words ("Guide radius"); the
  tooltip gives the param's name for scripts.
  - **Numbers:** each is one field with its name inside on the left and its value (and unit) on
    the right, filled by where the value sits in a soft range guessed from the default: 0–1 for
    fractions, or a round number above larger values. Drag across it to scrub (relative to where
    you pressed; **Shift** finer, **Ctrl** in steps of ten), or click it to type a value: a number
    or simple arithmetic (`0.5*2`, `1/3`, a comma as the decimal point). Enter, Tab or clicking
    away commits, Esc puts the old value back. With the field focused, Enter or F2 types and the
    arrow keys nudge it (Shift: ten steps).
  - **Stretching the range:** type a value outside the range and it stretches to reach it (a drag
    stays inside it). Right-click the field to fit, set or reset the range. Ranges set there are
    remembered per operator parameter across sessions.
  - **Dragging:** the groom updates live while you drag; releasing makes one undo step.
  - **Keys:** right-click a param > **Set Key**, or **S** with the mouse over it, keys it at the
    current frame. The first key links it to its own keyable attribute on the groom,
    `ctl_<node>_<param>` (the graph's `paramControls`; three channels for a vector, a color
    attribute for a color, a long with stepped keys for a switch), in one undo step, with no node
    on the canvas. Its field takes the Channel Box's colors (red: a key on this frame, pink:
    animated, yellow: driven by a Control node or a connection) and shows the value on each
    frame. An edit sets a key with Auto Key on, else the value until the time changes. **Delete
    Key**, **Remove Animation** (the value now back into the param) and **Select Attribute** are
    in the same menu. Params that set counts, segments, card topology or seeds can't be keyed
    (the schema's `animatable`: false). `groomlab.set_param_key`, `delete_param_key`,
    `remove_param_animation`, `param_key_state` by script.
  - **Mappable parameters:** the **Map** button beside the value switches it to a texture, a
    color set, a strand attribute, an expression or a **painted map** (a guide layer), and back. The yellow
    **Paint** chip at the row's end (as in the app), or right-click the name for **Paint**, offers On Guides / On Scalp Vertices / As Texture: a map of that kind, white, becomes the
    param's map source as every host links it (white = the value now, black = 0), and Groom Tools > Paint opens on
    it (the brush lowers the param, Ctrl raises it).
  - **Node buttons:** nodes that need something from the scene have it under their params:
    **Cards** (Show cards, Show textures, LOD, Bake Maps, Bake Scalp, Export Unreal Cards),
    **HairColor** (Create Hair Shader) and **Instance** (Prototype from Selection).
  - **Inputs:** the **Scalp** node shows the mesh it reads, with **Pick from Selection** (grow
    the groom on the selected mesh) and **Select**, and, for a moving scalp, the rest pose with
    **Set** and **Clear**. The **Guides** node shows the guides the groom has, with **Groups...** (the
    Groom Tools' Guide groups). Plumbing params (the Scalp input, the Guides input and hierarchy)
    stay hidden unless changed.
- **Adding nodes:** press Tab or right-click the canvas to search. Type part of a name
  or of what it does ("remap curve"), then Enter adds it there. Names come first, then a few
  search words ("symmetry" finds Mirror, "frizz" finds Noise), params ("density" finds Scatter),
  descriptions and the category; each result shows its category and a line on what it does. With
  one node selected, the new node is wired after it (as Add Node wires it). With no groom
  selected, Tab says to select one.
- **Linking:** drag from a port to a port. Over a port that can't take the link, a tooltip and
  the status line say why ("guides.guides gives Guides; scatter.scalp takes Mesh"); dropping it
  there changes nothing, a picked-up link stays where it was.
- **Header toggles:** every node header has two, as in Yeti. **Focus** (eye) shows the groom
  up to that node in the viewport, and **Bypass** (power, B) passes the node's input straight
  through; the node dims. Focus on a **Clump** draws its clump centers as dots on the scalp over
  its result (in the theme's `clumpCenters` color). Two node types have one more, left of the
  others: a **Clump**'s **Clump Colors** colors the strands by that node's clumps, and a
  **Braid**'s **Show Tubes** draws the braid's section tubes in the viewport
  ([braids](feathers-braids-scales.md#braids)); click again to turn either off. The tubes follow
  an edit of the Braid or of a node before it also while the hair is hidden or an earlier node is
  viewed. A param that a later version of a node's operator added (a Braid's `separate` and
  `inflate`, version 2) is left out of an older node's panel until **Upgrade**: it does nothing
  there. **Upgrade Nodes** (the **...** menu, Blender's and the app's **Edit** menu) upgrades every
  outdated node at once, those in the graph's compounds too, in one undo step; the look may change.
- **Color by Channel:** right-click a node giving strands or curves, **Color by Channel**, and
  pick one of the channels its last result carries (each marked per strand or per point: a
  Braid's `braidPress`, `braidTail`, `braidWoven`, a Clump's `clumpId`, HairColor's `colorR`...).
  The hair is colored by that channel as that node left it, blue at its least and red at its most,
  a point channel along each strand (the display's Attribute colors from `<channel>@<node>`, Min
  and Max set equal: fitted to the values; type a range to fix it). Pick it again for the colors
  as they were. Each point reads the node's value at the same distance from the root, so a Length
  or Resample after the node keeps it in place; a pattern finer than the final strands' points (a
  Resample to few segments) blurs, so **Focus** the node to see it on its own points. The list
  fills once an evaluation reached the node.
- **Live dragging:** every slider in the side panel (params and an Expression node's variables)
  shows the groom change while you drag; letting go makes one undo step.
- **Real units:** lengths, widths and densities show in real units (**...** > Units):
  lengths in cm by default (mm, m, in), widths in µm (mm, cm), density per cm² (mm², in²). Groom
  data stays in scene units, which are centimeters (Maya's API works in centimeters whatever the
  UI unit), so nothing is rescaled; map min/max and the Groom Tools' new-guide length follow too.
  `groomlab.units.set_unit("width", "um")` by script.
- **Curves:** ramp params (Clump profile, FieldRemap's curve and others) get a curve editor.
  - **Editing:** drag keys, click to add one, right-click a key to remove it, or right-click
    elsewhere for presets (rising, bell, tip only, flip and more).
  - **Sharing a curve:** expose a ramp param as an input and plug a **Curve** node into it, so
    one curve drives several nodes. The Curve node adds `interpolation` (smooth, ease or linear), `flip`, `min` and
    `max` (output = min + (max - min) x curve).
  - **Reshaping values:** a Curve plugged into FieldRemap's curve reshapes any field (noise, a
    texture, a painted map).
- **Keys on the selection:** Ctrl+C / Ctrl+V / Ctrl+D copy, paste and duplicate nodes,
  keeping the links between them.
  - **V:** views a node; the viewport shows its strands, while renders and exports still
    use the output (`viewNode`).
  - **B:** bypasses a node; it passes its input through, for a with/without comparison.
- **Node feedback:** a node that fails gets a red outline and a red "!" on its corner, with the
  error in its tooltip, and a red line under its header in the param panel when it is selected
  (in plain words). Each node's title row shows how long it took the last time it ran
  (`groomLabGraphStats`), beside the header toggles: grey, yellow from 10 ms. A yellow warning
  triangle there flags a Cards node whose baked maps are stale, and a node with a note (a Jiggle
  with no scalp motion to react to); hover the card for the text. A bypassed node is half
  transparent and its wires are dotted; a viewed node's eye is lit blue. `cmds.groomLabGraphStats(groom, points=True)` (`groomlab.viewport_points`)
  returns the points of the strands the viewport shows, to compare exports with.
- **Backdrops:** right-click a node and choose Add Backdrop Around Selection to frame nodes.
  Moving the backdrop (by its title bar) moves them, and double-clicking the title renames it; a
  drag on its body is a rubber band selecting the nodes on it. A node moved toward an edge grows
  the backdrop round it (graph_arrange.h grownBackdrop). The title bar's chevron, or **Fold** in
  its menu, folds it to its title bar ("collapsed": true): its nodes are hidden and the links into
  and out of them meet its edges. Backdrops are layout only.
- **Undo:** every graph edit is one undo step, layout too: a node move, a backdrop moved, resized
  or folded, a pin or portal moved, Align. Layout steps write the graph with nothing to evaluate.
- **By hand** (graph_arrange.h, the app's too): Shift+drag a node to move it with everything
  upstream (nodesWithUpstream), Ctrl+drag with everything downstream (nodesWithDownstream), neither
  through a portal's exit, the pins and dots between moved nodes carried too (carriedWith;
  Shift+click without a move adds it to the selection, Ctrl+click toggles it); Shift+drag from an output to pick up all its links and drop
  them on another output (GraphEdit::moveOutputLinks); Tab with a link selected adds the node into
  it; Ctrl+V pastes at the cursor; Ctrl+D's copies read what their nodes read
  (GraphEdit::duplicateNodes). **Align** (node menu, **...** menu): rows, columns, edges, centers,
  even spacing, Tidy Selection (L: tidyGraph). **Wire Style** (**...** menu, optionVar `groomLabGraphWireStyle`):
  Smooth, Square or Rounded. The node in Focus glows.
- **Round 2** (both hosts): Alt+drag duplicates (pan is the middle button); a chain drops on a wire as
  one (insertNodesOnLink); **.** pins the selected link; Shift+O and the Tab search's Backdrop add
  a backdrop, whose card edits its title, "description" and "fontSize"; a backdrop grows live while
  a node is dragged slowly past its edge and lets it go when dragged out fast (backdropKeeps); the
  bar after Presets has the wire style and Align buttons; a link dropped on the canvas opens the
  search, its node fed from that output.
- **Dots** (graph_portals.h addDot): the Tab search's Dot is a free dot; a link from an output
  dropped on it feeds it (feedDot); links drag out of a fed dot's nub (its entry's "links"); its
  card's Input Portal makes it an exit of another dot (joinPortal) or frees it (leavePortal).
- **Portals** (graph_portals.h, the graph's "portals", layout only): a link's menu > Teleport Link
  draws it through a named portal, an entry dot by its output and an exit dot by its input; drag
  from an exit's nub for another link of the signal; double-click renames; Delete removes an exit or
  (its entry) the portal.
- **Pass Through as Output** (an input port's menu): the node gets a `thru_<input>` output handing
  that input on ("passThrough" on the node; links reading it read what feeds the input when the
  graph loads: resolvePassThrough). The output's menu > Rename Output names it as shown
  ("passThroughNames" on the node, the spec output's "label"; GraphEdit::setPassThroughName);
  Move Output Up / Down reorders them (the "passThrough" list's order; GraphEdit::movePassThrough).
- **Round 4** (both hosts): Houdini's align gestures, A held and a node dragged from
  (graph_arrange.h alignGesture: A its chain, Shift+A the selection, Alt+A the selection spread
  evenly; across a row, up or down a column; live, one undo step; A tapped frames all); a
  backdrop carries the pins and dots on it and hides them folded (layoutOnBackdrop), is drawn over
  the links folded and as wide as its title; its card has color swatches (and any color) and a
  title-size slider.
- **Round 5** (both hosts): Shift+drag carries upstream and Ctrl+drag downstream (swapped);
  **L** is Tidy Layout (graph_arrange.h tidyGraph: the selected nodes, fewer than two the whole
  graph; columns by the longest path in, each card level with what feeds it; backdrops as groups
  laid out on themselves and moved as one card, a folded one as it is, one partly selected tidied
  in place; pins and dots carried; one undo step); a param's menu inside a compound has **Promote
  to Compound** (graph_controls.h promoteParam: the param shown on the compound you are in), each
  shown on the compound under a header named after its node (the definition's "exposeByNode").
- **Inside a compound:** double-click a Compound (or I) opens its graph to edit (ScopedModel: each
  edit written back with withCompoundGraph, its inputs following its Input nodes, one undo step);
  the path bar over the canvas, or U, goes back up.)
- **Sliders:** right-click one for Reset to Default.
- **Applying:** with **Live** on, each valid edit applies as one undo step. With it off, press
  Apply. An invalid graph (a missing input or no Output) is shown but never applied.
- **Layout storage:** node positions live in the groom's `graphUi` attribute, so moving nodes
  never re-evaluates the groom.

**Presets** are graph JSON files. The Graph Editor's **Presets** button lists them in a submenu
per category, each with its description as the tooltip; pick one to load it (with its layout
and backdrops), or save the graph (**Save as Preset...**); there is no preset item in the
GroomLab menu. They are found in `GROOMLAB_PRESET_PATH`, then the user folder (`<Maya app
dir>/groomlab/presets`, or `GROOMLAB_USER_PRESETS`), then the ones shipped with the module. Your
own presets (no category) sit at the menu's top level.

**Sharing a look as text.** **Presets** > **Copy Graph** (also in the **...** menu) puts the
groom's whole graph on the clipboard as JSON text, for a chat, a forum or a file:

- **The text is a preset:** what Save as Preset writes (`version`, `size`, `about` titled after
  the groom in the "Shared" category, `nodes`, `connections`, `output`, `backdrops`), plus
  `controls`: the values of the groom's `ctl_` attributes (`{"ctl_curls": 0.7, "ctl_color_dye":
  [0.5, 0.4, 0.3]}`). Keys do not travel. Saved as a `.json` file in a presets folder, it loads
  like any preset, its control values too.
- **Insert After Selected Node** (each preset's submenu, beside **Apply**) keeps the groom's graph
  and adds the preset's look to it: every node between the preset's sources and its Output becomes
  one Compound (named after the preset, fitted to this scalp) placed after the selected node, or
  before the Output when nothing is selected, fed by it and feeding what it fed; one undo step.
  The **Add-ons** presets (`wet`, `frizz`, `flyaways`, `cards_mid`, `gravity`, `two_tone_tips`, `lock_fuzz`) are small looks made
  for inserting; any preset inserts the same way (`groomlab_core.insert_preset_json`, the core's
  `insertPresetJson`). The Compound exposes the look's key params (the preset's `"exposed"`
  list, below), each with its inner param's range, unit and group, so it is tweaked, keyed and
  saved as one node.
- **Paste Graph** replaces the shown groom's graph with the clipboard's: lengths, widths,
  densities and keyed lengths fitted to this scalp, the layout and the control values set, one
  undo step. A ```` ```json ```` code block around the text is fine.
- **What did not travel** is listed in the status bar: painted maps, color sets, files (textures,
  Alembic paths) that do not exist here, Instance prototypes, colliders, guide groups and parts.
  Nodes reading them use their defaults until they exist.
- **Safety:** the text is parsed as JSON only and checked against the operators (unknown node
  types, params and links are refused, nothing changes, and the reason shows in the status bar).
  Text over 4 MB or graphs over 2,000 nodes are refused. File paths on other machines
  (`\\host\share`) are left out, so a pasted graph never makes Maya reach a stranger's server.

The shipped presets are a small core set of starting points and lessons: each is one good-looking
example of one technique, in a small graph whose node names say what they do. The hair presets are
made on a 20 cm head, the fur presets on a wolf-sized body (100 cm), the feather designs on a
2-unit bird; all fit any scalp (see Presets fit the scalp, under [Flow arrows](guides-and-brushes.md#flow-arrows-guideless-short-hair)). Their clumps are
sized in scene units (Clump's `size`, with `clumpBy` size, fitted like any length), so a whole body
gets more clumps of the same size than a head, not the same number stretched over it.

| Category | Preset | What it shows |
| --- | --- | --- |
| Hair | `hair_basics` | The chain every groom builds on: Scatter, Interpolate, Clump (picking its own centers by `size`), a little Noise, HairColor, Width, Resample |
| Hair | `cinematic_hair` | The hero showcase: big locks and finer clumps inside them (two Clump levels picking their own centers by `size`, the strands waved by a Noise before each Clump: `lockWave`, `clumpWave`), restrained noise, frizz on a few strands near the tips (a Noise named `frizzNoise`), a few flyaways, uneven lengths and widths, color variation |
| Hair | `curly` | Ringlets: small clumps curled together by Curl with `coherence` `clump`, a little frizz, the segments curls need |
| Hair | `coily` | Tight 4C coils: small clumps coiled together by Curl with `coherence` `clump`, each strand coiling on its own near the root (`lockAt`), coils changing hand (`switchbacks`) and strands skipping a turn (`skips`), frizz on many strands |
| Braids | `braids_basic` | Basic braids along paths you draw (the braids group): three-strand braids gathered from around each path's start, a hair tie near the end and a tuft below it, the hair in each section gathered into small locks by a Clump after the Braid (`within` `braidSection`, exposed as `lockStrength`), a little frizz. First in the Braids menu |
| Braids | `braids` | Box braids with no curves to draw: the Braid node picks its own paths, one per 2.6 cm of scalp (`region`, exposed as `braidSpacing`), every strand into the nearest, woven to a sealed end (`end` bound) |
| Braids | `braids_beaded` | Box braids with beads and cuffs near the tips: the Braid's `ties` tighten it (`cinch`) and its `ties` output feeds an Instance node's `along` input, the built-in `groomlab:bead` and `groomlab:cuff` round each tie (`fitWidth`) |
| Braids | `braids_curly_ends` | Box braids tied off near the end (`groomlab:hairTie`), the ends curling: a Curl's `radius` mapped by the Braid's per-point `braidTail` |
| Braids | `braids_free_ends` | Box braids that come undone below a hair tie (`end` free): the free ends gathered by a Clump and curled by a Curl, both mapped by `braidTail` |
| Braids | `braids_twists` | Two-strand twists all over the head: the Braid's `rope` style (`sections` 3 for three-strand twists) |
| Braids | `braids_and_tubes` | Braids among plain hair on root tubes: draw roots (Roots brush), select some tubes and **Make braid**. A Braid joining by tube (`join` tube) braids the marked tubes' hair (and the tubes under them), as wide as each tube (`tubeWidth`), tied and finished in a tuft; every other tube's hair stays as its tube shapes it. Two Clumps after the Braid: `hairClump` (affect `1 - $braidWoven`) for the plain tubes' hair, `braidClump` (affect `$braidWoven`, centers by `braidSection`) for the locks inside the braids |
| Braids | `braids_cornrows` | Cornrows along rows you draw (the braids group): `feed` picks the hair up into every crossing from its side, the rows parting halfway, hanging as braids past `feedUntil`, a bead at each end |
| Braids | `braids_french` | A French braid along one path you draw down the back: fed from both sides down the head, hanging free past `feedUntil`, a hair tie and a tuft at the end (`dutch` for a Dutch braid) |
| Braids | `braids_fishtail_ponytail` | A fishtail ponytail from one path you draw from its base: the hair within `region` sweeps over the scalp into it, a hair tie at the base and the end |
| Hair | `parted_style` | A part drawn with the Part tool: Interpolate and Clump respect it, the Part node opens it |
| Hair | `tube_locks` | Tubes: Interpolate with `fillTubes` and `tubeBlend` fills each guide's tube, a Clump with `followTubes` and soft clumps, light Noise, HairColor, tapered Width, Resample; place guides, shape their tubes with the Shape brush |
| Fur | `creature_fur` | Fur for a whole animal: laid by flow arrows (Flow, no guides), soft tufts about a centimetre across, lighter tips |
| Fur | `feathered_fur` | Stylized fur in soft feather-shaped tufts, one per guide: a Clump onto the guides (its distChannel clumpDist), laid flat, and a Length keeping 1 - clumpDist^2 of each strand, so each tuft ends in a rounded point |
| Fur | `agouti_fur` | The creature fur in wild-type banding: guard hairs dark, a pale band, a black tip, the bands wandering hair to hair over a plain undercoat (HairColor, then Bands with guard hairs) |
| Fur | `white_wool` | Dense, crimped white fleece in soft locks: a picked off-white (HairColor's `color` mode, so no pigment browns it), a little brightness variation, white tips |
| Fur | `flow_with_guides` | Flow fur and guided, clumped hair blended by a painted map (`guideAreas`, made black on apply: paint it white where the guides take over) |
| Feathers | `layered_feathers` | The contour design's feathers laid over one another like roof tiles and off the body (Plume) |
| Feathers | `hand_placed_feathers` | Flight feathers (hand-placed): one flight feather per guide of the `feathers` group, made empty on apply with the Draw tool drawing into it (`"requires": {"groups"}`), for wings and tails (see [Feathers](feathers-braids-scales.md#feathers)) |
| Feathers | `feathers_plain`, `feathers_contour`, `feathers_down`, `feathers_flight`, `feathers_afterfeather`, `feathers_barred` | The Feathers tool's designs, each the standard feather Compound with its own values (`feathers_plain`: the plain one the Feather Designer's + adds; see [Feathers](feathers-braids-scales.md#feathers); `feathers_barred`: [Color patterns](looks-and-maps.md#color-patterns)) |
| Feathers | `feathers_spotted`, `feathers_eye_spot`, `feathers_iridescent` | The barred design's other color patterns: pale spots on both vanes, a ringed eye spot that shimmers blue, a dark feather shimmering green to blue (stylized; see [Color patterns](looks-and-maps.md#color-patterns)) |
| Scales | `dragon_scales` | Scales laid out by strands: a Bend combs them down the body, Transform (`scale`, `scaleRandom`) and Width size them (bigger on the back), HairColor colors them (darker tips), a Scales node lays a built-in keeled plate on each root (shields on the belly), tiled and bent onto the skin |
| Scales | `scales_from_guides` | Scales pointed by guides (Interpolate): comb or brush the guides and the scales turn with them; a Bend lays them down the body until there are guides |
| Scales | `scales_from_flow` | Scales pointed by Flow, no guides: draw flow arrows and the scales follow |
| Scales | `voronoi_scales` | Voronoi cells (Scales `shape` `voronoi`) fitted tight over the skin, pointing nowhere, as on a lizard's head or a crocodile's back: gaps, thickness, round corners and bevelled tops; flow arrows lean their bulges, drawn parts border them |
| Scales | `swept_spikes` | Long, narrow plates in `follow` `strand`: spikes or quills based on the skin that bend along their guides' curves |
| Motion | `everyday_sim` | Shoulder-length hair whose guides go through Simulate (calm settings: some bend, damping, a soft root hold) before Interpolate |
| Motion | `wind_and_jiggle` | Wind and Jiggle after the look and before Collide: motion with no cache |
| Techniques | `expression_driven` | Expression nodes: longer hair at the crown with a keyable variable, harder clumps on long strands |
| Techniques | `painted_maps` | One color map packing three masks: R clumps, G frizz, B length (the map is made on apply) |
| Techniques | `blend_two_looks` | A Blend of two looks of the same strands, its `mix` driven by a Control (the keyable `ctl_curls`) |
| Techniques | `merge_layers` | Layers, compounds and switches: a sparse, longer layer grown from its own Scatter and waved by a Compound with exposed params (`wavyFrizz`), merged onto the base; a Switch (`pickLook`) picks the full look or a light one (a third of the base) |
| Techniques | `vine_leaves` | The Instance node: leaves bent along curling vines (`deform` `alongStrand`; stylized) |
| Techniques | `twigs` | Two Scatter Along nodes: twigs on crooked branches, sprigs on the twigs alone (the second one's `amount` reads the first one's group) |
| Techniques | `pine_needles` | Scatter Along: needles all round drooping branches, colored apart by their group (`affect` `$grown`) |
| Techniques | `tassel` | Scatter Along with `tMin` and `tMax` at 1: every thread grows at the cord's end |
| Techniques | `frayed_yarn` | Scatter Along on thick yarn: loose fibers, more toward the worn end (`densityProfile`) |
| Games | `game_cards` | A Cards node at the mid level of detail, ready to bake and export |
| Add-ons | `wet` | For inserting: a Wet node (small clumps near the root merging into bigger ones toward the tip) and a darker color, as hair just out of the water |
| Add-ons | `frizz` | For inserting: kinky noise on a share of the strands, growing toward the tips |
| Add-ons | `flyaways` | For inserting: a few strands leave the flow near the tip and stand out |
| Add-ons | `cards_mid` | For inserting before the Output: a Cards node at the mid level of detail |
| Add-ons | `gravity` | For inserting: strands hang under their weight, stiff at the root (a Collide after it keeps them off the scalp) |
| Add-ons | `two_tone_tips` | For inserting: a picked root color (a skin tone) blending to white tips, each strand a little lighter or darker and its tip starting at its own place |
| Add-ons | `lock_fuzz` | For inserting: fine short hairs standing off the strands along their length (Scatter Along; map `amount` to say where) |

A preset file is a graph plus a few optional fields of its own, none of which reach the groom's
graph:

```json
{
  "version": 1,
  "size": 20.0,
  "about": {"title": "Painted maps", "category": "Techniques",
            "description": "One plain sentence: what the look is."},
  "requires": {"maps": [{"name": "groomMasks", "kind": "vertices", "color": [1.0, 0.1, 1.0]}]},
  "exposed": [{"node": "clump", "param": "strength", "name": "clumpStrength"}, {"node": "width", "param": "width"}],
  "nodes": [...], "connections": [...], "output": "output",
  "backdrops": [{"title": "a: sleek", "x": 944, "y": -40, "w": 240, "h": 168, "color": [70, 90, 120]}]
}
```

`size` is the scalp size it was made on (for fitting); `about` is what the menu shows (the
categories, in order: `Hair`, `Fur`, `Feathers`, `Scales`, `Motion`, `Techniques`, `Games`, `Add-ons`); `requires` lists
painted maps the graph reads, made as `add_map` makes them when the groom has none of that name,
and (`"groups": [{"name": "feathers", "draw": true}]`) guide groups the graph reads, made empty
when missing; with `draw` the Graph Editor (the app, Blender) then picks the Draw tool drawing
into that group (`hand_placed_feathers`: every guide drawn is a feather; `presets.required_groups`,
`presets.draw_group`; the core's `presetRequiredGroups`);
`exposed` lists the params the Compound shows when the preset is inserted (Insert after selected
node): a look node and its param each, `name` optional (the param's name; node and param,
`clumpStrength`, when the Compound has that name already), entries naming a node outside the
look skipped. Without the list a default pick shows: one param per look node for up to six,
the nodes of the types Clump, Wet, Curl, Noise, Braid, Tangle, Flyaway, Gravity, Bend, Length,
HairColor and Width first, each node's first float or int param that is not advanced and holds
a plain number. Every shipped preset with a look lists its own (1 to 8);
`backdrops` frame parts of the graph in the editor. `presets.check(preset)` lists what does not
fit the operators (unknown node types or params, values of the wrong kind or not among a param's
choices, links to ports that do not exist): the plugin ignores unknown params, so a test runs it
on every shipped preset.

The same editing is available from Python:

```python
from groomlab import graph, presets

model = graph.GraphModel.from_groom(groom)
model.add_node("Curl", name="curl")
model.insert_between("length", "width", "curl")   # insert_before, insert_after, insert_on_link too: the core's, as in every host
model.set_param("curl", "radius", 0.08)
model.save(groom)                  # validates, then writes the graph (undoable)

presets.save_preset(groom, "my_look", about={"title": "My look", "category": "Hair",
                                             "description": "Wavy, for the lead."})
presets.apply_preset(other_groom, "my_look")   # the graph, its layout and the maps it reads: one undo step
presets.list_presets(details=True)            # [{"name", "title", "description", "category", "path"}]
presets.check(presets.read_preset("my_look")) # [] when every node and param fits the operators

text = groomlab.copy_graph_text(groom)        # Copy Graph: the look as preset JSON, with control values
report = groomlab.paste_graph_text(other_groom, text)  # Paste Graph: checked, fitted, one undo step
report["missing"]   # {"maps", "colorSets", "files", "meshes", "colliders", "groups", "parts"} this groom lacks
report["message"]   # the line the Graph Editor's status bar shows
```

`paste_graph_text` raises `ValueError` (nothing changed) for text that is not a GroomLab graph.
Its report also holds `"title"`, `"nodes"`, `"fit"` (the sizes fitted from and to, or None),
`"controls"` (the control attributes set), `"controlsSkipped"` (and why: keyed on this groom,
say) and `"removed"` (params naming files on other machines, left out).

`graph.OperatorCatalog.from_maya()` lists every operator with its inputs, outputs and parameter
specs (the `groomLabOperators` command returns the same as JSON: `"outputs"` lists every output
port, `"output"` is the first).

**Compound nodes.** A compound packages part of a graph as one node. Select nodes and press
Group in the editor, or in Python:

```python
name = model.collapse(["noise", "curl"])           # one Compound node in their place
model.expose(name, "amount", "noise.amplitude")    # an inner param on the compound
model.set_param(name, "amount", 0.08)
model.expand(name)                                 # back to the nodes, exposed values kept
```

- **Inputs and output:** sources outside the group become the compound's inputs (`Input` nodes
  inside; one per source node and output it is read from). The one node feeding the rest of the
  graph is its output: a compound has one output, that node's first (links inside it may read
  any output of an inner node).
- **Storage:** the definition is stored readably in the graph JSON, and compounds nest.
- **Caching:** the outer graph caches a compound as one node.
- **Reuse:** presets carry compounds, so a compound saved in a preset is reusable across grooms.
- **Repeat:** `repeat` (1-64) runs the subgraph that many passes, each pass taking the previous
  pass's output as the compound's first strands input (the other inputs stay): a `Noise ->
  Smooth` compound repeated 4 times builds up like an iterative relax. An inner `Input` node
  named `iteration` of type `Field` yields the pass index (0, 1, ...) as a field, so a param
  exposed as an input (through a `FieldRemap`, say) can vary from pass to pass. With `repeat` 1
  the compound is what it was.
