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

**The other tools' side was first written from web-search extracts, then checked the same day**
against the pages themselves:

- **Houdini:** the 22.0 docs pages (Hair Clump, Hair Generate, Guide Partition) and the cited forum
  threads, read in full. The threads date from Houdini 16 to 19 and may no longer apply.
- **XGen:** the Autodesk help pages, read in full. The Autodesk forum threads refused automated
  reads, so the XGen complaints are unchecked.
- **Yeti:** the current docs.peregrinelabs.com pages and release notes. The old documentation site
  no longer resolves.
- **Blender:** docs.blender.org refused automated reads, so the node inputs and defaults were read
  from the hair node assets that ship with Blender 5.2, which is stronger than the manual. The
  tracker issues and the developer forum thread could not be read.
- **Ornatrix:** the cited docs pages (Max 9, Maya 3 and 5) and forum threads, read in full.

Where the check changed a claim, the text below says what the page says. Anything still marked
*(inferred)* is not stated on any page that was read. Few defaults are stated anywhere; the ones
given here are stated on the page or read from Blender itself.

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

- 27 params, 20 of them basic (some show only in some modes).
- `centersFrom` has five modes that flatten three separate questions: own or connected centers,
  follow the hair or the curves, stay inside earlier clumps.
- `upstreamChannel` and `regionChannel` both mean "stay within this channel's groups".
- `clumpBy` defaults to `count`, yet every preset that picks its own centers sets `size`
  (`node_audit.md` D1 already recommends the change).
- `pastTip` is an obscure name for "take the clump's length or keep my own".
- A negative `strength` is a different tool (repel) with its own `repelRadius`.

## The other tools

### Houdini: Hair Clump

Checked against the Houdini 22.0 page. The page has no Strays or Length headings: those params sit
under Shape. No defaults are stated.

- **General:** `Blend`, `Clump Size`, `Search Beyond Clump Radius`, `Crossover Rate`, `Random Seed`.
- **Shape:** `Method` (`Linear Blend` or `Extrude And Blend`), `Tightness`, `Clump Profile`.
- **Strays:** `Stray Amount`, `Stray Rate`, `Stray Falloff`.
- **Length:** `Preserve Length Differences`, `Extend To Match`, `Shorten To Match`.
- **Thickness:** `Accurate Bundling` uses curve width so curves do not collapse onto the clump
  curve where tightness is 1; `Hair Width` (used when there is no `width` attribute),
  `Hair Width Scale`.
- **Fractal Clumping:** `Iterations`, `Goal Feedback`, `Size Reduction`, `Tightness Reduction`.
  Each iteration clumps again at a smaller size, from a subset of the input guide curves. The page
  does not say the smaller clumps nest strictly inside the bigger ones.
- **Curling:** a `Curling` toggle, with `Amplitude` and `Frequency`, each with its own ramp; it
  curls the clump curves before clumping.
- **Output:** `Create ID Attribute` (named by `Clump ID Attribute`), `Create Tightness Attribute`,
  and a Clump Attribute Transfer section for point and primitive attributes.
- **Centers:** without clump curves, a set of curves from the first input spaced to about
  `Clump Size`. **Unresolved:** the 22.0 page says custom clump curves come through the first
  input; a 2022 forum thread (Houdini 19) wires them into a fourth input, "Custom Clump Curves".
- **Complaints (forum, Houdini 16 to 19):**
  - Fractal clumping changes per frame on animated guides (thread 49333). A 16.0 build fixed the
    neighbour lookup to use the rest root; one user stopped the popping with `Stray Rate` at 0.
    The 22.0 Hair Generate page has "Perform Hair Generation and Editing at Rest".
  - Hair Clump ignores Guide Partition (thread 84490). The poster's workaround: custom clump
    curves run through Guide Partition, with `Crossover Rate` at 0.

### XGen: Clumping modifier (classic) and Clump modifier (Interactive)

Checked against the Autodesk help pages. No defaults are stated. The forum threads could not be
read, so no XGen complaint below is checked.

- **Classic:** `Mask`, `Clump`, `Clump Scale`, `Clump Variance`, `Clump Volumize`, `Cv Attr`,
  `Noise` / `Noise Scale` / `Noise Frequency`, `Cut` (no scale), `Copy` / `Copy Scale`,
  `Curl` / `Curl Scale`, `Offset` / `Offset Scale`, `Flatness` / `Flatness Scale`.
