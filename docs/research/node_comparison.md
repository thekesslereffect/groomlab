# Nodes compared with other tools: what to change

Research note, 2026-11-30. Nothing here is built yet. It compares GroomLab's nodes, family by
family, with Houdini, XGen, Yeti, Blender, Ornatrix and (for cards) Unreal, and lists what to fix,
simplify and add. Clump has its own note: [clump_comparison.md](clump_comparison.md). It builds on
[node_audit.md](node_audit.md) and does not repeat it.

## Contents
- [How the research was done](#how-the-research-was-done)
- [Summary](#summary)
- [Seven patterns](#seven-patterns)
- [Ranked changes](#ranked-changes)
- [Param counts](#param-counts)
- [Growth: Scatter, Interpolate, Guides, Part](#growth-scatter-interpolate-guides-part)
- [Curl and noise: Curl, Noise, Flyaway, Twist, Static, Spectrum](#curl-and-noise-curl-noise-flyaway-twist-static-spectrum)
- [Length, width and cleanup](#length-width-and-cleanup)
- [Direction, collision and motion](#direction-collision-and-motion)
- [Special looks and game export](#special-looks-and-game-export)
- [Decisions for the owner](#decisions-for-the-owner)
- [Not verified](#not-verified)
- [Sources](#sources)

## How the research was done

Five read-only passes, one per family. Each read our ParamSpecs and kernels, counted which params
the shipped presets set, and searched for what the other tools offer for the same job.

- **Our side** was read from the code. Nothing was built, run or rendered, so every "issue" below
  is a reading of the kernel, not an observed picture. Nine of the claims were checked a second
  time against the cited code and held: Part, Blend, Noise, Twist, Braid, Scatter's default,
  HairColor, Wind's flutter rate and Wet's Clump version.
- **The other tools' side is second-hand.** The vendors' documentation sites were not reachable,
  so every competitor parameter comes from web-search extracts of the official pages. Names are
  spelled as the extracts gave them, almost no defaults were recovered, and "nothing found" means
  the search showed nothing, not that the feature does not exist.

## Summary

- **Where GroomLab leads is where the others' users complain.** Stable strand IDs, nothing baked,
  one set of parts and regions read by every node, widths that follow scene scale, and nodes that
  give the same shape at any point count. Forum complaints about the other tools cluster on
  exactly these.
- **The gap is surface area.** Simulate shows 34 params, Cards 25 of 44, Braid 26, Clump 17,
  Interpolate 12. Presets touch a small share of them.
- **A handful of kernels break shapes.** Part and Wind flatten curls, Braid ignores hair length
  without feed, Twist untwists under a falling profile, and about ten profiles are read by point
  index.
- **Three features every competitor has and we lack:** keep length inside the node, noise that
  agrees across a clump or between neighbours, and an absolute cut length.

## Seven patterns

Most findings are one of these, so each is better fixed once than node by node.

1. **Keep length, one way, everywhere.** XGen, Yeti, Blender and Ornatrix all have a preserve
   length switch on noise, curl and clump. Ours needs a RestoreLength node and a reference wire.
   BlendNeighbors (`preserveLength`, a uniform scale about the root) and Blend (`keepLength`,
   segments rebuilt) already do it two different ways under two names.
2. **Read along the strand by arc length.** Profiles and matches read by point index change with
   point spacing. Beyond the audit's list: Smooth, BlendNeighbors, Blend, Bend, Flow, Noise,
   Flyaway, Tangle, Wet and Spectrum.
3. **Carry the turn down the strand.** Gravity does, so curls hang whole. Part and Wind turn each
   segment on its own, which straightens curls and waves.
4. **One word per idea.** `coherence` (Curl) against `space` (Noise); `inclination` (Direction)
   against lift; `preserveLength` against `keepLength`; `frequency` meaning gust size on Wind and
   hertz on Jiggle; `blend` on Merge clashing with the Blend node; "kinky" used for both Curl's
   `zigzag` and Noise's `kinky`.
5. **Hide what no preset sets.** The counts are in [Param counts](#param-counts).
6. **Parts as a 0 to 1 strength.** Houdini and XGen let a part or region fade; ours are a switch
   and a hard edge, and real partings fade at the crown.
7. **Budget first for games.** Unreal's card generator starts from a card, triangle and texture
   count. Ours has a triangle budget only in Python.

## Ranked changes

### Fix: the result is wrong today

| # | Change | Where |
| --- | --- | --- |
| 1 | Clump chain order: docs and two presets contradict the editor | [clump_comparison.md](clump_comparison.md) |
| 2 | Part and Wind: carry turns down the strand so curls survive | `look.slang` `PartCS`; Wind kernel |
| 3 | Braid without feed maps every strand over the whole path: hair length is lost and every end lands at the path's end | `braid_op.cpp:2260` |
| 4 | One batch: profiles and matches by arc length | Pattern 2 |
| 5 | Twist: the angle is `rate * t * profile(t)`, so a falling profile untwists the tip; integrate it. Read `turns` per clump, not per strand | `look.slang:6981` |
| 6 | Length cuts points only: widths and point channels are squeezed onto the stub instead of cut | `look.slang`, `LengthCS` |
| 7 | HairColor: `melaninRandom` is added then clamped, so very light and very dark hair vary one-sided; multiply instead | `color_ops.cpp:480` |
| 8 | Wind's flutter runs at 2 x frequency x speed Hz with no cap, and aliases at film frame rates | `motion_ops.cpp:548` |
| 9 | Smaller: Direction's lift is unclamped and can dip under the skin; Bun's start angle jumps as its axis passes a world axis; RestoreLength passes through silently with nothing wired; Merge's seam match keeps no length | Family sections |

### Simplify: no look changes

| # | Change | Effect |
| --- | --- | --- |
| 1 | Simulate: wind from a Wind node, water into its own settings, six params to advanced | 34 shown to about 10 |
| 2 | Cards: fold the six hair and feather twins, move atlas settings to the bake, hide three | 44 to about 25, half hidden |
| 3 | Interpolate: split out `take: length`, hide `blend`, `guideWeight`, `curlLength`, gate `falloff` | 12 shown to about 7 |
| 4 | Clump: six controls on the face | 17 shown to 6 |
| 5 | Scatter: hide `layout` and the follicle details; ToStrands with no params; ToGuides one even `count` | About 8 params off the faces |
| 6 | Resample takes Subdivide and RestoreLength's `even`; its braid params merge | One node and about four params fewer |
| 7 | Wet down to `wetness` and `clumpSize`; Tangle, Flyaway and Braid hides | Family sections |

### Add: worth taking from the others

| # | Feature | From |
| --- | --- | --- |
| 1 | `keepLength` on Noise, Curl and Clump | XGen, Yeti, Blender, Ornatrix |
| 2 | Noise `coherence`: strand, clump or groom | XGen's `Correlation`, Blender's `Scale` |
| 3 | Soft parts and regions, read alike by Interpolate, Clump and Part; auto parts found before Interpolate | Houdini, XGen |
| 4 | Clump thickness from strand width, and strays | Houdini |
| 5 | Length: an absolute cut length | Houdini, XGen, Blender |
| 6 | Cards: a triangle budget on the node, LODs sharing one atlas | Unreal |
| 7 | Smaller: Width taper start; Merge with N inputs; Curl `flatness`; Wind gusts per clump; host force fields in Simulate; a coat control on HairColor for fur | Family sections |

## Param counts

Counts exclude the common `affect`. "Shown" is basic params; conditional ones may be folded.

| Node | Total | Basic / advanced | After the proposals (about) |
| --- | --- | --- | --- |
| Simulate | 39 | 34 / 5 | 10 basic |
| Cards | 44 | 25 / 19 | 25 total, half hidden |
| Propagate | 34 | 29 / 5 | 23 basic unless `down` is on |
| Braid | 28 | 26 / 2 | 19 basic |
| Clump | 27 | 17 shown | 6 basic |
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
| Direction | 8 | 7 / 1 | Removed or folded |
| Jiggle | 8 | 7 / 1 | 5 basic |
| Noise | 8 | 6 / 2 | 7 basic |
| Resample | 8 | 8 / 0 | 6 basic |
| SelfCollide | 8 | 8 / 0 | 3, with locks split out |
| Bend, Blend, Flyaway, Part, Spectrum | 7 each | | 5, 3, 4, 6, 5 basic |
| BlendNeighbors, Wet | 6 each | 4 / 2 | 3 and 2 basic |
| Collide, Guides | 5 each | 3 / 2 | 2 and 1 basic |
| Flow, Gravity, Length, Width, Displace, ToGuides | 4 each | | Gravity 3; ToGuides 1 |
| Smooth, Static, Twist, ToStrands | 3 each | | ToStrands 0 |
| Cull, Merge, Subdivide | 2 each | | Subdivide folded |
| RestoreLength | 1 | | Unchanged |

## Growth: Scatter, Interpolate, Guides, Part

**Who does it best.** Blender is the size to aim for: one node of about 11 inputs scatters,
interpolates and parts. Houdini and XGen have the better parting model, a 0 to 1 strength.
GroomLab is ahead on consistency: Interpolate, Clump, BlendNeighbors and Tangle read the same
parts and regions, which XGen and Houdini users report as missing.

| Node | Take | Simplify | Issue |
| --- | --- | --- | --- |
| **Scatter** | Nothing | Hide `layout` (no preset uses `uvGrid`; three grid params go with it), `follicleHairs`, `follicleRadius`. Label `length` as the unguided length: 48 of 49 preset Scatters override it and Interpolate replaces it. Audit A10 is still open | `randomness` defaults to 1, white noise, and no preset changes it. Follicles are near-even; Houdini relaxes and Blender offers Poisson. Default new nodes to about 0.3 |
| **Interpolate** | Soft parts and regions. Auto parts, which today are found after Interpolate, so it blends across them | Split `take: length` into its own node (no preset uses it; seven `.when` gates go). Hide `blend`, `curlLength`, `guideWeight`. Show `falloff` only with `limitDistance` above 0 | Nine of its twelve basic params are never moved off default by the 44 preset nodes |
| **Guides** | A picker for `group` and `exclude` | Take `input` and `hierarchy` off the UI | A typo in a typed group name throws |
| **ToGuides** | An even `count` | Replace `fraction` and `seed`; hide `channels` | It picks by ID hash, so the guides and clump centers it makes are unevenly spaced |
| **ToStrands** | Nothing | Cut `width` (it duplicates Width) and `segments` (its 0 means something different from Scatter's); hide `channels` | Both convert nodes report category "grow" but register as "convert" |
| **Part** | Per-line strength and radius | Hide `part`; move `strength` (1) and `width` (1.5) toward the one preset's 0.35 and 0.4 | Flattens curls: see Fix 2 |

**Other tools, as extracted**
- **Houdini Hair Generate:** `Influence Radius`, `Influence Decay`, `Max Guide Count`,
  `Guide Interpolation` (`Linear Blend`, `Extrude And Blend`), `Clump Crossover`,
  `Grow Unguided Hair`, `Relax Iterations`, `Seed`. Parting lines carry `partingradius` and
  `partingstrength`. Complaints: interpolation unsuited to long hair without many guides; Guide
  Partition silently does nothing after a rest position; Hair Clump ignores partitions.
- **XGen:** `Density`, `Mask`, `Modifier CV Count`, `Region Map`, `Region Mask` (0 ignore, 1
  respect, between dampens). Complaint: a region map leaks until the same map also masks Clump.
- **Yeti:** Scatter density and `Lock Density`; guide attributes `Weight`, `Inner/Outer Radius`,
  `Attraction Profile`, `Random Attraction`, `Twist`.
- **Blender Interpolate Hair Curves:** `Density`, `Density Mask`, `Poisson Disk Distribution`,
  `Interpolation Guides`, `Distance to Guides`, `Follow Surface Normal`, `Part by Mesh Islands`,
  `Viewport Amount`, `Seed`. Bug reports: flicker between frames, guides not following
  deformation.
- **Ornatrix:** only tutorial titles were found (parting by group, a parting brush).

## Curl and noise: Curl, Noise, Flyaway, Twist, Static, Spectrum

**Who does it best.** Nobody leads the family. XGen Interactive's Noise is the best break-up
node: six controls including `Correlation` and `Preserve Length`. Yeti's Curl is the best compact
curl. GroomLab's Curl leads on correctness: one curl at any resolution with points added for it,
where XGen and Blender need counts raised by hand.

| Node | Take | Simplify | Issue |
| --- | --- | --- | --- |
| **Curl** | `keepLength`; flattened curls | Replace `shape` helix and wave with `flatness` 0 to 1 (a wave is a fully flat helix). Hide `spacingRandom`. The 8 preset Curls set only `radius`, `frequency`, `randomness`, `profile`, `coherence` | None found |
| **Noise** | `keepLength`; clump coherence | Rename `space` to `coherence`: strand, clump, groom | In strand space the frequency is per strand, so short hairs frizz finer than long ones; Curl and world space are per unit length. Read by point index |
| **Flyaway** | Nothing | Hide `frequency` and `lengthen`. Re-default `standOut` (0.5; presets use 0 to 0.35). Rename `stray` to `distance` | A lengthened stray runs straight on along its last segment, a spike after a Curl |
| **Twist** | Nothing | Lean | See Fix 5. Category says "shape", the registry "look" |
| **Static** | No equivalent found elsewhere | Nothing | None found |
| **Spectrum** | No equivalent found elsewhere | Hide `lowWavelength`, `highWavelength` | `highGain` defaults to 0, so a new node is not the identity its docs describe. Bands are filtered by point index |

**Other tools, as extracted**
- **Houdini Guide Process:** Frizz (`Frequency`, `Random Frequency`, `Amplitude`,
  `Random Amplitude`, `Curve Mask`, `Noise Mask`), Wave, Bend. Curl is Hair Clump's `Curling`.
- **XGen:** Noise (`Frequency`, `Magnitude`, `Magnitude Scale`, `Correlation`, `Mask`,
  `Preserve Length`), Coil (`Count`, `Radius`, each with a scale ramp). Complaint: Noise "affects
  the overall hair rather than the clumps".
- **Yeti:** Curl (`Curl`, `Curl Random`, `Phase Random`, `Root Curl`, `Tip Curl`, `Length`,
  `U/V Scale`, `Maintain Length`), Scraggle (`Scraggle`, `Percentage`, `Frequency`,
  `Maintain Length`).
- **Blender:** Curl (`Factor`, `Radius`, `Frequency`, `Curl Start`), Frizz (`Factor`, `Distance`,
  `Shape`, `Preserve Length`), Hair Curves Noise (`Scale`, `Scale along Curve`), Roll.
- **Ornatrix:** Frizz (`Amount`, `Scale`, `Outlier Frizz Amount`, `Preserve Strand Length`), Curl
  (`Magnitude`, `Phase`, `Noise Amount`). Complaints: curl size depends on scene scale; curls
  stronger on one side of the head.

## Length, width and cleanup

**Who does it best.** Blender for cleanup: each job is one node of two to five inputs, and it cut
its Smooth from six inputs to two. Houdini's Set Length is the best length control: set, scale or
add in one operation, with a minimum and maximum. GroomLab's Resample and Smooth are ahead on
resolution independence.

| Node | Take | Simplify | Issue |
| --- | --- | --- | --- |
| **Length** | An absolute cut length; lengthening, so Transform is not needed for it | Rename `fraction`: next to `keep` both read as a share | See Fix 6 |
| **Width** | A taper start; a taper over an absolute length | Nothing | The default profile thins from the root. Flat, then a taper near the tip, is what the others' taper controls give |
| **Cull** | Nothing | Nothing | None |
| **Resample** | Nothing | `braidMode` to advanced; drop `braidMinSegments` and `braidMaxAngle` for the plain ones | `segments` 0 with `even` returns the input |
| **Subdivide** | Nothing | Fold into Resample as a mode | Overlaps Resample |
| **Smooth** | Nothing | Lean | `profile` by point index, though the node promises independence from point count |
| **RestoreLength** | Nothing | Move `even` to Resample: it respaces, it does not restore | Silent pass-through with no reference wired |
| **BlendNeighbors** | Search keywords: smooth, normalize, blend | Hide `respectParts` | Its length keep differs from Blend's |
| **Blend** | Nothing | `include` to advanced | With `keepLength`, a point whose weight is exactly 0 or 1 snaps to that look's own point after earlier points were integrated, so a profile that reaches 1 only at the tip can jump there (`look.slang`, `BlendCS`) |
| **Merge** | N inputs | Rename `blend` to `seamWidth`; `strength` to advanced | Seam match keeps no length and searches by current roots |

**Other tools, as extracted**
- **Houdini:** Set Length (set, multiply, add, subtract; `Min Length`, `Max Length`), Smooth,
  Straighten, one masking block. Complaints: width against `pscale` confusion; proportions break
  when the scene is rescaled.
- **XGen:** `Length`, `Width`, `Taper`, `Taper Start`, `Width Ramp`; Cut modifier (`Cut Mode`
  Absolute or Relative, `Amount`, `Min Remaining Length`). Complaint: width sliders with no effect,
  put down to scene units.
- **Yeti:** Width (`Base Width`, `Tip Width`, `Base/Tip Parameter`, `Minimum Width`), Resample,
  Blend, Merge (`Number of Inputs`).
- **Blender:** Trim Hair Curves, Set Hair Curve Profile, Smooth Hair Curves (`Amount`, `Shape`),
  Blend Hair Curves, Restore Curve Segment Length.
- **Ornatrix:** Length, Change Width, Strand Detail, Normalize Strands. Complaint: Length
  shrinking instead of scaling with scene scale.

## Direction, collision and motion

**Who does it best.** Houdini's Guide Process *(inferred from the extracts)*: direction, lift,
bend and length are operations of one node with one shared mask block. For motion without a
cache, nothing found beats Wind with Jiggle; Ornatrix's Oscillator is the only like.

| Node | Take | Simplify | Issue |
| --- | --- | --- | --- |
| **Flow** | An `along: direction` mode, if Direction goes | Lean | `bend` falls off by point index |
| **Bend** | Nothing | Show `direction` only with `along: direction` | All three preset uses are angle 180 along a direction: a comb. Start and end by point index |
| **Direction** | A direction from a map or expression | Remove, or keep and rename `inclination` to `lift` and drop `tangent` | No preset uses it. Lift plus its random is unclamped |
| **Gravity** | Nothing | Hide `stiffness`: it overlaps `strength` | Droop ignores strand length. The removed `directionColorSet` is still in `docs/reference/nodes.md` |
| **Displace** | Displacement that moves hair with displaced skin | Remove, or repurpose as that | No preset uses it. Ours pins the root |
| **Transform** | Nothing | Hide `translateRandom`, `rotateRandom` | All five preset uses set only scale |
| **Collide** | Nothing | `maxDepth` to advanced, defaulted from the scalp's size: every preset overrides it | None found |
| **SelfCollide** | No equivalent found elsewhere | Split `locks` into its own node: another algorithm with disjoint params | No preset uses it |
| **Wind** | Gusts per clump | One groom-level loop range for Wind and Jiggle; rename `frequency` to `gustSize` | See Fix 2 and 8 |
| **Jiggle** | Gravity and host fields | Loop range as above | One rigid turn per strand: no wave along long hair |
| **Simulate** | Host force fields | See Simplify 1. Rename `rootStiffness` to `hold`: it is a hold-to-groom weight | 34 basic params where Yeti lists about 8 |

**Other tools, as extracted**
- **Houdini:** Guide Process (Set Direction, Lift, Bend, Set Length, Frizz, Smooth, Straighten),
  Guide Collide With VDB. Complaint: the collide is "heavy-handed" and made the groom puffy.
- **XGen:** `Tilt U/V`, `Bend U/V`; Wind (`Stiffness`, `Const Strength`, `Gust Strength`,
  `Shear Strength`, `Clump`); Force; Collision (`Resolve Type`, `Iterations`). Complaints:
  collision abnormal on custom meshes; hair still intersecting in the cache.
- **Yeti:** Bend (`Bend`, `Bend Random`, `Bend Direction`, `Bend Start/End`); Simulation
  (`Gravity`, `Stiffness`, `Root/Tip Stiffness`, `Iterations`, `Collision Friction`).
- **Blender:** Displace Hair Curves, Shrinkwrap Hair Curves, Hair Dynamics.
- **Ornatrix:** only descriptions were found (Surface Comb, Push Away From Surface, Oscillator).

## Special looks and game export

**Who does it best.**
- **Braids:** GroomLab on features (six weaves, feed, pressed sections, ties). Blender is the
  simplest, one node with a hair tie built in. XGen has nothing; Houdini has no native node that
  was found.
- **Wet and tangle:** no competitor node was found.
- **Cards:** Unreal for the controls, budget first. GroomLab for fidelity (braid tubes, feather
  cards, fit, tints).

| Node | Take | Simplify | Issue |
| --- | --- | --- | --- |
| **Cards** | A `triangles` budget on the node; curvature-adaptive segments; LODs sharing one atlas; a width cap | See Simplify 2. Show `crossCount` with its switch | `game-export.md` says `thinnestStrand` defaults to 1; the code says 0 |
| **Braid** | A length variation; a tie mesh choice | Hide `separate`, `clumpChannel`, `tieLength`, `tieSpacing`, `display`. Merge the two smoothness params, and `width` with `tubeWidth` | See Fix 3 |
| **Bun** | Nothing | Hide `axis`. Express `rise` in braid widths | Start angle jumps: see Fix 9 |
| **Tangle** | Nothing | Merge `reach` into `radius`; hide `clumpChannel` | No preset uses it. Partners matched by point-index share |
| **Wet** | Clump's stable centers and thickness | Hide `levels` and `randomness`: two sliders left | Pins Clump version 1 and has no version of its own. Tips collapse toward a line |
| **HairColor** | A coat control for fur | Merge `melaninRandom` and `valueRandom` (exclusive by mode). Hide `clumpChannel`, `tipOffsetRandom`, `saturationRandom` | See Fix 7 |
| **Propagate** | Nothing | Show the six `down*` params only when `down` is above 0; `groupId`, `groupName` to advanced | None found |
| **Plume, FeatherColor** | Nothing | Nothing | None found |

**Other tools, as extracted**
- **Houdini Hair Card Generate:** `Curve Cluster Location`, `Smooth Orientation`, `Width Method`,
  `Width Scale`, `Width Max`, `Divisions`, `Division Method`, `Generate UVs`, `Padding`; a card
  texture output with alpha, ID, tip and depth.
- **Unreal Hair Card Generator:** `Target Number of Cards`, `Max Number of Flyaways`,
  `Target Triangle Count`, `Use Multi Card Clumps`, `Use Adaptive Subdivision`,
  `Number of Textures In Atlas`, `Reserve Texture Space LOD`, `Reduce Cards from Previous LOD`.
  Complaints: translucent results, poor on fur, experimental.
- **Blender Braid Hair Curves:** `Radius`, `Shape`, `Frequency`, `Thickness`, `Flare Length`,
  `Hair Tie`, `Hair Tie Scale`. Principled Hair: `Melanin`, `Melanin Redness`, `Random Color`,
  `Random Roughness`, `Coat`.
- **Yeti Braid:** `Diameter`, `Density`, `Step Size`, `Length Variation`, `Phase`.
- **Ornatrix:** braids as an option of its Clump modifier; parameter names not recovered.

## Decisions for the owner

These lose saved values or change saved looks, so they need a yes first.

1. **Remove Direction and Displace?** No preset uses either, and the audit named them the weakest
   nodes while saying none should go. Folding Direction into Flow and repurposing Displace as
   skin displacement is the middle path.
2. **Fold Subdivide into Resample, and split `take: length` out of Interpolate?** Both move a job
   between nodes.
3. **Default changes for new nodes:** Scatter `randomness` about 0.3, Width's profile flat then
   tapered, Part's strength and width, Flyaway's `standOut`. Saved nodes keep theirs through
   `formerDefault`.
4. **Kernel fixes that change looks:** Noise's frequency per unit length, Twist's integrated
   profile, Part's and Wind's carried turns, Braid keeping hair length. Each wants a node version
   so saved scenes keep their look.
5. **Renames:** `space` to `coherence`, `stray` to `distance`, `rootStiffness` to `hold`,
   `frequency` to `gustSize`, Merge's `blend` to `seamWidth`.

## Not verified

- No vendor page was read, and no competitor default was recovered.
- Nothing on our side was built, run or rendered.
- Preset counts came from grepping the preset JSON and may miss compounds.
- Not retrieved at all: Houdini's Guide Advect and Guide Collide With VDB params, Yeti's
  Direction and Motion details, every Ornatrix parameter list outside Clump, Frizz, Curl, Length
  and Change Width.
- Whether hosts already offer a group picker for Guides, and whether Arnold or Blender shaders
  read Wet's `wetness` channel.

## Sources

Seen through search extracts only.

**Houdini**
- https://www.sidefx.com/docs/houdini/nodes/obj/hairgen.html
- https://www.sidefx.com/docs/houdini/nodes/sop/guideprocess.html
- https://www.sidefx.com/docs/houdini/shelf/sop_groom_guideprocess_frizz.html
- https://www.sidefx.com/docs/houdini/shelf/sop_groom_guideprocess_length.html
- https://www.sidefx.com/docs/houdini/shelf/sop_groom_guideprocess_setdir.html
- https://www.sidefx.com/docs/houdini/nodes/obj/haircardgen.html
- https://www.sidefx.com/docs/houdini/nodes/out/haircardtex.html
- https://www.sidefx.com/docs/houdini/feathers/feathertemplate.html
- https://www.sidefx.com/forum/topic/82559/
- https://www.sidefx.com/forum/topic/83012
- https://www.sidefx.com/forum/topic/62132
- https://www.sidefx.com/forum/topic/48826

**XGen**
- https://help.autodesk.com/cloudhelp/2017/ENU/Maya/files/GUID-1BD26788-CF93-41A3-AE9F-5FE89E57A483.htm
- https://help.autodesk.com/cloudhelp/2017/ENU/Maya/files/GUID-941F9A2B-992A-4572-90C4-53B345DA9BD9.htm
- https://help.autodesk.com/cloudhelp/2017/ENU/Maya/files/GUID-033AB4A2-DF63-4966-8052-DCF93F91C178.htm
- https://help.autodesk.com/cloudhelp/2017/ENU/Maya/files/GUID-E80653AE-67DA-436B-9B2D-98EB9CA20EF5.htm
- https://help.autodesk.com/cloudhelp/2022/ENU/Maya-CharEffEnvBuild/files/GUID-968ACF77-A9CC-4BF1-9CE0-73C1B4EB06F7.htm
- https://forums.autodesk.com/t5/maya-dynamics-forum/xgen-region-map-clumping-problem/td-p/5981375
- https://forums.autodesk.com/t5/maya-forum/adding-extra-noise-to-xgen-interactive-clump/td-p/8084934
- https://forums.autodesk.com/t5/maya-forum/xgen-large-width-splines-bug/td-p/9536871
- https://polycount.com/discussion/184743/maya-xgen-interactive-groom-collision-modifiers

**Yeti**
- https://support.peregrinelabs.com/support/solutions/articles/66000482513-fur-hair-node-reference
- https://support.peregrinelabs.com/support/solutions/articles/66000481936-modifier-node-reference
- http://documentation.peregrinelabs.com/yeti/nodes/curl.html
- http://documentation.peregrinelabs.com/yeti/nodes/scraggle.html
- http://documentation.peregrinelabs.com/yeti/nodes/width.html
- https://peregrinelabs.freshdesk.com/support/solutions/articles/66000481429-guide-curves
- https://peregrinelabs.freshdesk.com/support/solutions/articles/66000481606-braids

**Blender**
- https://docs.blender.org/manual/en/latest/modeling/geometry_nodes/hair/generation/interpolate_hair_curves.html
- https://docs.blender.org/manual/en/3.5/modeling/geometry_nodes/hair/deformation/frizz_hair_curves.html
- https://docs.blender.org/manual/en/4.2/modeling/geometry_nodes/hair/deformation/trim_hair_curves.html
- https://docs.blender.org/manual/en/4.2/modeling/geometry_nodes/hair/deformation/blend_hair_curves.html
- https://docs.blender.org/manual/en/4.3/modeling/geometry_nodes/hair/deformation/shrinkwrap_hair_curves.html
- https://docs.blender.org/manual/en/latest/modeling/geometry_nodes/hair/guides/braid_hair_curves.html
- https://docs.blender.org/manual/en/latest/render/shader_nodes/shader/hair_principled.html
- https://projects.blender.org/blender/blender/issues/105775
- https://projects.blender.org/blender/blender/issues/119763

**Ornatrix**
- https://ephere.com/plugins/autodesk/max/ornatrix/docs/5/Frizz_modifier.html
- https://ephere.com/plugins/maxon/c4d/ornatrix/docs/1/Curl_Modifier.html
- https://ephere.com/plugins/autodesk/max/ornatrix/docs/4/Length_Modifier.html
- https://ephere.com/plugins/autodesk/max/ornatrix/docs/7/Change_Width_Modifier.html
- https://ephere.com/plugins/autodesk/maya/ornatrix/forums/general/thread_13442.html

**Unreal**
- https://dev.epicgames.com/documentation/unreal-engine/hair-card-generator-for-grooms-in-unreal-engine
- https://forums.unrealengine.com/t/tutorial-hair-card-generator/1918784
