# Node review: GroomLab against XGen, Yeti, Blender, Houdini and real hair

Research note, 2026-11-30; the plan carried out by 2026-12-01 (see [After the work](#after-the-work)). It reviews every node family against Maya
XGen, Yeti, Blender and Houdini (with Ornatrix and Unreal where they matter) and against measured
facts about real hair, on three axes: **usability** (how fast an artist gets a good result),
**simplicity** (how few nodes and params a look needs) and **physical accuracy** (how much the
result shapes and moves like real hair). It ends in one plan.

It consolidates two analyses made the same day: a first pass from a cloud session (search extracts
and a code read, later checked against the vendors' pages) and a second, independent pass in five
parts with firsthand data and measurements. The second pass's full reports are the evidence, in
[node_review/](node_review/): [XGen](node_review/xgen.md), [Yeti](node_review/yeti.md),
[Blender](node_review/blender.md), [Houdini](node_review/houdini.md) and
[physics](node_review/physics.md). Earlier notes this builds on: [node_audit.md](node_audit.md),
[curl_sweeps.md](curl_sweeps.md), [interpolation_methods.md](interpolation_methods.md),
[clump_lod.md](clump_lod.md).

## Contents
- [Principles](#principles)
- [How the research was done](#how-the-research-was-done)
- [Summary](#summary)
- [After the work](#after-the-work)
- [Scorecard](#scorecard)
- [Two rules we break](#two-rules-we-break)
- [The plan](#the-plan)
- [Param counts](#param-counts)
- [Node by node](#node-by-node)
- [Clumping in depth](#clumping-in-depth)
- [Physically grounded defaults](#physically-grounded-defaults)
- [The other tools at a glance](#the-other-tools-at-a-glance)
- [Where GroomLab leads](#where-groomlab-leads)
- [Decided](#decided)
- [Open decisions](#open-decisions)
- [Not verified](#not-verified)
- [Sources](#sources)

## Principles

Decided by the owner on 2026-11-30, and they shape every item below:

- **GroomLab builds hair from primitives and does not make the final decision for people.** A node
  does one job; combinations ship as compounds or presets. So Direction and Displace stay (no
  preset using a node is not a reason to remove it), multi-level clumping is a compound of single
  Clumps, and strays stay Flyaway's job rather than a share inside Clump.
- **A switch that makes a primitive itself correct is not folding.** `keepLength` on Curl, Noise
  and Clump keeps each node to its one job, done right.
- **Scale fitting stays.** A groom looks the same at any scene scale (`ScaleInvariance` tests every
  preset). Physical lengths therefore become length params fitted to the scalp like every other
  length.
- **No format migrations** (the code conventions): a change to a node's look reaches new nodes
  through `formerDefault` or a node version; saved nodes keep theirs.

## How the research was done

| Pass | Evidence |
| --- | --- |
| First pass (cloud) | Our ParamSpecs, kernels and presets read for every node family; competitor parameters from search extracts, then checked against the Houdini 22.0, Autodesk, Yeti, Ornatrix and Unreal pages and Blender 5.2's bundled assets. 30 of its code claims were rechecked: 19 held as written and 11 were corrected |
| [XGen](node_review/xgen.md) | Firsthand from Maya 2027: every node type `xgenToolkit` registers, with attributes, defaults, ranges and ramps; a classic description built through `xgenm` and its FX modules' defaults; XGen's OpenCL kernels for Clump, Noise, Cut, Scale and Collision; its 20 shipped presets |
| [Yeti](node_review/yeti.md) | All 73 pages of docs.peregrinelabs.com (nodes, samplers, grooming, simulation, braids, release notes 3.5 to 5.3.1). The docs give names, rarely defaults |
| [Blender](node_review/blender.md) | Firsthand from Blender 5.2 run headless: every hair node asset's inputs, defaults and internal graph, curves sculpt brushes, Principled Hair, legacy particle hair, Hair Dynamics; the assets **run and measured** on test strands, and ours measured the same way through `groomlab_core` |
| [Houdini](node_review/houdini.md) | The Houdini 22.0 docs for every groom SOP and object, Vellum hair and the card tools; the SideFX forum. Few defaults are stated |
| [Physics](node_review/physics.md) | Papers and cosmetic-science sources (Goldstein 2012 on hair mechanics, Bertails 2006 super-helices, Bico 2004 wet coalescence, Loussouarn on density and curl types, d'Eon and Chiang on shading) against our kernels |

The headline claims were checked again against the code: Curl's added length, Gravity's
length-blind droop, Jiggle's fixed 2 Hz, Scatter's 80/cm² and its comment, Width's linear default
taper, `coilWidths` 3, `keepCurls` 0, the Twist, HairColor, Wind-flutter and Braid formulas, and
the stale doc names.

## Summary

- **Usability: GroomLab wins nearly every family against all four.** Defaults are fitted to the
  scalp (XGen starts at 1 hair/cm² and 1 mm widths; Blender's defaults make 10 cm fur 11 times
  longer); one graph in three hosts; a GPU preview of the render's own strands; procedural
  brushing that survives upstream edits; no maps to regenerate or files to export.
- **Simplicity: Yeti and Blender beat us.** Yeti has 27 nodes and 6 samplers against our 77
  operators; Blender's Clump does its job with 12 inputs, Yeti's simulation with about 14 settings
  against our 34. Presets touch a small share of what our panels show.
- **Physical accuracy: we lead on what we model** (Gravity, SelfCollide, Static, Wet from the
  coalescence physics, a rod simulation with preload, melanin color) **but break two basic rules**
  and carry a handful of kernel bugs:
  - **Hair keeps its length.** Curl makes strands 45 to 60% longer (measured 10 cm to 15.3 cm at the
    defaults); Noise and Clump change length too.
  - **Physics runs on absolute lengths.** Nearly every node measures in shares of each strand, so
    2 cm fur and 50 cm hair hang, jiggle, catch the wind and clump wet the same way.
  - **Kernel bugs:** Part and Wind flatten curls, Twist untwists the tip under a falling profile,
    Braid without feed loses hair length, about ten nodes read profiles by point index.
- **To be the best on all three axes:** fix the two rules and the bugs, cut the panels to what
  looks use, and keep what we lead on. Nobody on the market gets curl shrinkage or length-aware
  droop right in a procedural node, so both are leads, not catch-ups.

## After the work

Checked 2026-12-01 against the `node-review` branch once every plan item was closed: two
independent read-only passes (one for XGen and Yeti, one for Blender, Houdini and the physics),
each against the code, not only the plan's "Done" notes, with the same per-tool reports as the
evidence for the other tools. The scorecard below replaces the one under [Scorecard](#scorecard),
which is kept as it was before the work.

**In one line:** GroomLab now leads all four on usability in every family and on physical accuracy
in nearly every family; Yeti still wins on simplicity (Clump, Simulate, Braid and the node count),
Blender on generality, and Houdini on a realistic simulation out of the box.

Most physical fixes are on for **new nodes** (saved ones keep their look); several stay **opt-in**
by the owner's choice (`realHair`, `byWidth`, `plasticity`, `newGrowth`, Curl's `weight` and
`leftHanded`, Interpolate's `keepCurls`), and no shipped preset turns those on.

### Scorecard after the work

Each cell names who wins: "GL" is GroomLab; "even" is a tie.

| Family | Usability | Simplicity | Physical accuracy |
| --- | --- | --- | --- |
| Growth | GL against all four | GL against XGen and Houdini; even with Yeti; Blender (one node) | GL; tie with Houdini (its relaxed roots; our Scatter keeps random roots, the owner's choice) |
| Clumping | GL against all four | Yeti (Clump shows 11, the plan's target was 6); even with XGen and Blender; Houdini slightly (fractal clumping in one node, ours a compound) | GL against all four: `packing` (Houdini's Accurate Bundling) and `keepLength` on new nodes; but Wet's levels still gather to a line |
| Curl, noise, frizz, flyaway, twist | GL against all four | GL against XGen and Houdini; even with Yeti; Blender slightly | GL against all four (was mixed): Curl shortens its reach and keeps the hair's length, Noise per unit length |
| Length, width, resample, smooth | GL against all four (Houdini's length modes matched) | Even | GL against all four; Yeti keeps a Minimum Width |
| Direction, gravity, collide, motion, simulate | GL against all four | GL against XGen and Houdini; even with Blender; Yeti (Simulate shows 23 settings, Yeti about 14) | Static nodes: GL against all four (Gravity, Wind and Jiggle by real length). Simulate: Houdini by default, since `realHair` is opt-in |
| Braids, wet, color, cards | GL against all four | GL against XGen and Blender; Yeti per node (Braid shows 24); Houdini on cards | GL (Houdini's medulla in its fiber shader aside) |
| Brushes and guide tools | GL against all four | Blender; even with the rest | n/a |

### The two rules and the physics

| Finding | Now |
| --- | --- |
| Hair keeps its length | Met for new nodes: Curl, Noise, Clump, Twist, Displace and Braid. Wet's levels turn it off |
| Physics on absolute lengths | Met for new Gravity, Wind, Jiggle, Wet and Noise; Simulate opt-in (`realHair`). Still by share of the strand: Flyaway's arcs and Curl's radius profile |
| Width in the physics | Opt-in (`byWidth` on Gravity, Wind and Jiggle) |
| Jiggle's frequency per strand | Met; still a rigid turn about the root, so no wave travels down long hair |
| Clump thickness from width | Met (`packing` 1 for new nodes), except Wet's levels |
| Width: a constant shaft and a tip taper | Met; `cut` 0 (the physics proposed 1 for scalp hair) |
| Simulate in physical units | Opt-in, and partly: no width term in `realHair`, damping a plain factor, drag not tied to width, no hair-to-hair friction |
| Curl | Coils' default 0.42 mm across (`coilWidths` 3) against 2 to 5 mm measured; `leftHanded` and `weight` opt-in |
| Scatter roots | Random (randomness 1, follicles off), the owner's choice |

### Done, but weaker than planned

- **Panels:** Interpolate (7 shown), Wet (2), Scatter (4) and HairColor met their targets; Clump (11
  shown of 30, target about 6), Simulate (23 shown of 44, target 10 to 14; `realHair` and
  `plasticity` added to it), Braid (24 shown, target 19) and Cards (21 basic of 45, target about 25
  in all) did not.
- **Node count:** 85 operators, 5 more than before (Repel, PressLocks, GuideLength, Lay, Roll and
  MeshDistance added; Subdivide folded into Resample), against Yeti's 27 nodes and 6 samplers. Each
  is a single job, as the [principles](#principles) want, but the list is longer.
- **Item 45, vector displacement:** Displace takes a world vector or a `vmap()` expression, not
  XGen's tangent-space displacement maps (Mudbox or Maya, with `base` and `offset`).
- **Item 38, brushes:** Attract and painted maps stand in for XGen's Clump brush and Blender's
  Density brush, but neither adds, removes or clumps strands directly.
- **`hairScale`:** the physics leads depend on it, and it is advanced and set per node (Gravity,
  Wind, Jiggle, Wet, Simulate), not once per groom: a groom built at the wrong scale hangs wrong
  until it is set on each.
- **Width 2 and Maya's level of detail, near (settled 2026-12-01, the check's measure):**
  lod_check's near framing read half the ink with displayClumpLod on (29 against 69). Against the
  empty view's own pixels it is 265 against 254, within its tenth (Width 1: 256 against 256). The
  check took the picture's top 4 rows for the background; near, `hair_basics` now fills them,
  Width 2's untapered tips drawn there lit with it off and dark with it on, so the two pictures were
  measured against different backgrounds. It now measures against a shot of the view without the
  hair. (A coverage rule by each point's most, tried meanwhile, changed nothing and was dropped.)

### Still open, by what it costs an artist

1. **High: a realistic simulation is opt-in.** A default Simulate still droops 2 cm guides 72 to 92
   degrees and depends on point count (item 43's probe); Houdini scales mass by length and width
   unasked. Its panel shows 23 settings against Yeti's 14.
2. **Medium-high:** live XGen import, as Yeti has (we read XGen's descriptions, not its Interactive
   Grooms live); Houdini's Guide Deform (shape-matched capture with Preserve Shape); Blender's
   general Geometry Nodes.
3. **Medium:** Clump's `clumpBy` default (`count`, where 20 of 23 preset Clumps set `size`); Wet's
   levels without packing; camera-adaptive pruning; breaking in the simulation (plasticity is
   there); width-driven simulation stiffness; Relax and Deintersect brushes, and strand-level
   Density and Clump brushes; Houdini's feather toolset; XGen's clump bulge and clump cut.
4. **Low:** tangent-space vector displacement and XGen archive primitives with LODs; Yeti's
   Minimum Width, paint Randomize and Sample, and Export Direction to a texture; guide advection
   through velocity fields; Blender's parting by mesh islands; Maya's and Blender's force fields
   in the simulation (not taken).

### Where GroomLab now leads that it did not

- **Hair keeps its length by default** on Curl, Noise, Clump, Twist, Displace and Braid (Yeti on
  Curl, Scraggle and Clumping only; XGen by a 0-100 rescale; Blender and Houdini not by default).
- **Curl shortens its reach as curly hair does**, its `weight` by the length below and the radius
  squared; `flatness`, left-handed curls and the Roll node (Blender's Roll, Yeti's U/V Scale).
  Nobody else on the market does curl shrinkage in a procedural node.
- **Length-aware droop in a static node**, tied to wetness: short fur stands and long hair hangs
  from one Gravity. Houdini gets this only from a simulation; XGen, Yeti and Blender not at all.
- **Jiggle's frequency per strand and Wind by the hair's weight.**
- **Clump thickness from strand width** (level with Houdini's Accurate Bundling) and wet clumps at
  real lengths.
- **Noise per unit length with octaves faded by the segments** (XGen's absolute wavelength, beyond
  Blender's point-count dependence, near Houdini's Limit Frequency To Representable Values).
- **Catch-ups:** Length's set, extend, minimum and new-growth modes (Houdini, XGen, Yeti); soft
  parts and parts found in the guides (Houdini's partition strength); the Lay node (Blender's
  Shrinkwrap); MeshDistance and the `curvature` variable (Yeti's Geometry sampler, Houdini's Guide
  Mask); ToGuides by shape (Guide Reduce); ellipticity for Blender's Huang model; plasticity; the
  Clump Levels and Clumps with Strays compounds; a cards triangle budget and LODs on one atlas.

## Scorecard

Before the work (2026-11-30). "GL" is GroomLab. Each cell is the verdict of the four tool passes taken together.

| Family | Usability | Simplicity | Physical accuracy |
| --- | --- | --- | --- |
| Growth (Scatter, Interpolate, Part) | GL against all four | GL against XGen and Houdini; even with Yeti | GL; tie with Houdini |
| Clumping | GL against all four | Yeti; Houdini; tie with XGen | GL on structure (parts, nesting, wet); Houdini on thickness from width; Yeti on length |
| Curl, noise, frizz, flyaway, twist | GL against all four | GL; even with Yeti | Mixed: our curl is richer but adds length; XGen's noise has an absolute wavelength and keeps length |
| Length, width, resample, smooth | GL, but Houdini on length modes | Even | GL, but a poor Width default |
| Direction, gravity, collide, motion, simulate | GL against all four | Yeti (far fewer sim settings) | GL on collide, self-collide, static shaping; Houdini on gravity scaling and sim depth |
| Braids, wet, color, cards | GL against all four | GL; Yeti per node | GL (nobody else has wet, groom-side color or cards baked from the strands) |
| Brushes and guide tools | GL | Even | n/a |

## Two rules we break

### Hair keeps its length

A fibre does not stretch. Curl wraps each strand around its original line without shortening it:
each turn uses √(1+(2πrf)²) units of hair per unit of line, 1.61 at the defaults (radius 0.5,
0.4 turns per unit), and the Blender pass measured 10 cm strands coming out 14.5 to 15.3 cm with
the reach unchanged. Real curly hair does the opposite: its length stays and its reach shrinks.
Noise offsets points (`look.slang:2873`) and Clump blends them toward the axis (`look.slang:2729`),
restoring lengths only when repelling. Yeti, Blender, XGen and Ornatrix put a keep length switch on
these nodes; ours need a RestoreLength node and a reference wire. Two of our nodes already keep
length two ways under two names: BlendNeighbors' `preserveLength` (a uniform scale about the root)
and Blend's `keepLength` (segments rebuilt).

### Real hair is ruled by absolute lengths

| Length | Human scalp hair | What it decides |
| --- | --- | --- |
| Gravito-bending length ℓ = (EI/ρgA)^(1/3) | 3.5 to 6 cm (4.6 cm at 70 µm) | short hair stands, long hair hangs; droop grows about as (L/ℓ)³ |
| Self-buckling height, about 2ℓ | 7 to 12 cm | how tall hair can stand |
| Curl survival length, about ℓ³/R² | 10 cm for 3 cm waves, 1.5 m for 2.5 mm coils | which curls stretch out under their weight |
| Wet coalescence length | 0.5 to 3 cm | where wet clumps start |

Ours measure in shares of each strand: Gravity (`look.slang:4423-4426`: both the load and the step
are divided by the strand's length), Width's taper, Wet's start (`wet_op.cpp:41-45`), Noise in
strand space, Flyaway, Wind, and Jiggle (one 2 Hz spring for every strand, `motion_ops.cpp:355`).
Four of the five second-pass parts ranked length-aware Gravity first.

**The fix keeps scale fitting.** A bare (L/ℓ)³ with ℓ fixed at 4.6 cm would break it. Instead ℓ is
a length param fitted to the scalp, 4.6 cm on a real-size head: scaling the whole scene scales ℓ
with it, so the look holds, while short and long hair *on the same groom* behave differently, as
in life.

## The plan

"New nodes" means new nodes get the change and saved nodes keep their look.

### Fix: wrong today

Physics, from the second pass (how many of its parts asked in brackets):

| # | Change | Evidence |
| --- | --- | --- |
| 1 | Done (phase 5, Gravity version 2, `hairScale`): each segment bends by ds L_b^2 / (2 l^3) times 2 / pi (a level strand bends as a cantilever; not sin of its angle, so hair standing straight up still falls), turned toward gravity by 1 - exp of that, the turns carried; l 4.6 cm over the hair scale; `stiffness` 1 real hair. Since: l from the strand's width (`byWidth`, opt-in) and wetness (Gravity version 2) done. **Gravity knows length** (4 of 5): droop scales as (L/ℓ)³, ℓ a fitted length (4.6 cm by default), optionally from the strand's width (ℓ ∝ d^(2/3)). `strength` 1 then means real hair. Node version 2 | `look.slang:4423-4426` |
| 2 | Done (phase 2, Curl version 2): **Curl keeps the hair's length** (4 of 5): the curl shortens the reach instead of lengthening the hair. On for new nodes; `frequency` counts turns per unit of hair | Measured +45 to 53%; only `weight` keeps wire length today |
| 3 | Done for Noise (version 3), Clump (version 3) and Twist (version 2) (phase 3): **`keepLength` on Noise and Clump** (4 of 5), and Twist and Displace: one switch, one walk, one name. The walk is Blender's Preserve Length (each segment the moved strand's own direction at its length before); a Clump keeping length lies along its center as `extend` does. Displace too (version 2, 2026-12-01), and `preserveLength` renamed `keepLength` on BlendNeighbors and Interpolate (old name still loading). (A walk written inside ClumpCS's pull loop made NVIDIA's OpenGL driver build a kernel that now and then never finished, even with keepLength off, and gave the GPU results of its own run to run; the walk runs after the loop as Noise's and Twist's does) | NoiseCS, ClumpCS above |
| 4 | Done (Clump version 3, `packing` 0-1, 1 for new nodes): each lock packs no tighter than radius (w/2)√(N/0.6), N its strands at full density (its core strands over their core share: coreShareOf, the same in every preview), w their mean root width (`hairWidth`, 70 µm at a head's scale and fitted with the groom, without one); ClumpCS gathers into that disk as into a volumized lock (`clumpLockRadii`, variation.w). A Wet's levels and a braid's sections none. **Clump thickness from strand width** (2 of 5): a lock never packs tighter than radius (w/2)·√(N/φ), so strength 1 no longer collapses it to a line | Houdini's Accurate Bundling |
| 5 | Done (Clump version 3): `keepLength`, on for new nodes, lays each point as far along the axis as along its strand, so `fit` acts as `extend` and a Length before the Clump keeps its uneven ends; nodes saved before keep fit's tip-to-tip mapping. **Clump's `pastTip fit` erases uneven ends** (3 of 5): tips map onto the center's tip, undoing a Length before the Clump. Default to keeping lengths, or map only up to each strand's own length | Five presets put Length before such a Clump |
| 6 | Done (2026-12-01, Interpolate version 3; keepCurls on the GPU not taken: it was wanted for keepCurls on by default, which the owner declined, so only an Interpolate with keepCurls turned on previews on the CPU): the detector counts turns (a guide's swing about its smoothing; none under three quarters of a turn, all from a turn and a quarter), and a strand's swing is only grown back, so bends are left alone; `keepCurls` stays 0 for new nodes (owner: only Flyaway's default changes) and the CPU's in the GPU preview. Earlier (tried 2026-12-01, reverted): on by default it rebuilds hair that only bends, because its curl measure smooths over `curlLength` (4 cm) and any bend of a guide shorter than that reads as curl; clearance and brush dabs then broke, and keepCurls sends Interpolate to the CPU in the GPU preview. Needs a curl detector by turns (a turn at least) first, and keepCurls on the GPU. **Interpolate `keepCurls` on for new nodes** (or automatic when the guides curl): strands between curly guides out of step come out straight | `interpolate.cpp:1255`, default 0 |
| 7 | Done (Width version 2): `profile` constant, `randomness` 0.2, `tipTaper` 0.5 (a length: the strand's last half centimetre tapers to a point) unless `cut` (the share cut blunt, by ID); version 1 nodes keep their defaults. The hair presets drop their thinning ramps for it; scales, leaves, feathers and braids keep their shapes (`tipTaper` 0). **Width: a constant shaft and a tip taper**, randomness about 0.2, for new nodes. Today it thins linearly to 0.3 over the whole strand, so mid-lengths render about 35% thin | `shape_ops.cpp:242`; all 32 preset Widths replace it |
| 8 | Done (phase 5, Jiggle and Wind version 2, `hairScale`): Jiggle's springs per strand at hairFrequencyHz (cantilever and hanging chain, an octave band each side), `stiffness` 1 real hair replacing `frequency`; Wind's push bends as Gravity's weight does, strength over the hair's weight. Width done (2026-12-01) as `byWidth` on Gravity, Wind and Jiggle, off by default (the owner's choice: opt-in): the bending length by the root's width to the two thirds (StageInputs::bendScales, widthBendScales), on the GPU too. **Jiggle and Wind know length:** each strand's own frequency from L and width (fur rings at tens of Hz, 30 cm hair near 1 Hz) | One 2 Hz spring for every strand |
| 9 | Done (Noise version 3): strand space per scene unit along the hair, by exact arc length (look.slang `noisePerLength`, `noiseArcTo`), its octaves faded by the segments' length; default 0.5, the frequency's unit per length in both spaces (ParamSpec `unitWhenBefore`: version 2 nodes keep per strand length for fitting and scaling). The 28 strand-space preset Noises converted to keep their waves per mean strand on the reference groom. Curl's refinement (adding points) not taken. **Noise frequency per unit length, by arc length, with Curl's refinement:** strand space gives every strand the same number of waves, read by point index, with no limit to what the points can show | `look_ops.cpp:2401`; Houdini's Limit Frequency To Representable Values |
| 10 | Done (Curl version 2, `weight` 1 real hair): the stretch along the wire 1.3 L R² / ℓ³ over the pitch's share of a turn's wire (look.slang `curlLoadScale`); version 1 counts the turns below. **Curl `weight` scaled physically:** stretch grows with the length below × R², so tight coils hold and loose waves fall out. Today it counts turns below, which gets that backwards | Miller 2014 |
| 11 | Done (the starts in phase 5, Wet version 2, `hairScale`; Simulate's wet weight in its version 2): each level from sqrt(r_k L_ec) cm, L_ec 3 cm, its Clump's profile over 30 cm (Clump's hidden `profileSpan`, look.slang profileAbsolute). Gravity (version 2) reads each strand's `wetness` (a Wet's channel): l × (1 − 0.3 wetness), on the GPU too (`StageInputs::wetness`). Simulate wets its own guides from water and rain (retuned 2026-12-01 in Simulate version 2: `wetWeight` 1 by default is real hair, 1.3 times the weight and half the bend stiffness soaked; version 1 nodes keep 0.5 and 1.5 times. Was: `wetWeight` 0.5: 1.5× the weight, 0.75× the bend at wetness 1, against the physics' 1.3× and 0.5×; a Wet runs on the look after it, so it cannot feed Simulate): retuning that is open. **Wet starts at absolute lengths** and its wetness feeds Gravity and Simulate | `wet_op.cpp:41-45` |

Kernel bugs, from the first pass (each confirmed against the code):

| # | Change | Where |
| --- | --- | --- |
| 12 | Done (phase 4, Part version 2, Wind version 2): each strand turns as a whole, its way (root to tip) turned toward the direction by each segment's share and the segment with it, so curls and waves turn with it; a straight strand turns as before. (Gravity's carried turns would compound share on share and change how far parts and wind reach.) Was: **Part and Wind carry turns down the strand**, as Gravity does: they turn each segment on its own toward a fixed direction, so curls and waves flatten | `look.slang:4033` (Part), `:4890` (Wind) |
| 13 | Done (Braid version 3, `keepLength`, on for new nodes): each strand runs along its path as far as its length is of the path's longest core strand (the user's choice of reference; `Braider::longest`, `reachOf`); each reach in steps of 1/128 (`reachStep`), a shared station table a step (`PathTables`): as fast as before; a dab changing a path's longest strand re-braids in full. **Braid without feed keeps hair length:** every strand is mapped over the whole path, so every end lands at the path's end | `braid_op.cpp:2261` |
| 14 | Done (phase 4b): profiles and the start, end and span shares by each point's share of the strand's arc length (look.slang `Along`, the profile's straight word's bit 1; look_stage_params.cpp `profileByArcSince` per node: Clump, Noise, Blend and Flyaway from 3, Part, Wind, Twist, Smooth, BlendNeighbors, Collide, SelfCollide, Static, Jiggle, Tangle and Bend from 2), with HairColor's tip and Blend's colors on the CPU. Wet's levels stay by index (its Clumps are version 1). Still by index: Curl's radius profile (its four-lane CPU path), Spectrum, SkinResponse, RenderData, and the matches (Tangle's partner point, Flyaway's stray path). **Profiles and matches by arc length, in one batch:** Smooth, BlendNeighbors, Blend, Noise, Wet and Spectrum read profiles by point index, and Bend, Flow, Flyaway and Tangle their start, end and span params. Gravity's `stiffnessProfile` and Width already use arc length | `rampAlong(i, n)` in each kernel |
| 15 | Done (phase 4, in Twist version 2): the profile scales the rate, the turns added up root to tip (exact at a constant profile); `turns` read per clump too (2026-12-01, version 2: at each clump's first core strand). **Twist integrates its rate:** the angle is `rate * t * profile(t)`, so a falling profile untwists the tip. Read `turns` per clump, not per strand | `look.slang:6982` |
| 16 | Done (phase 4b, Length version 2): each point's widths and point channels taken from where it lies on the strand as it came (LengthOp's withChannelsCut); the GPU preview hands a Length on strands with widths to the CPU. **Length cuts point channels with the strand:** it keeps every point and respaces them over the kept length, so widths and channels, which stay on their indices, are squeezed onto the shorter strand | `LengthCS` |
| 17 | Done (phase 4, HairColor version 2): m (1 + r d). **HairColor multiplies `melaninRandom`:** it is added then clamped, so very light and very dark hair vary one-sided | `color_ops.cpp:480` |
| 18 | Done (phase 4, Wind version 2): at a quarter of the frame rate. **Wind's flutter is capped:** it runs at 2 × frequency × speed Hz with no cap and aliases at film frame rates | `motion_ops.cpp:548` |
| 19 | Done (phase 4, Blend version 3): a look given back to the bit only while the whole strand so far is at 0 or 1. **Blend with `keepLength` does not snap:** a point at weight exactly 0 or 1 snaps to that look's own point after earlier points were integrated | `look.slang:4940` |
| 20 | Done: Direction version 3 (inclination with its random at most 90); Bun version 2 (its start from the least rotation of world up onto its axis: smooth, `bunStartWay`); RestoreLength notes why it passes through; Merge version 2 (seam keeps each strand's length, roots matched on the rest scalp); Spectrum version 2 (identity by default, bands and profile by arc length); ToGuides version 2 (a fraction spread evenly, `pickSpreadCount`); Guides notes a name of no group instead of throwing. Smaller: Direction's `inclination` plus its random is unclamped and can dip under the skin; Bun's start angle jumps where its axis's frame switches world axes; RestoreLength passes through silently with nothing wired; Merge's seam match keeps no length and searches by current roots; Spectrum's `highGain` defaults to 0, so a new node is not the identity; ToGuides picks by ID hash, so its guides are unevenly spaced; a typo in Guides' group name throws | Node by node |

Docs:

| # | Change |
| --- | --- |
| 21 | Done (phase 1): `USER_GUIDE.md` named Clump's `flatten` (the param is `flatAlong`) and described Collide's `smoothing`, merged into `softness` on 2026-10-28 |
| 22 | Done (phase 1): Gravity's comment named "Yeti's gravity node" (Yeti has none; Bend is the nearest); Scatter's density comment counted follicular units as hairs |
| 23 | Dropped: Scatter's and Interpolate's params are described in `getting-started.md` and `guides-and-brushes.md`. Also not a bug: an operator's `category()` is its role in a chain, kept apart from its menu category on purpose (`graph_io.cpp:583`) |
| — | Done on 2026-11-30 (`3e656fdf`): clump chain order large to small in the docs and `everyday_sim`, Thinnest Strand's default, Gravity's removed `directionColorSet` |

### Simplify: fewer params, better defaults

| # | Change | Effect |
| --- | --- | --- |
| 24 | Done in part (2026-12-01): 15 params to advanced (centerWeight, pastTip, the channels (back out 2026-12-02: no attribute param is advanced, owner), respectParts, followTubes, repelRadius, flatAlong, flatDirection, the randoms, copyAmount); `clumpBy` stays count for new nodes (owner). **Clump:** `clumpBy` `size` for new nodes (20 of 23 preset Clumps set it); six controls on the face (`size`, `strength`, `profile`, thickness, `keepLength`, and the rest advanced); `flatAlong` only with flatness | 20 basic to about 6 |
| 25 | Done in part: stretchStiffness, twist, inertia, substeps, iterations, preroll, dryTime and wetWeight to advanced; water, current and buoyancy only with `water`. Its wind from a Wind node settled 2026-12-01 as not moved: Simulate's wind is the air the solver drags toward (a speed), Wind a push on the hair (over its weight), so one cannot stand for the other without changing every saved simulation; `windGust` and `windFrequency` to advanced instead. (Was: Not done: its wind from a Wind node (a job move).) **Simulate:** wind from a Wind node, water and rain settings under their condition, six params to advanced (`everyday_sim` sets 6) | 34 shown to about 10 to 14 |
| 26 | Done for the panel (2026-12-01): the twins already show by `featherMode` (both only in auto); folding them would change saved nodes whose twins differ, so the feather twins' details (`featherSegmentsByLength`, `featherMinSegments`) and the atlas side (`padding`, `strandsRootFade`, `featherRootFade`, with `thinnestStrand` already) go to advanced instead of moving to the bake. Was: Not yet: folding the hair and feather twins and moving the atlas settings to the bake change the node, not its panel. **Cards:** fold the six hair and feather twins, move atlas settings to the bake, hide three | 44 to about 25, half hidden |
| 27 | Done: `blend`, `guideWeight`, `curlLength` to advanced; `falloff` and `influenceChannel` only while `limitDistance` is above 0 (2026-12-01: a numeric showWhen, `ParamSpec::whenAbove`, `{param, above}`, in the core's rule and Blender's copy; a map holds). **Interpolate:** hide `blend`, `guideWeight`, `curlLength`; show `falloff` only with `limitDistance` (8 of its 12 basic params never leave their default in 44 preset nodes) | 12 shown to about 7 |
| 28 | Done in part: `layout`, `follicleHairs`, `follicleRadius` to advanced; follicles and randomness keep their defaults (owner). **Scatter:** fix the "a head is 80 to 120" comment (that is follicular units; hairs are about 160 to 230/cm²); follicles on and `randomness` about 0.3 for new nodes (real follicles are near-regular); hide `layout` and the follicle details | About 8 params off the face |
| 29 | Done in part: Wet shows `wetness` and `clumpSize` (levels, randomness, hairScale advanced; clumpChannel shown again 2026-12-02, as every attribute param); Flyaway `standOut` 0.2 for new nodes (version 3), `frequency` and `lengthen` advanced; Braid, Bun, Tangle, Transform, Collide's `maxDepth`, HairColor hides as listed; also ToGuides, ToStrands, Part, Curl, Spectrum, Resample, BlendNeighbors, Blend, Merge, Guides per the node table. Merges of params settled 2026-12-01 without changing saved results: HairColor's `melaninRandom` and `valueRandom` and Braid's `width` and `tubeWidth` already show one at a time (by mode, by join), so they stay; Braid's two smoothness params and Tangle's `reach` go to advanced (was: Not done: merges of params (Braid's smoothness pair, HairColor's randoms, Tangle's reach)) and Propagate's down params (keyed to a number: done 2026-12-01, shown while `down` is above 0). **Wet** to `wetness` and `clumpSize`; hides on Tangle, Flyaway (and `standOut` from 0.5 to the presets' 0 to 0.35), Braid, Bun, Transform, Bend, Collide's `maxDepth`, HairColor, Propagate | Node by node |
| 30 | Done (2026-12-01): the shipped Clump Levels compound (three Clumps, each `upstreamClump` of the one before; each level's size and strength outside). **Multi-level clumping as a compound of single Clumps:** two or three Clumps inside, big to small and nested, showing size and tightness reductions outside; anyone can open it and put a Noise between levels | No new node type |
| 31 | Done (2026-12-01): the shipped Clumps with Strays compound (a Clump, then a Flyaway); nodes.md points to it instead of the expression. **Strays:** keep them Flyaway's job, paired with Clump in a compound if wanted; replace the documented expression route (`rand(7) < 0.03 ? 0.2 : 1`) with that | Per the principles |
| 32 | Done (2026-12-01): Noise `coherence`, Flyaway `distance`, Simulate `hold` and `holdProfile`, Wind `gustSize` (one over the old frequency), Merge `seamWidth`, Direction `lift` (90 less the inclination) and `liftRandom`; old names load through ParamSpec::renamedFrom (graph_io renameRetired: params, paramInputs, paramControls, links, exposes; fitting, scaling, paste and checks too). **One word per idea** (decision 4): `coherence` (Curl) against `space` (Noise); `inclination` (Direction) against lift; `preserveLength` against `keepLength`; `frequency` meaning gust size on Wind and hertz on Jiggle; Merge's `blend` against the Blend node | Renames |

### Add: worth taking

| # | Feature | From |
| --- | --- | --- |
| 33 | Done (2026-12-01, in Length version 2): `keep` above 1 extends straight on from the tip, `mode` set with a mappable `length`, `minLength`, `newGrowth` with `newGrowthLength` 6; all in LengthCS, on the GPU too. **Length modes:** trim (today), extend along the tip, set an absolute length, with a minimum; and a **new-growth share** (about 10% of scalp hairs under about 6 cm: the halo and thinning ends) | Houdini, XGen, Yeti, Blender; physics |
| 34 | Done (2026-12-01): a part's `strength` (Part::strength, 0-1, 1 hard as before, stored only below 1; Maya `set_part_strength`): Interpolate's guides and BlendNeighbors' neighbours across it weigh 1 - strength, a Clump's centers across it as 1 / (1 - strength) times as far, the Part node opens it that much (PartCS by the away vector's length); Interpolate's `partsFrom` auto finds the parts in its guides (findAutoParts). Regions' strength not taken (a region map is already a mask). **Soft parts and regions** (a 0 to 1 strength, read alike by Interpolate, Clump and Part) and auto parts found before Interpolate | Houdini's Guide Partition strength, XGen's Region Mask |
| 35 | Done (2026-12-01): `coherence` clump, each strand drawing by its clump's key (`clumpChannel`), on the GPU too. **Noise `coherence: clump`**, as Curl has, so each clump level can wave as one | XGen's Correlation |
| 36 | Done (2026-12-01): a MeshDistance field node (a mesh in; 1 within near to 0 past far, at each root or point, inverted at will); Group by mesh through it (a Group by map, MeshDistance on its value); the closest normal as its outputs nx, ny, nz (2026-12-01). **Mesh-distance fields:** an expression function or field reading a ColliderMesh (distance, closest normal), and Group by mesh | Yeti's Geometry sampler, Houdini's Guide Mask, XGen's force fields |
| 37 | Done (2026-12-01): a Lay node (the scalp or a mesh on `surface`; reach, softness, offset, strength and profile; keepLength rebuilds from the root and lays again, twice); CPU. **Lay hair onto a surface** (a Collide mode or a node): slicked and wet-on-skin hair, hair on shoulders | Blender's Shrinkwrap Hair Curves |
| 38 | Covered by the brushes there (2026-12-01): XGen's Clump brush is Attract (guide tips pulled toward the brush) with the Attribute brush's clump paint; Blender's Density brush is the Paint tab's density map on Scatter. **Clump and Density brushes** | XGen, Blender |
| 39 | Done (2026-12-01): Curl `flatness` (helix and coil turns to ellipses, at 1 a wave in the strand's plane) and `leftHanded` (with #40's handedness), on the GPU too; `roll` as a Roll node (2026-12-01: the end wound into a flat, tightening spiral under, out or toward a direction, each segment its length; on the GPU too). **Curl shapes:** `roll` (pin curls, flipped ends) and `flatness` between helix and wave | Blender's Roll, Yeti's U/V Scale |
| 40 | Done: handedness (Curl `leftHanded`, 0 for new nodes: a share of strands or clumps winding left); the ellipticity channel done (2026-12-01): RenderData's `ellipticity` (0 by default) writes it per strand; Blender's shader takes the Huang model with aspect ratio 1 - it; RenderMan's network is not wired to it yet (the channel reaches it as a primvar). **An ellipticity channel** for Principled Hair's Huang model and RenderMan's eccentricity; random curl handedness | Blender; physics |
| 41 | Done (2026-12-01): expression variable `curvature` (ScalpMesh::curvature, 1 / R on a ball: each triangle's vertex normals' spread along its edges, averaged at vertices by area), on the GPU too through the per-strand table. **Skin curvature at the root** as an expression variable | Houdini |
| 42 | Done (2026-12-01): ToGuides `by` count (that many guides) and `spread` shape (farthest-point sampling of each strand's eight points by arc length: where it grows and how it lies). **Shape-based guide reduction** for simulating dense grooms; ToGuides with an even `count` | Houdini's Guide Reduce |
| 43 | Done (2026-12-01): the probe, a level guide settled (gravity 980 cm/s^2, free past its root): with `bend` 0.5, 2 cm drooped 72 to 92 degrees and 40 cm 11 to 85 by its point count (6 to 41), so short guides were far too soft and points mattered. Simulate's `realHair` (opt-in): each joint EI / l (EI over the weight a length g l^3, l 4.6 cm by `hairScale`, times `hairStiffness`), each point the hair beside it, twist GJ 0.77 EI, the preload alike: 2 cm 0.7 to 0.85 degrees (the cantilever's 0.79), 10 cm 48 to 55, 40 cm 84.5 to 85 at any point count. Plasticity done (`plasticity`, 0 by default, `yieldAngle`: each frame a joint past the yield takes that share of the excess a second into its rest turn; held under its weight a guide creeps). Host force fields not taken: each host's fields (Maya's, Blender's) would be sampled per frame on the host side, beside the scalp's motion; the Wind node and Simulate's own wind and water cover the forces asked for. **Simulate in physical units:** stiffness, mass and drag from EI, ρA and width; plasticity; host force fields. First run a 2/10/40 cm probe: short guides may come out softer and point count may matter | Houdini, Yeti; physics |
| 44 | Done: triangle budget (2026-12-01: `triangleBudget`, segments first, then cards; off by default); LODs sharing one atlas done (2026-12-01: the glTF export's `sharedAtlas`, every level on the first one's atlas, one material and one set of maps). **Cards:** a triangle budget on the node, LODs sharing one atlas (our own idea: Unreal gives each LOD its own settings) | Unreal's `Num Triangles` |
| 45 | Done: keratin-yellow greys (HairColor `greyTint`, 0 for new nodes); Wind gusts per clump done (`coherence` clump: each clump's spot and flutter phase, on the GPU too); age-based sun bleach done (HairColor `sunBleach`, `bleachLength`: melanin faded by the length from the root, redness rising); coat done (HairColor `coat`, 0 by default: the render look's, Blender's Principled Hair Coat); Displace with displaced skin and vector displacement were there already (the scalp displaced before anything roots on it, issue #89; Displace's direction expression `vmap("name") * 2 - 1`); Merge with more inputs done (optional `c` and `d`, merged on in turn as chained Merges; the GPU preview hands such a Merge to the CPU). Smaller: Displace moving hair with displaced skin (and XGen-style vector displacement); Merge with N inputs; Wind gusts per clump; a coat control on HairColor for fur; keratin-yellow greys; age-based sun bleach | Node by node |

## Param counts

Counts exclude the common `affect`. "Basic" is not `.adv()`; conditional params may be folded.

| Node | Total | Basic / advanced | After the plan (about) |
| --- | --- | --- | --- |
| Simulate | 39 | 34 / 5 | 10 to 14 basic |
| Cards | 44 | 25 / 19 | 25 total, half hidden |
| Propagate | 34 | 29 / 5 | 23 basic unless `down` is on |
| Braid | 28 | 26 / 2 | 19 basic |
| Clump | 27 | 20 / 7 | 6 basic |
| FeatherColor | 24 | 23 / 1 | Unchanged |
| HairColor | 23 | 19 / 4 | 15 basic |
| Interpolate | 19 | 12 / 7 | 7 basic |
| Curl | 17 | 10 / 7 | 9 basic |
| Scatter | 15 | 10 / 5 | 7 basic |
| Plume | 12 | 9 / 3 | Unchanged |
| Wind | 11 | 10 / 1 | 8 basic |
| Bun | 10 | 9 / 1 | 8 basic |
| Tangle | 9 | 7 / 2 | 5 basic |
| Transform | 9 | 8 / 1 | 6 basic |
| Direction | 8 | 7 / 1 | About 6 basic |
| Jiggle | 8 | 7 / 1 | 5 basic |
| Noise | 8 | 6 / 2 | 7 basic |
| Resample | 8 | 8 / 0 | 6 basic |
| SelfCollide | 8 | 8 / 0 | 3, with locks split out |
| Bend, Blend, Flyaway, Part, Spectrum | 7 each | | 5, 3, 4, 6, 5 basic |
| BlendNeighbors, Wet | 6 each | 4 / 2 | 3 and 2 basic |
| Collide, Guides | 5 each | 3 / 2 | 2 and 1 basic |
| Flow, Gravity, Length, Width, Displace, ToGuides | 4 each | | Gravity 3; ToGuides 1 |
| Smooth, Static, Twist, ToStrands | 3 each | | ToStrands 0 |
| Cull, Merge, Subdivide | 2 each | | |
| RestoreLength | 1 | | Unchanged |

## Node by node

"Take" is what to take from the others, "Simplify" what to hide or cut, "Issue" what is wrong.

### Growth: Scatter, Interpolate, Guides, Part

Blender is the size to aim for (one node of 11 inputs scatters, interpolates and parts); Houdini
and XGen have the better parting model, a 0 to 1 strength. GroomLab leads on consistency
(Interpolate, Clump, BlendNeighbors and Tangle read the same parts and regions) and on
interpolation that keeps length: Blender's offset averaging gives strands of length 0 across a
part.

| Node | Take | Simplify | Issue |
| --- | --- | --- | --- |
| **Scatter** | Nothing | Hide `layout` (no preset uses `uvGrid`), `follicleHairs`, `follicleRadius`; label `length` as the unguided length (48 of 49 presets override it) | `randomness` 1 (white noise) by default; the density comment counts follicular units as hairs |
| **Interpolate** | Soft parts and regions; auto parts before Interpolate | See Simplify 27 | `keepCurls` 0 by default (Fix 6) |
| **Guides** | A picker for `group` and `exclude` | Take `input` and `hierarchy` off the UI | A typo in a group name throws |
| **ToGuides** | An even `count` | Replace `fraction` and `seed`; hide `channels` | Picks by ID hash: uneven spacing |
| **ToStrands** | Nothing | Cut `width` (Width's job) and `segments` (its 0 means something else than Scatter's); hide `channels` | None found |
| **Part** | Per-line strength and radius | Hide `part`; move `strength` (1) and `width` (1.5) toward the one preset's 0.35 and 0.4 | Flattens curls (Fix 12) |

### Curl and noise: Curl, Noise, Flyaway, Twist, Static, Spectrum

Nobody leads. XGen's classic Noise is the best break-up node (`Correlation`, `Preserve Length`;
the Interactive one keeps three controls); Yeti's Curl is the best compact curl. Ours is the most
correct at any resolution (points added for it), and measured the same at 8 and 64 points where
Blender's Noise changes 9 times.

| Node | Take | Simplify | Issue |
| --- | --- | --- | --- |
| **Curl** | `keepLength`; `flatness`; `roll` | Hide `spacingRandom` (presets set only `radius`, `frequency`, `randomness`, `profile`, `coherence`) | Adds 45 to 60% length (Fix 2); `weight` scales backwards (Fix 10); the default coil is 0.42 mm across (`coilWidths` 3 at 70 µm) against 2 to 5 mm measured; every strand curls the same way round |
| **Noise** | `keepLength`; clump coherence | `space` to `coherence`: strand, clump, groom | Frequency per strand, by point index, unrefined (Fix 9) |
| **Flyaway** | Nothing | Hide `frequency`, `lengthen`; re-default `standOut`; rename `stray` to `distance` | A lengthened stray runs straight on along its last segment: a spike after a Curl |
| **Twist** | Nothing | Lean | Fix 15 |
| **Static** | Nobody else has one | Nothing | None found |
| **Spectrum** | Nobody else has one | Hide `lowWavelength`, `highWavelength` | `highGain` 0 by default; bands by sample index |

### Length, width and cleanup

Blender is cleanest (each job its own node of three to eight inputs, a length keep on most);
Houdini's Set Length is the best length control (set, add or multiply, with a minimum and maximum,
cut or extend). Ours lead on resolution independence: Blender's Smooth does 7 times less on 128
points than on 16.

| Node | Take | Simplify | Issue |
| --- | --- | --- | --- |
| **Length** | Modes and new growth (Add 33) | Rename `fraction`: next to `keep` both read as a share | Squeezes channels (Fix 16); only trims, so lengthening is Transform's scale, which stretches curls |
| **Width** | A tip taper over an absolute length | Nothing | Default thins from the root; randomness 0 against a real 15 to 25% (Fix 7) |
| **Resample** | Nothing | `braidMode` to advanced; drop `braidMinSegments` and `braidMaxAngle` for the plain ones | `segments` 0 returns the input, as documented |
| **Subdivide** | Nothing | Overlaps Resample (decision 2) | |
| **Smooth** | Nothing | Lean | `profile` by point index |
| **RestoreLength** | Nothing | `even` belongs to Resample: it respaces, it does not restore | Silent pass-through with nothing wired |
| **BlendNeighbors** | Search keywords: smooth, normalize | Hide `respectParts` | Its length keep differs from Blend's |
| **Blend** | Nothing | `include` to advanced | Fix 19 |
| **Merge** | N inputs | `blend` to `seamWidth`; `strength` to advanced | Seam match keeps no length |
| **Cull** | Nothing | Nothing | None |

### Direction, collision and motion

Houdini's Guide Process puts direction, lift, bend and length in one node with one mask block; per
the principles we keep them as separate primitives. For motion without a cache nothing beats Wind
with Jiggle (Ornatrix's Oscillator is the only like).

| Node | Take | Simplify | Issue |
| --- | --- | --- | --- |
| **Flow** | Nothing | Lean | `bend` falls off by point index |
| **Bend** | Nothing | Show `direction` only with `along: direction` | Start and end by point index |
| **Direction** | A direction from a map or expression | Rename `inclination` to `lift`; drop `tangent` | Unclamped (Fix 20) |
| **Gravity** | Nothing | `stiffness` overlaps `strength`: make it a physical number | Length-blind (Fix 1) |
| **Displace** | Skin displacement; vector displacement | Nothing | Pins the root |
| **Transform** | Nothing | Hide `translateRandom`, `rotateRandom` (presets set only scale) | |
| **Collide** | A lay-onto-surface mode (Add 37) | `maxDepth` to advanced, defaulted from the scalp | |
| **SelfCollide** | Nobody else has one | Split `locks` into its own node (another algorithm, disjoint params) | |
| **Wind** | Gusts per clump | One groom-level loop range with Jiggle; `frequency` to `gustSize` | Fixes 8, 12, 18 |
| **Jiggle** | Gravity and host fields | Loop range as above | One damped spring per strand at 2 Hz; no wave travels along long hair (Fix 8) |
| **Simulate** | Host force fields; physical units | Simplify 25; `rootStiffness` to `hold` | Add 43 |

### Special looks and game export

Braids: GroomLab leads (six weaves, feed, pressed sections, ties); Blender's Braid is one node with
a tie but 22 inputs and three strands only; Ornatrix braids through Clump Patterns; XGen and
Houdini have nothing native. Wet, Tangle, Static and groom-side color: nobody else. Cards: Unreal
has the controls (budget first), we have the fidelity (cards baked from the groom's own strands,
braid tubes, feathers, LODs).

| Node | Take | Simplify | Issue |
| --- | --- | --- | --- |
| **Cards** | Triangle budget; curvature-adaptive segments; LODs sharing one atlas; a width cap | Simplify 26; show `crossCount` with its switch | |
| **Braid** | A length variation; a tie mesh choice | Hide `separate`, `clumpChannel`, `tieLength`, `tieSpacing`, `display`; merge the two smoothness params, and `width` with `tubeWidth` | Fix 13 |
| **Bun** | Nothing | Hide `axis`; `rise` in braid widths | Fix 20 |
| **Tangle** | Nothing | `reach` into `radius`; hide `clumpChannel` | Partners matched by point-index share |
| **Wet** | Clump's thickness | Simplify 29 | Pins Clump version 1, no version of its own; tips collapse toward a line; starts by share (Fix 11) |
| **HairColor** | Coat for fur; keratin greys | Merge `melaninRandom` and `valueRandom` (exclusive by mode); hide `clumpChannel`, `tipOffsetRandom`, `saturationRandom` | Fix 17 |
| **Propagate** | Nothing | Show the six `down*` params only with `down` | |
| **Plume, FeatherColor** | Nothing | Nothing | |

## Clumping in depth

### How real clumps work

- **Roots stay put**, follicles roughly evenly spaced, so clumping is zero at the root and grows
  along the length.
- **Clumps nest**, two or three levels: locks, sub-locks, wisps.
- **Dry and wet nest in opposite directions.** A dry lock is tight in its middle and splits into
  wisps toward the tip. Wet hair forms small bundles near the root that merge into bigger ones
  toward the tip (Bico et al. 2004): a bigger bundle needs a longer free length.
- **A clump has thickness:** N hairs of width d pack no tighter than radius (d/2)·√(N/φ), φ about
  0.5 to 0.9.
- **Hair does not stretch,** so a dry clump's tips are ragged unless the hair was cut that way.
- **Clumps differ** in size and tightness, and some hairs escape.

### GroomLab today

Each strand point moves toward its clump's axis by a plain lerp (`look.slang:2729`), the strength
times the `profile` ramp. Strands are assigned to the nearest center by root on the rest scalp, so
clumps hold still on a deforming head; centers are picked evenly with stable IDs; clumps never
cross a part, a region, a tube or a braid section; `volumize` gathers strands into a round lock
where none cross; `upstreamClump` nests a Clump inside an earlier one (the Graph Editor sets it when
a Clump is added after a Clump). Wet chains nested Clumps internally, largest first.

Gaps: zero thickness at strength 1 unless `volumize` is set by hand (Fix 4); `pastTip fit` takes
the axis's length (Fix 5); sub-clumps vanish at the tip when both levels' profiles reach 1 there;
27 params, 20 basic; `centersFrom`'s five modes flatten three questions (own or connected centers,
follow the hair or the curves, stay inside earlier clumps); `upstreamChannel` and `regionChannel`
both mean "stay within this channel's groups"; a negative `strength` is another tool (repel).

### The other tools' clumping

| | Houdini | XGen | Yeti | Blender | Ornatrix | GroomLab |
| --- | --- | --- | --- | --- | --- | --- |
| **Centers** | Subset of hairs by size, or clump curves | Points by density or at guides, written to a Ptex map | Subset of fibres by radius, or a second input | Hair curves by distance, or a guide map | Count, guides or external strands; made by a button | Even spots on the scalp by size or count, or an input |
| **Levels** | In one node (fractal); nesting not stated | Stack; nested by control map | Stack, large to small; nesting not stated | Stack; not nested *(inferred)* | Stack; nested only if wired | Chain; nested automatically in the editor |
| **Length** | Keeps length differences; extend or shorten to match | Preserve, 0 to 100 | Maintain length; conform if longer | Preserve length (off) | Preserve strand length | Fit or extend; never preserved |
| **Thickness** | From hair width | Volumize, offset | None found | Tip spread only | Absolute size with ramp | `volumize` by hand |
| **Strays** | Amount, rate, falloff | Clump and copy variance | Fly away | None | Flyaway fraction and amount | Strength random; Flyaway |
| **Parts** | Ignores Guide Partition (forum) | Docs: can cross a part | Obey parting, on | None (legacy children: parting) | Respected, plus regions | Respected, plus regions, tubes, braid sections |
| **Stability** | Popped on animated guides (Houdini 16 to 17) | Maps regenerated on update | Not found | Not checked | Guide-based clumps go stale | Rest scalp, stable IDs, nothing baked |

XGen's kernels also skip any hair whose point count differs from its clump guide's and cut longer
hairs to the guide's length; Blender's clumps meet at one point at the tip.

### Proposed Clump node

On the face, six controls: `size` (a length), `strength` (0 to 1, paintable), `profile`, thickness
(1 as tight as the strands' widths allow, 0 onto a line; reads the widths a Width before it sets,
and says so in a note without one), `keepLength` (on for new nodes; reuses the repel branch's
per-segment restore) and the advanced fold for the rest: center `randomness`, per-clump strength
and thickness, a tip spread, flatness, `copyAmount`, the output channels. Centers are automatic
unless something is wired in; one `within` channel can replace `upstreamChannel` and
`regionChannel`. Repel becomes its own node instead of a negative strength.

Not copied: baked maps (XGen classic) and stored clumps made by a button (Ornatrix), which go stale;
Blender's `Existing Guide Map`, on by default, which makes a second Clump reuse the first one's
guides *(inferred)*; centers picked on the moving hair.

### Multi-level clumps

A compound of single Clumps (owner's decision): two or three inside, big to small and nested,
showing `size`, `strength` and the size and tightness reductions outside; an unused level sits at
strength 0. With Noise's `coherence: clump` (Add 35) and each level writing its own channel, "wave
the big locks, frizz the small ones" is two Noise nodes after the compound, so most people never
open it. Default the big level's profile to relax toward the tip so sub-clumps show there (dry
hair); Wet stays the node for hair that merges toward the tip. Note that a nested Clump
(`upstreamClump`) previews on the CPU today (`look_chain.cpp:2083`); porting it to the GPU makes the
compound fast.

## Physically grounded defaults

For presets per hair type, from the [physics report](node_review/physics.md) section 9. Widths are
diameters in cm.

| Hair type | Hairs/cm² | Width | Width spread | Ellipticity | Curl | ℓ (cm) |
| --- | --- | --- | --- | --- | --- | --- |
| European straight to wavy | ~220 (95 units × 2.3) | 0.0074 | 0.2 | 1.4 | waves r 3 to 5 cm; curls r 1.5 to 3 | 4.7 |
| East Asian straight | ~175 | 0.0095 | 0.15 | 1.35 | none | 5.7 |
| Curly | ~195 | 0.0077 | 0.25 | 1.5 | r 0.3 to 1.5 cm, pitch about 2 diameters | 4.8 |
| Coily | ~165 | 0.0078 | 0.3 | 1.6 to 1.9 | diameter 0.2 to 0.5 cm, about 2.5 twists/cm | 4.8 |
| Vellus | 20 to 60 | 0.002 to 0.003 | 0.3 | 1.1 | none | ~2 |

Also: Scatter `randomness` 0.3 with follicles on; new growth 10% under 6 cm on scalps, none on
trimmed fur; Width a constant shaft with an uncut tip taper of about 0.5 cm; inclination 80° at the
hairline, 45 to 60° mid-scalp; E 4 GPa dry, 2 GPa wet, ρ 1.32 g/cm³; greys slightly yellow.

## The other tools at a glance

Beyond the plan, what each has that we lack:

- **XGen:** vector-displacement deformation (sculpt a groom change in ZBrush or Mudbox), archive
  primitives with LODs. Its defaults are absolute and unusable without retyping (1 hair/cm², 1 mm
  widths, 5 CVs), its workflow needs files on disk (clump maps, `mesh.abc` for collision), and
  Interactive Grooming has no curl, gravity or wind modifier.
- **Yeti:** paint Randomize and Sample modes, Maya fields in the simulation, live XGen import,
  Width's `Minimum Width`.
- **Blender:** Geometry Nodes' full generality with every asset editable; the Huang elliptical-fibre
  shader. Every default is a fixed metric number, and its Noise, Frizz and Smooth change with point
  count.
- **Houdini:** camera-adaptive pruning with width compensation, guide advection through velocity
  fields, plasticity and breaking, Guide Deform's shape-matched capture, a deep feather toolset. No
  curl node, no braids, color only in the shader.
- **Ornatrix** (first pass only): stored clumps with per-clump overrides and Clump Patterns for
  braids; every parameter in scene units, so curl size depends on scene scale (Ephere staff, 2020).
- **Unreal's Hair Card Generator** (first pass only): budget-first filters (`Num Clumps`,
  `Num Flyaways`, `Num Triangles`, `Num Textures`), each LOD its own settings; marked Experimental,
  and Epic staff say it is little tested on fur.

Not worth copying: a physics sculpt brush (rejected before), Houdini's multi-operation node and
object-level groom objects, Yeti's Region of Interest, Blender's absolute metric defaults and
offset-averaging interpolation.

## Where GroomLab leads

Worth keeping, and worth saying in the docs:

- **Scale-fitted, physically sized defaults** (Width 70 µm, curls 1 cm across).
- **Resolution independence, measured:** Noise, Curl, Smooth and Gravity give the same shape at 8
  and 64 points.
- **Interpolation that keeps length.**
- **Nodes nobody else has:** Curl with coils in strand widths and weighted ringlets, Braid and Bun,
  Wet, Static, SelfCollide, Tangle, Spectrum, Part with auto parts, Flyaway, Gravity.
- **Groom-side color** the same in every renderer and engine; **cards baked from the groom's own
  strands**.
- **Motion without caches** (Wind, Jiggle, SkinResponse) and a simulation with gravity preload,
  water and rain.
- **Workflow:** one graph, a 5 ms redraw, the preview is the render's strands, brushing that
  survives upstream edits, Maya, Blender and the app from one engine.

## Decided

Owner, 2026-11-30:

- **Presets always pick up the newest nodes** when a release ships, so people start from the most
  up-to-date code; a node's version goes up at most once per release.
- **Physical lengths are absolute**, the most accurate choice: ℓ (4.6 cm), the taper length, the
  wet start and the new-growth length are real lengths in the engine's centimetres. A groom made at
  the wrong scale, or the scale tests' tenth-size head, then hangs differently, as real hair of
  that size would; `ScaleInvariance` exempts the physics nodes.
- **`keepLength` on by default** for new Curl, Noise, Clump and Twist nodes.
- **Curl's `frequency` counts turns per unit of hair length** once Curl keeps length.
- **Curly presets accept the shorter reach** keeping length gives them; they are not lengthened to
  keep today's silhouette.
- **A hair scale param** on Gravity, Jiggle and Wind (1 by default) multiplies the lengths they
  read, so a groom built at another scale sets it once (open decision 1).
- **Gravity version 2 ships**, presets updated to it like every other node (open decision 2, for
  Gravity).
- **Physics params read as real hair** (owner, 2026-11-30: "whatever is more intuitive and accurate"):
  Jiggle's `stiffness` (1 real hair, each strand's frequency by its length) replaces `frequency`
  for new nodes; Wind's `strength` is its push over the hair's weight.

Owner, 2026-12-01:

- **Noise frequency per unit length** in strand space, presets converted (accepting looks shifting on
  other grooms); **Braid keeps length** against the longest strand of each braid.
- **Renames, all of them** (decision 4), old names still loading; **panels cut as proposed**
  (decision 5); of the new-node defaults only **Flyaway `standOut` 0.2** (Clump's `clumpBy` and
  Scatter's randomness and follicles stay); **split the jobs out** (decision 3): Subdivide into
  Resample, `take: length` out of Interpolate, SelfCollide's `locks` into a node of its own, Repel
  out of Clump.

## Open decisions

Each changes saved looks or moves a param, so it needs a yes first. Decisions 2 to 5 were answered
2026-12-01 (above).

1. **Physics on absolute lengths in detail** (phase 5): whether a stylized or wrong-scale groom
   gets a "hair size" factor on Gravity, Jiggle and Wind.
2. **Which other looks change for new nodes:** Gravity v2, Width's default, `keepCurls`,
   `clumpBy`, Scatter's randomness and follicles, Part's strength and width, Flyaway's `standOut`;
   and node versions for the kernel fixes that change looks (Noise per length, Twist, Part, Wind,
   Braid).
3. **Moving jobs between nodes:** Subdivide into Resample, `take: length` out of Interpolate,
   SelfCollide's `locks` into a node of its own, Repel out of Clump (all done 2026-12-01: Resample's
   subdivide mode, saved Subdivides loading as it; the GuideLength node, an inner Interpolate of take
   length, Interpolate's `take` kept for saved nodes; the Repel node, an inner
   Clump of the strength negated; Clump's strength 0-1 on its panel, a saved negative one still repels; and the PressLocks node,
   SelfCollide's locks mode, its `mode` advanced). Under the principles, splitting
   a second job out is in keeping; folding a primitive away needs a reason.
4. **Renames** (Simplify 32): `space` to `coherence`, `stray` to `distance`, `rootStiffness` to
   `hold`, `frequency` to `gustSize`, Merge's `blend` to `seamWidth`, `inclination` to `lift`.
5. **How far to cut the panels:** about 6 shown on Clump, 10 to 14 on Simulate.

## Not verified

- Nothing was rendered for this note; the visual weight of each fix is the physics report's
  estimate, and `cinematic_hair`'s guide Clump pulling the big locks' wave back is read from the
  wiring, not a render.
- The Simulate scaling (short guides softer, point count mattering) was confirmed by the 2/10/40 cm
  probe on 2026-12-01 (Add 43), and `realHair` fixes it.
- Houdini and Yeti give few defaults; Houdini 22's custom clump curves come through the first input
  per the docs and a fourth input per a Houdini 19 forum thread.
- The physics report's density and growth figures come from a review table (the primary pages
  refused automated reads); Lasisi's curvature unit, the taper length and the packing fractions are
  inferred.
- Autodesk's and Blender's forums and trackers, the yeticentral forum and Yeti's braid article
  could not be read.

## Sources

Each report in [node_review/](node_review/) lists its own sources. The first pass's, read
directly on 2026-11-30 except where marked:

- **Houdini:** sidefx.com/docs/houdini nodes `sop/hairclump`, `sop/hairgen`, `obj/hairgen`,
  `sop/guideprocess`, `sop/guidepartition`, `obj/haircardgen`, `out/haircardtex`; forum topics
  49333, 84490, 67806, 82559, 83012, 62132, 48826.
- **XGen:** Autodesk help (Maya 2017 to 2023) on the Clumping, Noise, Coil, Cut, Wind, Collision,
  Region Control and Spline attributes, Generate Clumping Maps, Work with Clump modifiers.
  forums.autodesk.com and polycount refused automated reads.
- **Yeti:** docs.peregrinelabs.com node pages, the simulation page and release notes 4.0 and 5.1.
- **Blender:** Blender 5.2's `datafiles/assets/nodes/procedural_hair_node_assets.blend` and `bpy`,
  read locally; blenderartists.org/t/problems-with-hair-clumping-in-geo-nodes/1529384.
- **Ornatrix:** ephere.com Ornatrix docs (Max 9 Clump Modifier; Maya 3 Clumping; Maya 5 Long
  Straight Hair Breakdown; Max 5 Frizz; C4D 1 Curl; Max 4 Length; Max 7 Change Width) and forum
  threads 13162 and 13442.
- **Unreal:** dev.epicgames.com, "Hair Card Generator for Grooms in Unreal Engine"; forum thread
  "Tutorial: Hair Card Generator" (pages 1 to 3).
- **Physics:** Bico, Roman, Moulin, Boudaoud, *Elastocapillary coalescence in wet hair*, Nature
  432, 2004; the rest in the [physics report](node_review/physics.md).
