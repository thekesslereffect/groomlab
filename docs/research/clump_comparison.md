# Clumping: how other tools do it, and how ours should

Research note, 2026-11-30. Nothing here is built yet. It reviews GroomLab's Clump node against
Houdini, XGen, Yeti, Blender and Ornatrix, and proposes a simpler node.

## Contents
- [How the research was done](#how-the-research-was-done)
- [How real clumps work](#how-real-clumps-work)
- [GroomLab today](#groomlab-today)
- [The other tools](#the-other-tools)
- [Comparison](#comparison)
- [Which does it best](#which-does-it-best)
- [Proposed Clump node](#proposed-clump-node)
- [Multi-level clumps](#multi-level-clumps)
- [Fixes that stand whatever we build](#fixes-that-stand-whatever-we-build)
- [Not verified](#not-verified)
- [Sources](#sources)

## How the research was done

**GroomLab's side** was read from the code and presets: `ClumpOp` in
`engine/core/src/operators/look_ops.cpp`, the kernel `ClumpCS` in `engine/gpu/shaders/look.slang`,
`wet_op.cpp`, `graph_edit.cpp`, the shipped presets and the docs. Nothing was built or rendered.

**The other tools' side is second-hand.** The vendors' documentation sites were not reachable from
the research session, so every parameter below comes from web-search extracts of the official
pages, not from the pages themselves. That means:

- Parameter names are spelled as the extracts gave them; grouping and completeness are unchecked.
- Almost no defaults were recovered.
- Anything marked *(inferred)* is not stated in what was retrieved.

Check a parameter against the vendor's page before relying on it.

## How real clumps work

- **Roots stay put.** Follicles are fixed and roughly evenly spaced, so clumping is zero at the
  root and grows along the length.
- **Clumps are nested.** Two or three levels is usual: locks, sub-locks, wisps.
- **Dry and wet hair nest in opposite directions along the strand.** A dry lock is tight in its
  middle and splits into wisps toward the tip. Wet hair forms small bundles near the root that
  merge into bigger ones toward the tip (Bico et al., *Elastocapillary coalescence in wet hair*,
  Nature 2004), because a bigger bundle needs a longer free length to bend together.
- **A clump has thickness.** N hairs of width d cannot pack tighter than a radius of about
  (d / 2) · sqrt(N / packing), with packing somewhere around 0.5 to 0.9.
- **Hair does not stretch.** Clumping cannot change a strand's length, so the tips of a dry clump
  are ragged unless the hair was cut that way.
- **Clumps are not alike.** Size and tightness vary from clump to clump, and some hairs escape.

## GroomLab today

### What the node does

- Pulls each strand point toward its clump's axis by a plain lerp, `p + (axis - p) * w`
  (`look.slang`, `ClumpCS`), with `w` from `strength` times the `profile` ramp.
- Assigns each strand to the nearest center by root, on the rest scalp, so clumps hold still on a
  deforming head.
- Picks its own centers evenly on the scalp (`size` apart, or about `count`), each with a stable ID.
- Never clumps across a part or a region, and keeps inside tubes and braid sections.
- `volumize` gathers strands into a round lock where each keeps its place round the axis, so none
  cross.
- Wet is a separate node: a chain of nested Clumps run largest first, driven by one `wetness`
  slider.

### Chain order: the product disagrees with itself

Small clumps must sit wholly inside big ones. The only way to guarantee that is to define the big
ones first and pick the small centers inside each, so **the graph order is big to small**. The
engine already works that way; the docs and presets do not.

| Where | What it says or does |
| --- | --- |
| Graph Editor (`GraphEdit::adoptUpstreamClump`) | Wiring a Clump after a Clump sets `centersFrom` to `upstreamClump`: the second nests inside the first |
| Wet (`wet_op.cpp`) | Runs its levels largest first |
| `docs/USER_GUIDE.md`, `docs/reference/looks-and-maps.md` | "Chain Clumps from small to large" |
| `everyday_sim` preset | Small (0.8) then big (2.4), both on `pick`: the big clumps cut small ones in half |
| `cinematic_hair` preset | Big, then guide clumps at strength 1 on the unmoved guide curves: the second Clump pulls the tips back onto the guides and mostly erases the big locks' wave there |

**The trap:** someone who follows the docs in the Graph Editor wires a large Clump after a small
one, and the editor confines the large one inside the small clumps. Most small clumps then hold no
large center, so the node does almost nothing. No note says why.

With both Clumps on `pick`, order barely matters: both lerps are linear and both assign by root, so
the two orders give nearly the same result and neither nests.

### Realism gaps

- **Zero thickness.** At strength 1 the strands collapse onto a line unless `volumize` is set by
  hand; it defaults to 0.
- **Length is not kept.** The default `pastTip: fit` gives every strand its axis's length, so
  clumps end in paintbrush points and any earlier length variation is lost. `extend` is closer but
  still does not preserve length.
- **Sub-clumps vanish at the tip** when both levels' profiles reach 1 there. Dry hair wants the big
  level to relax toward the tip.

### Simplicity gaps

- 27 params, about 17 showing on a fresh node.
- `centersFrom` has five modes that flatten three separate questions: own or connected centers,
  follow the hair or the curves, stay inside earlier clumps.
- `upstreamChannel` and `regionChannel` both mean "stay within this channel's groups".
- `clumpBy` defaults to `count`, yet every preset that picks its own centers sets `size`
  (`node_audit.md` D1 already recommends the change).
- `pastTip` is an obscure name for "take the clump's length or keep my own".
- A negative `strength` is a different tool (repel) with its own `repelRadius`.

## The other tools

### Houdini: Hair Clump

- **General:** `Blend`, `Clump Size`, `Search Beyond Clump Radius`, `Crossover Rate`, `Random Seed`.
- **Shape:** `Method` (`Linear Blend` or `Extrude And Blend`), `Tightness`, `Clump Profile`.
- **Strays:** `Stray Amount`, `Stray Rate`, `Stray Falloff`.
- **Length:** `Preserve Length Differences`, `Extend To Match`, `Shorten To Match`.
- **Thickness:** `Accurate Bundling` uses curve width so curves do not collapse onto the clump
  curve at tightness 1; `Hair Width`, `Hair Width Scale`.
- **Fractal Clumping:** `Iterations`, `Goal Feedback`, `Size Reduction`, `Tightness Reduction`.
  Each iteration clumps again at a smaller size. Strict nesting is not stated *(inferred:
  approximate, through `Goal Feedback`)*.
- **Curling:** `Curling`, `Amplitude`, `Frequency`, each with a ramp; curls the clump curves before
  clumping.
- **Output:** `Clump ID Attribute`, `Create Tightness Attribute`, `Clump Attribute Transfer`.
- **Centers:** a subset of the input curves spaced by `Clump Size`, or custom clump curves on the
  fourth input.
- **Complaints (forum):** fractal clumping changes per frame on animated guides (clump at rest,
  then deform); it ignores Guide Partition; clumps do not follow guides unless they are wired in.

### XGen: Clumping modifier (classic) and Clump modifier (Interactive)

- **Classic:** `Mask`, `Clump`, `Clump Scale`, `Clump Variance`, `Clump Volumize`, `Cv Attr`,
  `Noise` / `Noise Scale` / `Noise Frequency`, `Cut` / `Cut Scale`, `Copy` / `Copy Scale`,
  `Curl` / `Curl Scale`, `Offset` / `Offset Scale`, `Flatness` / `Flatness Scale`.
- **Classic map window:** `Density`, `Mask`, `Radius Variance`, `Texels Per Unit`,
  `Use Control Maps`; points generated by density or at guides, then baked to a map.
- **Interactive:** `Clump`, `Mask`, `Clump Scale`, `Clump Variance`, `Clump Volumize`,
  `Preserve Length` (0 to 100), `Randomness`, `Density`, `Density Mask`, `Seed`,
  `Radius Variance`, `Map Subdivision Level`, `Use Control Map`, `Control Using`, and in newer
  versions `Noise`, `Noise Correlation`, `Cut`, `Copy`, `Copy Variance`, `Curl`, `Offset`,
  `Flatness`.
- **Levels:** stack modifiers, large first. A later modifier uses the earlier one's map as its
  control map (on by default for the second in classic), so its clumps form inside the earlier
  ones. The docs suggest about double the density each level.
- **Complaints (forum):** classic maps must be regenerated after changes; Interactive clumps pull
  across part lines and stretch on a moving mesh with a density mask.

### Yeti: Clumping node

- `Weight`, `Weight Random`, `Clump Size`, `Clump Selection`, `Base Attraction`,
  `Tip Attraction`, `Attraction Bias`, `Twist`, `Twist Random`, `Fly Away`, `Length Handling`
  (`Conform If Longer`), `Obey Weight`, `Retain Shape`, `Flatness`, `Rotation`,
  `Opposing Attraction`. Legacy: `Min/Max Distance`, `Maintain Length`.
- **Centers:** a subset of the fibres themselves (4.0 onward), or a second fibre input.
- **Shape along the length:** three numbers (base, tip, bias) instead of a ramp.
- **Levels:** chain nodes. The node writes `clumpIndex` and `clumpCount` for downstream use;
  nothing enforces nesting *(inferred)*.
- **Complaints:** strays when a fibre is longer than its clump (the reason for
  `Conform If Longer`); a user request for clump density separate from hair density.

### Blender: Clump Hair Curves, and legacy particle children

- **Clump Hair Curves:** `Factor`, `Shape`, `Tip Spread`, `Clump Offset`, `Distance Falloff`,
  `Distance Threshold`, `Seed`, `Preserve Length`, `Guide Index`, `Guide Distance`, `Guide Mask`,
  `Existing Guide Map`.
- **Centers:** hair curves chosen as guides, `Guide Distance` apart, or a supplied guide map.
- **Levels:** stack modifiers. A second one does nothing unless `Existing Guide Map` is turned off
  (developer forum); later maps are then built from the clumped curves, so nesting is not
  guaranteed *(inferred)*.
- **Legacy children:** `Clump`, `Shape`, `Twist`, `Use Clump Curve`, `Clump Noise`,
  `Clump Noise Size`; the parent hair is the center.
- **Complaints (forum):** tips glued together; clumps cross partings; the default
  `Guide Distance` merges everything into one clump.

### Ornatrix: Clump modifier

- `Clump Create Method` (Random, Guides, External Clump Strands), `Clump Count`, `Random Seed`,
  `Amount` (ramp, multiplier, channel), `Twist` (ramp, multiplier, channel),
  `Attract to Closest Stem Point`, `Preserve Strand Length`, `Flyaway Fraction`,
  `Flyaway Amount`, `Round Clumps`, `Clump Size` (absolute diameter, with ramp),
  `Root Blending Position`, `Region` (multiplier, channel), `Add Clump Index Channel`,
  `Use UV Space`, `Respect Hair Parts`, `Set Guide Clump Shapes`, per-clump overrides, and in v9
  `Dynamic Clumping` and `Patterns`.
- **Levels:** stack two modifiers, large first. Sub-clumps jump between large clumps unless the
  lower modifier's clump index is wired in as the upper one's region channel.
- **Complaints (docs and forum):** clumps are created by a button and must be recreated when the
  hair or guide count changes; flyaways flickered across render machines.

## Comparison

| | Houdini | XGen | Yeti | Blender | Ornatrix | GroomLab today |
| --- | --- | --- | --- | --- | --- | --- |
| **Centers** | Subset of hairs by size, or clump curves | Points by density or at guides; baked map or grid | Subset of fibres by size, or a second input | Hair curves by distance, or a guide map | Random count, guides or external strands; made by a button | Even spots on the scalp by size or count, or an input |
| **Levels** | In one node (fractal) | Stack; nested by control map | Chain; not nested *(inferred)* | Stack; not nested *(inferred)* | Stack; nested only if wired | Chain; nested automatically when wired in the editor |
| **Length** | Keeps length differences; extend or shorten to match | Interactive: preserve 0 to 100 | Conform if longer | Preserve length | Preserve strand length | Fit or extend; never preserved |
| **Thickness** | From hair width | Volumize, offset | None found | Tip spread only | Absolute size with ramp | `volumize` by hand |
| **Strays** | Amount, rate, falloff | Clump and copy variance | Fly away | None | Flyaway fraction and amount | Per-strand strength random; a separate Flyaway node |
| **Parts** | Ignored (complaint) | Crossed (complaint) | None found | Crossed (complaint) | Respected, plus regions | Respected, plus regions, tubes and braid sections |
| **Stability** | Changes per frame on animated guides (complaint) | Classic maps regenerated by hand | Not found | Jitter after a surface deform (bug report) | Recreate on count change | Assigned on the rest scalp, stable IDs, nothing baked |

## Which does it best

**Houdini, for correctness.** It is the only one with thickness from hair width, it keeps length
differences within a clump, strays are built in, and multi-level clumping is in one node. Its weak
points are parts and stability on animated guides.

- **Blender** is the simplest (about a dozen inputs, one size, one shape number) and the weakest.
- **XGen** has the best nesting rule and the worst workflow.
- **Ornatrix** has the most art direction, but its clumps are stored state that goes stale.
- **Yeti** sits in the middle; its base, tip and bias numbers are a simpler shape control than a
  ramp.

**GroomLab already leads on:** stable clumps with nothing baked, parts and regions respected by
default, nesting that needs no setup when chained in the editor, and locks whose strands never
cross.

**GroomLab lacks:** thickness from width (Houdini), real length preservation (everyone but classic
XGen), strays inside the node (Houdini, Yeti, Ornatrix), a tip spread (Blender), and a small
param list (Blender, Yeti).

## Proposed Clump node

### On the face: six controls

| Param | What it does | Taken from |
| --- | --- | --- |
| `size` | Clump spacing, a length. `count` goes | Houdini, Yeti, Blender |
| `strength` | 0 to 1, paintable | All |
| `profile` | The pull along the length, root to tip | Kept |
| `thickness` | 1: as tight as the strands' widths allow; 0: onto a line. Replaces `volumize` as a hand-set length | Houdini's `Accurate Bundling` |
| `keepLength` | On by default. Replaces `pastTip` | Blender, Ornatrix, XGen Interactive, Houdini |
| `strays` | The share of strands that leave their clump | Houdini, Yeti, Ornatrix |

Notes:

- `thickness` reads the widths the strands carry, so it wants a Width before the Clump. Without
  one it uses a fallback width and says so in the node's note, as Curl's coil mode does.
- `keepLength` can reuse the kernel's repel branch, which already walks each segment back to its
  own length after the pull.

### Folded away

- **Variation:** center `randomness`, per-clump strength, per-clump thickness, and a tip spread.
- **Centers:** automatic unless something is wired in; then one choice, follow the hair or follow
  the curves. One `within` channel replaces `upstreamChannel`, `regionChannel` and `followTubes`,
  filled in by wiring. Parts are always respected.
- **Shape:** flatness and its direction, and `copyAmount`.
- **Output:** the clump ID, distance and side channels.

### Moved out

- **Repel** becomes its own node instead of a negative strength.
- **`centersFrom`** goes: its five modes follow from what is wired and from `within`.

### Not copied

- Baked maps (XGen classic) and stored clumps made by a button (Ornatrix): both go stale.
- Blender's `Existing Guide Map` switch, which silently makes a second clump do nothing.
- Centers picked on the moving hair (Houdini's complaint): ours stay on the rest scalp.

## Multi-level clumps

A single node with built-in levels cannot take a Noise, a Collide or a Simulate between its
levels. So:

1. **Keep Clump one level.**
2. **Ship multi-level as a compound node:** two or three chained Clumps inside, big to small and
   already nested. Outside it shows `size`, `strength`, and Houdini's two ratios (size reduction
   and tightness reduction). Anyone who needs something between levels opens it. The level count
   is fixed by what is inside, so an unused level sits at strength 0.
3. **Give Noise a `coherence: clump` mode**, as Curl has. Each level writes its own channel, so
   "wave the big locks, frizz the small ones" becomes two Noise nodes after the clumps, each
   naming a level, and most people never open the compound.
4. **Default the big level's profile to relax at the tip** so sub-clumps show there (dry hair);
   Wet stays the node for hair that merges toward the tip.

## Fixes that stand whatever we build

1. Change "small to large" to "large to small" in `docs/USER_GUIDE.md` and
   `docs/reference/looks-and-maps.md`.
2. Rewire `everyday_sim` big to small with the second Clump nested.
3. Look at `cinematic_hair` rendered: check how much of the big locks' wave survives the guide
   clump, and nest or reorder if it does not.
4. Add a note when a nested Clump is larger than the clumps it sits inside.
5. Default `clumpBy` to `size` for new nodes (`node_audit.md` D1).

## Not verified

- No vendor page was read directly; see [How the research was done](#how-the-research-was-done).
- The `cinematic_hair` and `everyday_sim` findings come from the kernel's math and the presets'
  wiring, not from a render.
- Whether Houdini's fractal clumping nests strictly, and how Yeti and Blender behave when chained,
  are inferred.

## Sources

Seen through search extracts only.

**Houdini**
- https://www.sidefx.com/docs/houdini/nodes/sop/hairclump.html
- https://www.sidefx.com/docs/houdini20.0/nodes/sop/hairclump.html
- https://www.sidefx.com/docs/houdini/nodes/sop/hairgen.html
- https://www.sidefx.com/forum/topic/49333
- https://www.sidefx.com/forum/topic/84490/
- https://www.sidefx.com/forum/topic/67806/

**XGen**
- https://help.autodesk.com/cloudhelp/2017/ENU/Maya/files/GUID-C3CDB895-8108-4A67-B96A-4EA306077D63.htm
- https://help.autodesk.com/cloudhelp/2023/ENU/Maya-CharEffEnvBuild/files/GUID-809D1ADA-4D78-45E5-9900-9997089DFC3F.htm
- https://help.autodesk.com/cloudhelp/2022/ENU/Maya-CharEffEnvBuild/files/GUID-ECB5DCC2-738D-4047-91EF-F2A7EA8FD3F8.htm
- https://help.autodesk.com/cloudhelp/2017/ENU/Maya/files/GUID-ADFA6FA6-2D7F-4152-8CB5-4194CDE85B4E.htm
- https://forums.autodesk.com/t5/maya-forum/xgen-interactive-groom-guides-and-clumps/td-p/7673553
- https://forums.autodesk.com/t5/maya-forum/clump-xgen-interactive-grooming-weird-behaviour-when-moving/td-p/11795963

**Yeti**
- https://docs.peregrinelabs.com/ref/nodes/clumping
- http://documentation.peregrinelabs.com/yeti/nodes/clumping.html
- https://docs.peregrinelabs.com/release-notes/4-0-x
- https://docs.peregrinelabs.com/release-notes/5-1-x
- https://yeticentral.com/viewtopic.php?p=226

**Blender**
- https://docs.blender.org/manual/en/latest/modeling/geometry_nodes/hair/guides/clump_hair_curves.html
- https://docs.blender.org/manual/en/latest/modeling/geometry_nodes/hair/guides/create_guide_index_map.html
- https://docs.blender.org/manual/en/latest/physics/particles/emitter/children.html
- https://devtalk.blender.org/t/procedural-hair-nodes-nodegroup-assets-for-blender-3-5/27601?page=2
- https://blenderartists.org/t/problems-with-hair-clumping-in-geo-nodes/1529384
- https://polycount.com/discussion/233769/geometry-nodes-hair-blender
- https://projects.blender.org/blender/blender/issues/109285

**Ornatrix**
- https://ephere.com/plugins/autodesk/max/ornatrix/docs/9/Clump_Modifier.html
- https://ephere.com/plugins/autodesk/maya/ornatrix/docs/3/Clumping.html
- https://ephere.com/plugins/autodesk/maya/ornatrix/docs/5/Long_Straight_Hair_Breakdown.html
- https://ephere.com/plugins/autodesk/maya/ornatrix/forums/general/thread_13162.html

**Physics**
- Bico, Roman, Moulin, Boudaoud, *Elastocapillary coalescence in wet hair*, Nature 432, 2004.
