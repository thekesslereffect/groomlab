# Blender's hair system vs GroomLab: an independent analysis

Date: 2026-11-30. Blender 5.2.3 LTS (installed build e13b728c6880), GroomLab HEAD `3e656fdf` (dev). Read-only:
nothing in the repo was changed.

## How this was done (evidence base)

Blender, firsthand. I did not use any web pages:
- `dump_hair.py` loaded every node group from `datafiles/assets/nodes/procedural_hair_node_assets.blend` and
  wrote each group's interface (names, defaults, ranges, tooltips) and its whole internal node graph to
  `analysis/dump/*.json`. A summary of the inputs is in `analysis/dump/_inputs.txt`. `show.py` prints a group's
  internals in dependency order, with reroutes resolved.
- `dump_dyn.py` did the same for `geometry_nodes_dynamics_assets.blend` (`analysis/dump_dyn/`). That file holds
  Blender 5.x's **Hair Dynamics** asset, an XPBD Cosserat-rod solver.
- `probe2.py` dumped the curves sculpt brush assets and settings, the Principled Hair BSDF (both models, all three
  parametrizations), Hair BSDF, Hair Info, the legacy particle hair settings and hair dynamics (ClothSettings)
  (`dump/_probe2.txt`).
- `probe3.py`, `probe5.py` and `probe6.py` ran the real Blender assets as modifiers on synthetic grids of
  straight curves (12x12 curves, 0.02 apart) and measured them: tip displacement, length ratio, lateral reach,
  and the spread inside a clump. Point counts went from 8 to 128, and hair lengths were 1 m and 0.1 m
  (`dump/_probe3.txt`; the other probes print to the console).
- `probe4.py` ran Blender's built-in **Interpolate Curves** node, the one `Interpolate Hair Curves` wraps. It
  interpolated a strand between two leaning guides and between two helical guides that are out of phase
  (`dump/_probe4.txt`).
- I also read Blender's Quick Fur operator source
  (`5.2/scripts/startup/bl_operators/object_quick_effects.py:44-228`).

GroomLab:
- `docs/reference/nodes.md` (rows cited as `nodes.md:<line>`), `docs/USER_GUIDE.md`, `engine/core/src/operators/*.cpp`.
  `specs.py` extracted every operator's ParamSpecs (defaults, `.adv()`, `.when()`) into `analysis/specs.txt`.
- `engine/gpu/shaders/look.slang` and the shipped presets (`engine/assets/presets/*.json`; their node usage is
  summarized below).
- `gl_probe.py` ran GroomLab's own operators through the existing `groomlab_core` Python module
  (`build/ninja-maya2027-tests/.../groomlab_core.cp313-win_amd64.pyd`). It is **version 0.51.0**, slightly
  older than HEAD, and was loaded inside Blender's bundled Python 3.13. Nothing was built. It grew about 2,500
  straight strands, 10 cm long, on a sphere of radius 10 cm and measured length and reach at 8 to 64 segments.

As the brief required, I did not read the first analysis's notes (since merged into [node_review.md](../node_review.md)).

Anything marked *(inferred)* is reasoning from the graph or code, not a measurement.

---

## 0. The two systems in one paragraph each

**Blender** has three hair systems:
1. **New hair curves (the current one).** A `Curves` object attached to a surface mesh by UV. You groom it with
   **curves sculpt mode**, which has 11 brushes. The look comes from **26 node-group assets** stacked as
   Geometry Nodes modifiers: Generate, Interpolate, Clump, Curl, Frizz, Noise, Smooth, Trim, Braid, and others.
   Each asset is a node graph of 13 to 254 built-in nodes. **Quick Fur** builds a stack of 5 modifiers in one
   click. Dynamics are the separate **Hair Dynamics** asset (XPBD, effector-driven). Shading is the
   **Principled Hair BSDF** (Chiang 2016 or Huang 2022).
2. **Legacy particle hair** is still in 5.2 (`ParticleSettings`). It has children, clump, kink, roughness,
   parting and cloth-based hair dynamics.
3. The general **Geometry Nodes** toolkit underneath, which can build anything.

**GroomLab** is a dedicated groom engine of about 76 operators with typed ports and fields. It has a Tonic-style
guide hierarchy, tubes, parts, flow, correctives and photo alignment. Its brushes are the same in Maya,
Blender and the app. The look graph is Yeti-style, with physically motivated nodes (Gravity, Wet, Static,
SelfCollide, weighted Curl) and a Cosserat-rod guide simulation.

---

## 1. Growth: Scalp / Scatter / Guides / Interpolate / Part

### Blender's equivalents (real inputs and defaults)
- **Generate Hair Curves** (14 inputs): Surface Source (Attached), Surface, Surface UV Map, Resting Surface
  (True), Attach to Surface (True), **Hair Length 1.0**, Hair Material, **Control Points 12**; Distribution
  panel: Distribution Method (Random | Poisson Disk), **Density 10.0** (curves per m²), Density Mask, Mask
  Texture, Viewport Amount 1.0, Seed.
- **Interpolate Hair Curves** (11 inputs): Resting Surface (True), Follow Surface Normal (False), **Part by
  Mesh Islands (True)**, **Interpolation Guides 4** (1-8), Distance to Guides (0: everywhere), Distribution
  Method, Density 10.0, Density Mask, Mask Texture, Viewport Amount, Seed. Internally the Poisson option uses
  `Distance Min = sqrt(0.3 / Density)` and `Density Max = 2 x Density`. Mesh islands become the Group ID of
  the built-in `Interpolate Curves` node.
- **Duplicate Hair Curves** (7): Amount 10, Viewport Amount, Radius 0.1, Distribution Shape, Tip Roundness,
  Even Thickness, Seed. These are copies of each guide around itself, like legacy "simple children".
