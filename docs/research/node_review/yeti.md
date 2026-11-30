# Yeti (Peregrine Labs, Maya) vs GroomLab: node-by-node competitive analysis

Date: 2026-11-30. Analyst: Yeti track (one of five). Independent: the first analysis's notes
(since merged into [node_review.md](../node_review.md)) were not read.

## 0. Sources and method

**Yeti side.** Yeti is not installed. Every page of https://docs.peregrinelabs.com was downloaded from
its `sitemap.xml` (73 pages: all 27 node pages under `/ref/nodes/`, the 6 sampler pages, Basics, Graph
Editor, Yeti node, Grooming, Grooming Context, Groom node, Guide Curves, Braids, Component Editing,
XGen, Simulation, Feathers, Pipeline/Unreal, Expression reference, release notes 3.5 to 5.3.1). Text
copies were working files (not kept). The current docs give parameter **names** and
descriptions but almost no numeric defaults; where a default is stated it is quoted, everything
else is marked "default not stated". `pgYetiCacheInfo --parameters <node> --detailed` would list
the real defaults (5.1.0 notes) but needs an install.

**GroomLab side.** `docs/reference/nodes.md` (rows cited as `nodes.md:<line>`), the ParamSpecs
(dumped through the built `groomlab_core` module, `operator_specs_json()`, Maya 2027 build of
2026-11-28; no operator source changed since, checked with `git log`), the kernels in
`engine/gpu/shaders/look.slang`, the 49 shipped presets in `engine/assets/presets/` (tallied by a
script: which nodes and params real looks set), and `docs/USER_GUIDE.md`. Param counts below are
"total / shown by default" (shown = not `.adv()`; `.when()` hides a few more conditionally).

**Inference marking.** "(inferred)" marks anything not read directly in a doc or code.

### Inventory at a glance

| | Yeti 5.3 | GroomLab 0.52 |
| --- | --- | --- |
| Graph nodes | 27 (Attribute, Bend, Blend, Clumping, Comb, Convert, Curl, Direction, Displacement, File, Group, Grow, Guide, Import, Instance, Merge, Motion, Plume, Reference, Resample, Resolve, Scatter, Scraggle, Shader, Switch, Transform, Width) | 77 visible operator types (80 registered; Compound, Input, Script hidden) |
| Field/sampler nodes | 6 samplers (Texture, Noise, Groom, Curve, Geometry, Expression) | 9 field nodes (Map, Control, Expression, FieldNoise, FieldRemap, FieldCombine, Layers, ColorLayers, Curve) |
| Maya-side objects | Yeti node, Groom node (brushes, painting, sim), Feather node, Braid node, guide-curve sets | One groom node; Groom Tools panel; graph holds everything else |
| Params | ~4 to 23 per node; every numeric param takes an SeExpr expression or a sampler | 750 total, 645 shown by default; mappable params take maps, attributes, expressions, field nodes |
| Hosts | Maya 2026/2027 only (5.3 dropped 2024/2025, Redshift and 3Delight) | Maya 2022-2027, Blender, standalone app, one engine |

---

## 1. Growth: Scalp / Scatter / Guides / Interpolate / Part

### Yeti equivalents
- **Import** (`Selection` default `*`, `Type` Geometry/Groom/Guides/Feather/Braid/XGen Interactive
  Groom). Objects found **by name only**; the docs warn that names change (Maya adds `Deformed`)
  and tell users to use wildcards (`*Head*`).
- **Scatter**: `Density Multiplier`, `Density` (0-1 keep probability, times a groom's `density`
  attribute), `Lock Density`, `Seed`, `Groom Attribute` (default `density`), `Source Objects`,
  `Face Set`, `Ignore Region of Interest`, `Base Density`/`Tip Density`, `Up Vector`, `Relax Steps`,
  `Obey Face Set`. 13 params.
- **Grow**: `Direction` (default `$N`), `Minimum Length`/`Maximum Length` (each fibre random between
  them), `Length Multiplier`, `Length Bias` (-1 short ... 1 long), `Segment Count`,
  `Inherit Attributes`. 7 params. A groom/guides on input 1 scales length only.
- **Comb** (`Weight`, `Weight Random`, `Spread`; 3 params) applies a **Groom**; **Guide** (`Weight`,
  `Max Clump Influences`, default 1 per 3.5 notes) applies guide curves, whose per-curve attributes
  are `Weight`, `Length Weight`, `Inner Radius`/`Outer Radius`, `Density`, `Base Attraction`/`Tip
  Attraction`, `Attraction Profile`, `Random Attraction`, `Twist`, `Random Twist`, `User Float/Vector`
  (+ set-level `Max Number Of Guide Influences`, `Step Size`, `Minimum Number Of Steps`, default 10).
- Groom node: `Radius Of Influence` (default 0 = unlimited), parting by painting masks named
  `part_*` per side plus `part_randomness`, or **Auto Parting** (`Auto Parting Threshold` angle,
  `Auto Parting Reference Position`).
- Render vs viewport: Yeti node `Viewport Density` (default 1) and `Render Density` (default 10).