- **Classic map window:** `Density`, `Mask` (a multiplier on density), `Radius Variance`,
  `Texels Per Unit`, `Use Control Maps`, and a Guide button that places points at the guides.
  Generate writes a points file (.xuv) and a Ptex clumping map.
- **Interactive:** `Clump`, `Clump Scale`, `Clump Variance`, `Clump Volumize`, `Preserve Length`
  (the page describes 0 and 100), `Randomness`, `Density`, `Density Mask`, `Seed`,
  `Radius Variance`, `Map Subdivision Level`, `Use Control Map`, `Control Using`, and on the 2023
  page `Noise`, `Noise Correlation`, `Cut`, `Copy`, `Copy Variance`, `Curl`, `Offset`, `Flatness`.
  Masks are painted, not a named attribute.
- **Levels:** a secondary Clump uses the primary as its control map, so its clumps form inside
  the primary clumps. Classic docs say to set the second map's density to twice the first;
  Interactive docs say only "higher than". `Use Control Maps` is on by default only when the
  description uses a Region Map, not for every second clump.
- **The docs themselves** say Interactive clumps can form across region boundaries, for example
  in the middle of a part, and that Update Clump Map regenerates the map when Auto Update is off.

### Yeti: Clumping node

Checked against docs.peregrinelabs.com. No defaults are stated for the main sliders.

- `Weight`, `Weight Random`, `Clump Weight Random`, `Clump Radius` ("the rough size of the
  clumps"; 4.0 notes called it Clump Size), `Clump Selection` (`By Fibre Length` by default,
  `Always`, `Within Radius`), `Base Attraction`, `Tip Attraction`, `Attraction Bias`, `Twist`,
  `Twist Random`, `Fly Away`, `Length Handling` (`Conform If Longer` or `Do Nothing`),
  `Maintain Length` (current, not legacy), `Obey Weight`, **`Obey Parting` (on by default)**,
  and from 5.1.2 `Flatness`, `Flatness Random`, `Rotation` (in turns, -1 to 1),
  `Rotation Random`, `Enable Opposing Attraction`, `Opposing Attraction`. No `Retain Shape` or
  `Min/Max Distance` on the current page.
- **Centers:** without a second input, some of the clumped fibres, spaced by `Clump Radius`; with
  one, every fibre of the second input is a center.
- **Shape along the length:** base, tip and bias numbers, not a ramp.
- **Levels:** the page says to stack Clumping nodes from large clumps to small. `clumpIndex`
  (from 1; 0 is unclumped) and `clumpCount` are reset between Clumping nodes (5.1.7). Nothing on
  the page says the levels nest.
- **Complaints:** the page itself says a fibre longer than its clump gives stray-looking hairs,
  especially with guide curves, which `Conform If Longer` fixes.

### Blender: Clump Hair Curves, and legacy particle children

Read from the assets shipped with Blender 5.2; the defaults are Blender's own.

- **Clump Hair Curves:** `Factor` 1, `Shape` 0.5, `Tip Spread` 0, `Clump Offset` 0,
  `Distance Falloff` 0, `Distance Threshold` 0, `Seed`, `Preserve Length` (off), `Guide Index`,
  `Guide Distance` 0.1, `Guide Mask` 1, `Existing Guide Map` (on).
- **Centers:** hair curves chosen as guides `Guide Distance` apart, or a supplied guide map.
- **Levels:** stack nodes. `Existing Guide Map` is on by default, so a second Clump reuses the
  first one's guides unless it is turned off *(inferred: the developer-forum report could not be
  read)*; with it off, the next map is built from the clumped curves, so nesting is not
  guaranteed *(inferred)*.
- **Legacy children:** `clump_factor`, `clump_shape`, `use_clump_curve`, `use_clump_noise`,
  `clump_noise_size`, `twist`, and a parting control (`child_parting_factor`, `_min`, `_max`); the
  parent hair is the center.
- **Complaints (one forum thread, 2024):** clumps glued the tips of some clumps together and pulled
  hair from one side of the head to the other; `Preserve Length` freed the small clumps' tips;
  splitting the hair into left and right parts fixed the crossing. The claim that the default
  `Guide Distance` merges everything into one clump was not found.

### Ornatrix: Clump modifier

