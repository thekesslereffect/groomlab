# GroomLab vs SideFX Houdini grooming (Houdini 22.0)

Independent analysis, 2026-11-30. Read-only on the repo. Houdini is not installed: the Houdini side
comes from the official docs (sidefx.com/docs/houdini, version 22.0, plus What's New 20.5/21/22) and
the SideFX forum. **The Houdini docs state almost no defaults**: nearly every node page lists
parameter names and meanings only. Where a default is stated it is quoted; elsewhere "no default
stated". Anything I inferred rather than read is marked *(inferred)*.

GroomLab side: `docs/reference/nodes.md` (the node rows), `engine/core/src/operators/*.cpp`
(ParamSpecs), `engine/gpu/shaders/look.slang` (kernels), `engine/assets/presets/*.json` (48
presets), `docs/USER_GUIDE.md` and `docs/reference/*.md`. Param counts were taken by a script over the
ParamSpecs (a counting script, not kept): "shown" = not `.adv()` and not behind a `.when()`; they
are approximate (a `.when()` on the default mode is in fact shown).

---

## 0. The two systems in one paragraph each

**Houdini.** Grooming is a set of SOPs (Guide Groom, Guide Process, Hair Clump, Hair Generate,
Guide Deform, Guide Mask, Guide Partition, ...) wrapped in OBJ-level "groom objects" (Guide Groom,
Hair Generate, Guide Deform, Guide Simulate, Groom Fetch) that each hold an editable SOP network.
The **Add Fur** shelf tool makes a Guide Groom object and a Hair Generate object; styling is done
mostly on the **guides** with Guide Process operations, then Hair Generate interpolates the dense hair
("Clump Guides and Frizz Guides ... Apply them to guides, not generated hair",
[fur/workflow](https://www.sidefx.com/docs/houdini/fur/workflow.html)). Simulation is the Wire
solver (Guide Simulate object) or Vellum Hair. Shading is the renderer's (Karma Hair/Fur with
melanin, Hair Shader 2.0). Since 20.0 a large feather toolset; since 22.0 a rebuilt Guide Deform
(shape-matched capture plus a Cosserat "Preserve Shape" relaxation) and Guide Reduce.

**GroomLab.** One node graph (Yeti-style) on top of a guide hierarchy and brush tool set
(Tonic-style), evaluated by one engine for Maya, Blender and the app, with a GPU preview that is
the same kernel as the CPU (`look.slang`). Create Groom builds a 9-node default graph
(`Scalp -> Scatter -> Interpolate (<- Guides) -> Length -> Noise -> HairColor -> Width -> Resample
-> Output`, USER_GUIDE.md section 1) that already shows hair. Look nodes act on the dense strands
(Clump, Curl, Noise, Flyaway, Static, Wet, Braid, Tangle...), color is geometry data exported to every
renderer, and there is a built-in XPBD rod Simulate plus cache-free Wind/Jiggle/SkinResponse.

The deepest difference: **Houdini styles guides and interpolates last; GroomLab interpolates first
and styles the strands.** That one choice drives most of the verdicts below (GroomLab's per-strand
look nodes are richer and preview the render; Houdini's guide-first stack is cheaper to simulate and
deform but cannot express per-strand detail without running the same SOPs on millions of hairs,
which the forum reports as slow).

---

## 1. Growth: Scalp, Scatter, Guides, Interpolate, Part

### 1.1 Houdini equivalents

- **Guide Groom object** ([obj/guidegroom](https://www.sidefx.com/docs/houdini/nodes/obj/guidegroom.html)):
  Guide Creation **Mode** (Scatter On Surface / Guide Per Point / Use External Geometry),
  **Density** (overridable by attribute/texture), **Scatter Seed**, **Relax Iterations**,
  **Segments**, **Length**, **Initial Direction Attrib**, **Snap To Skin**, Skin VDB (**Voxel Size**).
  No defaults stated. The Guide Groom SOP guide page says the default **Segment Count** is `8`
  ([fur/groom](https://www.sidefx.com/docs/houdini/fur/groom.html)).
- **Hair Generate** SOP/OBJ ([sop/hairgen](https://www.sidefx.com/docs/houdini/nodes/sop/hairgen.html),
  [obj/hairgen](https://www.sidefx.com/docs/houdini/nodes/obj/hairgen.html)):
  Distribution **Mode** (Scatter On Surface / Per Point / Group), **Density**, **Scatter Seed**,
  **Relax Iterations**, **Relax Using Normal Attribute**; Guide Weights: **Use Guides**, **Assume
  Uniform Segment Count & Length**, **Compute Weights Using Skin Coordinates**, **Blending Method**
  (Linear Blend / Extrude And Blend), **Blend in Skin Space** (0-1), **Guide Group**, **Influence
  Radius**, **Influence Decay**, **Maximum Guide Count**, **Max Guide Angle**, **Clump Crossover**,
  **Create Guide & Weight Attribs**; Unguided Hairs (**Grow Unguided Hair**, **Segments**,
  **Length**, **Minimum Length**); Optimization (**Prune**, **Pruning Ratio**, **Thicken Remaining
  Hairs**, **Limit To Bounding Box**, **Adaptive Prune** with **Camera**, **Size Unit**, **Size
  Threshold**, **Aggressiveness**); Thickness (**Thickness**, **Thickness Ramp**/Hair Profile);
  Skin (**Move Curves To Subdivision Surface**, **Displace Curves** with Match Skin Shader). No
  defaults stated. ~45 params on the OBJ.
- **Guide Interpolation Mesh** ([sop](https://www.sidefx.com/docs/houdini/nodes/sop/guideinterpolationmesh.html)):
  a remeshed low-res skin with **biharmonic** guide weights (**Remesh**, **Remesh Sequence**,
  **Mode** Uniform/Adapt to Guide Density, **Max/Min Triangle Size**, **Compute Weights**, **Max Solve
  Iterations**, **Solve Tolerance**). Used by Hair Generate (Compute Weights Using Skin Coordinates),
  Guide Deform and (21.0) **Guide Fill** / **Guide Surface**.
- **Reguide** ([sop](https://www.sidefx.com/docs/houdini/nodes/sop/reguide.html)): scatters new
  guides interpolated from groomed ones (**Density Scale**, **Max Source Guides**, **Distance
  Bias**, **Only Display Roots**). Equivalent of GroomLab's "Edit Guides > Children".
- **Guide Partition** ([sop](https://www.sidefx.com/docs/houdini/nodes/sop/guidepartition.html)):
  **Draw Parting Line**, **Radius**, **Strength** ("At 1.0, guides on one side ... may not affect hair
  on the other side at all"), **Resample**, **Segment Length**. Guide Groom draws parting lines too
  (**Curve Type: Parting Line**). Partitioning only *limits interpolation*; nothing opens the part.

### 1.2 GroomLab

- `Scatter` (scatter.cpp:434): `density` 80 /cm² (474; "a head of hair is 80 to 120"),
  `length` 1, `randomness` 1 (white noise; 0 = blue noise), `layout` random/uvGrid, `follicles`,
  `follicleHairs` 2.5, `follicleRadius` 0.03 (follicular units), `previewAll`, `guideRadius`,
  `segments` 0 (= what the Resample after asks, else 8; adv). 15 params, ~6 shown.
- `Interpolate` (interpolate.cpp:1185): `smoothness` 0.5, `neighbors` 3 (adv), `guideWeight` 1,
  `blend` directions (keeps length), `followBends`, `preserveLength` on, `keepClearance` on,
  `keepCurls`, `curlLength`, `respectParts` on, `followSurface` on (reach measured along the scalp),
  `limitDistance`, `falloff`, `take` shape/length, `regionMap`, `fillTubes`, `tubeBlend`. 19 params,
  ~11 visible with the default `take` shape. Weights: modified Shepard over a grid of guide roots
  (docs/research/interpolation_methods.md section 1).
- `Part` (deform_ops.cpp:216): `partsFrom` painted/auto, `width` 1.5, `strength` 1, `profile`,
  `part`, auto: `splitAngle` 90, `minLength` 0.15. Plus the Part brush, and `respectParts` on
  Interpolate, Clump, BlendNeighbors.
- Viewport shows 10% of the render's own strands with `displayCoverageDensity` compensation
  (looks-and-maps.md:432).

### 1.3 Usability
- **Steps.** Houdini: Add Fur (2 objects) -> groom guides (dive into Guide Groom) -> Hair Generate
  object. GroomLab: Create Groom gives hair at once with a fitted default graph ("on a 2 m creature
  the strands are 10 times as long", USER_GUIDE.md:42). Both are about one click to first hair;
  GroomLab's first result already has uneven ends, noise, color and width.
- **Feedback.** Houdini users report slow generation: "it's the Relax Iterations which cause the
  bottleneck" ([forum 52583](https://www.sidefx.com/forum/topic/52583/)); docs advise
  `HOUDINI_VEX_MEMORYCACHESIZE` for "large VEX arrays" and **Isolate Groom Parts** to speed cooking.
  GroomLab: "100k strands through a full look graph evaluate in under 0.1 s, and tweaking one
  parameter redraws in about 5 ms" (USER_GUIDE.md:71).
- **OBJ/SOP split** is a known Houdini pain ("keep diving back and forth",
  [forum 78506](https://www.sidefx.com/forum/topic/78506/)); GroomLab has one graph.
- **Parting.** Houdini needs a Guide Partition (or a drawn parting line) and still does not open a
  part; GroomLab's Part node opens it and `partsFrom auto` finds parts combed into guides.

### 1.4 Simplicity
Hair Generate OBJ ~45 params in one panel; GroomLab splits the same job over Scatter (6 shown) +
Interpolate (~11) + Width + Length. GroomLab's names (`density`, `smoothness`, `followSurface`) are
plain; Houdini's are clear too but technical (`Influence Decay`, `Compute Weights Using Skin
Coordinates`, `Assume Uniform Segment Count & Length`). Houdini's single `Influence Radius` is
easier to reason about than GroomLab's relative `neighbors` x reach, but GroomLab hides `neighbors`
as advanced and the default adapts to guide spacing.

### 1.5 Physical accuracy
- **Root distribution.** Real follicles are near-regular with follicular units of 1-4 hairs.
  Houdini's **Relax Iterations** gives blue noise. GroomLab's default `randomness` 1 is white
  noise (clusters and gaps) *(inferred to read as uneven at low density)*; but GroomLab alone has
  follicular units (`follicles`, `follicleHairs`, `follicleRadius`), off by default.
- **Interpolation across skin gaps.** Houdini uses **Max Guide Angle** (normal threshold) or
  biharmonic weights on an interpolation mesh; the forum shows the geodesic method failing on thin
  geometry ("our geodesic distance methods aren't quite ready for this use case", Kai Stavginski,
  [forum 321313](https://www.sidefx.com/forum/post/321313/), 2020). GroomLab measures along the
  scalp (`followSurface`) and adds `keepClearance` (strands drape over an ear instead of standing
  off it) and length-keeping direction blend (`blend directions`). Houdini's **Blend in Skin Space**
  (22.0) is what GroomLab does always (offsets turned from the guide's root normal to the strand's).

### 1.6 Verdict (growth)
| Axis | Winner | Why |
| --- | --- | --- |
| Usability | **GroomLab** | One graph, hair from one click, 5 ms tweaks; Houdini's relax cost and OBJ/SOP diving. |
| Simplicity | **GroomLab** (slight) | Fewer params shown per node; Houdini's one big Hair Generate panel is one place but ~45 params. |
| Physical | **Tie** | Houdini relaxes roots by default and has biharmonic weights; GroomLab has follicular units, surface reach, keepClearance and length-keeping blends. GroomLab's white-noise default is the weak spot. |

---

## 2. Clumping

### 2.1 Houdini: Hair Clump 2.0
[sop/hairclump](https://www.sidefx.com/docs/houdini/nodes/sop/hairclump.html). No defaults stated.
- General: **Blend**, **Clump Size** (center spacing, or influence radius with clump curves),
  **Search Beyond Clump Radius**, **Crossover Rate**, **Random Seed**.
- Shape: **Method** (Linear Blend / Extrude And Blend), **Preserve Length Differences**, **Extend To
  Match**, **Shorten To Match**, **Accurate Bundling** ("Accounts for curve width ... keeps curves
  from collapsing onto the clump curve when Tightness is 1.0"), **Hair Width**, **Hair Width Scale**,
  **Tightness**, **Stray Amount**, **Stray Rate**, **Stray Falloff**, **Clump Profile**.
- Fractal Clumping: **Iterations**, **Goal Feedback**, **Size Reduction**, **Tightness Reduction**.
- Curling (curls the *clump curves*, not the hair): **Curling**, **Amplitude**, **Amplitude Ramp**,
  **Frequency**, **Frequency Ramp**.
- Attributes: **Create ID Attribute**/**Clump ID Attribute**, **Create Tightness Attribute**, clump
  attribute transfer. 20.5 added an `orient` input.
- Around it: Hair Generate **Clump Crossover**; Guide Simulate **Create Clump Constraints**;
  Guide Deform **Preserve Clumps**; 21.0 **Guide Clump Center** (one center curve per clump, with
  radius attribute). ~30 params.

### 2.2 GroomLab: Clump (look_ops.cpp:1022, kernel look.slang:2458)
`strength` 0.7 (look_ops.cpp:1032, -1 to 1; negative repels), `profile` (0 -> 0.5 at 0.4 -> 1),
`centersFrom` pick/inputPoints/inputCurves/upstreamClump/upstreamClumpCurves, `clumpBy` count
(default)/size, `count` 300, `size`, `randomness`, `centerWeight`, `pastTip` fit/extend,
`clumpChannel`, `respectParts`, `regionChannel`, `followTubes`, `repelRadius`, `flatness`,
`flatAlong`, `flatDirection`, `volumize` (lock thickness), `volumizeProfile`, `strengthRandom`,
`strandStrengthRandom`, `volumizeRandom`, `copyAmount`, `copyNeighbors`, `seed`. 27 params,
~17 shown by default. Clump centers are picked on the rest scalp so edits move clumps locally.
Multi-level clumping = several Clump nodes with `upstreamClump` (set automatically when wired after
a Clump). `Wet` chains Clumps internally (nested levels, Bico et al. 2004).

The pull itself is a positional blend: `moved = p + (at - p) * w` (look.slang:2729), the target
point taken at the same share of the center's length (`fit`) or the same arc length (`extend`).
With `volumize` 0 every strand at `w = 1` lands on the axis.

### 2.3 Usability
- Houdini users stack Hair Clump nodes to shape clumps: "stacking multiple Hair Clump nodes with
  'Only Clump within existing Clumps' ... produced the tapered clumps"
  ([forum 88387](https://www.sidefx.com/forum/topic/88387/?page=1), 2023); also "Clumping: results vary
  with UVs, and the clump node doesn't always update" ([forum 78506](https://www.sidefx.com/forum/topic/78506/)),
  and clumps flickering on thin geometry ([forum 321313](https://www.sidefx.com/forum/post/321313/)).
- GroomLab: Focus on a Clump draws its centers on the scalp; centers are stable under density
  changes ("changing the Scatter's density or seed moves the clumps a little instead of rerolling
  them", nodes.md Clump row). Presets show what artists change: in 23 shipped Clumps, `clumpBy` is
  set to `size` 20 times and `size` 22 times (preset tally), so the `count` default is almost always
  overridden.

### 2.4 Simplicity
Similar size (Houdini ~30, GroomLab 27). Houdini's **Fractal Clumping** does nested clumps in one
node with 4 params; GroomLab needs one Clump per level (the cinematic_hair preset has two). GroomLab
names (`strength`, `volumize`, `flatness`, `pastTip`) are clear; `centersFrom`'s five modes are a lot
to learn. Houdini's Stray Amount/Rate/Falloff are inside the clump node; GroomLab uses
`strandStrengthRandom` plus a separate Flyaway.

### 2.5 Physical accuracy
- **Clump thickness from width:** Houdini's **Accurate Bundling** uses each strand's `width` so a
  tight clump keeps its cross-section. GroomLab has no width-aware packing: a lock's thickness is the
  hand-set `volumize`; without it a tight clump collapses onto a line (look.slang:2729).
  **Houdini better.**
- **Length:** both are positional blends that change length; Houdini offers Preserve Length
  Differences / Extend To Match / Shorten To Match; GroomLab offers `pastTip fit|extend` and a
  RestoreLength node after it (nodes.md Clump row: "a RestoreLength after it ... keeps every strand's
  length"). Even.
- **Wet clumping:** GroomLab's `Wet` (elastocapillary coalescence, nested levels engaging from the
  tip in) has no Houdini equivalent.
- **Parting/regions:** GroomLab never clumps across a part or region; Houdini's clump search is
  geodesic/euclidean with known thin-geometry issues.

### 2.6 Verdict (clumping)
| Axis | Winner | Why |
| --- | --- | --- |
| Usability | **GroomLab** | Stable local centers, Focus dots, parts respected, no reported update bugs. |
| Simplicity | **Houdini** (slight) | Fractal clumping in one node; GroomLab needs a node per level. |
| Physical | **Houdini** on bundling, **GroomLab** on wet hair | Accurate Bundling vs manual `volumize`; GroomLab's Wet is unique. |

---

## 3. Curl, noise, frizz, flyaway, twist

### 3.1 Houdini
- **Guide Process** ([sop/guideprocess](https://www.sidefx.com/docs/houdini/nodes/sop/guideprocess.html))
  operations, each with **Active**/**Solo**, a **Curve Mask** (Range Min/Max, Effect Position,
  Falloff, Influence Width, ramp), a **Noise Mask** (Amount, Noise Mask Frequency, Gain, Bias) and
  texture/attribute overrides:
  - **Frizz**: **Frequency**, **Random Frequency**, **Limit Frequency To Representable Values**,
    **Amplitude**, **Random Amplitude**.
  - **Wave** ("Make Wavy"): **Frequency X**, **Amplitude X** (tangential), **Frequency Y**,
    **Amplitude Y** (normal).
- **No curl operation.** Curls come from Hair Clump's **Curling** (curls the clump curves), the
  Guide Groom **Twist** utility, or custom VEX (an artist: "Set curl amplitude and frequency with
  randomized values in an attribute wrangle, then apply hairclump curling",
  [80.lv](https://80.lv/articles/artist-shows-grooming-workflow-for-curls-afros-braids-in-houdini));
  the same artist: "I had a lot of issues with curls intersecting one another."
- **Flyaways/strays**: Hair Clump **Stray Amount/Rate/Falloff**; Guide Mask **Random Mask**
  (Fraction) feeding other ops; 21.0 **Guide Find Strays** finds isolated guides (detection, not
  creation).
- **Twist**: Guide Groom Utility **Twist** (Angle). No procedural rope/lock twist node.
- **White hairs**: **Add White Hairs** writes `whitehair` for the shader.

### 3.2 GroomLab
- `Curl` (curl_op.cpp:111): `shape` helix/wave/zigzag/coil, `radius` 0.5, `frequency` 0.4 turns/unit,
  `frequencyProfile`, `randomness` 0.3, `spacingRandom`, `profile` (eased in over the first quarter),
  `coilWidths` 3 (coil radius from the strand widths), `phase`, `phaseRandom` 1, `coherence`
  strand/clump (ringlets), `weight` 0 (ringlets stretch under the hair they carry, wire length per
  turn kept, `r' = sqrt(r² - (q² - 1)/(2πf)²)`), `weightDirection`, `tolerance` 0.5 and `maxSegments`
  256 (adds points so a curl never aliases). 17 params, 8 shown. Resolution-independent (curve of
  the strand's shape in rotation-minimizing frames).
- `Noise` (look_ops.cpp:2392): `amplitude` 0.2, `frequency` 3, `octaves` 1, `profile`, `space`
  strand/world, `fraction` 1 (frizz on a share), `mode` smooth/kinky. 8 params, 6 shown. No
  anti-aliasing or point refinement.
- `Spectrum` (band EQ of a strand's shape: low/mid/high gains), `Flyaway` (`fraction` 0.01, `stray`,
  `frequency`, `start`, `standOut`, `lengthen`), `Static` (charged hair, a real potential solve),
  `Tangle`, `Twist` (`turns`, `profile`; ropes and locs around clump middles or an axes input).

### 3.3 Usability
GroomLab: a ringlet/coily look is `Clump -> Curl (coherence clump)` (the curly preset, 11 nodes in
all), live. Houdini: two guide levels, wrangle-randomized clump curling, a clump node, frizz
(80.lv's 3-stage recipe), with intersection problems. Houdini's per-op **Solo** and **Visualize
Masks** are good feedback; GroomLab's Focus/Bypass headers and the Debug node cover the same.

### 3.4 Simplicity
Houdini Frizz 5 params + shared masks (~12 more); GroomLab Noise 6 shown. GroomLab Curl has more
params (8 shown) but replaces a VEX recipe. Houdini's Wave splits X/Y amplitudes; GroomLab's
`Curl shape wave` is one radius/frequency.

### 3.5 Physical accuracy
- **Curl:** GroomLab models helix/coil geometry, coil radius from fiber width, ringlets stretching
  under load with the wire length kept per turn, clump-coherent ringlets. Houdini has none on
  strands. **GroomLab far ahead.**
- **Length under curl/noise:** both are offsets about the strand's path, so the root-to-tip span
  stays and the fiber grows longer (GroomLab: "an offset of radius r ... turning at the frequency",
  look.slang:2979 comment; Houdini Frizz/Wave displace points *(inferred same)*). Real curly hair
  keeps its fiber length and *shrinks* (a helix of radius r at f turns/unit has fiber length
  `sqrt(1 + (2πrf)²)` per unit of span). Neither models shrinkage; GroomLab's `weight` keeps wire
  length per turn only when stretching.
- **Aliasing:** Houdini Frizz has **Limit Frequency To Representable Values**; GroomLab Curl adds
  points (`tolerance`), but GroomLab Noise has neither (curly preset: Noise `frequency` 10 on 40
  segments; hair_basics frizz on 16) *(inferred risk)*.
- **Static/flyaway:** GroomLab's Static solves a potential field with the scalp as a conductor;
  Houdini has nothing comparable.

### 3.6 Verdict
| Axis | Winner | Why |
| --- | --- | --- |
| Usability | **GroomLab** | Curl/coils/ringlets in one node vs a VEX + clump-curling recipe. |
| Simplicity | **GroomLab** | One node per effect; Houdini needs wrangles for curls. |
| Physical | **GroomLab** | Coil from widths, weighted ringlets, Static; Houdini only clamps frizz to the point density. Neither keeps fiber length under curl. |

---

## 4. Length, width, cut, resample, smooth

### 4.1 Houdini
- Guide Process **Set Length**: **Mode** (Set / Add / Subtract / Multiply), **Method** (Scale / Cut
  Or Extend), **Randomize**, **Length**, **Min Length**, **Max Length**, **Scale Factor**, **Min/Max
  Scale Factor**, **Cull Threshold**. Guide Groom **Adjust Length** (Cut / Extend or Scale).
  A tutorial: keep Cut and Extend, "since scaling would result in a breakup in the uniformity of the
  curl" (80.lv advanced grooming tips).
- Width: Hair Generate **Thickness** + **Thickness Ramp**; Guide Groom **Width** (detail attribute).
  Forum: lengthening "doesn't resample width, so part of the hair is invisible"
  ([forum 78506](https://www.sidefx.com/forum/topic/78506/)).
- Cut to a shape: none as a node *(inferred)*; Guide Advect **Fill Collision Field** grows guides
  inside a volume instead.
- Resample: Guide Groom **Segment Count** (default 8), **Redistribute** (Shift+D), **Resample**
  (Shift+R), Guide Advect **Segment Mode** Adaptive. Hair inherits guide segment counts.
- Smooth: Guide Process **Smooth** (**Smoothing Mode** Object/Skin Space, **Search Radius**, **Num
  Neighbors**: a neighbour average, like GroomLab's BlendNeighbors), **Straighten** (**Tangent
  Straightness**, **Normal Straightness**); brushes Smooth, Blur, Straighten.

### 4.2 GroomLab
`Length` (shape_ops.cpp:180): `keep` 1, `fraction` 1, `randomness` 0 — trims only ("Lengthening is
Transform's scale", shape_ops.cpp:177). `Width` (`width` 0.007, `profile` 1 -> 0.3, `randomness`).
`MeshCut` (`keep` outside/inside a mesh, `offset`; XGen's). `Cull`. `Resample` (`segments` 16, `mode`
even/curvature/length, `minSegments`, `maxAngle`, braid modes, `rootDepth`); `Subdivide`
(Catmull-Rom levels). `Smooth` (`strength`, `scale` 0.09 of the length, `profile`; length and roots
kept, resolution-independent), `Spectrum`, `BlendNeighbors`, `RestoreLength`.

### 4.3 Verdict
| Axis | Winner | Why |
| --- | --- | --- |
| Usability | **Houdini** on length, **GroomLab** on the rest | Set Length's absolute Set/Add/Multiply and Cut Or Extend in one node; GroomLab can only trim, and lengthens by scaling the shape (which stretches curls). GroomLab's Resample by curvature, MeshCut and width that follows the strand are ahead. |
| Simplicity | **Tie** | Set Length has ~11 params in one node; GroomLab spreads length over Length + Transform + Scatter `length`. |
| Physical | **GroomLab** | Smooth keeps length and is resolution-independent; Spectrum takes frizz out letting the strand reach farther "as straightened hair does". Houdini's Smooth is a neighbour average; Blur changes lengths. |

---

## 5. Direction, bend, gravity, collide, wind, jiggle, simulate

### 5.1 Houdini
- **Direction:** Guide Process **Set Direction** (**Uniform Direction**, **Direction Attribute**,
  **Direction Amount**, **Lift Amount**, **Mode** Rigidly Rotate / Rotate Each Segment), **Set Lift**
  (**Lift**, **Randomize**, **Min/Max Lift**, **Follow Skin Contour**); **Guide Initialize** (**Wind
  Amount**, **Wind Direction**, **Tangential to Skin**, **UV Blend**, **UV Rotation**, **Lift**);
  **Curve Advect** shelf tool (paint a few strokes, a velocity field is built) + **Guide Advect**
  (Constrained Advection keeps point count and length; Fill Velocity / Fill Collision Field) +
  **Hair Growth Field**.
- **Bend:** Guide Process **Bend** (**Bend Axis Mode** Bend in Root Direction / Uniform Axis /
  Curve Attribute / Skin Attribute, **Angle**, **Random Angle**, **Randomness Bias**). Brush tool
  **Bend**/**Bend Falloff**.
- **Gravity (static):** **no Guide Process gravity op.** Gravity is a simulation: Guide Groom
  **Sculpt with Physics** brush (Vellum: **Gravity**, **Bend Stiffness**, **Stretch Stiffness**,
  **Settle/Damped**, **Set Rest State**), or a Vellum/Guide Sim drape.
- **Collide:** **Guide Collide With VDB** (**Collide With Skin**, **Surface Offset**, **Push Range**,
  **Push Amount**, curve mask); Guide Groom **Collide with Skin**, **Ray Bias**, **Deintersect** brush.
- **Simulate:** **Guide Simulate** object, Wire solver ([obj/guidesim](https://www.sidefx.com/docs/houdini/nodes/obj/guidesim.html)):
  **Spatial Scale** ("very important that you set this to the right value"), **Minimum Substeps**,
  **Solve Tolerance**; Physical **Compute Mass**, **Density**, **Mass**, **Width**, **Friction**;
  Elasticity **Linear/Angular Spring Constant**, **Linear/Angular Damping Constant**, **Adjust For
  Length**, **Adjust For Mass**, **Reference Matching**, **Reference Length**; **Plasticity**
  (Stretch/Bend Threshold, Rate, Hardening); Forces **Target**, **Gravity**, **Wind** (Velocity,
  Strength), **Noise** (Turbulence, Roughness, ...), **Drag** (Normal/Tangent); **Root Constraint**
  (Position & Orientation / Position); **Create Clump Constraints**; collisions (Self Collisions,
  SDF/Local/Global Geometric, skin VDB, external). ~60 params.
- **Vellum Hair** ([sop/vellumconstraints](https://www.sidefx.com/docs/houdini/nodes/sop/vellumconstraints.html),
  [shelf/vellumhair](https://www.sidefx.com/docs/houdini/shelf/vellumhair.html)): distance + bend
  constraints whose "bend includes the edges' twist" (an `orient` frame per segment), **Stretch**
  and **Bend** **Stiffness** (logarithmic, "change values by factors of 10"), **Damping Ratio**,
  **Rest Length Scale**, **Rest Angle Scale**, **Plasticity**, **Breaking**, pin types
  (Permanent/Stopped/Soft; Orientation Pin "Same as Position" by default), mass from density
  (hair density `0.001`, [vellum/mass_thickness](https://www.sidefx.com/docs/houdini/vellum/mass_thickness.html))
  x polyline length. 22.0: **Quasistatic** solve for Bend/Twist ("higher bend stiffness ...
  especially branching hair") and solver **Angular Damping**
  ([news/22/vellum](https://www.sidefx.com/docs/houdini/news/22/vellum.html)). No stiffness defaults stated.
- **Deform:** **Guide Deform** 22.0 ([sop/guidedeform](https://www.sidefx.com/docs/houdini/nodes/sop/guidedeform.html)):
  **Deform Method** Guide Shape Interpolation (matches groom curves to guides by arc-length-sampled
  shape; **Max Candidates**, **Min/Max Guides**, **Blur Width**, **Weight Threshold**, **Length Penalty
  Scale** "Default is 0") / Guide Weights / Guide Interpolation Mesh / Surface Deform / Point Deform;
  **Preserve Shape** (a "Cosserat rod quasi-static relaxation": **Iterations**, **Stretch/Bend
  Stiffness**, **Ref Pos Strength**, **Lock Roots**) and **Preserve Clumps**. Plus **Guide Reduce**
  (22.0: **Target Guide Count**, picks guides that best reconstruct the dense groom).
- **Wind/jiggle without a sim:** none *(inferred)*.

### 5.2 GroomLab
- `Direction` (inclination 45, roll, strength, along tangent/direction, random spreads); `Flow`
  (painted flow arrows, `lift` 12, `bend` 0.6); `Bend` (`angle` 30, `start`, `end`, `along`
  normal/tangent/direction, `randomness`; never past the target or below the tangent plane);
  `Displace`; `Transform`.
- `Gravity` (deform_ops.cpp:364; kernel look.slang:4363): `strength` 1, `direction` -Y, `stiffness`
  1, `stiffnessProfile` (1 at root -> 0.5 from 0.25). Each segment turns toward gravity by
  `1 - exp(-strength * 8 * (1 - stiff) * load * len / total)`, `load` = share of the strand past the
  segment (look.slang:4423). "The rate is per unit of the strand's length" (deform_ops.cpp:357):
  **the hanging shape does not depend on the strand's absolute length or its width.**
- `Collide` (`offset` 0.05, `softness` 0, `maxDepth` 3, `method` field/exact; lengths kept, soft
  approach) + Interpolate `keepClearance`; `SelfCollide` (incompressible packing, `packing` 0.3,
  locks mode); `MeshCut`.
- `Wind` (gust, turbulence, loopable), `Jiggle` (spring from scalp motion, loopable), `SkinResponse`
  (fur rising/flattening with skin squash/stretch): procedural motion, no cache.
- `Simulate` (simulate_op.cpp:28; simulation.cpp): XPBD rod with stretch-shear and bend-twist rows,
  each guide solved whole (block-tridiagonal 6x6, simulation.cpp:428-441); `stretchStiffness` 1,
  `bend` 0.5, `twist` 0.5, `damping`, `drag`, `mass`, `gravity` 980, `groomedUnderGravity` preload
  (holds the groomed shape at frame 1, 14° and buckling limits, simulation.cpp:145-152), wind,
  `rootStiffness`+profile, `inertia`, scalp/collider collisions with `friction`, guide `repulsion`,
  `volume`, water (`buoyancy`, `waterDrag`, current), wetness (`dryTime`, `wetWeight`, `rain`). 39
  params, ~29 shown. Stiffness is unitless 0-1, calibrated so "the tip of a 10 cm guide held out level
  drops 1.2 of its length at 0.5" (simulation.cpp:127-137); width does not enter.
  `DriveGuides` (rig curves), `GuideCache` (Alembic by guide ID), correctives keyed per shot.

### 5.3 Usability
- Gravity: GroomLab one node, live, 4 params. Houdini: a sim (Vellum drape or the physics brush,
  then **Set Rest State**) — more steps, needs Spatial Scale and stiffness tuning in factors of 10.
- Simulation setup: Houdini Guide Simulate's Spatial Scale warning, Wire constants, external DOP
  network option; Vellum hair needs `roots` group, orient pins ("Without an orientation pin, hair can
  fall flat"). GroomLab: Add Simulate Node, 0-1 sliders, preload so frame 1 matches the groom.
- Houdini's dedicated sim-guide tools (Guide Reduce, shape-matched Guide Deform with Preserve
  Shape, Configure Guide Deform LOP at render time) are a mature deformation pipeline GroomLab only
  partly has (re-running the graph on simulated guides; FollowGuides; GuideCache).

### 5.4 Simplicity
Gravity 4 vs (sim) dozens. Simulate ~29 shown vs Guide Simulate ~60 / Vellum Constraints ~50. Houdini
names are engineering terms (Linear Spring Constant, Angular Damping Constant, Reference Matching);
GroomLab's are artist terms (bend, twist, drag, inertia, rootStiffness).

### 5.5 Physical accuracy
- **Gravity as bending:** a real hair is a cantilever whose sag scales with `ρ g A L³ / (E I)`; with
  `A ∝ d²` and `I ∝ d⁴` that is `∝ L³ / d²`. A 1 cm fur hair barely droops, a 30 cm hair hangs, and
  thick hair droops less. GroomLab's Gravity gives both the same shape (scale-invariant by design,
  deform_ops.cpp:357) and ignores width. Houdini's sims get the length dependence from mass x length
  (Vellum density x polyline length; Wire **Width** -> mass, **Adjust For Length**). **Houdini better.**
  GroomLab's turns are carried down the strand and lengths kept, so curls hang whole (good), and
  `stiffnessProfile` keeps the root leaving the scalp (good).
- **Rod model:** both XPBD rods with stretch and bend-twist; Vellum adds plasticity and breaking,
  22.0 a quasistatic bend/twist solve; Wire has plasticity and width-based mass. GroomLab solves
  each guide whole (stiff guides converge in few iterations), preloads the groomed shape under gravity
  (Houdini has no built-in preload *(inferred; Vellum users set rest state from a drape)*), and models
  water/buoyancy/wetness. Neither ties bend stiffness to fiber diameter by default.
- **Collision:** Houdini's Guide Collide With VDB pushes points out (no stated length keeping);
  GroomLab's Collide keeps segment lengths and approaches surfaces softly, and SelfCollide gives
  static volume from packing (Houdini needs a sim for hair-hair volume).
- **Wind/jiggle:** GroomLab's are procedural approximations (no dynamics state) — fast but not
  physical; Houdini only does wind in a sim (physical, more setup).

### 5.6 Verdict
| Axis | Winner | Why |
| --- | --- | --- |
| Usability | **GroomLab** | Static Gravity/Bend/Collide/Wind/Jiggle live; one-click Simulate with preload. |
| Simplicity | **GroomLab** | 4-param Gravity vs a sim; artist-named sim params. |
| Physical | **Houdini** for gravity and sim depth; **GroomLab** for collide/self-collide | Length/width-scaled sag, plasticity, breaking, Cosserat preserve-shape deform vs GroomLab's scale-invariant Gravity. |

---

## 6. Braids, wet, color, cards / game export

### 6.1 Braids
Houdini: no native braid node. Artists use Epic's MetaHuman Groom tools for Houdini (braid node
emitting tubes, tube fill), and a custom rooter because the built-in "had a locked value on how much
the root is spreading" ([80.lv](https://80.lv/articles/artist-shows-grooming-workflow-for-curls-afros-braids-in-houdini)).
GroomLab: `Braid` (three/four/five/fishtail/rope/cornrow, feed, ties, pressed sections in v2), `Bun`,
tubes (`Roots`/`Tube` brushes, `fillTubes`), `SelfCollide locks`, `FollowGuides` for sculpting
sections. **GroomLab wins all three axes.**

### 6.2 Wet
Houdini: none (clump + Vellum by hand *(inferred)*). GroomLab: `Wet` (one `wetness` slider, Bico et
al. coalescence) and Simulate's wetness/rain/dry. **GroomLab wins.**

### 6.3 Color
Houdini: color lives in the shader: **Karma Hair** (Chiang, melanin and **Melanin Redness**),
**Karma Fur** (medulla), **Karma Melanin** VOP (21.0), Hair Shader 2.0 Root/Tip Color, **Add White
Hairs** -> `whitehair` ([search results on kma_hair/kma_melanin](https://www.sidefx.com/docs/houdini/nodes/vop/kma_hair.html)).
Per-strand variation needs attributes wired into the shader by hand *(inferred)*.
GroomLab: `HairColor` writes per-strand/point RGB in aiStandardHair's base-color sense (melanin,
redness, dye, greys, random spreads, clumpShare, tips, highlight), exported to every renderer and
engine; `Bands` (agouti), `FeatherColor`, `RenderData`. **GroomLab wins usability and simplicity**
(one node, every renderer). **Physical: Houdini** for the fiber model itself (medulla, the renderer's
own melanin absorption); GroomLab bakes melanin to a base color via Chiang's mapping, which Karma's
docs warn can over-saturate when fed as base color ("deviations occur when you promote the color
output to a baseColor input" per the Karma Melanin page) *(this concerns Karma; GroomLab's hosts
use the same mapping as Arnold, so it is consistent there)*.

### 6.4 Cards / game export
Houdini: **Hair Card Generate** ([sop](https://www.sidefx.com/docs/houdini/nodes/sop/haircardgen.html)):
**Number Hair Cards**, **Seed**, **Curve Cluster Location**, **Smooth Orientation**, **Width Method**
(Specify / Compute using Cluster Distribution), **Width**, **Width Scale**, **Width Max**,
**Divisions**, **Bend Range**, **Width Ramp**, **Extra Length**, **Division Method**, **UV Method**,
**Packing Method**, **Padding**. Textures: **Hair Card Texture ROP**
([out/haircardtex](https://www.sidefx.com/docs/houdini/nodes/out/haircardtex.html)) renders
*generic hair strips* (Diffuse, Alpha, ID, Tip, Depth, UV Bounds); cards are matched to "the strip
whose length and width proportions are closest" ([fur/haircards](https://www.sidefx.com/docs/houdini/fur/haircards.html)).
No LODs, no engine export in the docs; Unreal export via **Labs Unreal Groom Export**; artists hit
Unreal's 255-points-per-strand limit.
GroomLab: `Cards` follows the groom's own clumps, bakes the atlas *from its own strands* (color,
coverage, direction, AO), LOD presets Hero/Mid/Low, braids and feathers carded, live display,
Unreal/Unity/glTF exporters. **GroomLab wins usability and fidelity**; Houdini's card node is simpler
(~20 params vs 44, though ~25 GroomLab ones are shown).

---

## 7. Brushes and guide tools (high level)

Houdini **Guide Groom** SOP ([sop/guidegroom](https://www.sidefx.com/docs/houdini/nodes/sop/guidegroom.html)):
Draw, Plant, Move, Relax, Delete, Cull, Smooth, Clump, Sculpt, **Sculpt with Physics**, Blur,
Deintersect, Transform Handle, Brush (Bend/Bend Falloff), Adjust Length, Lift, Straighten, Paint Group,
Paint Mask; utilities Resample/Twist/Mirror; live **Mirroring** (Shift+M); **Edit Selection as Clump**;
Feathers section. Brush options: **Maintain Length**, **Constrain Length**, **Lock Root**, **Respect
Parting Lines**, **Collide with Skin**. Known pain: the node "stores a locked copy of the geometry"
and ignores upstream changes ([forum 88387](https://www.sidefx.com/forum/topic/88387/?page=1)); smooth
brush "the slowest of them all"; brushes "slower and harder to use than in other software"
([forum 78506](https://www.sidefx.com/forum/topic/78506/)). **Shot Sculpt** (poses/clips/tracks over
time, guides follow skin sculpts). **APEX Add Groom** (20.5: master hairs as rig controls).

GroomLab: Place, Draw, Roots, Part, Flow, Comb, Slide, Smooth (curve/length/shape), Lift, Swing,
Attract, Tube, Cut, Length, Length Keys, Erase, Paint, Select, Freeze; guide hierarchy (children
follow parents); symmetry; root-to-tip and falloff curves; `SculptGuides`/`SculptStrands` store
strokes as relative edits so they **survive upstream changes**; keyed **Correctives** (= Shot Sculpt);
`DriveGuides` (= APEX Add Groom); reference photos.

Verdict: **GroomLab** on usability (procedural brushing, hierarchy, same tools in every host) and
simplicity; Houdini has more specialist tools (Relax, Deintersect, Blur, Sculpt with Physics, Paint
Mask per tool). Sculpt with Physics is the notable one, but the owner has already rejected a physics
brush (memory: competitor-sisir), so it is listed, not recommended.

---

## 8. Masks, fields and attributes (cross-cutting)

Houdini: every Guide Process op has **Curve Mask**, **Noise Mask**, texture/attribute overrides,
**Solo**, **Visualize Masks**; **Guide Mask** adds Noise, **Length** (Longer/Same/Shorter/Normalized
Ramp/Range Ramp), **Skin Curvature** (Concave/Convex Maximum, Curvature Ramp), **Geometry Mask** (VDB
distance band to a mesh), **Random Mask**, Curve Mask. GroomLab: mappable params, `profile` ramps,
`affect` masks, `Expression` (`$length`, `$longest`, `$reach`, `$straightness`, `$lift`, `rand`,
`closestOnScalp`, `dist`, channels), `FieldNoise`, `FieldRemap`, `Group` (sphere/box/map/guideGroup),
`Control` sliders, `Debug`. GroomLab's expression language is more general; Houdini has two
ready-made masks GroomLab has no variable for: **skin curvature** and **distance to an arbitrary
mesh (VDB band)** *(inferred from the expression symbol list in expression.cpp)*.

---

## 9. Summary verdict table

| Family | Usability | Simplicity | Physical |
| --- | --- | --- | --- |
| Growth (scatter/interp/part) | GroomLab | GroomLab (slight) | Tie |
| Clumping | GroomLab | Houdini (fractal in one node) | Houdini (width-aware bundling); GroomLab for wet |
| Curl/noise/frizz/flyaway/twist | GroomLab | GroomLab | GroomLab |
| Length/width/cut/resample/smooth | Houdini on length, GroomLab otherwise | Tie | GroomLab |
| Direction/bend/gravity/collide/motion/sim | GroomLab | GroomLab | Houdini (gravity scaling, sim depth); GroomLab (collide, self-collide) |
| Braids | GroomLab | GroomLab | GroomLab |
| Wet | GroomLab | GroomLab | GroomLab |
| Color | GroomLab | GroomLab | Houdini (fiber model in the renderer) |
| Cards | GroomLab | Houdini (fewer params) | GroomLab (baked from the groom) |
| Brushes/guide tools | GroomLab | GroomLab | Houdini (physics brush; not wanted) |

---

## 10. (a) What Houdini has that GroomLab lacks entirely

1. **Width-aware clump bundling** (Hair Clump **Accurate Bundling**, **Hair Width**, **Hair Width Scale**).
2. **Fractal clumping in one node** (**Iterations**, **Goal Feedback**, **Size Reduction**,
   **Tightness Reduction**). GroomLab has it only as chained nodes, or inside Wet.
3. **Absolute/extending length** (Set Length **Mode** Set/Add/Subtract/Multiply, **Method** Cut Or
   Extend, **Min/Max Length**, **Cull Threshold**).
4. **Frizz anti-aliasing** (**Limit Frequency To Representable Values**) for noise.
5. **Guide Reduce** (dense groom -> sparse sim guides by reconstruction quality), and **Guide Deform**'s
   shape-matched capture + **Preserve Shape** Cosserat relaxation + **Preserve Clumps** for deforming a
   static dense groom with sim guides; render-time deform (Configure Guide Deform LOP).
6. **Sim plasticity and breaking** (Vellum/Wire **Plasticity**, **Breaking**), sim mass from width
   (**Width**, **Compute Mass**, **Adjust For Length**).
7. **Camera-adaptive pruning** with width compensation (**Adaptive Prune**, **Thicken Remaining Hairs**).
8. **Skin curvature mask** and **mesh-distance (VDB) mask** (Guide Mask).
9. **Velocity-field advection** of guides, incl. **Fill Collision Field** (grow guides to fill a volume)
   and **Stop on Collision** (Guide Advect).
10. **Guide Find Strays**, **Guide Volume** (tet/shell volumes from guides), **Guide Clump Center**.
11. **Sculpt with Physics** brush (Vellum) — owner has rejected this kind of tool.
12. A much deeper **feather** toolset (20+ SOPs: Template Interpolate, Deintersect, Surface Blend,
    Feather Primitive with GPU skinning, render-time Feather Procedural).
13. Fiber shading features in the renderer: **medulla** (Karma Fur).

## 10. (b) What GroomLab has that Houdini lacks

1. A real **Curl** node (helix/wave/zigzag/coil, coil radius in strand widths, clump-coherent
   ringlets, weighted ringlets keeping wire length, resolution-independent, auto refine).
2. **Braid**, **Bun**, tubes with **fillTubes**, locks pressing (**SelfCollide locks**).
3. **Wet** (coalescence model), **Static** (potential solve), **Tangle**, **Spectrum** (shape EQ).
4. **Part** that opens parts and **auto-detects** them; `respectParts`/regions everywhere.
5. **SelfCollide** (static volume from packing), soft length-keeping **Collide**, `keepClearance`.
6. Cache-free motion: **Wind**, **Jiggle**, **SkinResponse**; Simulate with groomed-shape **preload**,
   water/buoyancy/wetness/rain.
7. Geometry-level **HairColor/Bands/FeatherColor** exported identically to every renderer and engine.
8. **Cards** baked from the groom's own strands, LODs, Unreal/Unity/glTF export.
9. **Procedural brushing** that survives upstream changes (SculptGuides/SculptStrands), keyed
   correctives, guide hierarchy.
10. **GPU preview identical to the render's strands**, 5 ms tweaks, one graph in three hosts.
11. **Follicular units** in Scatter; **MeshCut** to a haircut hull.

---

## 11. (c) Ranked changes to GroomLab

Ranked by (gain on the three axes) x (evidence strength) / (cost). Constraint from the owner's
conventions: no format migrations, so anything that changes an existing node's look must be a new
param at an identity default or a node version bump where saved nodes keep the old version (as
Clump v2 and Braid v2 already do).

1. **Fix: Gravity scales with length and width (physical).** Today the hanging shape is
   scale-invariant and width-blind: `load` and `len / total` are both shares of the strand
   (look.slang:4423) and "the rate is per unit of the strand's length" (deform_ops.cpp:357). Add a
   cantilever term `(L / L_ref)³ · (d_ref / d)²` (d from the strand's widths when it has them),
   with `L_ref` a "reference length" param fitted to the scalp like other lengths, so a 15 cm head
   look is unchanged and fur stops drooping like long hair. Houdini gets this for free from mass x
   length in its sims. Version 2 of the node; v1 keeps today's math.
2. **Add: width-aware clump packing (physical, simplicity).** When strands carry widths, give each
   clump a minimum cross-section `r_min = (w/2)·sqrt(N / packing)` (N strands in the clump at that
   point, `packing` as SelfCollide's 0.3), applied like `volumize` (spot in the lock's disk, look.slang
   ~2720) so `strength` 1 no longer collapses a lock to a line (look.slang:2729). Evidence: Houdini
   **Accurate Bundling**. Off by default for saved nodes (`bundle` param, 0), on for new nodes via the
   node-creation defaults if the owner agrees.
3. **Add: Curl/Noise "keep fiber length" (physical).** Optional `keepLength` on Curl (and Noise) that
   shrinks the span so the fiber keeps the length the strand grew with (a helix of radius r at f has
   fiber `sqrt(1 + (2πrf)²)` per unit of span), i.e. real shrinkage for 3C-4C hair. Today both are
   offsets about the path that lengthen the fiber (look.slang:2979 comment). Houdini does not do this
   (Frizz/Wave are offsets) and *(inferred, not checked here)* neither do Yeti/XGen: a
   physical-accuracy lead.
4. **Fix: Length can extend and set absolutely (usability).** Add `mode` trim (default, today's) /
   extend (continue along the tip direction, as Houdini's **Cut Or Extend**, keeping curl spacing) /
   set (absolute length, mappable, with min/max random). Today: "Lengthening is Transform's scale"
   (shape_ops.cpp:177), which scales curls and noise — the exact problem the 80.lv tutorial warns
   about in Houdini.
5. **Fix: Noise anti-aliasing (physical, usability).** Give Noise Curl's `tolerance`/`maxSegments`
   refinement (or at least clamp frequency to the points, as Houdini's **Limit Frequency To
   Representable Values**). Noise has neither (look_ops.cpp:2392 params); shipped presets run frizz at
   frequency 10 on 40 segments (curly) and frizz on 16 (hair_basics) *(aliasing inferred, not rendered)*.
6. **Simplify: multi-level clumping in one Clump (simplicity).** `levels`, `sizeReduction` (0.5),
   `tightnessReduction` as in Houdini's **Fractal Clumping**; Wet already chains nested Clumps
   internally (wet_op.cpp:130), so the machinery exists. Saves a node per level (cinematic_hair
   uses two Clumps; Houdini users stack clumps for tapered locks, forum 88387).
7. **Simplify: Clump's default sizing (usability).** 20 of 23 shipped Clumps switch `clumpBy` to
   `size` (preset tally). Make `size` the default for *new* nodes (presets/creation defaults, not the
   ParamSpec default, to avoid changing saved files), or show `size` and `count` together.
8. **Add: shape-based guide reduction (pipeline/sim).** ToGuides picks a random `fraction`
   (look_ops.cpp:2332); Houdini 22's **Guide Reduce** picks the guides that best reconstruct the
   dense groom to a **Target Guide Count**. Useful for simulating an imported or brushed dense groom.
9. **Add: `$curvature` (skin curvature at the root) to expressions (usability, physical).** Houdini
   **Guide Mask > Skin Curvature**. Fur fans out over convex skin and bunches in concave folds; one
   variable lets any mappable param use it.
10. **Change: Scatter roots evenly by default for new grooms (physical).** `randomness` 1 is white
    noise (scatter.cpp, the randomness spec); real follicles are near-regular (Houdini relaxes by
    default). Consider 0.5-0.8 or `follicles` on in the default graph *(inferred visual gain; verify on
    a render)*.
11. **Add: camera-adaptive density for renders (performance).** Houdini **Adaptive Prune** +
    **Thicken Remaining Hairs**; GroomLab already compensates coverage in the viewport
    (`displayCoverageDensity`), so the same rule could thin distant render strands.
12. **Add: Simulate plasticity and width-aware stiffness (physical, lower priority).** Bend stiffness
    `∝ d⁴` from strand widths (option), and a plastic set (hair that keeps a new shape after a wet
    style or a hat). Vellum/Wire **Plasticity**; today `bend` is a calibrated unitless 0-1
    (simulation.cpp:127-137).

Not recommended despite Houdini having them: a physics sculpt brush (owner rejected), a
Guide-Process-style multi-op stack node (GroomLab's one-node-per-op with Focus/Bypass is already
clearer), and OBJ-level groom objects.

---

## Sources (Houdini)

Docs (Houdini 22.0): [fur index](https://www.sidefx.com/docs/houdini/fur/index.html),
[fur workflow](https://www.sidefx.com/docs/houdini/fur/workflow.html),
[Guide Groom guide](https://www.sidefx.com/docs/houdini/fur/groom.html),
[hair cards](https://www.sidefx.com/docs/houdini/fur/haircards.html),
[Guide Process](https://www.sidefx.com/docs/houdini/nodes/sop/guideprocess.html),
[Hair Clump](https://www.sidefx.com/docs/houdini/nodes/sop/hairclump.html),
[Hair Generate SOP](https://www.sidefx.com/docs/houdini/nodes/sop/hairgen.html),
[Hair Generate OBJ](https://www.sidefx.com/docs/houdini/nodes/obj/hairgen.html),
[Guide Groom SOP](https://www.sidefx.com/docs/houdini/nodes/sop/guidegroom.html),
[Guide Groom OBJ](https://www.sidefx.com/docs/houdini/nodes/obj/guidegroom.html),
[Guide Simulate OBJ](https://www.sidefx.com/docs/houdini/nodes/obj/guidesim.html),
[Guide Deform](https://www.sidefx.com/docs/houdini/nodes/sop/guidedeform.html),
[Guide Initialize](https://www.sidefx.com/docs/houdini/nodes/sop/guideinit.html),
[Guide Partition](https://www.sidefx.com/docs/houdini/nodes/sop/guidepartition.html),
[Guide Mask](https://www.sidefx.com/docs/houdini/nodes/sop/guidemask.html),
[Guide Transfer](https://www.sidefx.com/docs/houdini/nodes/sop/guidetransfer.html),
[Guide Advect](https://www.sidefx.com/docs/houdini/nodes/sop/guideadvect.html),
[Guide Collide With VDB](https://www.sidefx.com/docs/houdini/nodes/sop/guidecollidevdb.html),
[Guide Interpolation Mesh](https://www.sidefx.com/docs/houdini/nodes/sop/guideinterpolationmesh.html),
[Guide Reduce](https://www.sidefx.com/docs/houdini/nodes/sop/guidereduce.html),
[Guide Clump Center](https://www.sidefx.com/docs/houdini/nodes/sop/guideclumpcenter.html),
[Guide Find Strays](https://www.sidefx.com/docs/houdini/nodes/sop/guidefindstrays.html),
[Reguide](https://www.sidefx.com/docs/houdini/nodes/sop/reguide.html),
[Groom Blend](https://www.sidefx.com/docs/houdini/nodes/sop/groomblend.html),
[Hair Growth Field](https://www.sidefx.com/docs/houdini/nodes/sop/hairgrowthfield.html) (a stub),
[Shot Sculpt](https://www.sidefx.com/docs/houdini/nodes/sop/shotsculpt.html),
[Hair Card Generate](https://www.sidefx.com/docs/houdini/nodes/sop/haircardgen.html),
[Hair Card Texture ROP](https://www.sidefx.com/docs/houdini/nodes/out/haircardtex.html),
[Vellum Constraints](https://www.sidefx.com/docs/houdini/nodes/sop/vellumconstraints.html),
[Vellum Hair shelf](https://www.sidefx.com/docs/houdini/shelf/vellumhair.html),
[Vellum mass/thickness](https://www.sidefx.com/docs/houdini/vellum/mass_thickness.html),
[Curve Advect shelf](https://www.sidefx.com/docs/houdini/shelf/sop_groom_curveadvect.html),
What's New [22 hair](https://www.sidefx.com/docs/houdini/news/22/feathers.html),
[22 Vellum](https://www.sidefx.com/docs/houdini/news/22/vellum.html),
[21 grooming](https://www.sidefx.com/docs/houdini/news/21/muscles.html),
[20.5 hair](https://www.sidefx.com/docs/houdini/news/20_5/feathers.html),
[20 feathers](https://www.sidefx.com/docs/houdini/news/20/feathers.html),
[Karma Hair](https://www.sidefx.com/docs/houdini/nodes/vop/kma_hair.html),
[Karma Melanin](http://www.sidefx.com/docs/houdini/nodes/vop/kma_melanin.html).

Forum and articles: [Guide Groom not procedural (2023)](https://www.sidefx.com/forum/topic/88387/?page=1),
[thoughts on hair tools (2021)](https://www.sidefx.com/forum/topic/78506/),
[clumping bugs (2020)](https://www.sidefx.com/forum/post/321313/),
[16.5 hairgen slow](https://www.sidefx.com/forum/topic/52583/),
[80.lv curls/afros/braids in Houdini](https://80.lv/articles/artist-shows-grooming-workflow-for-curls-afros-braids-in-houdini),
[80.lv advanced grooming tips](https://80.lv/articles/advanced-grooming-tips-and-houdini-to-unreal-engine-tutorial/).