### GroomLab
- Scalp (5 params, `subdivision` `matchRender`), Scatter 15/10 (`density` 80 per unit area,
  `randomness` 1 = white noise, 0 = blue noise, `layout` random/uvGrid, follicles), Guides (hierarchy,
  groups), Interpolate 19/12 (`smoothness`, `blend` directions, `followSurface`, `keepClearance`,
  `regionMap`, `fillTubes`, `limitDistance`...), Part 8/8 (`partsFrom` painted/auto, `width`,
  `splitAngle`). Default graph is built for you: Scalp -> Scatter -> Interpolate (<- Guides) ->
  Length -> Noise -> HairColor -> Width -> Resample -> Output, fitted to the scalp's size
  (USER_GUIDE.md:43-47). Preview = 10% of the render's own strands (USER_GUIDE.md:52-53).

### Usability
- **Steps to first groomed hair.** Yeti (from Basics, First Graph, Grooming): CRM -> GE -> Import ->
  Scatter -> Grow -> set Root (nothing shows until a Root is set) -> CRG -> Edit Groom -> Add tool ->
  Fill -> brush -> add groom to Yeti node's Input Grooms -> Import (Type Groom, type its name) ->
  Comb with 2 inputs -> Width -> assign shader; plus a Texture Reference Object by hand for any
  deforming mesh. About 8 nodes and 6 setup chores. GroomLab: Create Groom from Selection gives hair
  at once; Place guides; the rest is already in the graph; the rest mesh is connected automatically
  when the scalp is skinned (USER_GUIDE.md:56-58). GroomLab clearly ahead.
- **Stable clumps across densities.** Yeti's own docs: a clump input needs "a second Scatter node
  with a lower density and Lock Density turned on ... followed by a Grow node, and the same Comb"
  (Clumping page), i.e. 3 extra nodes, or clumps change between viewport and render. GroomLab's
  preview strands are the render's own and clump centers are picked locally on the rest scalp
  (nodes.md:44), so the viewport shows the render's clumps. GroomLab ahead.
- **Parting.** Yeti: paint one `part_` mask per side (2 attributes per part) or tune Auto Parting's
  threshold. GroomLab: draw the part line; or `partsFrom auto` with `splitAngle` 90
  (USER_GUIDE.md:224-239); regions by one color map. GroomLab ahead.
- **Scale.** Yeti widths and lengths are absolute scene units ("use Width Multiplier to scale
  them"); Motion needs `Scene Scale` 0.01 for cm. GroomLab fits every new node and preset to the
  scalp (USER_GUIDE.md:43-47, 298-299). GroomLab ahead.
- **Length variety.** Yeti Grow has Min/Max Length and `Length Bias`; GroomLab's Length only trims
  (`keep` <= 1, nodes.md:71: "Lengthening is Transform's scale"). A user looking for "longer" on the
  Length node is sent to Transform. Small Yeti advantage in discoverability.

### Simplicity
Yeti splits growth over 4 nodes (Scatter 13, Grow 7, Comb 3 or Guide 2 + 11 per-curve attributes),
GroomLab over 3 (Scatter 10 shown, Interpolate 12 shown, Guides 3 shown). Comparable counts; Yeti's
Comb is the simplest single node in either product, but Yeti hides the hard part (parting, influence
radius) in the Groom node's Attribute Editor.

### Physical accuracy
Neither scatters by real follicle structure by default; GroomLab has follicle grouping
(`follicles`, `follicleHairs` 2.5, `follicleRadius`), which real scalps show (1-4 hairs per follicular
unit). GroomLab Interpolate's `followSurface` (geodesic reach) and `keepClearance` (no strand into an
ear) model the skin; Yeti has `Radius Of Influence` and `Obey Surface Normal` in the brush only.

### Verdict
Usability GroomLab (auto graph, scale fitting, stable clumps, drawn parts). Simplicity even. Physical
GroomLab (follicles, clearance, geodesic reach). Yeti keeps one edge: Grow's min/max/bias length in
one place.

---

## 2. Clumping

### Yeti: Clumping
Inputs: fibres; optional clump fibres (needs rest positions, lengths, root IDs, strandu).
Params (docs): `Weight`, `Weight Random`, `Clump Weight Random`, `Clump Radius`, `Clump Selection`
(**By Fibre Length** default / Always / Within Radius), `Fly Away`, `Obey Parting` (default on);
Shape: `Attraction`, `Enable Opposing Attraction`, `Opposing Attraction`, `Flatness`, `Flatness
Random`, `Base Attraction`/`Tip Attraction`, `Attraction Bias`, `Twist`, `Twist Random`, `Rotation`
(-1..1 turns), `Rotation Random`; Geometry: `Length Handling` (Do Nothing / Conform If Longer),
`Maintain Length` (added 5.2.2), `Obey Weight`. Undocumented but in notes: `Retain Shape` (on by
default, 4.2.1), "volume preservation" (4.2.2), clump size as expression (4.0). Writes `clumpIndex`
(from 1; 0 = unclumped) and `clumpCount`. ~22 documented params. Stack several for big-to-small.
Numeric defaults not stated.

### GroomLab: Clump (nodes.md:44)
28 params / 21 shown: `strength` 0.7 (-1..1), `profile` (0 -> 0.5 at 0.4 -> 1), `centersFrom` pick /
inputPoints / inputCurves / upstreamClump / upstreamClumpCurves, `clumpBy` **count** (300) or size
(1.0), `randomness` 0.3, `pastTip` fit/extend, `flatness`, `flatAlong`, `volumize`,
`volumizeProfile`, `strengthRandom`, `strandStrengthRandom`, `copyAmount`, `repelRadius` (negative
strength repels), regions, tubes. Plus separate Twist (ropes), RestoreLength (length), Flyaway
(strays) nodes.