Checked against the Max 9 and Maya 3 pages and the forum.

- `Clump Create Method` (Guides, External Clump Strands; the Maya 3 page also has Random),
  `Clump Count`, `Random Seed`, `Amount` (ramp, multiplier, channel), `Twist` (ramp, multiplier,
  channel), `Attract to Closest Stem Point`, `Preserve Strand Length`, `Flyaway Fraction`,
  `Flyaway Amount`, `Round Clumps`, `Clump Size` (an absolute diameter with a ramp, only with
  `Set Clump Size` on), `Root Blending Position`, `Region` (multiplier, channel),
  `Add Clump Index Channel`, `Use UV Space` (off), `Respect Hair Parts`, `Set Guide Clump Shapes`,
  per-clump overrides, `Dynamic Clumping`, and Clump Patterns (Rope, French Braid, Custom), which
  is how Ornatrix makes braids.
- **Levels:** the lower modifier makes the big clumps, the upper one the sub-clumps. Without
  wiring, sub-clump hairs "jump between the larger existing clumps"; the fix is
  `Add Clump Index Channel` on the lower and its channel as the upper one's region channel.
- **Stored clumps:** made by a Create Clumps button. With the Guides or External Clump Strands
  methods they do not update when guide count or positions change; a change in hair count does
  not affect them.
- **Complaints (forum, 2020):** flyaways flickered between two render machines, with no fix given.

## Comparison

| | Houdini | XGen | Yeti | Blender | Ornatrix | GroomLab today |
| --- | --- | --- | --- | --- | --- | --- |
| **Centers** | Subset of hairs by size, or clump curves | Points by density or at guides, written to a Ptex map | Subset of fibres by radius, or a second input | Hair curves by distance, or a guide map | Count, guides or external strands; made by a button | Even spots on the scalp by size or count, or an input |
| **Levels** | In one node (fractal); nesting not stated | Stack; nested by control map | Stack, large to small; nesting not stated | Stack; not nested *(inferred)* | Stack; nested only if wired | Chain; nested automatically when wired in the editor |
| **Length** | Keeps length differences; extend or shorten to match | Interactive: preserve, 0 to 100 | Maintain length; conform if longer | Preserve length (off by default) | Preserve strand length | Fit or extend; never preserved |
| **Thickness** | From hair width | Volumize, offset | None found | Tip spread only | Absolute size with ramp | `volumize` by hand |
| **Strays** | Amount, rate, falloff | Clump and copy variance | Fly away | None | Flyaway fraction and amount | Per-strand strength random; a separate Flyaway node |
| **Parts** | Ignores Guide Partition (forum) | Docs: clumps can cross a part | Obey parting, on by default | Clump node: none; legacy children: parting | Respected, plus regions | Respected, plus regions, tubes and braid sections |
| **Stability** | Pops on animated guides (forum, Houdini 16 to 17) | Maps regenerated on update | Not found | Not checked (tracker unreadable) | Guide-based clumps go stale when guides change | Assigned on the rest scalp, stable IDs, nothing baked |

## Which does it best

**Houdini, for correctness.** It is the only one with thickness from hair width, it keeps length
differences within a clump, strays are built in, and multi-level clumping is in one node. Its weak
points are parts and, in older versions, stability on animated guides.

- **Blender** is the simplest (twelve inputs, one size, one shape number) and the weakest.
- **XGen** has the best nesting rule and the worst workflow.
- **Ornatrix** has the most art direction, and braids come out of the same modifier, but
  guide-based clumps are stored state that goes stale.
- **Yeti** sits in the middle and is closest to us on parts: `Obey Parting` is on by default. Its
  base, tip and bias numbers are a simpler shape control than a ramp.

**GroomLab already leads on:** stable clumps with nothing baked, parts and regions respected by
default (Yeti and Ornatrix also respect parts), nesting that needs no setup when chained in the
editor, and locks whose strands never cross.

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
| `strays` | The share of strands that leave their clump. *Reconsidered under the owner's primitives principle: strays are Flyaway's job, paired with Clump in a compound if wanted* | Houdini, Yeti, Ornatrix |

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
- Blender's `Existing Guide Map` switch, on by default, which makes a second clump reuse the
  first one's guides *(inferred)*.
