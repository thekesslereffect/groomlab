# GroomLab against XGen, Yeti, Blender and Houdini: usability, simplicity, physical accuracy

Research note, 2026-11-30. Nothing here is built yet. Five independent passes compared GroomLab's
nodes with XGen, Yeti, Blender and Houdini, and with measured facts about real hair, on three axes:
how fast an artist gets a good result (usability), how few nodes and params a look needs
(simplicity), and how much the result shapes and moves like real hair (physical accuracy). The
full reports are in [market_comparison/](market_comparison/); this note is the synthesis. The
passes did not read [node_comparison.md](node_comparison.md) or
[clump_comparison.md](clump_comparison.md): the last section compares the two analyses.

## Contents
- [How the research was done](#how-the-research-was-done)
- [Summary](#summary)
- [Scorecard](#scorecard)
- [The one big gap: absolute lengths](#the-one-big-gap-absolute-lengths)
- [Ranked changes](#ranked-changes)
- [What the others have that we lack](#what-the-others-have-that-we-lack)
- [Where GroomLab leads](#where-groomlab-leads)
- [Physically grounded defaults](#physically-grounded-defaults)
- [Decisions for the owner](#decisions-for-the-owner)
- [Compared with the cloud session's notes](#compared-with-the-cloud-sessions-notes)
- [Not verified](#not-verified)

## How the research was done

| Pass | Evidence |
| --- | --- |
| [XGen](market_comparison/xgen.md) | Firsthand from Maya 2027: every node type `xgenToolkit` registers, with attributes, defaults, ranges and ramps; a classic description built through `xgenm` and its FX modules' defaults; XGen's OpenCL kernels for Clump, Noise, Cut, Scale and Collision; its 20 shipped presets |
| [Yeti](market_comparison/yeti.md) | All 73 pages of docs.peregrinelabs.com (nodes, samplers, grooming, simulation, braids, release notes 3.5 to 5.3.1). The docs give names, rarely defaults |
| [Blender](market_comparison/blender.md) | Firsthand from Blender 5.2 run headless: every hair node asset's inputs, defaults and internal graph, curves sculpt brushes, both Principled Hair models, legacy particle hair, Hair Dynamics; the assets **run and measured** on test strands (length, reach, point-count dependence), and ours measured the same way through `groomlab_core` |
| [Houdini](market_comparison/houdini.md) | The Houdini 22.0 docs for every groom SOP and object, Vellum hair and the card tools, and the SideFX forum. Few defaults are stated |
| [Physics](market_comparison/physics.md) | Papers and cosmetic-science sources (Goldstein 2012 on hair mechanics, Bertails 2006 super-helices, Bico 2004 wet coalescence, Loussouarn on density and curl types, d'Eon and Chiang on shading), against our kernels |

Our side came from `docs/reference/nodes.md`, the ParamSpecs, `look.slang` and the 49 shipped
presets. The headline claims were checked again against the code before they went in here: Curl's
added length, Gravity's length-blind droop, Jiggle's fixed 2 Hz, Scatter's 80/cm² and its comment,
Width's linear default taper, `coilWidths` 3, `keepCurls` 0, and the two stale names in the user
guide.

## Summary

- **On usability GroomLab wins nearly every family against all four.** Defaults fitted to the
  scalp (XGen starts at 1 hair/cm² and 1 mm widths; Blender's defaults make 10 cm fur 11 times
  longer), one graph in three hosts, a GPU preview of the render's own strands, procedural brushing
  that survives upstream edits, and no maps to regenerate or files to export.
- **On simplicity Yeti and Blender beat us.** Yeti has 27 nodes and 6 samplers against our 77
  operators; Blender's Clump does its job with 12 inputs, Yeti's Simulate with about 14 against our
  34. Our panels show params no shipped preset touches.
- **On physical accuracy we lead on structure** (Gravity, SelfCollide, Static, Wet from the
  coalescence physics, a rod simulation with preload, melanin color) **but break two basic rules**:
  - **Hair keeps its length.** Curl makes strands 45 to 60% longer (measured 10 cm to 15.3 cm at
    the defaults); Noise and Clump also change length. Yeti, Blender, XGen and Ornatrix put a keep
    length switch on these nodes; we need a RestoreLength node and a reference wire.
  - **Physics runs on absolute lengths.** Nearly every node measures along the strand by its share
    of the length, so 2 cm fur and 50 cm hair hang, jiggle, catch the wind and clump wet the same
    way. Real hair stands when short and hangs when long.
- **Being the best on all three axes** means: fix those two rules, cut the visible params to what
  looks use, and keep everything we already lead on. Nobody on the market gets curl shrinkage or
  length-aware droop right in a procedural node, so both are leads, not catch-ups.

## Scorecard

Who is better on each axis, per family, by pass. "GL" is GroomLab.

| Family | Usability | Simplicity | Physical accuracy |
| --- | --- | --- | --- |
| Growth (Scatter, Interpolate, Part) | GL against all four | GL against XGen and Houdini; even with Yeti | GL; tie with Houdini |
| Clumping | GL against all four | Yeti; Houdini (levels in one node); tie with XGen | GL on structure (parts, nesting, wet); Houdini on thickness from width; Yeti on length |
| Curl, noise, frizz, flyaway, twist | GL against all four | GL; even with Yeti | Mixed: our curl is richer but adds length; XGen's noise has an absolute wavelength and keeps length |
| Length, width, resample, smooth | GL, but Houdini on length modes | Even | GL, but a poor Width default |
| Direction, gravity, collide, motion, simulate | GL against all four | Yeti (far fewer sim params) | GL on collide, self-collide, static shaping; Houdini on gravity scaling and sim depth |
| Braids, wet, color, cards | GL against all four | GL; Yeti per node | GL (nobody else has wet, groom-side color or cards baked from the strands) |
| Brushes and guide tools | GL | Even | n/a |

## The one big gap: absolute lengths

Real hair is ruled by a few absolute lengths ([physics](market_comparison/physics.md) section 0):

| Length | Human scalp hair | What it decides |
| --- | --- | --- |
| Gravito-bending length ℓ = (EI/ρgA)^(1/3) | 3.5 to 6 cm (4.6 cm at 70 µm) | short hair stands, long hair hangs; droop grows about as (L/ℓ)³ |
| Self-buckling height, about 2ℓ | 7 to 12 cm | how tall hair can stand |
| Curl survival length, about ℓ³/R² | 10 cm for 3 cm waves, 1.5 m for 2.5 mm coils | which curls stretch out under their weight |
| Wet coalescence length | 0.5 to 3 cm | where wet clumps start |

Ours measure in shares of each strand's length: Gravity (`look.slang:4423-4426`: both the load and
the step are divided by the strand's length), Width's taper, Wet's start (`wet_op.cpp:41-45`),
Noise in strand space, Flyaway, Wind, and Jiggle (one 2 Hz spring for every strand,
`motion_ops.cpp:355`). Four of the five passes independently ranked length-aware Gravity first.

**This must not break scale fitting.** GroomLab's rule is that a groom looks the same at any scene
scale, and `ScaleInvariance` tests every preset for it. A bare (L/ℓ)³ with ℓ fixed at 4.6 cm would
break that. The fix keeps it: ℓ becomes a length param fitted to the scalp like every other length,
4.6 cm on a real-size head. Scaling the whole scene scales ℓ with it, so the look holds; what
changes is that short and long hair *on the same groom* now behave differently, as they do in life.

## Ranked changes

Each item says how many passes asked for it. "New nodes" means new nodes get the change and saved
ones keep their look through `formerDefault` or a node version, as the conventions allow.

### Fix: the result is physically wrong today

| # | Change | Asked by | Evidence |
| --- | --- | --- | --- |
| 1 | **Gravity knows length:** droop scales as (L/ℓ)³, ℓ a fitted length (4.6 cm default), optionally the strand's width (ℓ ∝ d^(2/3)). `strength` 1 then means real hair. Node version 2 | XGen, Yeti, Houdini, Physics | `look.slang:4423-4426` |
| 2 | **Curl keeps the hair's length:** the curl shortens the strand's reach instead of lengthening the hair, the real shrinkage of curly hair. On for new nodes | Yeti, Blender, Houdini, Physics | Measured +45 to 53% at the defaults; helix factor √(1+(2πrf)²) = 1.61; only `weight` keeps wire length today |
| 3 | **`keepLength` on Noise and Clump** (and Twist, Displace): one switch, one walk, the same name everywhere | XGen, Yeti, Blender, Houdini | NoiseCS offsets points (`look.slang:2873`); Clump restores length only when repelling (`look.slang:2729-2739`) |
| 4 | **Clump thickness from strand width:** a lock never packs tighter than radius (w/2)·√(N/φ), so strength 1 no longer collapses it to a line | Houdini, Physics | Plain blend toward the axis (`look.slang:2729`); Houdini's Accurate Bundling |
| 5 | **Clump's `pastTip fit` erases uneven ends:** tips are mapped onto the center's tip, so a Length before a Clump is undone. Default to keeping lengths, or map only up to each strand's own length | XGen, Yeti, Physics | Five presets put Length before such a Clump |
| 6 | **Interpolate `keepCurls` on for new nodes** (or automatically when the guides curl): strands between curly guides out of step come out straight | Blender | `interpolate.cpp:1255`, default 0 |
| 7 | **Width default: a constant shaft and a tip taper**, randomness about 0.2. Today the default thins linearly to 0.3 over the whole strand, so mid-lengths render about 35% thin | Yeti, Physics | `shape_ops.cpp:242`; all 32 preset Widths replace it |
| 8 | **Jiggle and Wind know length:** each strand's own frequency, f from L and width (fur rings at tens of Hz, 30 cm hair near 1 Hz) | Physics | One 2 Hz spring for every strand |
| 9 | **Noise frequency per unit length, by arc length, with Curl's refinement:** today strand space gives every strand the same number of waves, read by point index, with no limit to what the points can show | XGen, Houdini | `look_ops.cpp:2401`; Houdini's Limit Frequency To Representable Values |
| 10 | **Curl `weight` scaled physically:** stretch grows with the length below × R², so tight coils hold and loose waves fall out. Today it counts turns below, which gets that backwards | Physics | `nodes.md` Curl row; Miller 2014 |

### Simplify: fewer params, better defaults

| # | Change | Asked by | Evidence |
| --- | --- | --- | --- |
| 11 | **Clump `clumpBy` defaults to `size`** for new nodes | XGen, Yeti, Houdini | 20 of 23 preset Clumps set it |
| 12 | **Clump's panel to about 10 params:** `clumpChannel`, `centerWeight`, `pastTip`, `followTubes`, `respectParts`, `copyAmount`/`copyNeighbors` to advanced; `flatAlong` only with flatness | XGen, Blender | Presets use `clumpBy`, `size`, `strength`, `profile`, `strengthRandom` |
| 13 | **Strays:** keep them a primitive of their own (Flyaway after the Clump, or a per-strand strength) rather than a `strays` share inside Clump, per the owner's principle; a compound can pair Clump and Flyaway. What is worth fixing is that the documented route is an expression, `rand(7) < 0.03 ? 0.2 : 1` | Yeti (Houdini, Ornatrix have it inside) | `nodes.md` Clump row |
| 14 | **Simulate panel from 34 to about 14:** wind behind its switch, water and rain settings under their condition | Yeti | `everyday_sim` sets 6 |
| 15 | **Scatter defaults:** fix the "a head is 80 to 120" comment (that is follicular units; hairs are about 160 to 230/cm²), follicles on and `randomness` about 0.3 for new nodes | Houdini, Physics | `scatter.cpp:473`; real follicles are near-regular |
| 16 | **Multi-level clumping as a compound of single Clumps** (owner's decision): two or three Clumps inside, big to small and nested, showing size and tightness reductions outside; anyone can open it and put a Noise between levels | Houdini's Fractal Clumping, for the controls | Wet already chains nested Clumps internally (`wet_op.cpp:130`) |

### Add: worth taking

| # | Feature | From |
| --- | --- | --- |
| 17 | **Length modes:** trim (today), extend along the tip, set an absolute length, with a minimum; and a **new-growth share** (about 10% of scalp hairs under about 6 cm: the halo and thinning ends) | Houdini, XGen, Yeti; Physics |
| 18 | **Mesh-distance fields:** an expression function or field reading a ColliderMesh (distance, closest normal), and Group by mesh: shorten or flatten fur under a strap | Yeti's Geometry sampler, Houdini's Guide Mask, XGen's local force fields |
| 19 | **Lay hair onto a surface** (a Collide mode or a node): slicked and wet-on-skin hair, hair on shoulders | Blender's Shrinkwrap Hair Curves |
| 20 | **Clump and Density brushes** | XGen, Blender |
| 21 | **Curl shapes:** `roll` (pin curls, flipped ends) and an `aspect` between wave and helix | Blender's Roll, Yeti's U/V Scale |
| 22 | **An ellipticity channel** for Principled Hair's Huang model and RenderMan's eccentricity; random curl handedness | Blender, Physics |
| 23 | **Skin curvature at the root** as an expression variable | Houdini |
| 24 | **Shape-based guide reduction** for simulating dense grooms | Houdini's Guide Reduce |
| 25 | **Simulate in physical units:** stiffness, mass and drag from EI, ρA and width; plasticity. First run a 2/10/40 cm probe: the physics pass suspects short guides come out softer and point count matters | Houdini, Physics |

### Docs

- `USER_GUIDE.md:334` names Clump's `flatten`; the param is `flatAlong`.
- `USER_GUIDE.md:360-365` describes a Collide `smoothing` param that does not exist.
- `deform_ops.cpp:360` says Gravity follows "Yeti's gravity node"; Yeti's docs list none (Bend is
  the nearest).
- Scatter and Interpolate have no parameter table anywhere in `docs/reference`.

## What the others have that we lack

Beyond the ranked list:

- **XGen:** vector-displacement deformation (sculpt a groom change in ZBrush or Mudbox), archive
  primitives with LODs.
- **Yeti:** paint Randomize and Sample modes, Maya fields in the simulation, live XGen import.
- **Blender:** Geometry Nodes' full generality, every asset editable.
- **Houdini:** camera-adaptive pruning with width compensation, guide advection through velocity
  fields, plasticity and breaking, a deep feather toolset, Guide Deform's shape-matched capture.

Not recommended by the passes: a physics sculpt brush (rejected before), Houdini's multi-operation
node, object-level groom objects, Yeti's Region of Interest, Blender's absolute metric defaults and
offset-averaging interpolation.

## Where GroomLab leads

Worth keeping, and worth saying in the docs:

- **Scale-fitted, physically sized defaults** (Width 70 µm, curls 1 cm across) against fixed units
  everywhere else.
- **Resolution independence, measured:** our Noise, Curl, Smooth and Gravity give the same shape at
  8 and 64 points; Blender's Noise changes 9 times, its Smooth 7 times. XGen's clump kernels skip
  hairs whose point count differs from their guide's.
- **Interpolation that keeps length:** Blender's offset averaging gives strands of length 0 across a
  part.
- **Nodes nobody else has:** Curl with coils sized in strand widths and weighted ringlets, Braid and
  Bun, Wet, Static, SelfCollide, Tangle, Spectrum, Part with auto parts, Flyaway, Gravity.
- **Groom-side color** that is the same in every renderer and engine, and **cards baked from the
  groom's own strands**.
- **Motion without caches** (Wind, Jiggle, SkinResponse) and a simulation with gravity preload,
  water and rain.
- **Workflow:** one graph, a 5 ms redraw, the preview is the render's strands, brushing that
  survives upstream edits, Maya, Blender and the app from one engine.

## Physically grounded defaults

From [physics](market_comparison/physics.md) section 9, for presets per hair type. Widths are
diameters in cm.

| Hair type | Hairs/cm² | Width | Width spread | Ellipticity | Curl | ℓ (cm) |
| --- | --- | --- | --- | --- | --- | --- |
| European straight to wavy | ~220 (95 units × 2.3) | 0.0074 | 0.2 | 1.4 | waves r 3 to 5 cm; curls r 1.5 to 3 | 4.7 |
| East Asian straight | ~175 | 0.0095 | 0.15 | 1.35 | none | 5.7 |
| Curly | ~195 | 0.0077 | 0.25 | 1.5 | r 0.3 to 1.5 cm, pitch about 2 diameters | 4.8 |
| Coily | ~165 | 0.0078 | 0.3 | 1.6 to 1.9 | diameter 0.2 to 0.5 cm, about 2.5 twists/cm | 4.8 |
| Vellus | 20 to 60 | 0.002 to 0.003 | 0.3 | 1.1 | none | ~2 |

The default coil is 0.42 mm across (`coilWidths` 3 at 70 µm); measured coily hair is about 2 to
5 mm. Greys should be slightly yellow (keratin), not neutral.

## Decisions for the owner

**Owner, 2026-11-30:** GroomLab builds hair from a set of primitives and does not make the final
decision for people. So Direction and Displace stay; multi-level clumping is a compound of single
Clumps, not levels inside Clump; and features that are a node's own job stay in that node rather
than being folded into another (strays stay Flyaway's). A switch that makes a primitive correct,
such as `keepLength`, is not folding.

Still open:

1. **Physical lengths, fitted.** ℓ, taper length, wet start and the new-growth length become length
   params fitted to the scalp, so scale invariance holds while short and long hair differ. Yes?
2. **Which looks change for new nodes:** Gravity v2, Curl keeping length (and what `frequency`
   then counts: turns per length of hair or of reach), Width's default, `keepCurls`, `clumpBy`,
   Scatter's randomness and follicles. Saved nodes keep theirs.
3. **How far to cut the panels:** about 10 shown on Clump, about 14 on Simulate.

## Compared with the cloud session's notes

The cloud session's [node_comparison.md](node_comparison.md) and
[clump_comparison.md](clump_comparison.md) were written earlier today from search extracts and a
code read; this analysis used firsthand data and measurements. Both reach the same overall picture
(we lead on structure and usability, lose on surface area), but they weight things differently.

**Both found:**

- Keep length inside Noise, Curl and Clump instead of RestoreLength (the cloud's pattern 1 and
  Add 1; here items 2 and 3).
- Clump thickness from strand width, strays, `clumpBy` `size`, a smaller Clump panel.
- An absolute cut length; Scatter `randomness` about 0.3; Width flat then tapered; Simulate's
  panel cut; Noise's per-strand frequency.
- Multi-level clumping without manual wiring (the owner chose the compound).

**Only this analysis found:**

- **Length-aware Gravity as the top fix.** The cloud note mentions "droop ignores strand length"
  in one table cell but does not rank it; four of five passes here put it first, and the physics
  pass shows the same blindness in Width, Wet, Wind and Jiggle.
- **How much Curl adds:** measured, +45 to 53%, and that real curls shorten rather than lengthen.
- `keepCurls` off by default; `pastTip fit` erasing uneven ends as a ranked fix; the Width default
  as a physical error; Curl `weight` scaling backwards; Jiggle's fixed 2 Hz; new growth; the
  default coil 5 to 10 times too tight; the Scatter density comment.
- Mesh-distance fields, lay onto a surface, Roll and aspect curls, Clump and Density brushes,
  skin curvature, guide reduction, an ellipticity channel.
- Two stale param names in the user guide.

**Only the cloud notes found** (not contradicted here, and the code check earlier confirmed them):

- Kernel bugs: Part and Wind turn each segment on its own and flatten curls; Twist untwists the
  tip under a falling profile; HairColor's one-sided `melaninRandom`; Wind's flutter rate; Braid
  without feed losing hair length; Length squeezing widths; Blend's snap at weight 1.
- Profiles read by point index in about ten nodes.
- The clump chain-order contradiction (already fixed on dev) and `cinematic_hair`'s guide Clump
  pulling the big locks' wave back.
- Renames for one word per idea, and the card generator's triangle budget.

**Where they differ:**

- **Direction and Displace.** The cloud note proposes removing or folding them; here nobody did
  (XGen's pass would add vector displacement to Displace, Blender's `keepLength`). **Owner: both
  stay.**
- **Multi-level clumps.** The cloud note prefers a compound of chained Clumps (so a Noise can sit
  between levels); the Houdini pass preferred levels inside one Clump. **Owner: the compound.**
- **What "best" means.** The cloud note optimises param count; this one adds measured physics, and
  finds the larger gap there.

The two lists together make one plan: the cloud notes' kernel bugs and this note's fixes 1 to 10
are all "fix" items, and both agree on the simplifications.

## Not verified

- Nothing was rendered for this note; the visual weight of each fix is the physics pass's estimate.
- The Simulate scaling (short guides softer, point count mattering) is a code reading; it needs the
  2/10/40 cm probe.
- Houdini and Yeti give few defaults; Houdini's are inferred where marked in its report.
- The physics pass's density and growth figures come from a review table (the primary NCBI pages
  refused automated reads); Lasisi's curvature unit, the taper length and the packing fractions
  are inferred.
- Autodesk's and Blender's forums and trackers could not be read.