### Usability
- **Defaults vs real use.** 20 of the 23 Clump nodes in the shipped presets set `clumpBy` to
  `size` (sizes 0.5 to 2.4 on a 20-unit head), and 23/23 set their own `strength` and `profile`
  (preset tally). The default `count` 300 is not what the authors themselves use; Yeti's control is
  a size (`Clump Radius`). Default should be `size`.
- **Big-to-small chains.** Yeti: stack Clumping nodes, nothing else to set (each smaller clump
  may straddle a bigger one). GroomLab: wiring a Clump after a Clump sets `upstreamClump`
  automatically and keeps small clumps inside the big ones (USER_GUIDE.md:319-322). GroomLab ahead.
- **Strays.** Yeti has a `Fly Away` param on Clumping. GroomLab's doc suggests an expression,
  `rand(7) < 0.03 ? 0.2 : 1` on `strength` (nodes.md:44), or a separate Flyaway node. The expression
  route is an expert-only path for a very common need.
- **Keeping length.** Yeti: `Maintain Length` checkbox. GroomLab: add a RestoreLength node and wire
  the Clump's input to its `reference` (nodes.md:44, 83): one node plus a side wire.
- **Twist.** Yeti: `Twist`/`Twist Random` inside Clumping. GroomLab: a Twist node after (nodes.md:61).
- Feedback: GroomLab's Focus shows centers as dots, `strandColorMode clump`, node notes when inputs
  are ignored. Yeti: none documented for clumps (Draw Feedback is for Group only).

### Simplicity
Yeti: one node does pull, strays, twist, flatten, length handling (~22 params). GroomLab: Clump (21
shown) + Twist (3) + RestoreLength (2) + Flyaway (7) for the same set. GroomLab's `centersFrom` has
five modes, two of them (`upstreamClumpCurves`, `inputPoints` vs `inputCurves`) needing the docs to
tell apart; Yeti has two (input or not). Yeti simpler on this family.

### Physical accuracy
- GroomLab's pull is a straight blend of each point toward the center's point,
  `moved = p + (at - p) * w` (look.slang:2729); segment lengths are put back only in repel mode
  (look.slang:2733-2739). With `pastTip fit` a strand takes the axis's length "as much as it clumps"
  (nodes.md:44): a short hair in a long clump is stretched toward the clump's length. Real hair does
  not stretch; Yeti now offers `Maintain Length` in the node.
- Clump thickness: GroomLab's `volumize` gathers into a round lock of a set radius, strands keeping
  their place around it so none cross (look.slang:2667-2689); without it strands converge to a line at
  w = 1. Yeti claims volume preservation in its "Volumetric model" (4.0.0, 4.2.2 notes) but documents
  no thickness param (inferred: thickness follows Attraction).
- Wet-hair clumping: GroomLab's Wet node is the physical model (Bico et al. 2004 elastocapillary
  coalescence, nested levels from root to tip, nodes.md:51). Yeti has nothing comparable.

### Verdict
Usability: GroomLab (stable centers, automatic nesting, regions, repel) except for strays and
length, where Yeti has one checkbox each. Simplicity: Yeti. Physical: GroomLab for structure (nested,
wet, volumize, never across parts), Yeti for length preservation (one toggle; GroomLab needs a node).

---

## 3. Curl / Noise / Frizz / Flyaway / Twist

### Yeti
- **Curl**: `Curl`, `Curl Random`, `Phase Random`, `Root Curl`/`Tip Curl`, `Length` (length of a turn),
  `Length Random`, `U Scale`/`V Scale` (elliptical cross-section), `Maintain Length`, `Up Vector`
  (default Y). 11 params. Docs: "Where the fibres point straight along the Up Vector ... the curls can
  twist unpredictably, so set it to a direction that varies over the surface, such as a vector
  attribute."
- **Scraggle**: `Scraggle`, `Scraggle Multiplier`, `Scraggle Random`, `Root Scraggle`/`Tip Scraggle`,
  `Scraggle Frequency`, `Scraggle Shift`, `Maintain Length` (**on by default**), `Space` Length /
  Parameter, `Distribution` **Random** (default) / Uniform, `Percentage`. 11 params.
- Strays: Clumping's `Fly Away`. Twist: Clumping's `Twist`, guide-curve `Twist`.

### GroomLab
- **Curl** 18/11 (nodes.md:46): `shape` helix/wave/zigzag/coil, `radius` 0.5, `frequency` 0.4
  turns per unit, `frequencyProfile`, `randomness` 0.3, `spacingRandom`, `profile`, `coilWidths` 3,
  `phase`, `phaseRandom` 1, `coherence` strand/clump, `weight` (ringlets stretched by the hair hanging
  below), `tolerance`, `maxSegments`. Built on a smooth axis in rotation-minimizing frames seeded by
  the scalp normal (look.slang:2979-3001): no up vector, no pole flips, same curl at any point count.
- **Noise** 9/7 (nodes.md:45): `amplitude` 0.2, `frequency` 3, `octaves` 1, `space` strand/world,
  `fraction`, `mode` smooth/kinky.