- Centers picked on the moving hair (Houdini's complaint): ours stay on the rest scalp.

## Multi-level clumps

**Owner, 2026-11-30: multi-level clumping is a compound of single Clumps.** GroomLab builds hair
from primitives and leaves the final decision to the artist.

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

- The XGen forum complaints, the Blender tracker issues and developer-forum thread, and the
  yeticentral post could not be read.
- Where Houdini 22 takes custom clump curves (first input per the page, a fourth input per a
  Houdini 19 forum thread).
- The `cinematic_hair` and `everyday_sim` findings come from the kernel's math and the presets'
  wiring, not from a render.
- Whether Houdini's fractal clumping nests strictly, and how Yeti and Blender behave when chained:
  no page says.

## Sources

First seen through search extracts, then read directly on 2026-11-30 except where marked.

**Houdini**
- https://www.sidefx.com/docs/houdini/nodes/sop/hairclump.html
- https://www.sidefx.com/docs/houdini20.0/nodes/sop/hairclump.html
- https://www.sidefx.com/docs/houdini/nodes/sop/hairgen.html
- https://www.sidefx.com/forum/topic/49333
- https://www.sidefx.com/forum/topic/84490/
- https://www.sidefx.com/forum/topic/67806/
- https://www.sidefx.com/docs/houdini/nodes/sop/guidepartition.html

**XGen**
- https://help.autodesk.com/cloudhelp/2017/ENU/Maya/files/GUID-C3CDB895-8108-4A67-B96A-4EA306077D63.htm
- https://help.autodesk.com/cloudhelp/2023/ENU/Maya-CharEffEnvBuild/files/GUID-809D1ADA-4D78-45E5-9900-9997089DFC3F.htm
- https://help.autodesk.com/cloudhelp/2022/ENU/Maya-CharEffEnvBuild/files/GUID-ECB5DCC2-738D-4047-91EF-F2A7EA8FD3F8.htm
- https://help.autodesk.com/cloudhelp/2017/ENU/Maya/files/GUID-ADFA6FA6-2D7F-4152-8CB5-4194CDE85B4E.htm
- Autodesk help, 2023: "Work with Clump modifiers" (GUID B1E0E26A…, found from the Clump attributes page)
- (not readable) https://forums.autodesk.com/t5/maya-forum/xgen-interactive-groom-guides-and-clumps/td-p/7673553
- (not readable) https://forums.autodesk.com/t5/maya-forum/clump-xgen-interactive-grooming-weird-behaviour-when-moving/td-p/11795963

**Yeti**
- https://docs.peregrinelabs.com/ref/nodes/clumping
- (not readable) http://documentation.peregrinelabs.com/yeti/nodes/clumping.html
- https://docs.peregrinelabs.com/release-notes/4-0-x
- https://docs.peregrinelabs.com/release-notes/5-1-x
- (not readable) https://yeticentral.com/viewtopic.php?p=226

**Blender**
- Blender 5.2's `datafiles/assets/nodes/procedural_hair_node_assets.blend` and `bpy`, read locally
- (manual pages refused automated reads; the inputs above come from the assets)
- https://docs.blender.org/manual/en/latest/modeling/geometry_nodes/hair/guides/clump_hair_curves.html
- https://docs.blender.org/manual/en/latest/modeling/geometry_nodes/hair/guides/create_guide_index_map.html
- https://docs.blender.org/manual/en/latest/physics/particles/emitter/children.html
- (not readable) https://devtalk.blender.org/t/procedural-hair-nodes-nodegroup-assets-for-blender-3-5/27601?page=2
- https://blenderartists.org/t/problems-with-hair-clumping-in-geo-nodes/1529384
- https://polycount.com/discussion/233769/geometry-nodes-hair-blender
- (not readable) https://projects.blender.org/blender/blender/issues/109285

**Ornatrix**
- https://ephere.com/plugins/autodesk/max/ornatrix/docs/9/Clump_Modifier.html
- https://ephere.com/plugins/autodesk/maya/ornatrix/docs/3/Clumping.html
- https://ephere.com/plugins/autodesk/maya/ornatrix/docs/5/Long_Straight_Hair_Breakdown.html
- https://ephere.com/plugins/autodesk/maya/ornatrix/forums/general/thread_13162.html

**Physics**
- Bico, Roman, Moulin, Boudaoud, *Elastocapillary coalescence in wet hair*, Nature 432, 2004.