- **Attach Hair Curves to Surface** and **Deform Curves on Surface** keep hair on a deforming mesh.
- **Quick Fur** (object_quick_effects.py:44-228) takes Density Low/Medium/High (1k/10k/100k curves over the
  mesh area), **Length 0.1**, Hair Radius 0.001, View Percentage, Apply Hair Guides, Noise and Frizz. It
  builds Generate (guides at 1% of the density, then applied), Set Hair Curve Profile, Interpolate, Noise
  and Frizz. **It refuses meshes without a UV map** ("Mesh UV map required").
- Parting: there is no Part node and no part brush. You get parting only from mesh islands
  (`Part by Mesh Islands`) or from a Group ID on `Create Guide Index Map`, which is not exposed on the user
  assets. Legacy particles had `child_parting_factor/min/max` (a parting angle), which the new system dropped.

### Physical accuracy (measured)
Blender's interpolation is plain **offset averaging** (probe4, the built-in Interpolate Curves with 2 guides):

| Guides | Interpolated strand |
| --- | --- |
| two 1.0-long guides leaning ±30° | length **0.866** |
| leaning ±60° | length **0.500** |
| leaning ±90° (a parting) | length **0.000** |
| two helices r 0.1, ¼ turn out of phase | radius 0.071, length 2.05 (guides 2.70) |
| two helices ½ turn out of phase | **radius 0.000, length 1.00**: a straight strand |

GroomLab's Interpolate defaults to `blend` **directions** (interpolate.cpp:1228). Each segment goes along the
guides' average direction at their average length, so a strand between two parted guides keeps its length.
There is also `preserveLength` for `offsets` (:1244), `keepCurls` (:1255) to restore curls that cancel out,
`followBends` (:1235), `keepClearance` (:1249, strands draped over ears), `followSurface` (:1272, distances
measured along the skin), regions (:1293) and `fillTubes` (:1309). **But `keepCurls` defaults to 0**, so
between out-of-phase curly guides GroomLab also straightens the curl by default. It keeps the length; it does
not keep the curl.

Scatter (scatter.cpp:474-536) offers `randomness`, a continuum from blue noise to white noise where "the same
strands at every value". Blender only switches between Random and Poisson. Scatter also has follicular units
(`follicles`, `follicleHairs` 2.5, `follicleRadius`), which Blender has nothing for. Real scalp hair grows in
units of 1 to 4 hairs, so this is a physical-realism feature.

### Usability
- **Blender:** Quick Fur is one click but needs a UV map. It uses absolute metric defaults (length 0.1 m on any
  mesh). Guides become real curves you then sculpt. The look is a linear modifier stack.
- **GroomLab:** Create Groom from Selection is one click, and "Create Groom fits them to your scalp: on a 2 m
  creature the strands are 10 times as long" (USER_GUIDE.md:43-47). It is scale-aware. Blender's defaults are
  not.
- Blender's `Interpolation Guides 4` is the only interpolation control. GroomLab exposes `smoothness` and keeps
  `neighbors` under Advanced. GroomLab's has more depth; Blender's is simpler.

### Simplicity
- Blender: Generate 14 + Interpolate 11. GroomLab: Scatter 11 basic + 5 advanced, Interpolate 17 basic + 6
  advanced, many of them conditional (`.when`).
- Blender's names are plain ("Density", "Interpolation Guides"). GroomLab's `take`, `blend` and `followBends`
  need their tooltips.

### Verdict: growth
- **Usability:** GroomLab, because its defaults fit the scalp's size, Blender needs a UV map, and GroomLab has
  a real Part tool.
- **Simplicity:** Blender, with fewer and plainer inputs.
- **Physical accuracy:** GroomLab, clearly. Blender collapses parted strands to zero length (probe4). GroomLab
  keeps length (interpolate.cpp:1228) and drapes over the skin (:1249).
- **Gap on our side:** `keepCurls` = 0 by default (interpolate.cpp:1255) still straightens curls between curly
  guides.

---

## 2. Clumping

### Blender: Clump Hair Curves (8 inputs + the 4-input Guide Map panel)
Inputs: Factor 1.0, Shape 0.5 (-1..1: 0 constant, 0.5 linear), **Tip Spread 0.0**, Clump Offset 0, Distance
Falloff 0, Distance Threshold 0, Seed, **Preserve Length False**. Guide Map panel: Guide Index (-987654
sentinel), **Guide Distance 0.1**, Guide Mask 1.0, Existing Guide Map True.

How it computes (`Clump_Hair_Curves.json`, read via show.py):
- **Centers** come from `Create Guide Index Map`. Each curve's root becomes a point. The points are
  `Merge by Distance` with Guide Distance (absolute scene units), randomly thinned by Guide Mask, and each
  curve takes the curve nearest its merged point as its guide. The result is stored as a `guide_curve_index`
  attribute. Later Clump, Curl and Braid nodes **reuse it when Existing Guide Map is on (the default)**.
- Each point's target is the guide sampled at the **same factor** along it (tip to tip, like GroomLab's
  `pastTip fit`). Added to it are the root offset in the guide's root frame times (1 - shape) and the Tip
  Spread and Clump Offset random vectors times shape. The point is mixed toward the target by shape x Factor x
  distance falloff. Preserve Length runs `Restore Curve Segment Length`, which walks from the root along the
  deformed segment directions with the rest segment lengths.
- Measured (probe5, defaults, 12x12 grid): **5 clumps on a 0.22-wide patch**, and the in-clump **tip spread is
  exactly 0.0**. Every strand of a clump meets at one point. Tip Spread 0.02 gives 0.019.

### GroomLab: Clump (nodes.md:44; look_ops.cpp:1032-1185)
Defaults: `strength` 0.7, profile ramp (0,0)-(0.4,0.5)-(1,1), `clumpBy` count, `count` 300 (scale-free,
re-fitted to the scalp area) or `size`. Centers are picked by dart throwing with `randomness` (stable under
density and seed changes; edits are local). Also: `volumize` (a round lock of given thickness: dreads),
`flatness` (ribbons), negative strength (repel), `upstreamClump` (nested clumps), `copyAmount`, per-clump
`strengthRandom` and `volumizeRandom`, regions and parts respected, and the `pastTip` fit/extend modes.