- **Flyaway** 8/7 (nodes.md:48), **Twist** 4/3 (nodes.md:61), **Spectrum** 8/8 (nodes.md:47: take
  frizz out and keep curls), **Static** 4/4 (nodes.md:49), **Tangle** 10/8 (nodes.md:50).

### Usability
- Curl: GroomLab needs no up-vector expression (Yeti's documented pain), never aliases (adds points by
  `tolerance`; Yeti says "add points [with Resample] before nodes such as Curl and Scraggle"), and has
  presets (`curly`). GroomLab ahead.
- Coily hair: GroomLab's `coil` reads strand widths ("put a Width before it"); Yeti has no coil mode
  (inferred: achieved with a short `Length` and small scales).
- Frizz: Yeti has a dedicated node with `Percentage`; GroomLab's frizz is Noise with `fraction` and
  high `frequency` (the `frizz` preset). Equal, but the word "frizz" only finds Noise via Tab search
  (USER_GUIDE.md:293-294).

### Simplicity
Curl: Yeti 11 vs GroomLab 11 shown (18 total). Noise vs Scraggle: GroomLab 7 shown vs 11. GroomLab
has more nodes in the family (Noise, Curl, Flyaway, Twist, Spectrum, Static, Tangle) with overlap:
Noise `kinky` and Curl `zigzag` both make kinks; Noise frizz and Flyaway both make strays. Yeti has 2
nodes. Even, with a naming-overlap cost on GroomLab's side.

### Physical accuracy
- **Curl lengthens strands.** Each point is moved by an offset around the axis,
  `loadPoint(...) + curlOffset(...)` (look.slang:3927-3930; description look.slang:2981-2987), and no
  step restores segment lengths (curl_op.cpp has no length handling). A helix of radius r at f turns
  per unit is `sqrt(1 + (2 pi r f)^2)` times as long as its axis: at the defaults (0.5, 0.4) about
  **1.6x**, at the `curly` preset (0.45, 0.4) about **1.5x** (computed from the formula, not
  measured). Real hair keeps its length, so curling shortens its reach (a ringlet hangs much
  shorter than the straight hair). Yeti's Curl has `Maintain Length`. GroomLab already keeps a turn's
  wire length inside its `weight` stretch (look.slang:3017-3019) and keeps length in Spectrum
  (nodes.md:47), so the method exists.
- **Noise adds length** too: `moved = v + vectorNoise(...) * a` (look.slang:2873). Small for waves,
  ~10% for frizz (amplitude 0.12 over a 1.5-unit wavelength, inferred from the slope). Yeti's
  Scraggle keeps length by default.
- GroomLab ahead on everything else: weighted ringlets (load-dependent pitch), coherent clump curls,
  coils by strand width, Static as an electrostatic solve, Tangle.

### Verdict
Usability GroomLab. Simplicity even (fewer params per node in GroomLab, fewer nodes in Yeti).
Physical: GroomLab's models are richer, but **Yeti wins on the basic invariant (length kept)** in
Curl and Scraggle. Fixing that would make GroomLab ahead on all three axes.

---

## 4. Length / Width / Cut / Resample / Smooth

### Yeti
- Length: Grow (min/max/multiplier/bias), Attribute `Set Length`/`Length Value` (5.0), groom `length`
  attribute painting, Trim brush, groom `Strand Length`. No trim node in the graph (inferred from the
  node list: none).
- **Width**: `Width` (at the root), `Width Multiplier`, `Width Random`, `Base Width`/`Tip Width`,
  `Base Parameter`/`Tip Parameter`, `Minimum Width`. 8 params. "Without one, the renderer uses a
  small default width." Scene units.
- **Resample**: `Resample By` Count / Min Segment Length, `Segment Count`, `Min Segment Length`,
  `Interpolation Type` Spline/Linear. 4 params.
- Smooth: Resolve's `Smooth`/`Smooth Radius` (neighbour directions), groom Smooth brush.

### GroomLab
Length 5/4 (`keep`, `fraction`, `randomness`), Width 5/4 (`width` 0.007, `profile` linear 1 -> 0.3,
`randomness`), Resample 8/8, Subdivide 3/3, Smooth 4/4 (`scale` 0.09 of length, arc-length window),
RestoreLength 2/2, MeshCut 3/3 (cut by a mesh hull: haircut shapes), Cull 2/1.

### Usability
- Width: GroomLab's default **profile tapers linearly over the whole length**
  (shape_ops.cpp:242), but **all 32 Width nodes in the presets override the profile**, mostly to a
  late taper (`[0,1],[0.75,0.75],[1,0.25]` or `[0,1],[0.6,0.85],[1,0.08]`). The default is the
  thing every author fixes first. Yeti's Base/Tip Parameter express "taper only in the last part"
  directly.
- Width in GroomLab is fitted to scalp size; Yeti's needs a multiplier per scene. GroomLab ahead.
- MeshCut (haircut by a hull mesh) has no Yeti node (Resolve pushes out, does not cut). GroomLab
  ahead.

### Simplicity
Width: GroomLab 4 shown vs 8. Resample: Yeti 4 vs GroomLab 8 (braid-specific params). Even.

