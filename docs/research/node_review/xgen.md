# GroomLab vs Autodesk Maya XGen (classic and Interactive Grooming)

Independent analysis, 2026-11-30. Read-only; nothing in the repo was changed. The first analysis's notes
(since merged into [node_review.md](../node_review.md)) were not read.

## 0. Sources and method

**XGen, firsthand (Maya 2027 install, this machine):**

- `mayapy` + `xgenToolkit`: every registered node type created and its attributes dumped with defaults, ranges and
  enums (`xgen_work/xg_attrs.txt`), the Interactive Grooming (IG) modifier ramps' default keys (`xgen_work/xg_ramps.txt`).
- A classic description built through `xgenm` (`createDescription(..., 'Spline', 'Random', 'Renderman', 'Guides')`),
  then every classic FX module added with `addFXModule` and dumped with `allAttrs`/`getAttr`
  (`xgen_work/xg_classic.txt`): these are the real classic defaults.
- The OpenCL kernels XGen IG runs: `plug-ins/xgen/kernels/XgModifierClump.cl`, `XgModifierNoise.cl`,
  `XgModifierCut.cl`, `XgModifierScale.cl`, `XgModifierCollision.cl` (the math, read directly).
- The 20 shipped classic presets `plug-ins/xgen/presets/library/*.xgp` (which modules real XGen looks use).
- The classic UI (`scripts/xgenm/ui/fxmodules/*Tab.py` and `_res.py` string tables) and the IG brush scripts.

**XGen, web (one page):** the Maya 2025 help page for the IG Clump modifier (see Sources). forums/polycount not used.

**GroomLab:** `docs/reference/nodes.md`, `docs/USER_GUIDE.md`, ParamSpecs from `engine/core/src/operators/*.cpp`
(extracted with a parser: `xgen_work/gl_specs_xgen.txt`; counts are approximate where a spec spans unusual syntax),
kernels in `engine/gpu/shaders/look.slang`, and the 48 presets in `engine/assets/presets/`.

"Inferred" marks anything not read directly from code, data or a doc.

### XGen's two systems in one paragraph

**Classic XGen** (palette > description): one *primitive* (Spline, Card, Sphere, Archive), one *generator*
(Random, Uniform, Point, Guide, File), a guide method, then a *stack of FX modules* (Clumping, Coil, Noise, Cut,
Collision, MeshCut, Wind, PreserveClumps, Directional/Plane/Sphere/Polyline force, AnimWires, ControlWires,
Snapshot, BlockAnim, BakedGroomManager, Debug, Particle). Every attribute is a SeExpr expression; data (ptex maps,
clump maps, points, Alembic meshes) lives in files under `${DESC}/${FXMODULE}/...`.
**Interactive Grooming (IG)** (`xgmSplineDescription` + `xgmSplineBase`): every hair is a spline brushed directly
(15 brushes), plus a linear stack of nine modifier nodes: `xgmModifierClump`, `Noise`, `Cut`, `Collision`,
`Displacement`, `Guide`, `LinearWire`, `Scale`, `Sculpt` (from `pluginInfo -dependNode`). No Coil, no Wind, no
Gravity, no Width-along modifier in IG.

---

## 1. Growth: Scalp / Scatter / Guides / Interpolate / Part

### XGen equivalents (firsthand defaults)

| Need | Classic | IG |
| --- | --- | --- |
| Density | `RandomGenerator.density = 1.0` (per unit², i.e. 1 hair/cm² in Maya cm), `mask = 1.0 # map('${DESC}/density/')`; `UniformGenerator`, `PointGenerator` (`pointDir`), culls `cullFlag/cullBackface/cullFrustrum/cullAngleBF/cullAngleF/cullExpr` | `xgmSplineBase.densityMultiplier = 1.0` (0-100 soft), `densityMask = 1.0`, Density brush |
| Length / width at birth | `SplinePrimitive.length = 1.0`, `width = 0.1`, `taper = 0`, `taperStart = 0`, `widthRamp` flat, `depth`, `offU/offV/offN/aboutN = 0`, `bendParam[0]/bendU[0]/bendV[0]` | `initLength = 1.0`, `initWidth = 0.01`, `initDirection = (0,0,0)` |
| Points per strand | `fxCVCount = 5`, `uniformCVs = true`, `CVFrequency = 1.0` | `cvCount = 5` (hidden, min 4) |
| Interpolation | Guides method, `iMethod = 1`, `guideSpacing`, `guideMask`, `regionMap = ${DESC}/Region/`, `regionMask = 0` | `interpolate = true`, `interpFrom` (Current Description / Interpolation Source), `interpSmoothness = 0`; `xgmModifierGuide` (`magnitude 1`, `magnitudeScale` flat 1, `blend 0`, `useRegionMap`, `regionMask`, `regionMap`) |
| Parts | region maps (painted per region) + guide placement | Part brush (`kernels/Part.cl`), region maps on the Guide modifier |

### GroomLab

- `Scatter` (scatter.cpp:471): `density 80` per cm² ("a head of hair is 80 to 120", scatter.cpp:473), `length 1.0`,
  `randomness 1.0` (blue to white noise, same strands at every value), `layout random|uvGrid`, follicles group
  (`follicles`, `follicleHairs 2.5`, `follicleRadius 0.03`), adv `segments`, `seed`, `previewAll`, `guideRadius`,
  `tubeMargin`. 16 params, 5 advanced.