### Usability
- Blender: one node, but **Guide Distance is absolute** (0.1 m). On a head that gives about 5 clumps; on a cat
  you must retype it. The guide-map coupling is implicit: a later Curl reuses the Clump's centers silently,
  which is convenient but invisible.
- GroomLab: `count 300` fits any scalp. Focus mode shows the centers as dots (nodes.md:44), which is real
  feedback.

### Simplicity
- Blender: 12 inputs.
- GroomLab: about 30 ParamSpecs, about 20 visible at once. Basic ones include `clumpChannel`, `centerWeight`,
  `pastTip`, `followTubes`, `respectParts` and `copyAmount`. This is the heaviest panel in the look set.

### Physical accuracy
- A real clump has a thickness set by how many hairs it holds. Blender's default converges to a line (spread
  0), with no thickness model.
- GroomLab's strength 0.7 keeps 30% of the spread. `volumize` gives an explicit lock radius, and Wet
  (nodes.md:51) derives nested clump sizes from elastocapillary theory.
- Both lay strands tip to tip (`fit` vs `FACTOR` sampling), so length is about kept. Measured: GroomLab 10.0 to
  10.02 (gl_probe), Blender 1.0 to 1.002 (probe3).

### Verdict: clumping
- **Usability:** GroomLab, because of scale-free defaults and visible centers.
- **Simplicity:** Blender, at 12 inputs vs about 20 visible.
- **Physical accuracy:** GroomLab, because clumps keep a thickness and Wet nests them physically.

---

## 3. Curl, noise, frizz, flyaways, twist

### Blender
- **Curl Hair Curves** (9 + Guide Map 4): Factor 1, Subdivision 1, Curl Start 0.1, **Radius 0.1**, Factor
  Start 1, Factor End 1, **Frequency 1.0**, Random Offset 0.25, Seed. How it computes (Curl_Hair_Curves.json):
  - The angle is `accumulate(segment length x Frequency x 3) x 2π`, so **Frequency 1 means 3 turns per scene
    unit**. That x3 is a hidden constant (node `Math.017`).
  - The phase is the **guide's** random value (0..3.9 turns) plus `Random Offset x per-curve random`.
  - The position is set to `guide sample at the same arc length + (cos, sin) x radius` in the guide's
    normal/binormal frame, blended in with `smootherstep(0..Curl Start)^0.5`.
  - So it is a true helix, but **about the guide, and it replaces the strand's position**: every curve of a
    guide is pulled onto one helix. Measured (probe5): with Random Offset 0, the in-group spread is **0.0**,
    so all strands collapse onto one curve. With 0.25 they lie on the same helix at shifted phases.
  - Length is **not** kept and has no Preserve Length option. Measured: 1 m hair goes to **2.1 m** at
    defaults, and **0.1 m fur to 2.9x**. The result depends on resolution: at R 0.02 and Frequency 3 the
    length is 1.12 at 8 points vs 1.47 at 32 (aliasing; Subdivision 1 only doubles the points).
- **Hair Curves Noise** (9): **Cumulative Offset True**, Factor 1, **Distance 0.01**, Shape 0.5, Scale 1, Scale
  along Curve 1, Offset per Curve 0, Seed, Preserve Length False. It is a 3D Noise Texture (scale 5,
  detail 0) at `root x Scale + seed offset + (0, 0, arc length x Scale along Curve)`, put in the
  tangent/normal frame. With Cumulative, each point's offset is the **running sum of all offsets before it**.
  - Measured (probe3): tip displacement **0.012, 0.026, 0.054, 0.110 at 8, 16, 32, 64 points**. It is
    linear in point count, so **the same settings give 9x more noise on a strand resampled from 8 to 64
    points**.
  - With Cumulative off it is resolution-independent (0.0086 at every count).
  - With absolute Distance 0.01 on 0.1 m fur, the tip moves 0.069, which is **69% of the hair's length**
    (probe6).
- **Frizz Hair Curves** (6): Cumulative Offset True, Factor 1, **Distance 0.01**, Shape 0.5, Seed, Preserve
  Length False. It is per-point white noise (Random Value by index) in the tangent frame, accumulated: a
  random walk. Measured tip displacement 0.024, 0.038, 0.053, 0.073 at 8/16/32/64 points, about √N. **It
  depends on resolution.**
- Flyaways: none. Twist: none. **Rotate Hair Curves** (Axis default the root tangent, Angle 0, Random Offset
  0.349 rad = 20°, Lock Ends) turns whole curves about an axis; it is not a lock twist.
- **Roll Hair Curves** (12): Roll Length 0.1, Roll Radius 0.05, Roll Depth, Roll Taper, Retain Overall Shape,
  Roll Direction, Random Orientation 0.5, Variation Level 10, Subdivision, Preserve Length. It makes a planar
  roll of the tips (rollers, pin curls, flipped ends).
- Legacy particles had kink types Curl, Radial, Wave, **Braid**, **Spiral**, `kink_frequency 2` (per total
  length), `kink_shape`, `kink_flat`, `kink_amplitude_clump`, `roughness_1` (location), `roughness_2`
  (random, with a threshold), `roughness_endpoint`, `clump_noise`, and `twist` (turns around the parent).