### Physical accuracy
Real uncut hair keeps nearly its full diameter until a short tapered tip; cut hair is blunt.
GroomLab's default (65% of the root width at mid-length) is not realistic; the presets are. Yeti's
`Minimum Width` keeps tips from going sub-pixel; GroomLab handles that at display
(`displayWidthCoverage`, USER_GUIDE.md:538-540) but not in the data. Smooth in GroomLab keeps lengths
and is resolution-independent (nodes.md:64). GroomLab ahead except for the default taper.

### Verdict
Usability GroomLab (fitting, MeshCut) once the Width default is fixed. Simplicity even. Physical
GroomLab (length-kept Smooth, RestoreLength), with the Width default the one lapse.

---

## 5. Direction / Bend / Gravity / Collide / Wind / Jiggle / Simulate

### Yeti
- **Direction**: `Weight`, `Random`, `Roll` (-1..1 = 90 degrees), `Inclination` (-1..1), `Normal`
  (default `$N`), `Up Vector` (default Y). 6 params.
- **Bend**: `Bend`, `Randomize`, `Direction` (-1..1), `Start`/`End`, `Normal` (`$N`), `Up Vector` (Y).
  7 params. Described as "like hair bending under its own weight". Per-vertex evaluation (5.0.5).
- **No gravity node.** Gravity exists only in the groom simulation (`Gravity`, `Gravity Direction`).
- **Resolve** (5.2): `Collide`, `Iterations`, `Falloff`, `Falloff Power`, `Smooth`, `Smooth Radius`.
- **Motion**: `Motion`, `Time` (default `$time / 24`; "Change 24 to your scene's frame rate"),
  `Scene Scale` (default 0.01), wind `Wind`, `Direction`, `Scale`, `Spread`, `Fall Off`. 8 params.
- **Simulation** (on the Groom node's strands): `Start Frame`, `Frames Per Second`, `Iterations`,
  `Gravity`, `Gravity Direction`, `Damping`, `Mass`, `Stiffness`, `Root Stiffness`/`Tip Stiffness`,
  `Rest Influence`, Density Gradient `Weight`/`Radius`; per-collider `Collision Friction`/`Collision
  Offset`; Maya fields; painted `sim_simulate`, `sim_mass`, `sim_stiffness`. ~14 params. "By default,
  a groom doesn't collide with any objects in the scene, not even the surface its strands grow from."
  Must play every frame. Corrective grooms layered over the result.

### GroomLab
Direction 9/8, Bend 8/7, Gravity 5/5, Displace 5/5, Collide 6/4, SelfCollide 9/9, Wind 12/11 (gusts,
turbulence, seamless loop), Jiggle 9/8 (no cache), SkinResponse 10/8, DriveGuides 3/3, Simulate 39/34
(5 more hidden unless `water`).

### Usability
- Yeti's Motion needs two expressions edited for frame rate and units by hand; GroomLab's Wind and
  Jiggle are fitted and frame-rate aware, loop for game idles (USER_GUIDE.md:659-662). GroomLab ahead.
- Yeti's simulation collides with nothing until colliders are added; GroomLab's Simulate collides
  with the scalp by default (`collideScalp` true), starts settled with `groomedUnderGravity` preload,
  has `preroll`, bakes per node, runs in every host. GroomLab ahead.
- Rigged hair: GroomLab DriveGuides (guides bound to rigged curves, sim on top). Yeti: guide curves
  can be rigged directly (they are Maya curves) but then are not groom strands and cannot be brushed
  or simulated with the groom (inferred from Guide Curves page). Even to slight GroomLab.
- Gravity without a sim: GroomLab has a Gravity node; Yeti only Bend.

### Simplicity
Simulate: GroomLab 34 shown (29 with water off) vs Yeti ~14. Wind 11 vs 8. Direction 8 vs 6. Yeti
simpler. GroomLab's extra sim params are real features (water, rain, wetness, drag, inertia,
repulsion, volume, wind) but most artists touch 4-6 (the `everyday_sim` preset sets 6: bend,
damping, drag, collisionOffset, friction, rootStiffnessProfile).