- `Interpolate` (interpolate.cpp:1206): `smoothness 0.5`, `neighbors 3` (adv), `guideWeight`, `blend directions`,
  `followBends 0`, `preserveLength`, `keepClearance on`, `keepCurls`/`curlLength`, `respectParts`, `followSurface`,
  `limitDistance`/`falloff`, `regionMap`, `fillTubes`/`tubeBlend`. 19 params, 7 advanced, many conditional.
- `Part` (deform_ops.cpp:219): `partsFrom painted|auto`, `width 1.5`, `strength 1`, `profile`, `splitAngle 90`,
  `minLength 0.15`. Parts drawn with the Part tool; Interpolate, Clump, BlendNeighbors, Tangle respect them.
- Create Groom fits every length to the scalp (USER_GUIDE.md:43-47): a 2 m creature gets 10x the lengths.

### Usability

- **Defaults.** XGen classic out of the box: 1 hair/cm², 1 mm wide (`width 0.1`), 5 CVs. A head gets a few hundred
  thick, straight sticks; every shipped `.xgp` retypes density (155, 200...) and width (0.02-0.03). IG's `initWidth
  0.01` (100 um) is sane, but `initLength 1.0` is absolute. GroomLab's default graph gives hair at once, with
  realistic 70 um width (`Width.width 0.007`, shape_ops.cpp:239) and lengths fitted to the scalp.
- **Scale.** Every XGen number is absolute scene units, unfitted; GroomLab fits presets and new nodes to the scalp.
- **Feedback.** Classic XGen previews through a GL renderer (`GLRenderer.percent`, `primNumLimit`) and file-backed
  data; region maps, density maps and ptex live on disk under the description. GroomLab: 10% preview of the render's
  own strands (USER_GUIDE.md:52), every node writes a note when it does nothing (USER_GUIDE.md:794).
- **Steps for "hair from guides":** classic: create description (dialog: primitive, generator, method), place guides,
  set density/width/CVs, Update preview. IG: create description, brush. GroomLab: Create Groom from Selection, Place.

### Simplicity

Classic needs about 30 SplinePrimitive attrs + 17 generator attrs to set what GroomLab's Scatter (11 basic) and
Width (3 basic) set. IG is simpler (8 attrs on `xgmSplineBase`) but most of the shape lives in brush strokes, not
params. GroomLab's Interpolate is heavy (19 params) but hides most behind `take`/`neighbors`/groups.

### Physical accuracy

Neither side grows hair from a follicle model, except GroomLab's `follicles` group (several hairs per follicle,
real on many animals and on human scalps). Interpolation: GroomLab `blend directions` keeps length between parted
guides; `followSurface` measures reach along the skin; `keepClearance` lifts strands over bulges. XGen classic
interpolation blends positions (inferred from `iMethod` and the guide/primitive model); IG's Guide modifier has a
single `blend`.

**Verdict: GroomLab ahead on all three axes.** Usability (fitted, working defaults; one click), simplicity (fewer
params to a first good result), accuracy (follicles, direction blending, surface reach, clearance).

---

## 2. Clumping

### XGen (firsthand)

**IG `xgmModifierClump`** (about 34 user attrs): `mask 1`, `clump 1.0`, `clumpScale` ramp (root 0.5 -> tip 0.0),
`clumpVolumize false`, `clumpVariance 0 (-1..1)`, `preserveLength 0 (0..100)`; clump points `pointDensity 1`,
`pointDensityMask`, `pointRandomness 1`, `pointSeed 0`, `useInputPoints`, `inputPoints`; clump map `autoUpdate true`,
`updateClumpMap`, `radiusVariance 0.5`, `mapSubdLevel 3`, `useControlMap`, `controlMaps`, `customControlMap`,
`controlMask`, `previewColor`; shape `flatness 0` + `flatnessScale`, `offset 0` + `offsetScale` (0,0.5:1,1:0 bump),
`curl 0` + `curlScale` (flat 0.5 = neutral), `orient 0 (0..360)`; secondary `copy 0 (0..100)` + `copyScale` +
`copyVariance`, `cut 0 (0..100)`, `noise 0` + `noiseScale` + `noiseFrequency 0` + `noiseCorrelation 0 (0..100)`.

**Classic `ClumpingFXModule`**: the same set plus file dirs (`pointDir`, `mapDir = ${DESC}/${FXMODULE}/Maps/`,
`exportDir`, `controlMapDir`), `ptDensity 1.0`, `ptMask`, `ptLength`, `texelsPerUnit 10`, `mapInitialized false`,
`cvAttr`. Its UI has **Setup Maps...** and **Generate Clumping Maps** buttons (`xgClumpingFXModuleTab_res.py:52-87`).

**What the IG kernel computes** (`XgModifierClump.cl`):
- `applyClump`: per CV index i, `vec = p - g; vec *= (1 - clump*clumpScale[i]*variance*mask)`: a straight lerp toward
  the clump guide's CV with the *same index*. Every kernel returns early `if (guideCvNum != cvNum)`: hairs and clump
  guides must have the same CV count.
- Clump guides are made by `clumpModifierInterpolateGuideSum`: a Gaussian-weighted average (`pow(2, -16 w^2)` of the
  root distance over `maxRadius`, normals within ~81 deg) of the member hairs' shapes. So the clump axis is the mean
  of its hairs, like GroomLab's "mean of its core strands" in Curl/Twist.
- `clumpModifierComputeCutSpline`: "Any primitive that is longer than its clump guide needs to be scaled to the clump
  guide's length. This prevents any bubbles at the tips" (kernel comment). Long hairs lose length; shorter hairs are
  pulled tip-to-guide.
- `clumpVolumize` blends `vec` toward a vector built from `cross(cross(gCurrent, vec), gCurrent)` with weight
  `pow(amount, 0.7)`: it uses the guide point's *position vector*, not its tangent, so the result depends on where
  the origin is (inferred bug-like behavior: a groom moved away from the origin volumizes differently).
- `curl`: rotation of the offset about the frame normal by `0.025*curl*100*2*pi/polyLen*segLen*(0.5 - curlScale)`:
  a twist of the clump about its axis, scaled by the guide's length (turns per clump, not per unit length).
- `preserveLength`: scales the root-to-point vector, a blend, not a length-keeping walk.
- `copy`: `copyPt = p0 + (gi - g0)`: the hair takes the clump guide's shape translated to its root (no rotation).
- The web help says Cut "0.1 cuts 10%"; the kernel divides by 100 (`cut /= 100.0f`) and the attribute's range is
  0-100. XGen's own doc and code disagree.

**Presets:** Wet_Labrador and Wet_Otter stack two Clumping modules; Dreadlocks uses one with `curl 13`; Lion_Mane,
Bear, Sheep etc. all redraw `clumpScale`. 28 Clumping modules in 20 presets.

### GroomLab

`Clump` (look_ops.cpp:1030): `strength 0.7`, `profile` (0,0)(0.4,0.5)(1,1) (look_ops.cpp:1036), `centersFrom
pick|inputPoints|inputCurves|upstreamClump|upstreamClumpCurves`, `clumpBy count` (look_ops.cpp:1064) with `count 300` or
`size 1.0`, `randomness`, `centerWeight` (adv), `pastTip fit|extend` (look_ops.cpp:1094), `clumpChannel`,
`respectParts`, `followTubes`, `repelRadius` (adv), `flatness`, `flatAlong`, `flatDirection`, Shape group (`volumize`,
`volumizeProfile`, `copyAmount`, `copyNeighbors`), Random group (`strengthRandom`, `strandStrengthRandom`,
`volumizeRandom`), adv `distChannel`, `sideChannel`, `seed`, `regionChannel`, `upstreamChannel`. 27 params, 20 shown.
Kernel `ClumpCS` (look.slang:2586): pulls by *arc-length share* of the center (fit) or by arc length past its tip
(extend), so strands and centers may have any point counts; volumize gathers into a lock of a real radius with each
strand keeping its angle (no crossing); negative strength repels within `repelRadius`. `Wet` (wet_op.cpp:145) is a
nested clump hierarchy from one `wetness` slider.

### Usability

- XGen classic needs clump *maps* generated from files and regenerated when density/points change ("Setup Maps",
  "Generate", `mapInitialized`, `autoUpdate`/`updateClumpMap` in IG); stale clump maps are the classic XGen trap
  (inferred from the buttons and flags; widely reported). GroomLab picks centers procedurally with local stability
  (an edit moves only nearby clumps, nodes.md:44), no maps to regenerate, and the GPU preview runs it while dragging.
- Clump-of-clumps: XGen stacks Clumping modules and uses `useControlMap` to keep small clumps inside big ones;
  GroomLab sets `upstreamClump` automatically when a Clump follows a Clump (USER_GUIDE.md:319-322).
- XGen's ramp semantics are inconsistent and undocumented: `curlScale` 0.5 = no curl (above/below sets direction, from
  `computeCurl`), `noiseScale`/`magnitudeScale` are plain 0-1 multipliers, and `clumpScale`'s default runs 0.5 at the
  root to 0 at the tip although the help's own example is "tighter at the tips" (the help never says what a value
  means). GroomLab's profiles are all "share of the effect, root to tip".
- Clump size: XGen sets clump *count* by `pointDensity` per unit² (absolute units). GroomLab has `count` (scale-free)
  or `size` (a length); **20 of 23 shipped Clumps set `clumpBy: size` while the default is `count`** (preset scan).

### Simplicity

Roughly a tie on raw counts: IG Clump ~34 attrs, classic ~37, GroomLab 27 (20 visible). GroomLab moved clump noise,
curl and cut out to Noise/Curl/Twist/Length nodes (simpler node, more nodes); XGen packs them in one node. But
GroomLab shows plumbing as basic params: `clumpChannel`, `respectParts`, `pastTip`, `flatAlong` (always shown even at
`flatness 0`), `centersFrom`. A first-time artist sees ~20 fields; XGen IG shows ~15 in its default-expanded frames
(inferred from the AE template layout).

### Physical accuracy

- **Length.** XGen cuts long hairs to the clump guide's length and lerps shorter ones tip-to-tip (kernel); default
  `preserveLength 0`. GroomLab's default `pastTip fit` also maps tip to tip (the strand "takes the axis's length as
  much as it clumps", nodes.md:44). Both lose the uneven tips a real lock has. GroomLab's `extend` keeps each strand's
  own length; XGen has only the root-vector scaling blend. Note five presets put `Length` (uneven ends) *before* a
  `fit` Clump (agouti_fur, creature_fur, white_wool, flow_with_guides, expression_driven), which pulls those uneven
  tips back toward the center's tip by `strength x profile` (inferred from the kernel; worth a render check).
- **Lock thickness.** XGen: `clumpVolumize` is a boolean blend (origin-dependent, see above). GroomLab: `volumize` is a
  lock radius in scene units, per-strand angle kept, `volumizeProfile` along it. Real.
- **Wet.** GroomLab's Wet follows the elastocapillary coalescence result (Bico et al. 2004): small clumps near the
  root merging into bigger ones toward the tip. XGen: two hand-tuned stacked clumps.
- **Resolution.** XGen's per-CV-index math changes the look when CV counts change; GroomLab's is by arc length
  (though `profile` itself is read by point index, `rampAlong`/`paramAt` look.slang:217; even with an even Resample,
  skewed after a curvature Resample: minor).

**Verdict:** usability **GroomLab** (no maps, stable centers, scale-free count, auto nesting, GPU drag); simplicity
**tie** (GroomLab has fewer params per node but exposes channel plumbing; XGen has one node for clump + clump noise +
clump curl); physical accuracy **GroomLab** (real lock radius, Wet physics, arc-length mapping), with the shared
weakness that the default tip-to-tip mapping erases uneven ends.

---

## 3. Curl / Noise / Frizz / Flyaway / Twist

### XGen (firsthand)

- **Classic `CoilFXModule`**: `count = 1.0` ("Number of coils for curve (multiply by $cLength to specify
  frequency)", `xgCoilFXModuleTab_res.py:5`), `countScale` ramp (0:0.75 -> 1:1), `radius = 1.0` (scene units),
  `radiusScale` ramp (0:0 -> 0.3:1). Four params. Llama and Sheep presets use it with `count = rand(-6.77, 4.74)`.
- **IG: no coil/curl modifier at all.** Curls come from the Clump modifier's `curl` (a twist of each clump about its
  axis, per clump length) or from Noise.
- **Noise** (classic `NoiseFXModule`; IG `xgmModifierNoise`): `frequency 1.0`, `magnitude 1.0` (scene units),
  `magnitudeScale` ramp 0 -> 1, `correlation 0 (0..100)`, `preserveLength 0 (0..100)`, classic `mode 0`, IG `live`.
  Kernel (`XgModifierNoise.cl`): three 1D noise lookups along `arcLength * frequency` (so **frequency is per unit
  length, an absolute wavelength**), offset in a parallel-transported frame, `frequency` clamped so a strand gets at
  least half a wave, `preserveLength` rescales the whole curve toward its old length.
- **Flyaways:** classic `Description.strayPercentage = 0.0` (render-time strays); no IG equivalent.
- **Twist:** Clump `curl`/`orient`; no standalone twist.

### GroomLab

- `Curl` (curl_op.cpp:115): `shape helix|wave|zigzag|coil`, `radius 0.5`, `frequency 0.4` turns per unit length,
  `frequencyProfile`, `randomness 0.3`, `spacingRandom`, `profile` (ease-in over a quarter), `coilWidths 3`,
  `coherence strand|clump`, `weight` (gravity-stretched ringlets with wire length kept), adv `phase`, `phaseRandom`,
  `clumpChannel`, `weightDirection`, `tolerance 0.5`, `maxSegments 256`, `seed`. 17 params, 10 shown. Curl is a curve
  of the strand's smooth axis in rotation-minimizing frames, closed-form phase, adds points to meet `tolerance`
  (nodes.md:46).
- `Noise` (look_ops.cpp:2398): `amplitude 0.2`, `frequency 3.0` per *strand length* in `space strand` (default)
  or per scene unit in `world`, `octaves 1` (adv), `profile` 0 -> 1, `fraction 1`, `mode smooth|kinky`, `seed`.
  No length preservation: NoiseCS displaces points (look.slang:2852-2880); its parameter is the point index
  (`paramAt`, look.slang:217).
- `Flyaway` (cinematic_ops.cpp:55): `fraction 0.01`, `stray`, `frequency`, `start`, `standOut`, `lengthen`, `seed`.
- `Twist` (extra_ops.cpp:42): `turns`, `profile`, `clumpChannel`. `Spectrum` (band EQ on shape), `Static`, `Tangle`.

### Usability

- XGen classic Coil on the default 5 CVs aliases into zigzags; the artist must raise `fxCVCount` (Dreadlocks uses 48)
  and keep it in step with everything else. GroomLab Curl adds the points it needs and says how many it added.
- XGen Coil `count` is per strand: longer hairs get stretched coils unless the artist writes `* $cLength`. GroomLab
  Curl's `frequency` is per unit length (constant curl pattern over lengths), the right default.
- GroomLab Noise in `strand` space is the opposite: `frequency 3` waves per strand whatever its length (look_ops.cpp:2401),
  so short and long strands get the same number of waves; XGen's noise wavelength is absolute.
- Frizz: GroomLab one Noise with `fraction` + high frequency, or `mode kinky`; XGen needs a mask expression with
  `rand()` (as its presets do: `noise rand(.4,2)`).

### Simplicity

XGen Coil has 4 params, but cannot make a wave, zigzag, coil-by-width, ringlet weight or clump-coherent curl.
GroomLab Curl shows 10. Noise: XGen 5-6, GroomLab 8 shown. Close; GroomLab covers more looks per param.

### Physical accuracy

- **Curl as helix:** GroomLab yes (true helix about the smooth axis, arc-length phase, resolution-independent;
  `coil` sized in strand widths for 4A-4C hair; `weight` stretches turns under the hair's own load keeping wire
  length). XGen classic Coil: radial offsets about the strand (inferred: adds length; no frame or resolution handling
  in its 4 params); IG: no curl.
- **Length kept:** XGen Noise has `preserveLength` (default 0, a whole-curve rescale). GroomLab Noise keeps no length;
  a RestoreLength node after it is needed (nodes.md:83).
- **Curl pattern vs length:** real curl/wave pattern is set at the follicle, so the wavelength is the same on short and
  long hair: GroomLab Curl right, XGen Coil wrong by default; for Noise waves, XGen right, GroomLab `strand` space wrong.

**Verdict:** usability **GroomLab** (auto resolution, per-length curls, frizz by fraction); simplicity **GroomLab**
(one Curl covers four shapes); physical accuracy **GroomLab** for curl, **XGen** for noise (absolute wavelength and a
built-in length-preserve).

---

## 4. Length / Width / Cut / Resample / Smooth

### XGen (firsthand)

- **Cut:** classic `CutFXModule`: `amount = rand(0.0,0.2)` (scene units from the tip), `rebuildType 1`. IG
  `xgmModifierCut`: `cutMode Absolute|Relative` (default Absolute), `amount 0`, `percentage 10`, `minRemainLength 0`,
  `redistributingCV true`. Kernel: cut from the tip by an absolute amount or a percentage, never below
  `minRemainLength`, CVs respaced. Cut brush in IG; `MeshCutFXModule` (classic: `meshFile = ${DESC}/${FXMODULE}/mesh.abc`,
  `testsPerPrim 10`, `offset 0`, `cutType 1`, `mode 0`).
- **Scale:** IG `xgmModifierScale.scale 1.0` (scales root-to-CV vectors); Length brush.
- **Width:** classic `width 0.1`, `taper 0 (-1..1)`, `taperStart 0`, `widthRamp`; IG `initWidth 0.01` + Width brush.
- **Resample:** `fxCVCount 5`, `CVFrequency`; IG `cvCount 5` (hidden).
- **Smooth:** IG Smooth brush (`kernels/Smooth.cl`); no smooth modifier.

### GroomLab

`Length` (shape_ops.cpp:184): `keep 1.0` share, `fraction 1.0`, `randomness 0`, `seed`. `Width` (shape_ops.cpp:237):
`width 0.007`, `profile` 1 -> 0.3, `randomness`. `Resample` (shape_ops.cpp:381): `segments 16`, `mode even|curvature|
length`, braid modes. `Subdivide` (levels 2, viewport 1). `Smooth` (`strength`, `scale 0.09`, `profile`), `MeshCut`
(`keep`, `offset`), `Transform.scale` to lengthen. Brushes: Cut, Length, Length Keys, Smooth.

### Usability

- XGen's Cut speaks in absolute units or percent with a floor (`minRemainLength`): "take 2 cm off everything but keep
  at least 5 cm" is two fields. GroomLab Length is a share only; an absolute trim needs an expression on `keep`
  (`1 - 2/$length`). Uneven ends in one node (`fraction`, `randomness`) is GroomLab's advantage.
- Resolution: XGen's CV count is a global lock-step value (clump guides must match, coil aliasing); GroomLab resamples
  where it wants and Curl/Subdivide add points locally.
- Width: GroomLab's default profile (1 -> 0.3) is the one 16 of 43 preset Widths keep; XGen classic's width is 14x a
  real hair.

### Simplicity

Comparable (XGen Cut 5, GroomLab Length 3 shown + Width 3). XGen hides resolution in one CV count; GroomLab has a
Resample node in every graph (one more node, but more control).

### Physical accuracy

Both trim from the tip keeping shape. GroomLab Width's per-strand `randomness` (real hair varies 20-30% in diameter,
inferred general knowledge) and taper by arc length are closer to real hair than XGen's flat `widthRamp` default.

**Verdict:** usability **tie** (XGen's absolute/min-length cut is handier; GroomLab's uneven ends and auto
resolution are handier); simplicity **tie**; accuracy **GroomLab** (realistic width, resolution independence).

---

## 5. Direction / Bend / Gravity / Collide / Wind / Jiggle / Simulate

### XGen (firsthand)

- **Direction/bend at birth:** classic `offU`, `offV`, `offN`, `aboutN`, `bendParam[0]`, `bendU[0]`, `bendV[0]` (each an
  expression), `Direction` brush in IG (`kernels/Direction.cl`), `initDirection`.
- **Forces (classic):** `DirectionalForceFXModule` (`center`, `xVec/yVec/zVec`, `magnitude 1`, `range 0.5`),
  `PlaneForceFXModule` (4 points, `depth 1`, `magnitude 1`, `falloff 1`), `SphereForceFXModule` (`center`, `radius 1`,
  `magnitude 1`, `falloff 1`), `PolylineForce`, `ApplyNetForce`. No gravity-as-bending module; IG has none.
- **Collision:** classic `CollisionFXModule`: `meshFile = ${DESC}/${FXMODULE}/mesh.abc` (the collider must be exported
  to Alembic), `iterations 50`, `resolveType 0`, `popBake`. IG `xgmModifierCollision`: `collisionDistance 0.01`,
  `meshSampling 5 (3..20)`, `resolveType`, `iterations 5 (3..20)`, `sigma 1`, `deformationPreserved false`. The IG GPU
  kernel `applyCollision` is a stub (`// TODO: Apply collision to vertex`, XgModifierCollision.cl): collision runs on
  the CPU path (inferred).