### GroomLab
- **Curl** (nodes.md:46; curl_op.cpp:117-179; look.slang:2979-3023):
  - Shapes: helix, wave, zigzag, coil (`coilWidths` x strand width). `radius` 0.5 and `frequency` 0.4 turns
    per unit (cm: 1 turn per 2.5 cm, 1 cm across, plausible type-3 curls).
  - The curl is built about the **strand's own smooth axis** (or the clump's mean with `coherence clump`), by
    arc length, in rotation-minimizing frames, with adaptive refinement by `tolerance`. So it is
    resolution-independent.
  - Also: `frequencyProfile`, `spacingRandom` (closed-form integrated phase), and `weight` (ringlets stretched
    by the hair hanging below, keeping each turn's wire length).
  - Measured (gl_probe, 10 cm strands): reach stays **10.013 at every resolution**. But **length grows to 14.5
    to 15.3 (+45 to 53%)**, converging to the helix factor √(1+(2πfr)²) = 1.606. **GroomLab's Curl adds hair
    length just as Blender's does.** Only `weight` keeps wire length, and only for the stretch it adds.
- **Noise** (nodes.md:45; look.slang:2830-2870): a per-point offset (not cumulative) at the point's share of
  the strand (or world position). Octaves finer than the point spacing fade out (anti-aliased). `kinky` mode
  puts knots per length. `fraction` gives frizz on a share of strands. Measured: length 10.005 to 10.006 and
  reach 10.0 at 8/16/32/64 segments, so it is **resolution-independent**. It has no keep-length switch.
- **Flyaway** (nodes.md:48; cinematic_ops.cpp:57-64): fraction 0.01, stray 0.75, frequency 1.5, start 0.25,
  standOut 0.5, lengthen 0.15. Blender has nothing like it.
- **Twist** (nodes.md:61): `turns` per unit length about clump means or an axes input. Blender has nothing
  like it.
- **Spectrum** (nodes.md:47): band gains for sweep, curl and frizz, so you can take out frizz and keep curls.
  Blender has nothing like it.

### Usability
- Blender's Curl is one node, and it curls each guide's group as a ringlet with no extra settings. But Radius
  0.1 m and 3 turns per meter are wrong for hair at any scale, so you must retype both. Frequency's x3 is not
  documented in the tooltip ("Frequency factor of the curls").
- GroomLab needs `coherence clump` for ringlets (the curly preset sets it), and the `curly` preset is one
  click.

### Simplicity
- Blender: Curl 13, Noise 9, Frizz 6.
- GroomLab: Curl 13 basic + 7 advanced, Noise 8 + 2, Flyaway 6 + 1.
- Names: Blender's "Distance" for amplitude and "Scale" for spatial frequency are ambiguous. GroomLab's
  `amplitude`, `frequency` (per unit length) and `radius` are clearer.

### Physical accuracy
- Both curls are true helices.
- Neither keeps arc length (GroomLab +53%, Blender +110% to +190%). A real strand's length is fixed; curling
  shortens its span ("curl shrinkage").
- Blender collapses all of a guide's hair onto one helix. GroomLab curls each strand about its own axis, or a
  clump about its mean while strands keep their place.
- Blender's Noise and Frizz change with point count (8 to 9x and 3x over 8 to 64 points). GroomLab's do not.
- GroomLab's weighted ringlets (load-dependent pitch) are physically grounded; Blender has no equivalent.

### Verdict: curl and noise
- **Usability:** GroomLab, because its defaults are scaled to hair, it has presets, and nothing depends on
  resolution.
- **Simplicity:** Blender (slightly).
- **Physical accuracy:** GroomLab, though its Curl still adds length. Blender's resolution-dependent cumulative
  defaults are a real defect.

---

## 4. Length, width, cut, resample, smooth

### Blender
- **Trim Hair Curves** (8): Scale Uniform False, Length Factor 1, **Replace Length True, Length 1.0**, Mask 1,
  Random Offset 0 (absolute), Pin at Parameter 0, Seed. With the defaults, every curve is set to **1.0 unit**.
  Measured on 0.1 m fur: the length ratio is **10.99** (probe6), so dropping Trim onto fur makes it 11x
  longer. It extrapolates along the tip direction when lengthening and resamples points evenly.
- **Set Hair Curve Profile** (5): Replace Radius True, **Radius 0.01** (a 2 cm diameter), Shape 0.5, Factor Min
  0, Factor Max 1. Quick Fur sets it to 0.001 m (a 2 mm diameter, still about 30x a real hair).
- **Smooth Hair Curves** (6): Amount 1, Shape 0, **Iterations 10**, Weight 0.5, Lock Tips False, Preserve
  Length True. It is a `Blur Attribute` on positions (neighbor average), so its window is counted **in
  points**. Measured on waves of amplitude 0.019: residual 0.0026 at 16 points, 0.0083 at 32, 0.0173 at 64,
  **0.0185 at 128** (barely smoothed). **The same node smooths 7x less on a finer strand.**
- **Straighten Hair Curves** (3): Amount 1, Shape 0, Preserve Length True.
- **Redistribute Curve Points** (Factor, Feature Awareness) and the built-in **Resample Curve** node.
- Cut: there is no node cut by a mesh; the closest is Trim with a Mask. The sculpt **Grow/Shrink** brush is the
  interactive length tool (`use_uniform_scale`, `minimum_length 0.01`).

### GroomLab
- **Length** (nodes.md:71; shape_ops.cpp:186): `keep` 1.0 (a share of the strand's own length, mappable),
  `fraction`, `randomness`, seed. It only trims; Transform scale lengthens.
- **Width** (nodes.md:72; shape_ops.cpp:239): `width` **0.007** cm = **70 µm**, which is real human hair
  diameter. Also a `profile` ramp and `randomness`.
- **Smooth** (nodes.md:64; extra_ops.cpp:140-145): `scale` 0.09 of the strand length. It averages direction
  over an arc-length window (three box filters, about a Gaussian) and keeps lengths. Measured stable across 16
  and 64 segments (gl_probe).
- **Resample** (shape_ops.cpp:383-419): even, curvature (`maxAngle 15`) or length mode, with separate braid
  settings. **Subdivide** (centripetal Catmull-Rom).
- **MeshCut** (nodes.md:81): inside/outside of a mesh (a haircut hull), like XGen's.
- Brushes: Cut, Length, Length Keys.

### Verdict: length and shape
- **Usability:** GroomLab. Its Length trims by share, so it cannot turn fur into 1 m hair as Blender's Trim
  default does. Its Width default is physical.
- **Simplicity:** about a tie. Trim's 8 inputs vs Length's 4. Blender's `Replace Length`/`Length` pair is
  confusing.
- **Physical accuracy:** GroomLab. Its 70 µm width default is real, and its Smooth does not depend on
  resolution, while Blender's Smooth does (measured).

---

## 5. Direction, bend, gravity, collide, wind, jiggle, simulate

### Blender
- Static shaping: **Rotate Hair Curves** (6), **Displace Hair Curves** (10: Factor, Shape, Object Space,
  Displace Vector, Surface Normal toggle, Surface Input Type, Surface, Surface UV Map, Surface Normal
  Distance), **Shrinkwrap Hair Curves** (8: Surface, Factor, **Offset Distance 0**, **Above Surface 0.5**,
  Smoothing Steps 0, Lock Roots True), **Blend Hair Curves** (Factor, Blend Radius 0.05, Blend Neighbors 10,
  Preserve Length).
- There is **no static Gravity, no Direction or comb node, no Bend node, and no static Collide** other than
  Shrinkwrap (which pulls onto a surface).
- Sculpting can collide with the surface: `Curves.use_sculpt_collision` and `surface_collision_distance`.
- **Hair Dynamics** (dynamics asset, 24 inputs). Mode Animation | Simulation, Substeps 10, Constraint Steps 15,
  Time Scale, **Mass 0.01**, Friction 0.1, Stretchiness 0, **Bendiness 0.5**, **Root Bendiness 0.2**, a
  Randomness panel, Linear and Angular damping 3.0, Surface Collision (off) with Edge Contacts, Gravity
  (0,0,-9.81), Effectors Collection, Hair Tags.
  - It is XPBD with Cosserat `Rod Stretch/Shear` and `Rod Bend/Twist` constraints.
  - Bendiness maps to compliance through a **static cantilever deflection** model, with an embedded note:
    "Stiffness model based on static beam deflection ... uniform load ... Bernoulli model". The compliance is
    `tan(softness·π/2) x L x 8 / (g x m x L³)`.
  - There is **no hair-hair interaction** (no density or volume term, no self-collision) and **no rest-shape
    preload**: the groomed shape is the rest shape, so it sags when gravity turns on (inferred; nothing in
    the inputs addresses it).
  - Forces (wind, turbulence) come from the generic effector system (`Custom Force`, `Collider`).
- Legacy hair dynamics (ClothSettings) had `bending_stiffness` 0.5, `mass` 0.3, `air_damping`, and a
  **`density_target` / `voxel_cell_size` hair-volume term**, which the new solver lacks.

### GroomLab
- **Direction** (nodes.md:65), **Bend** (:66), **Transform** (:67), **Displace** (:74): Yeti's shapers.
- **Gravity** (nodes.md:73; deform_ops.cpp:370-379; look.slang:4363-4372): turns each segment toward
  `direction` by a share that grows with the load beyond it, times its softness (`stiffness` x
  `stiffnessProfile`). It keeps lengths and works the same at any point count (measured reach 9.106 vs 9.091
  at 8 vs 32 segments). The gain is a heuristic constant: `GRAVITY_BEND 8.0`, "within about 2% of gravity's".
- **Collide** (nodes.md:77): signed distance field or exact, with `softness` (strands curve onto the surface
  before touching) and `maxDepth`. **SelfCollide** (:78): an incompressible-hair pressure projection, plus a
  lock-pressing mode. **Static** (:49): a Poisson-solved electrostatic repulsion.
- **Wind** (motion-and-simulation.md:21) and **Jiggle** (:22): procedural motion without a cache, with loops.
- **Simulate** (simulate_op.cpp:37-180; simulation.h:13-40): a Cosserat rod solved directly per guide (Deul et
  al. 2018 block-tridiagonal). It has `groomedUnderGravity` preload/weightless, wind, root stiffness,
  repulsion, `volume`, water and rain with buoyancy and drag, and `wetWeight`.

### Usability
- Hanging long hair:
  - **Blender** needs a simulation (play frames, about 24 inputs) or hand sculpting.
  - **GroomLab** needs one Gravity node (the `gravity` preset: strength 0.6, stiffness 0.8).
- Wind:
  - **Blender** needs a force-field object plus an effectors collection plus a simulation.
  - **GroomLab** needs one Wind node.

### Simplicity
- Blender has fewer nodes because it lacks them.
- Hair Dynamics (24) is simpler than Simulate (about 41 ParamSpecs). Blender's 0..1 "Bendiness" and "Root
  Bendiness" are friendlier names than `bend`/`twist` compliance.

### Physical accuracy
- Both simulations are Cosserat rods. GroomLab's has preload, hair volume, repulsion and water. Blender's has
  general effectors and curve-edge contacts.
- GroomLab's static Gravity is a physically shaped heuristic (load-weighted turning with a tuned constant).
  Blender's simulation stiffness has a principled beam-deflection mapping.

### Verdict: deformers and dynamics
- **Usability:** GroomLab, decisively. Static Gravity, Bend, Direction, Collide and Wind are one node each.
- **Simplicity:** Blender, for the sim panel.
- **Physical accuracy:** GroomLab overall (preload, volume, self-collision). Blender has the better documented
  stiffness parameterization, and Shrinkwrap.

---

## 6. Braids, wet, color, cards and game export

### Braids
- **Blender, Braid Hair Curves** (18 + 4): Factor, Subdivision 1, Braid Start 0.1, **Radius 0.1**, Shape 0.5,
  Frequency 1.0, Factor Min/Max, Thickness 1, Thickness Shape 0.5, Shape Asymmetry, Flare Length/Opening,
  Hair Tie (object or geometry, scale). Internals (braid.txt):
  - The section count is **fixed at 3** (`Integer 3`). A strand's section is the **angle sector of its root
    around the guide** (atan2 x 3, wrapped).
  - Each section follows an analytic figure-eight: x = sin(2π(φ+i/3))·r and y = sin(2·…)·r·(1-flatness),
    with a random disc offset in the section.
  - There is no pressing or contact between sections (inferred: purely analytic).
- **GroomLab Braid** (nodes.md:62): three, four, five, fishtail, rope and cornrow styles. Version 2 presses
  sections against each other (flat where they touch, round where free). It also has feed (the braid thickens
  with gathered hair), ties as an Instance input, free tails, `braidPress` for keeping contacts, sculptable
  sections (FollowGuides), and 10 braid presets.
- **Verdict:** GroomLab on all three axes, except that Blender's single node is quicker for a plain 3-strand
  braid.

### Wet
- **Blender:** none. You can chain Clump nodes, but nesting does not happen by itself (inferred). A second
  Clump reuses the first guide map by default (Existing Guide Map True). With it off you get a new map, but
  the Group ID that would nest it inside the first is not exposed.
- **GroomLab Wet** (nodes.md:51): one `wetness` slider, Bico et al. 2004. Levels engage at
  `sqrt(r_k/clumpSize)` of the length. It writes a `wetness` channel, and Simulate can make hair wet over
  time.
- **Verdict:** GroomLab wins outright.

### Color
- **Blender, shader side:**
  - Principled Hair BSDF, Chiang model. Parametrization Absorption / **Melanin** / **Color (the default)**.
    Melanin 0.8, Melanin Redness 1.0, Tint, Roughness 0.3, Radial Roughness 0.3, Coat 0, IOR 1.55, **Offset
    0.0349 rad (2°)**, Random Color, Random Roughness, Random.
  - **Huang model:** adds **Aspect Ratio 0.85 (elliptical fibres)** and Reflection, Transmission and
    Secondary Reflection gains.
  - Hair Info outputs Intercept, Length, Thickness, Random.
  - Tip color, greys or bands must be built in the shader. They are not groom data and do not export.
- **GroomLab HairColor** (nodes.md:52; color_ops.cpp:112-211): melanin 0.35, redness 0.2, dye, greys, random
  per strand and per clump (`clumpShare 0.5`), tip color, specular 0.3, roughness 0.5, tilt 3°.
  - Color is groom data, exported everywhere (Alembic `Cd`, USD `displayColor`, Unreal `groom_color`).
  - It maps onto Principled Hair (Chiang, COLOR) in Blender (hosts/blender/addon/groomlab/shading.py:263-265).
  - **Bands** (agouti) and **FeatherColor** add more.
  - Missing: an elliptical cross-section or eccentricity (Huang's aspect ratio) and a coat or medulla term.
- **Verdict:** GroomLab on usability and portability. Blender's renderer has the more complete fibre model
  (Huang ellipse), which GroomLab could feed with a channel.

### Cards and game export
- **Blender:** nothing built in for hair cards or LODs (curves export via Alembic/USD).
- **GroomLab:** Cards (cinematic_ops.cpp:446, 64 basic + 15 advanced params), Card Atlas, Unreal, Unity and
  glTF exports (game-export.md).
- **Verdict:** GroomLab, unopposed. The Cards panel's 79 params is the simplicity cost.

---

## 7. Brushes and guide tools (high level)

### Blender curves sculpt (11 brush types)
- The brushes are Selection Paint, Add, Delete, Density, Comb, Snake Hook ("Pull Tips"), Grow/Shrink, Pinch,
  Puff, Smooth and Slide. Defaults: size 70 px, strength 1.0.
- `curve_parameter_falloff` is a root-to-tip curve.
- **Add** settings:
  - `add_amount` 1 and `points_per_curve` **8**, `curve_length` **0.3**, `curve_radius` 0.01.
  - Interpolation from nearby curves:
    - `use_radius_interpolate` **on**;
    - `use_length_interpolate` **off**, `use_shape_interpolate` **off** and `use_point_count_interpolate`
      **off**.
  - So a new curve is a straight 0.3 m stick unless you turn those on.
- **Density:** `minimum_distance`, `density_add_attempts` 100, `density_mode` AUTO (adds or removes).
- **Grow/Shrink:** `use_uniform_scale`, `minimum_length` 0.01.
- Symmetry X/Y/Z, sculpt collision with the surface, and curves edit mode for point editing.

### GroomLab (USER_GUIDE.md:98-128)
- Brushes: Place, Draw, Roots, Part, Flow, Comb (with Stretch), Slide, Smooth (Curve/Length/Shape/All,
  Straighten), Lift, Swing, Attract, Tube, Cut, Length, Length Keys, Erase, Paint, Select and Freeze.
- **New guides copy the shape of the guides near them** by default (USER_GUIDE.md:39).
- Workflow tools: a guide hierarchy (primary/children), solo/freeze, the radial menu, symmetry by world X or
  **topology**, correctives with keyable weights and shot fixes, **photo alignment**, flow arrows, drawn parts,
  and SculptGuides/SculptStrands nodes that keep strokes relative to their inputs.

### Brush mapping
| GroomLab | Blender |
| --- | --- |
| Place | Add |
| Comb | Comb |
| Draw | Snake Hook (roughly) |
| Length | Grow/Shrink |
| Attract | Pinch |
| Lift | Puff |
| Smooth | Smooth |
| Slide | Slide |
| Erase | Delete |
| Select / Freeze | Selection Paint |

- Blender lacks Cut (trim by brush), Swing, Part, Flow, Tube, Roots, correctives, photos, a hierarchy and
  topology symmetry.
- GroomLab lacks an interactive **Density** brush with a target spacing. Density there is a painted map, and
  Place-drag scatters.

### Verdict: brushes
- **Usability:** GroomLab. New guides inherit their neighbours' shape by default, and it has hierarchy,
  correctives and photos.
- **Simplicity:** Blender, with 11 brushes and few options.
- **Physical accuracy:** about equal. Both have surface collision while brushing ("Keep off scalp" vs
  `use_sculpt_collision`).

---

## 8. Cross-cutting findings

1. **Scale.** Every Blender hair default is an absolute metric number chosen without a reference size: Hair
   Length 1.0, Radius 0.1, Guide Distance 0.1, Distance 0.01, Trim Length 1.0, Profile Radius 0.01, Add brush
   length 0.3. Measured consequences on 0.1 m fur: Trim makes it 11x longer, Noise moves tips by 69% of the
   length, and Curl makes it 2.9x longer. GroomLab fits defaults to the scalp (USER_GUIDE.md:43-47) and uses
   physically sized values (Width 70 µm, Curl 1 cm across).
2. **Resolution independence.** Blender's Noise (cumulative), Frizz and Smooth all change with point count
   (measured). GroomLab's Noise, Curl, Smooth and Gravity were measured stable.
3. **Length.** Blender puts a **Preserve Length** checkbox on almost every deformer (Clump, Noise, Frizz,
   Blend, Roll, Smooth, Straighten). It is off for Clump, Noise, Frizz, Blend and Roll and on for Smooth and
   Straighten. It is always the same walk: rest segment lengths along the new directions. GroomLab bakes length
   handling into each node (Bend, Gravity, Direction, Smooth, Collide and SelfCollide keep length) or offers a
   separate RestoreLength node with a `reference` input. But **Curl and Noise have no keep-length option**.
4. **Coupling by attribute.** Blender's assets share an implicit `guide_curve_index` map. Clump then Curl gives
   ringlets for free, but it is invisible, and the "Existing Guide Map" checkbox decides whether a second
   Clump re-clumps. GroomLab's coupling is explicit: `clumpChannel`, `coherence`, `upstreamClump`.
5. **Feedback.** Blender has node warnings, the spreadsheet and timings. GroomLab has node notes ("the node
   says so" all through nodes.md), the Debug node, Focus with clump dots, and `groomlab.errors`.
6. **Generality.** Blender's Geometry Nodes can express anything (simulation and repeat zones, closures,
   bundles); every hair asset is just an editable graph. GroomLab's escape hatches are Expression, Script and
   Compound.

---

## (a) What Blender has that GroomLab lacks entirely

1. **Shrinkwrap Hair Curves:** pulls strands onto a surface (Offset Distance, Above Surface blend 0.5,
   Smoothing Steps, Lock Roots). Uses: slicked or wet hair stuck to skin, fur under a strap or collar, hair
   resting on shoulders. GroomLab's Collide only pushes out, and its `softness` acts only where strands would
   go in.
2. **Roll Hair Curves:** planar tip rolls (rollers, pin curls, flipped ends) with taper, depth and "Retain
   Overall Shape". GroomLab's Curl is a helix or wave about the axis; Bun makes coils only for braid paths.
3. **The Huang elliptical-fibre BSDF** (Aspect Ratio 0.85), plus Coat. GroomLab writes no cross-section
   eccentricity channel.
4. **A general effector system for dynamics:** any force field or collider collection, tags, custom closures,
   and Edge Contacts for curve-versus-mesh collision.
5. **An interactive Density brush** that adds or removes guides to a target minimum spacing.
6. **Mesh-island parting for free** (`Part by Mesh Islands` on by default). GroomLab's equivalent is
   `regionMap`, which needs a map.
7. **Full Geometry Nodes generality**, and every asset's internals are inspectable and editable.
8. Legacy only: child parting by an angle threshold (GroomLab has Part `auto`) and a voxel hair density
   target in dynamics (GroomLab's Simulate has `volume`).

## (b) What GroomLab has that Blender lacks

- **Static deformers:** Gravity, Bend, Direction, a static Collide with softness, SelfCollide, Static,
  Tangle, Spectrum, Flyaway, Twist, Part (painted or auto), Flow and MeshCut.
- **Physical looks:** Wet (elastocapillary), weighted ringlets, coils sized in strand widths, follicular
  units, volumized clumps, nested clumps (`upstreamClump`) and clump repel.
- **Interpolation:** direction blending that keeps length, `keepClearance`, `followSurface`, `keepCurls`,
  tubes and regions.
- **Braids:** six styles with pressing, feed, ties and tails.
- **Groom-side color exported everywhere:** HairColor, Bands, FeatherColor and RenderData.
- **Cards, atlases and game exports.**
- **Motion:** Wind, Jiggle and SkinResponse without a cache; a Simulate with preload, water and rain; rigged
  driver curves (DriveGuides); GuideCache.
- **Feathers** (Propagate, Plume) and **Scales and Instance**.
- **Grooming:** guide hierarchy, tubes, correctives, photo alignment, topology symmetry, the radial menu, and
  the same tools in Maya, Blender and the app.
- **Scale-aware defaults and presets:** 48 shipped presets.

---

## (c) Ranked changes for GroomLab

Ranked by impact on the three axes per unit of work. Each item has its reason and evidence.

1. **Fix: give Curl a `keepLength` option** (arc length conserved, tip drawn in). Default it on for new nodes
   and keep the old behavior for saved files with `.formerDefault`, as Interpolate's `blend` does at
   interpolate.cpp:1233.
   - *Why:* a strand's length is fixed, and curling shortens its span (curl shrinkage). Today the axis keeps
     its length and the wire grows.
   - *Evidence:* gl_probe, 10 cm strands, Curl defaults: length **14.5 to 15.3 (+53%)**, reach 10.013. The
     helix factor √(1+(2π·0.4·0.5)²) = 1.61. Blender has the same flaw (x2.1, x2.9 on fur), so fixing it
     makes GroomLab the only one that is right.
   - *Note:* only `weight` keeps wire length today (nodes.md:46).
   - *Unit change:* this changes the meaning of `frequency` (turns per unit of hair vs of span). State which
     unit in the tooltip.
2. **Fix: turn `keepCurls` on by default** (or automatically when the guides curl) in Interpolate, for new
   nodes.
   - *Why:* out-of-phase curly guides cancel, so strands come out straighter than any guide.
   - *Evidence:* probe4 shows Blender's offset blend gives radius 0.000 at half a turn out of phase. GroomLab's
     own tooltip says the same happens unless keepCurls is set (interpolate.cpp:1255-1263), and its default is
     0.0.
   - *Check first:* the cost (it is "the CPU's").
3. **Simplify: cut Clump's visible panel to about 10 params.** Move `clumpChannel`, `centerWeight`, `pastTip`,
   `followTubes`, `respectParts` and `copyAmount`/`copyNeighbors` to Advanced or a collapsed "Shape/Random"
   section.
   - *Why:* Blender's Clump does its main job with 8 inputs. GroomLab's has about 30 ParamSpecs
     (look_ops.cpp:1032-1185), about 20 visible.
   - *Evidence:* the presets use only `clumpBy`, `size`, `strength`, `profile` and `strengthRandom` (curly,
     hair_basics, creature_fur).
4. **Add: a `keepLength` switch on Noise** (and Displace and Twist), with the same walk as RestoreLength
   `segments`. This would give the uniform "Preserve Length" switch Blender has on its deformers.
   - *Why:* simplicity. No extra RestoreLength node with a `reference` wire for the common case.
   - *Evidence:* Blender has Preserve Length on 7 deformers. GroomLab's Noise has none (look_ops.cpp:2400-2414),
     and RestoreLength needs a reference input (nodes.md:83).
5. **Add: a "lay onto surface" deformer** (a Collide `mode attract`/`onto`, or a Shrinkwrap node) with
   `offset`, `strength` by profile, `aboveSurface` and lock roots.
   - *Why:* slicked-back and wet-to-skin looks, cornrow lead-ins, fur under a strap, hair resting on
     shoulders. Today Collide only pushes out (nodes.md:77).
   - *Evidence:* Blender's Shrinkwrap Hair Curves inputs (dump/_inputs.txt).
6. **Unify: Gravity's stiffness with Simulate's**, so a static Gravity matches the simulation's rest under
   preload, and its parameter has a physical meaning (for example the droop angle of a strand of a given
   length).
   - *Why:* Gravity's bend uses a tuned constant (look.slang:4372, `GRAVITY_BEND 8.0`). Blender maps its sim's
     softness through a cantilever-deflection formula (Curve Bending Compliance, dump_dyn).
   - *Note:* inferred benefit. Check whether Gravity and Simulate's preload already share a model before doing
     this.
7. **Add: a `roll` shape to Curl:** a planar spiral at the tips, radius tapering inward, with `start` and
   random orientation.
   - *Why:* rollers, pin curls, 1950s sets and flipped ends. Blender ships Roll Hair Curves (12 inputs).
     GroomLab's Curl shapes are helix, wave, zigzag and coil (curl_op.cpp:132-135).
8. **Add: an `aspectRatio` (eccentricity) strand channel on HairColor or RenderData.** In Blender, wire it to
   Principled Hair Huang's Aspect Ratio. In RenderMan, wire it to the Marschner eccentricity.
   - *Why:* physical accuracy for curly and coily hair, which has elliptical cross-sections.
   - *Evidence:* Huang model inputs (dump/_probe2.txt). shading.py:263-265 always uses Chiang/COLOR.
   - *Priority:* low.
9. **Add: a spacing target to Place drag** (or a Density brush) that adds or removes guides to a minimum
   distance.
   - *Evidence:* Blender's Density brush (`minimum_distance`, `density_mode AUTO`).
   - *Priority:* low. A usability nicety.
10. **Keep as is (do not copy Blender):**
    - absolute metric defaults;
    - cumulative per-point noise and frizz (measured 9x and 3x resolution dependence);
    - neighbour-count Smooth (measured 7x);
    - offset-averaging interpolation (strands go to zero length across a part);
    - Curl that collapses all of a guide's hair onto one helix;
    - Trim's `Replace Length` default (fur becomes 1 m).

    These are the main things GroomLab already does better. They are worth stating in marketing and docs as
    "resolution-independent, scale-aware, length-preserving".

---

## Appendix: measured numbers

Blender, defaults unless stated, a 12x12 grid of straight curves, length 1.0 (or 0.1 where marked):

| Node | 8 pts | 16 | 32 | 64 | 128 |
| --- | --- | --- | --- | --- | --- |
| Hair Curves Noise, tip displacement (Cumulative on) | 0.0122 | 0.026 | 0.0539 | 0.1097 | |
| Hair Curves Noise, Cumulative off | 0.0086 | 0.0086 | 0.0086 | 0.0086 | |
| Frizz, tip displacement | 0.0241 | 0.0378 | 0.0525 | 0.0728 | |
| Smooth, residual wave (input 0.019) | | 0.0026 | 0.0083 | 0.0173 | 0.0185 |
| Curl, length ratio | 1.994 | 2.088 | 2.115 | | |
| Curl R 0.02, Freq 3, length ratio | 1.124 | | 1.471 | | |

Other Blender measurements:
- Clump defaults: tip spread inside a clump 0.000 (Factor 0: 0.0428). Length ratio 1.002 (Preserve Length
  on: 1.000).
- Curl, Random Offset 0: spread inside a guide group 0.000. Strands collapse onto one helix.
- 0.1 m fur: Trim length ratio 10.99; Noise tip 0.0686 (69% of length); Frizz length ratio 1.19; Curl length
  ratio 2.95.
- Interpolate Curves between ±30°/±60°/±90° guides: lengths 0.866/0.500/0.000. Between helices ¼ and ½ turn
  out of phase: radius 0.071/0.000.

GroomLab 0.51.0 (`groomlab_core`), 10 cm strands on a sphere, defaults:

| Node | 8 segments | 16 | 32 | 64 |
| --- | --- | --- | --- | --- |
| Noise, length | 10.005 | 10.006 | 10.006 | 10.006 |
| Curl, length (reach 10.013 at every count) | 14.482 | 14.482 | 15.155 | 15.334 |
| Clump, length | 10.023 | | 10.023 | |
| Gravity, reach (length 10.0) | 9.106 | | 9.091 | |
| Smooth after Noise, reach (length 10.12 to 10.15) | | 10.106 | | 10.13 |

Scripts and raw dumps were working files (not kept):
`dump_hair.py`, `dump_dyn.py`, `show.py`, `probe2.py` to `probe6.py`, `gl_probe.py`, `specs.py`, `specs.txt`,
`dump/`, `dump_dyn/` and `braid.txt`.