### Physical accuracy
- **Gravity is length-normalized.** In GravityCS the load and the step are both divided by the
  strand's total length: `load = (total - arc) / total`, `share = 1 - exp(-amount * 8 * (1 - stiff) *
  load * len / total)` (look.slang:4423-4426; doc deform_ops.cpp:357 "The rate is per unit of the
  strand's length"). So a 1 cm whisker and a 40 cm strand hang to the **same shape** at the same
  strength. A real hair is a cantilever under its own weight: its droop grows with the
  bending number `rho g A L^3 / (E I)`, i.e. with the cube of its length, which is why short fur stands
  and long hair hangs on the same animal. Today that needs an expression on `strength`. Yeti's Bend is
  equally length-blind, and has no gravity node at all, so this is not a gap versus Yeti, but it is
  the obvious next step to be clearly "physically accurate" here.
- Gravity's `stiffness` 1.0 default is not stiff: the profile is 0.5 over the body
  (`stiffnessProfile [[0,1],[0.25,0.5],[1,0.5]]`, deform_ops.cpp:376-380). The number reads wrong.
- deform_ops.cpp:360 says Gravity copies "the behaviour artists know from Yeti's and Ornatrix's
  gravity nodes"; Yeti's current reference has no gravity node (Bend is its nearest). Comment/doc
  accuracy only.
- Simulation model: GroomLab documents XPBD Cosserat rods with stretch-shear and bend-twist
  constraints solved directly per guide, follow-the-leader inextensibility, SDF collisions with
  friction (engine/core/include/groomlab/simulation.h:14-42). Yeti documents iterations of "internal
  constraints", stiffness, root/tip stiffness, rest influence and a density-gradient field for volume
  (model not named; inferred PBD-like). GroomLab models twist and keeps length exactly; Yeti
  documents neither.
- Collide: GroomLab's `softness` bends strands onto a surface before contact (nodes.md:77); Yeti's
  Resolve pushes out with a falloff. SelfCollide (static incompressibility solve, nodes.md:78) has no
  Yeti counterpart outside the sim's density gradient.

### Verdict
Usability GroomLab. Simplicity Yeti (smaller sim and wind panels). Physical GroomLab (rods,
twist, inextensible, static gravity, self-collision), with length-scaled gravity as the remaining
gap to real physics.

---

## 6. Braids, wet, color, cards / game export

### Yeti
- **Braid** is a Maya node, not a graph node: `Diameter`, `Density`, `Step Size`, `Length
  Variation`, `Phase`, `Profile` ramp, `Rotation` ramp, `Width`, `Width Ramp`, `Seed`, `Up Vector`.
  To render: add as input object -> Import (Type Braid) -> **Convert** (Braids to Fibres, mesh on
  input 1) -> Root. One weave (no style choice documented); "Save Guides Rest Position" needed for
  animation. 5.3 changed braid density by pi (looks change on upgrade).
- **Wet**: nothing (Clumping flatness, opposing attraction).
- **Color**: Shader node passes `diffuse_color` (per point), `hsv_adjust`, `max_hue_shift`,
  `max_sat_shift`, `max_val_shift`, `occlusion_color`, `base_opacity`/`tip_opacity`, `Ks`,
  `specular_color`, each behind a toggle; "your shader needs to read the values ... with a user data
  node". Viewport hair shader: `Melanin`, `Melanin Redness`, `Roughness`, `Specular Intensity`, `IOR`
  (viewport only).
- **Games**: Unreal Alembic export (`width`, `groom_root_uv`, `groom_id`, `groom_group_id`,
  `groom_guide`, `diffuseColor -> groom_color`), Live ABC. No cards.

### GroomLab
Braid 28/26 in the graph (three, four, five, fishtail, rope, cornrow; feed; ties; free ends; sections
pressed against each other; box braids with no curves; nodes.md:62), Bun, FollowGuides; Wet 7/5
(nodes.md:51); HairColor 24/20 (melanin/redness/dye, `aiStandardHair`-consistent mapping, greys, tip
color, clump-shared variation, highlight), Bands, FeatherColor, RenderData; Cards 44/25 with atlas
bake; Unreal, glTF, FBX, USD exports.

### Usability
Braids: Yeti 4 steps through 3 objects; GroomLab one call or menu item (USER_GUIDE.md:519-524),
presets for 10 styles. Color: Yeti needs a user-data shading network per renderer; GroomLab's
HairColor renders the same in viewport, Arnold, RenderMan, Blender, Unreal, and Create Hair Shader
builds the network. Cards: Yeti has none. GroomLab ahead on all.

### Simplicity
Yeti Braid ~11 attributes vs GroomLab Braid 26 shown; Yeti's Shader 9 toggled values vs HairColor 20
shown. Yeti simpler per object, but needs more objects and a shader graph to get the same result.

### Physical accuracy
GroomLab: melanin absorption (Chiang et al. 2016 mapping, nodes.md:52), elastocapillary wet clumping
(Bico 2004), braid sections as non-intersecting pressed tubes (nodes.md:62 version 2). Yeti: a color
attribute and a viewport-only melanin. GroomLab ahead.

### Verdict
GroomLab ahead on usability and physics; Yeti simpler per node but not per result.

---

## 7. Brushes and guide tools (high level)

### Yeti (Grooming Context)
Populate: Add, Delete, Scatter (spray). Comb: Comb, Direction, Straighten, Smooth, Lift, Move, Scale,
Clump, Twist, Tangent. Sculpt: Sculpt (screen-space push), Trim. Workflow: Fill, Deselect All, Invert
Selection, Mirror (Selected) Strands, Undo/Redo; `Update Frequency` Always / On Release. Brush
settings: `Strength`, `Radius`, `Softness`, `Randomness` (5.0), `Base Strength`/`Tip Strength`,
`U/V Tangent Weight`, `Mirror Axis`, `Sculpt Mirror Style`, `Obey Surface Normal`, `Disable Surface
Collision`, `Draw Ghost Strands`, Falloff curve (root to tip, default weak at root). Hotkeys B, M,
[ ], C (lock end points), Shift invert, Ctrl+C/V copy-paste strands (5.3). Attribute painting: Paint,
Increase, Decrease, Smooth, **Randomize**, **Sample**; heat-map display; texture import/export,
**Export Direction** to texture. Component editing with Maya soft selection; Shift drag edits length.
Corrective grooms and deformation layers with painted `layer_mask` / `corrective_weight`.

### GroomLab
Place, Draw, Roots, Part, Flow, Comb (Stretch), Slide, Smooth (Curve/Length/Shape/All, Straighten),
Lift, Swing, Attract, Tube (width/flatness/twist), Cut, Length, Length Keys, Erase, Paint, Select,
Freeze; clone (copy-paste with spin); guide hierarchy (primaries/children), solo/freeze/hide, radial
menu, symmetry by world X or topology, SculptGuides (non-destructive, survives upstream edits),
SculptStrands (brush the final strands), correctives with Fix Frame, photo alignment, transfer to a
new head with markers (USER_GUIDE.md:79-279, 603-645).

### Verdict
Usability GroomLab (hierarchy, freeze/solo, topology symmetry, procedural sculpt layers, photo
reference, transfer). Yeti has three small brush features GroomLab lacks or hides: paint
**Randomize** and **Sample** (eyedropper), and a per-brush **Randomness** (stroke jitter per strand,
5.0). Simplicity: Yeti's 17 tools vs GroomLab's ~20 plus modes: even. Physics: Yeti relaxes segments
and keeps length while brushing; GroomLab Comb pins roots and has Stretch as an opt-in (equal).

---

## 8. Scoreboard

| Family | Usability | Simplicity | Physical accuracy |
| --- | --- | --- | --- |
| Growth (scatter, guides, interpolate, parts) | GroomLab | Even | GroomLab |
| Clumping | GroomLab (Yeti: strays, length one click) | Yeti | GroomLab structure; Yeti length |
| Curl / noise / frizz / strays / twist | GroomLab | Even | Mixed: GroomLab richer, **Yeti keeps length** |
| Length / width / resample / smooth | GroomLab (bad Width default) | Even | GroomLab (bad Width default) |
| Direction / bend / gravity / collide / motion / sim | GroomLab | Yeti | GroomLab (gravity not length-scaled) |
| Braids / wet / color / cards | GroomLab | Yeti per node | GroomLab |
| Brushes and guide tools | GroomLab | Even | Even |

The pattern: GroomLab wins usability and physics nearly everywhere; Yeti wins simplicity by having
a third of the node count and smaller panels, and wins one physical invariant (length kept by
default in Curl and Scraggle, available in Clumping) that GroomLab leaves to a separate node.

---

## (a) What Yeti has that GroomLab lacks

1. **Maintain Length inside Curl, Scraggle (default on) and Clumping.** GroomLab: Curl and Noise
   never restore lengths (look.slang:3927-3930, 2873); Clump only when repelling (look.slang:2729,
   2733-2739); the doc route is a RestoreLength node with a reference wire.
2. **Geometry sampler**: any param driven by distance, closest point, closest normal, face index or a
   vertex attribute of another mesh (shorten or flatten fur under a strap, near a collar). GroomLab's
   expression variables (`engine/core/src/expression.cpp:46-50`) have no mesh-distance variable;
   Collide and MeshCut act on shape only.
3. **Group by mesh** (`Mode` Bounding Object: inside/below, outside/above, close to surface within
   `Distance From Surface`, animated). GroomLab Group `by`: sphere, box, map, guideGroup only.
4. **Fly Away inside Clumping** (a share of strands left out of clumps). GroomLab: an expression or a
   separate Flyaway node.
5. **Elliptical curls** (`U Scale`/`V Scale`): GroomLab has helix (round) or wave (flat), nothing
   between (inferred: no aspect param in Curl's 18).
6. **Width's `Minimum Width`** and Base/Tip Parameter (taper limited to a span). GroomLab's ramp can
   express the span; no minimum.
7. **Grow's `Length Bias`** and min/max random length in one place; GroomLab's Length only trims.
8. **Attribute paint Randomize and Sample**; brush **Randomness** per stroke.
9. **Maya dynamic fields** acting on the simulation (GroomLab has its own wind/water; no host fields,
   inferred from motion docs).
10. **Region of Interest** box limiting evaluation (low value given GroomLab's speed: 100k strands in
    under 0.1 s, USER_GUIDE.md:76-77).
11. **XGen Interactive Groom import** live in the graph and "Convert XGen to Groom". GroomLab reads XGen
    only through Alembic curves (USER_GUIDE.md:607) (inferred: no live XGen description import).
12. **Export Direction to texture** from a groom (flow map for other tools) (inferred missing; not
    found in GroomLab docs).

## (b) What GroomLab has that Yeti lacks

- Static shaping physics: **Gravity** node, **SelfCollide** (incompressible packing), **Collide** with
  softness, **Static** (electrostatics solve), **Wet** (elastocapillary nesting), **Tangle**,
  **Spectrum** (band-wise shape equalizer, length kept).
- Look nodes: **Twist** with axes input, coil curls by strand width, weighted ringlets, curl by
  clump, **Flyaway**, **Bun**, braids in the graph with 6 styles, feed, ties, free ends, section
  pressing; **Scales**; feathers grown procedurally (**Propagate**) and **FeatherColor**.
- Color: physically based **HairColor** (melanin/redness/dye, greys, tip, clump-shared variation,
  highlight), **Bands**, iridescence, consistent across every renderer and game export.
- Games: **Cards** with atlas bake, LOD presets, Unreal/glTF/FBX/USD.
- Grooming: guide hierarchy, drawn parts and Part node, Flow arrows, tubes and root tubes, regions,
  **SculptGuides** and **SculptStrands** (procedural brush layers), photo alignment, groom transfer
  with markers, topology symmetry, Mirror node, MeshCut.
- Motion: Cosserat-rod simulation in every host, water/rain/wetness, gravity preload, DriveGuides
  (rigged hair), cache-free Wind (looping) and Jiggle, SkinResponse.
- Workflow: scale fitting of nodes and presets, preview = the render's own strands (stable clumps),
  GPU preview while dragging, Debug node, node notes, Maya + Blender + standalone, free.

## (c) Ranked changes for GroomLab

Ranked by (impact on the three axes) x (how often it bites) / cost.

1. **Fix: Curl keeps each strand's length** (physics, high). Today a default Curl makes strands about
   1.6x longer and the `curly` preset about 1.5x (helix factor `sqrt(1 + (2 pi r f)^2)`;
   look.slang:2981-2987, 3927-3930). Add `keepLength` (default on for new nodes, off for saved
   ones via `ParamSpec::formerDefault`, the pattern Blend's `keepLength` and Noise's `octaves` already
   use, look_ops.cpp:3100, 2393): lay the curl along the strand's own arc length and shorten the axis
   so the wire length equals the strand's (the `weight` code already keeps a turn's wire length,
   look.slang:3017-3019). Evidence vs Yeti: Curl `Maintain Length`. Real curly hair hangs far shorter
   than straight hair of the same length; this is the first thing a groomer notices when matching a
   photo.
2. **Fix: gravity that depends on length** (physics + usability, high). GravityCS normalizes load and
   step by the strand's length (look.slang:4423-4426), so short and long hair droop alike. Make the
   bending scale with `(L / Lref)^3` (cantilever under self-weight), `Lref` fitted to the scalp like
   other lengths (or `strength` defined at a reference length). One Gravity then lets short fur
   stand and long hair hang on the same groom, with no expression. Also make the `stiffness` number
   honest (default 1 is not stiff: profile 0.5 over the body, deform_ops.cpp:376-380) and drop
   "Yeti's gravity node" from deform_ops.cpp:360 (Yeti has none; Bend is its nearest).
3. **Simplify: Clump `clumpBy` default `size`** (usability, high, trivial). 20 of 23 preset Clumps set
   it (preset tally); Yeti's control is a radius; size gives the same clumps on a head and a body.
   Keep `count` for saved nodes via `formerDefault`.
4. **Simplify: Width default profile = a tip taper** (physics + usability, high, trivial). Default is
   linear 1 -> 0.3 (shape_ops.cpp:242); all 32 preset Width nodes replace it, mostly with
   `[0,1],[0.75,0.75],[1,0.25]`. Real hair keeps its diameter until the tip.
5. **Fix: Clump `keepLength`** (physics, medium). The pull is a point blend (look.slang:2729) and
   `pastTip fit` stretches short strands toward the clump's length (nodes.md:44). Offer the repel
   path's per-segment length restore (look.slang:2733-2739) as a checkbox instead of RestoreLength +
   a reference wire (nodes.md:83). Yeti: Clumping `Maintain Length` (5.2.2).
6. **Fix: Noise `keepLength`** (physics, medium-low). Point offsets add length
   (look.slang:2873), about 10% for frizz settings. Yeti's Scraggle keeps length by default. Same
   restore as 5; could share one helper with 1 and 5.
7. **Add: mesh-distance fields** (usability, medium). A `meshDistance("collider")` expression function
   or a Field node reading a ColliderMesh/Scalp: distance, closest normal. Drives Length, Clump
   strength, Bend near straps and collars. Yeti: Geometry sampler (5.2). Reuses the signed distance
   fields Collide already keeps (nodes.md:77).
8. **Simplify: strays in Clump** (usability, medium). Replace the documented expression
   `rand(7) < 0.03 ? 0.2 : 1` (nodes.md:44) with a `strays` share (strands that keep a low pull),
   by ID and seed. Yeti: Clumping `Fly Away`.
9. **Add: Group by mesh** (usability, medium-low). `by mesh`: inside / outside / near a ColliderMesh,
   following an animated mesh. Yeti: Group Bounding Object. Shares 7's distance field.
10. **Simplify: Simulate panel** (simplicity, medium-low). 34 shown params vs Yeti's ~14; `everyday_sim`
    touches 6. Group wind (4 params) behind `windSpeed > 0` or a Wind section collapsed by default,
    move `dryTime`/`wetWeight` under the water/rain condition, keep stiffness, damping, drag, gravity,
    root stiffness, collision and start frame up top.
11. **Usability: Length can lengthen** (low). `keep` above 1 extends along the tip's direction, or
    the node's tooltip/Tab search points "longer" at Transform `scale`. Yeti: Grow Length Multiplier,
    Attribute Set Length.
12. **Add: paint Randomize and Sample** (low). Two paint modes beside replace/add/subtract/min/max
    (guides-and-brushes.md:216). Yeti has both.
13. **Add: Curl aspect** (low). One `aspect` (0 wave ... 1 helix) replaces nothing and covers Yeti's
    U/V Scale; it would also merge `wave` into `helix` conceptually.

Not recommended: copying Yeti's Region of Interest (GroomLab's speed and GPU preview remove the
need), the Shader node's pass-through attributes (HairColor already supersedes them), or folding
Twist/Flyaway into Clump (keep the nodes; add only the cheap params in 5 and 8).