- **Wind (classic only):** `WindFXModule`: `stiffness 0.3`, `constStrength 0.5`, `gustStrength 0.5`, `shearStrength
  0.1`, `seed`, `lowS 1`, `loBias 0.5`, `hiS 0.1`, `hiBias 0.5`, `hiFreq 2`, `shearFreq 1`, `direction`, region locator +
  `regionFalloff`, `rigidBody`, `loopableNoise`, `loopStartFrame 0`, `loopEndFrame 200`, `loopNoiseSpan 10`,
  `loopNoiseType`, `clumpType`, `prefNoise`. ~22 params.
- **Simulation:** none native; guides made dynamic with nHair (`xgmDynamicGuidesTool`, `xgmMakeCurvesDynamicHairs`),
  brought back with `AnimWiresFXModule` (`wiresFile = ...wires.abc`, `refWiresFrame 1`, `interpolation 0.0 # good value
  is 0.5`, 25+ attrs). IG: `xgmModifierLinearWire` (`magnitude 1`, `magnitudeScale` flat 0.5, `smoothness 0`,
  `breakage 0`) driven by curves.

### GroomLab

`Direction` (inclination/roll/strength + randoms, Yeti's), `Bend` (angle/start/end, along normal/tangent/direction),
`Gravity` (deform_ops.cpp:368: `strength 1`, `direction`, `stiffness 1`, `stiffnessProfile` (0:1, 0.25:0.5, 1:0.5)),
`Displace`, `Collide` (deform_ops.cpp:79: `offset 0.05`, `maxDepth 3`, `softness 0`, adv `iterations 2`, `method
field|exact`), `SelfCollide` (pressure projection), `Wind` (11 params, loopable), `Jiggle` (8, cache-free), `Simulate`
(simulate_op.cpp:35: 39 params incl. water, rain, wetness, preroll, preload under gravity), `DriveGuides`, `GuideCache`.

### Usability

- XGen collision needs an Alembic export of the collider per description (classic) and cannot see an animated mesh
  without re-export (inferred from `meshFile`); GroomLab picks a mesh (`ColliderMesh`), follows animation, keeps an SDF.
- XGen has no gravity: artists bend guides by hand or simulate. GroomLab: one Gravity node.
- Motion: XGen classic Wind is powerful but ~22 cryptic params (`lowS`, `loBias`, `hiS`, `hiBias`); GroomLab Wind has
  10 shown with plain names (`strength`, `gust`, `frequency`, `speed`, `turbulence`). Simulation in XGen is a
  round-trip through nHair and Alembic wires; GroomLab's Simulate sits in the graph, bakes in place, and Jiggle needs
  no cache at all.

### Simplicity

GroomLab's Simulate shows 34 params (heavy, but grouped: Wind, Collisions, Volume, Water, Solver). XGen's equivalent
is nHair's own node (far more) plus AnimWires. GroomLab simpler.

### Physical accuracy

- **Gravity as bending:** GroomLab Gravity turns each segment toward gravity by the load beyond it and the softness
  there, lengths kept (look.slang:4399-4440). But the turn uses only *shares* (`load` = hair beyond / total,
  `len / total`, `GRAVITY_BEND 8`, look.slang:4371/4426): **the shape is identical for a 1 cm whisker and a 1 m strand.**
  Real hair sags by its length over the elastogravity length `l = (EI / (rho g A))^(1/3)`: for a 70-80 um human hair
  (E ~ 4 GPa, rho ~ 1300 kg/m^3) l ~ 4-5 cm (my estimate, inferred), so fur shorter than a few cm stands and long hair
  hangs. GroomLab's node cannot show that without a hand-made map. XGen has no gravity at all.
- **Collision:** GroomLab keeps segment lengths and slides (`softness`); XGen IG pushes CVs to `collisionDistance` with
  `sigma` smoothing (lengths not mentioned; inferred not kept unless `deformationPreserved`).
- **Self-collision / volume:** GroomLab SelfCollide (packing fraction 0.2-0.5, real hair figures); XGen none outside nHair.
- **Dynamics:** GroomLab Simulate has stretch/bend/twist, drag, mass, root stiffness, gravity preload; XGen relies
  on nHair (a mature solver, but outside XGen).

**Verdict:** **GroomLab** on all three; its one weakness here, Gravity's scale invariance, is a gap XGen does not fill
either.

---

## 6. Braids, Wet, Color, Cards / game export

| Feature | XGen | GroomLab |
| --- | --- | --- |
| Braids | none (by hand, or archives of braid geometry) | `Braid` (29 params: three/four/five/fishtail/rope/cornrow, feed, ties, sections pressed against each other), `Bun` |
| Wet | stacked Clumping modules (Wet_Labrador/Wet_Otter presets), noise | `Wet` (one slider, nested clumps per Bico et al.), Simulate's `rain`/`wetness`, wet shading |
| Color | none in the groom: per-strand variation by SeExpr into custom attributes the shader reads (`aiStandardHair` melanin set in the material) | `HairColor` (melanin/redness/dye, Chiang 2016 mapping, greys, per-clump share, tip color, highlight), `Bands`, `FeatherColor`, `RenderData` |
| Cards | `CardPrimitive` (flat cards scattered as primitives, for grass/feathers; firsthand from the primitive list) and polygon conversion (`xgConvertPrimitiveToPolygonUI`) | `Cards` (46 params: clump-fit cards, atlas bake, LODs, feather cards, Unreal/Unity/glTF export) |
| Render culling/LOD | `pixelCullSize`, `pixelFadeSize`, `cullFade`, `lodFlag`, `inCameraOnly`, backface/frustum culls | `lodDistance`, `cameraCull`, `backfaceCull` (engine/ui/properties.json:187-196), clump LOD in the viewport |
| Renderers | Arnold, RenderMan, V-Ray, (XPU) procedurals | Arnold, V-Ray, RenderMan (per project notes), USD/Alembic |

**Verdict:** **GroomLab ahead** on usability, simplicity and accuracy for braids, wet, color and cards; XGen wins only
on renderer reach (every Maya renderer reads XGen natively).

---

## 7. Brushes and guide tools (high level)

- **XGen IG:** 15 brushes (`xgmSet*BrushTool`: Place, Comb, Grab, Smooth, Direction, Part, Clump, Noise, Cut, Length,
  Width, Density, Freeze, Select, Bifrost) acting **on every spline**, plus `xgmModifierSculpt` layers (tweak groups,
  `activeTweak`, `mask`). Classic: guide tools (`xgmGuideSculpt`, Lattice, Straighten, Scale Guide Curvature, Flip,
  Curves-to-Guides, Guides-to-Curves, Poly-to-Guides, Caps-to-Guides) on sparse guides.
- **GroomLab:** 19 tools on guides with a parent/child hierarchy (Place, Draw, Roots, Part, Flow, Comb, Slide, Smooth,
  Lift, Swing, Attract, Tube, Cut, Length, Length Keys, Erase, Paint, Select, Freeze), correctives with keyable weights,
  SculptGuides/SculptStrands (strands brushed late in the chain, XGen IG's way), symmetry by world or topology, photo
  alignment, radial menu, tubes.

Usability: IG brushes whole hair directly (fast for short fur, no procedural layer to fight); GroomLab does that too
with SculptStrands and keeps the strokes as relative edits that survive upstream changes (nodes.md:80). XGen has a
**Clump brush** and a **Density brush** that add/remove real strands under the brush; GroomLab paints a map for
density and has no clump brush (Attract pulls guide tips together). **GroomLab ahead** overall (hierarchy,
correctives, procedural sculpt layers, tubes), XGen ahead on direct per-strand density painting.

---

## 8. Summary scorecard

| Family | Usability | Simplicity | Physical accuracy |
| --- | --- | --- | --- |
| Growth | GroomLab | GroomLab | GroomLab |
| Clumping | GroomLab | tie | GroomLab (shared tip-to-tip weakness) |
| Curl/noise/frizz | GroomLab | GroomLab | GroomLab curl; XGen noise |
| Length/width/cut | tie | tie | GroomLab |
| Deform/motion | GroomLab | GroomLab | GroomLab (Gravity scale-invariant) |
| Braids/wet/color/cards | GroomLab | GroomLab | GroomLab |
| Brushes | GroomLab | tie | n/a |

## 9. (a) What XGen has that GroomLab lacks

1. **Absolute cut with a floor**: IG Cut `cutMode Absolute`, `amount`, `minRemainLength`.
2. **Length preserve built into Noise and Clump** (`preserveLength` 0-100); GroomLab needs a RestoreLength node.
3. **Clump-internal secondary shapes in one node**: `offset` + `offsetScale` (a lock bulging off its point mid-length),
   `orient`, clump `cut` (shortening clump guides), clump `noise` with `noiseCorrelation`. GroomLab does clump noise
   with three nodes (ToGuides -> Noise -> Clump.centers, nodes.md:44) and has no offset/bulge.
4. **Vector displacement deformation**: IG `xgmModifierDisplacement` (`vectorDisplacement` map, `coordsys
   Mudbox|Maya`, `scale`, `base`, `offset`, `bump`): sculpt a groom deformation in Mudbox/ZBrush as a VDM.
5. **Density and Clump brushes** that act on the strands themselves.
6. **Local force fields with falloff** (Sphere/Plane/Directional force modules, locator-driven). GroomLab gets there
   with Group (sphere) + Affect + Displace/Bend: two nodes instead of one.
7. **Archive primitives with LODs** (`.xarc` with per-renderer archives). GroomLab's Instance/Scales covers meshes;
   no archive LOD swap (inferred from the Instance params listed).
8. **Ptex-based maps without UVs.** GroomLab covers the no-UV case with vertex and guide maps, so this is minor.

## 10. (b) What GroomLab has that XGen lacks

Fitted defaults and scale-free params; procedural clump centers with no maps; nested clumps set up automatically;
real lock radius (volumize), repel/parting around whiskers; Curl with four shapes, auto resolution, ringlet weight,
clump coherence; Spectrum (shape EQ); Static; Tangle; Wet from physics; Gravity; SelfCollide; soft Collide on SDFs
following animated meshes; Wind/Jiggle without caches; an in-graph simulator with water and rain; DriveGuides; Braid
and Bun; HairColor/Bands/FeatherColor with one color for every renderer; game Cards with atlas, LODs and engine
exports; feathers and scales; guide hierarchy, correctives, tubes, photo alignment, topology symmetry; a GPU preview
of most nodes while dragging; a standalone app and Blender from one engine.

## 11. (c) Ranked changes to GroomLab

1. **Fix: make Gravity length-aware (physical).** Today the bend depends only on shares of the length
   (look.slang:4426), so fur and long hair sag alike. Add a `sagLength` (the elastogravity length, ~4-5 cm for human
   hair, a length param fitted to the scalp) and scale the bend by `(L / sagLength)^3` (cantilever deflection under
   own weight ~ rho g A L^4 / EI, i.e. rotation ~ (L/l)^3), keeping `strength` as a multiplier. Short fur then stands
   and long hair hangs from one node. XGen has nothing here, so this is pure lead on accuracy. *Evidence:*
   look.slang:4371-4440; deform_ops.cpp:368-380.
2. **Fix: Clump's default should not erase uneven ends.** Default `pastTip fit` maps strand tips onto the center's
   tip (look.slang:2655-2680; nodes.md:44), and five presets put Length before such a Clump. Either default to
   `extend` (lengths kept, physically right; strands longer than their center run on past it) or, in `fit`, map by the
   *center's* share only up to each strand's own length ratio. Render-check agouti_fur/creature_fur first. *Evidence:*
   presets scan; XGen does the same tip-to-tip (`cutToLength`) and gets the same "paintbrush" tips.
3. **Simplify: Clump defaults and visibility.** Default `clumpBy` to `size` (20 of 23 preset Clumps set it;
   look_ops.cpp:1064); show `flatAlong` only when `flatness > 0`; move `clumpChannel`, `respectParts` and `pastTip`
   to advanced (they are set in 3, 1 and 1 of 23 presets). That brings the visible set to about 14, below XGen IG's.
4. **Add: `preserveLength` (or a `keepLength` toggle) on Noise.** NoiseCS displaces points freely
   (look.slang:2852-2880); XGen Noise and Clump both carry `preserveLength`. Today it costs a RestoreLength node with a
   `reference` wire. A per-segment length restore inside Noise (as Gravity/Bend already do) removes a node and a wire
   from every frizz/wave look.
5. **Fix: Noise `strand` space frequency is per strand, not per length.** `frequency 3` gives every strand three waves
   whatever its length (look_ops.cpp:2401), unlike Curl (per unit length) and XGen's noise. Add a `perLength` option
   (or make `world`-style wavelength with per-strand offset the default) so short and long hair share a wave pattern.
   Also evaluate it by arc length, not point index (`paramAt`, look.slang:217), as Curl does.
6. **Add: absolute trim on Length.** `mode share|amount` with `amount` (a length, mappable) and `minLength`
   (XGen IG Cut's `cutMode`, `amount`, `minRemainLength`). A haircut "2 cm off, never under 5 cm" without an
   expression. *Evidence:* shape_ops.cpp:184-190 (only `keep` share).
7. **Fix docs: stale param names and missing rows.** USER_GUIDE.md:334 names Clump's `flatten` (the param is
   `flatAlong`); USER_GUIDE.md:360-365 describes a Collide `smoothing` param that does not exist (Collide has
   `offset`, `maxDepth`, `softness`, `iterations`, `method`, deform_ops.cpp:81-92) and gives `softness` an older meaning.
   `docs/reference/nodes.md` has no row for Scatter, Interpolate, Part, Resample, Flow, Cards, Simulate, Instance,
   Scales, Guides, Scalp, ToGuides, ToMesh, Group, Bun (checked by grep): the "one row per node" page lacks the
   growth nodes every groom uses.
8. **Add: clump offset/bulge and clump noise inside Clump (optional, advanced).** XGen's `offset` + `offsetScale`
   and clump `noise` + `noiseCorrelation` give locks that wave as one and swell mid-length in one node; GroomLab needs
   ToGuides -> Noise -> Clump.centers. A `clumpNoise` amplitude/frequency pair (waving the picked centers) would make
   the most common clump look a one-node job. Keep it in an advanced group to protect item 3.
9. **Add: a Clump brush and a strand Density brush.** XGen IG's most-used brushes after Comb (inferred). GroomLab's
   Attract pulls guide tips, and density is a painted map; a Clump brush that writes `centerWeight`/strength maps and
   a Density brush that is a one-click "paint Scatter density" would match IG's directness.
10. **Add: vector-displacement deform** (a Displace `along vectorMap` reading an RGB map in tangent or object space,
    XGen's `xgmModifierDisplacement`): lets studios sculpt broad groom changes in ZBrush/Mudbox. Low priority.

## Sources

- Firsthand: Maya 2027 `xgenToolkit` dumps (`xgen_work/xg_attrs.txt`, `xg_classic.txt`, `xg_ramps.txt` in this
  folder), `C:/Program Files/Autodesk/Maya2027/plug-ins/xgen/kernels/*.cl`, `presets/library/*.xgp`,
  `scripts/xgenm/ui/fxmodules/*`.
- [XGen interactive grooming Clump modifier attributes (Maya 2025 help)](https://help.autodesk.com/cloudhelp/2025/ENU/Maya-CharEffEnvBuild/files/GUID-809D1ADA-4D78-45E5-9900-9997089DFC3F.htm)
- [Clumping modifier options (Maya 2017 help, search snippet only)](https://help.autodesk.com/cloudhelp/2017/ENU/Maya/files/GUID-C3CDB895-8108-4A67-B96A-4EA306077D63.htm)

## Side notes

- The classic preset `Wet_Labrador.xgp` holds its palette expressions duplicated as commented copies nested up to ~27
  `#` levels deep: each save appears to append the previous expression as comments (firsthand file; mechanism
  inferred). An example of XGen's file-state cruft.
- The raw XGen dumps (attributes, defaults, kernels) were working files and are not kept.
