# Physical-accuracy audit: real hair vs GroomLab's nodes

Date: 2026-11-30. Scope: how real hair is shaped and behaves (geometry, curl, mechanics, clumping,
frizz/flyaways, partings, dynamics, color), set against what GroomLab's nodes compute, with fixes
that keep the artist-facing surface small. Repo read-only; no build. Numbers derived here were
computed in a working script (not kept).

Conventions:
- Scene unit = cm (GroomLab's own assumption: Simulate gravity 980 "in centimeters",
  `simulate_op.cpp:57`; Scatter density "per cm²", `scatter.cpp:473`). `GroomFile::units` exists
  (`usd_writer.h:69`), so physical lengths can be converted to any file's units.
- "**Inferred**" marks my own derivations or judgements, not a cited measurement.
- Code citations are `file:line` at commit 3e656fdf (dev).

---

## 0. The one cross-cutting finding

Almost every shaping node measures along the strand by **normalized arc length t (0 root, 1 tip)** or
by unitless 0-1 "stiffness/strength" values: Gravity's load and bend (`look.slang:4426`), Clump's
profile, Width's taper, Wet's start (`wet_op.cpp:41-45`), Noise in strand space ("features per strand
length", `look_ops.cpp:2401`), Flyaway arcs ("per strand length", `cinematic_ops.cpp:60`), Wind and
Jiggle (one response for every strand). Real hair physics is dominated by **absolute lengths**:

| Physical length | Value (human scalp hair) | What it decides |
| --- | --- | --- |
| Gravito-bending length ℓ = (EI/ρgA)^(1/3) | ≈ 3.5-6 cm (4.6 cm at 70 µm, E 4 GPa) | short hair stands, long hair hangs |
| Self-buckling height 1.986 ℓ (Greenhill) | ≈ 7-12 cm | how tall hair can stand straight up |
| Curl survival length ~ ℓ³/R² | ≈ 10 cm for R = 3 cm waves, ≈ 1.5 m for R = 0.25 cm coils | which curls stretch out under weight |
| Elastocapillary coalescence length | ≈ 0.5 cm (neighbours) to ≈ 3 cm (3 cm-spaced bundles) | where wet clumps start |
| Natural tip taper | mm to ~1-2 cm (inferred) | tip look; cut hair has none |
| Growth: 0.26-0.41 mm/day (~0.8-1.2 cm/month) | | length distribution, new-growth halo |

Because of t-normalisation, a 2 cm fur strand and a 50 cm hair strand hang, clump wet, taper, blow in
the wind and jiggle **identically** under the same settings. Real hair does the opposite: the
response scales roughly as (L/ℓ)³. This is the single biggest physical departure, and it also costs
artists work: every creature/length needs retuned strengths. Fixing it mostly removes parameters'
need to be tuned rather than adding parameters (sections 3, 7 and the ranked list).

---

## 1. Strand geometry

### 1.1 Physical facts

**Count and density.**
- Scalp density, young adults (L'Oréal survey of 2,249 people, 24 ethnic groups; Loussouarn et al.
  2016, *Eur J Dermatol* 26:144; figures as tabulated in a 2020 review summarising this line of work,
  could not open the primary table): **Caucasian ~226 hairs/cm², Asian ~175, African ~161** (another
  L'Oréal report gives African ~190 ± 50). Caucasian density highest, African lowest, Asian growth
  fastest (abstract of Loussouarn 2016).
- Total: ~100-150k hairs on ~500-700 cm² of hair-bearing scalp (inferred from count / density).
- **Follicular units (FU):** scalp hair exits in groups of 1-4 terminal hairs (Headington 1984, *Arch
  Dermatol* 120:449). Hair-restoration literature: ~65-100 FU/cm², ~2.0-2.5 hairs/FU; a typical mix is
  roughly 15-20% singles, 40-50% doubles, 25-35% triples, 5-10% quads (surgical rule of thumb; approximate).
  Hairs in a unit share one opening (ostium), exiting within a fraction of a mm and diverging a few degrees.
- **Spacing is regular, not Poisson:** follicle placement comes from a reaction-diffusion
  (WNT/DKK activator-inhibitor) process (Sick et al. 2006, *Science* 314:1447): units have an
  inhibition zone around them, i.e. blue-noise-like spacing at the unit level, clustering within units.

**Diameter and cross-section** (Lasisi et al. 2016, *Am J Phys Anthropol* 160:341, Table 2; micro-CT
study of curl types, PMC11733847):
| Group | Cross-section area (µm²) | Equivalent diameter | max/min diameter |
| --- | --- | --- | --- |
| European | 4266 ± 980 | ~74 µm | 1.40 ± 0.13 |
| East/South Asian | 7352 ± 2034 | ~97 µm | 1.35 ± 0.12 |
| African | 4690 ± 1119 | ~77 µm | 1.57 ± 0.14 |
| African diaspora | 4746 ± 1113 | ~78 µm | 1.61 ± 0.13 |
- Micro-CT by curl type: type II ellipticity ~1.3-1.4, type IV ~1.2-1.5, type VI ~1.7-1.9; type VI
  diameter varies **erratically along the strand** (73-155 µm major axis on one fibre); low-curl
  types vary smoothly.
- General range 40-120 µm; between-hair spread within one head is wide (CV ~15-25%, inferred from the
  SDs above, which mix between- and within-person variation). Within-strand variation ~10% for
  straight hair.
- Fine/vellus hairs: < 30 µm, short, unpigmented (textbook; Robbins, *Chemical and Physical
  Behavior of Human Hair*, 5th ed. 2012).
- Cross-section shape correlates with curl *across* populations (R² 0.29) but **not within** a
  population (Lasisi 2016): curl is programmed by the bulb's asymmetry (Thibaut et al. 2005, *BJD*
  152:632), not caused by ellipticity.

**Tips.** Hair grows from the bulb; the first-formed part (the tip) is thin because the new anagen
bulb is small, so a **never-cut hair has a tapered tip**; a cut hair has a **blunt end** whose diameter
is the shaft's. Weathering removes cuticle toward old tips (tips "partially or totally devoid of
cuticle", JSCC weathering studies) and splits/fibrillates them. On a regularly cut head almost every
tip is blunt (a microscopy survey found 1 tapered tip in hundreds). I found no measured taper length;
**inferred**: it is the growth of early anagen, a few mm to ~1-2 cm, i.e. an absolute length, not a
share of the strand.

**Growth and length distribution.**
- Growth: Asian ~411 µm/day, Caucasian ~367-396, African ~256-280 (same review / Loussouarn 2005,
  *Int J Dermatol* 44 Suppl 1:6) ⇒ ~0.8-1.2 cm/month.
- Cycle: anagen 2-7 years (85-90% of follicles), catagen ~2 weeks, telogen ~3 months (10-15%); 50-100
  hairs shed a day (Paus & Cotsarelis 1999, *NEJM* 341:491).
- **Consequence (inferred, steady-state renewal):** the share of hairs younger than T is ≈ T / cycle
  length. With cycles of 3-5.5 years, **~9-16% of all hairs are under ~6-7 cm (younger than ~6 months)
  and ~5-8% under ~3 cm** — whatever the person's hair length, because cutting only shortens the long
  ones. Long uncut hair has a near-uniform length distribution up to its maximum, so the mass thins
  steadily toward the ends ("see-through ends"). These short hairs are shorter than ℓ, so they
  stand up out of the mass: the classic halo of "flyaways" on a smooth head is mostly **new growth**.

**Emergence angle.** Hair leaves the scalp obliquely. Surgical guidance (clinical, not peer reviewed):
temporal hairline 5-10°, frontal hairline 15-20°, mid-scalp 30-45° from the skin, radial at the
crown whorl.

### 1.2 What GroomLab computes

- `Scatter.density` default **80 /cm²** (`scatter.cpp:474`), with the comment "a head of hair is
  80 to 120" (`scatter.cpp:473`). `randomness` default **1 = white noise** (`scatter.cpp:490`).
  Follicles default **off** (`follicles` 0, `follicleHairs` 2.5, `follicleRadius` 0.03 cm,
  `scatter.cpp:528-540`). Strands grow along the normal (`length` 1, `scatter.cpp:485`).
- `Width.width` default **0.007 cm = 70 µm** (`shape_ops.cpp:239`): physical. `profile` default
  **linear 1 → 0.3 over the whole strand** (`shape_ops.cpp:241`). `randomness` default **0**
  (`shape_ops.cpp:243`). Presets: 1 → 0.08 over the last 40% (hair_basics), 1 → 0.4 (curly),
  1 → 0.15 (creature_fur). No cross-section ellipticity anywhere.
- `Length`: trims a `fraction` of strands by a uniform share up to `randomness`, default 0
  (`shape_ops.cpp:186-190`, `look.slang:2314`).
- `Direction.inclination` default 45° (`transform_ops.cpp:187`); `Flow.lift` 12° (`cinematic_ops.cpp:332`).

### 1.3 Departures and visual weight

1. **Density ~2.5× low for a human head; the comment is wrong.** 80/cm² is a unit (FU) density, not a
   hair density. With `follicles` 1 and `follicleHairs` 2.3 the same density gives ~185 hairs/cm²,
   which is right. Visually: less coverage at physical widths; artists compensate with fatter
   widths, which then broadens highlights and darkens the volume wrongly (thick fibres absorb more
   per fibre: absorption scales with the radius in the Chiang/d'Eon models). Medium.
2. **White-noise roots** (randomness 1) give clumps and bald gaps at low/preview density that real
   scalps do not have; real FUs are evenly spaced with clusters inside. Visible on short hair, fur,
   hairlines and partings (skin shows through irregularly). Medium-low.
3. **Whole-length taper** (1 → 0.3 linear): the strand loses ~58% of its cross-section area on
   average along its length; mid-length hair renders ~35% thinner than it is. Physically the shaft is
   constant and either ends blunt (cut) or tapers over its last mm-cm (uncut). The "wispy ends" look
   of real long hair comes from the **length distribution**, not from each hair narrowing. Medium:
   it changes how dense/opaque the mid-lengths read and makes cut bobs look feathered.
4. **No per-strand width spread by default** (real CV 15-25%). Low-medium (highlights look too uniform).
5. **No short-hair population** (Length randomness 0 by default, and a trim is a share of the strand
   rather than a hair-cycle age). Medium-high: the halo, the thinning toward the ends and the frizzy
   crown are all missing unless built by hand.
6. **Ellipticity absent.** Affects shading (glints, azimuthal asymmetry; Khungurn & Marschner 2017,
   *ACM TOG* 36:4) and twisting of curly hair. Low for most shots; noticeable on close-ups of
   African/afro-textured hair.

### 1.4 Fixes (simple, physical)

- **Scatter:** fix the comment ("units per cm²; a human scalp holds ~65-100 units of 1-4 hairs, ~160-230
  hairs/cm²"). For *new* nodes ship `follicles` 1 / `follicleHairs` 2.2 and `randomness` ~0.3
  (blue-noise units, clusters within), keeping saved nodes as they are via `formerDefault` (no format
  migration). Per-hair-type defaults in section 9.
- **Width:** replace the whole-length ramp default with two physical params: `tipTaper` (an absolute
  length, default ~0.5 cm, inferred) and `cut` (share of strands that end blunt, default 1 for scalp
  hair, 0 for fur/vellus). Keep `profile` for art direction (default constant 1 for new nodes).
  `randomness` default 0.2.
- **Length:** add a **`newGrowth`** share (default 0.1 for human scalp, inferred from the cycle model)
  with lengths drawn uniformly from 0 to `newGrowthLength` (default ~6 cm ≈ 6 months). One checkbox-
  like share plus one length; physically it is "hairs younger than N months". Combined with a
  length-aware Gravity (section 3) these stand up by themselves and make the halo.
- **Ellipticity:** an optional per-strand `eccentricity` channel written by Width (one param,
  default 0 = round; 1.35/1.4/1.6 per hair type), exported to RenderMan (`PxrMarschnerHair`
  eccentricity) and USD; Arnold ignores it. Low priority.

---

## 2. Curl

### 2.1 Physical facts

- **Geometry:** a curly fibre is a rod with **intrinsic curvature κ₀ and twist τ₀**; at rest without
  load it forms a helix of radius R = κ₀/(κ₀²+τ₀²) and pitch 2πτ₀/(κ₀²+τ₀²) (Kirchhoff rod; Audoly &
  Pomeau, *Elasticity and Geometry*, 2010; Bertails et al. 2006, "Super-Helices", *ACM TOG* 25:1180).
  Curvature comes from the bulb's asymmetric keratinisation (Thibaut 2005).
- **Classification by curve diameter CD** (De la Mettrie et al. 2007, *Hum Biol* 79:265; Loussouarn et
  al. 2007, *Int J Dermatol* 46 Suppl 1:2), cut-offs as tabulated in the micro-CT study:
  | Type | CD (cm) | Radius | Notes |
  | --- | --- | --- | --- |
  | I | straight | ∞ | |
  | II | 5.7-10.8 | 3-5 cm | planar waves |
  | III | 3.1-5.7 | 1.5-3 cm | |
  | IV | 1.2-3.1 | 0.6-1.5 cm | planar, pronounced |
  | V-VI | < 1.2 | < 0.6 cm | VI: 3-D helix, CD ≤ 0.2 cm measured; pitch 3-5 mm; 12.3 twists and 6.8 waves per 5 cm |
  | VII-VIII | 6 cm of hair fits inside a 0.98 cm circle | ~1-3 mm (inferred) | waves: ≤5 (VII), ≥6 (VIII) per 4 cm |
  Lasisi 2016 average curvature: African 0.395 ± 0.20, diaspora 0.484, European 0.042, Asian 0.032
  (units mm⁻¹ inferred: African radius ≈ 2.5 mm, CD ≈ 5 mm, consistent with types VI-VIII).
- **Variation:** pitch varies between and within strands; type VI curvature and diameter vary
  abruptly ("irregularity", Hrdy 1973; micro-CT study). Helix **handedness varies hair to hair and can
  reverse along a hair** (perversions; tendril-like; Bertails 2006 shows mixed chirality).
- **Fibre length is conserved:** curling shortens the apparent length. Curl index = relaxed/extended
  length; tightly coiled hair shows 50-75% "shrinkage" (cosmetic literature; curl index method in
  De la Mettrie 2007).
- **Curls under gravity** (Bertails 2006; Miller, Lazarus, Audoly & Reis 2014, *PRL* 112:068103,
  "Shapes of a suspended curly hair"): a naturally curved rod hanging under its weight is straightened
  where the weight below is large (near the root) and stays curled near the free end. The shape is set
  by two numbers: L/ℓ and κ₀ℓ. Scaling (inferred from the helical-spring law, extension ∝ F D³ n /
  (G d⁴)): for similar-shaped curls the local stretch under tension F is ∝ F R²/EI, so the length of
  curl that survives at the tip is ~ c·ℓ³/R² (c of order 1):
  - R = 3 cm (type II-III waves): ~10 cm survives ⇒ long wavy hair hangs straight at the top, wavy at the ends.
  - R = 1 cm (ringlets): ~95 cm ⇒ a 30 cm ringlet stretches only modestly.
  - R = 0.25 cm (coils): ~1.5 m ⇒ coils barely stretch; they stand as a mass.
  **Tight curls stretch less than loose waves.**

### 2.2 What GroomLab computes

- `Curl` displaces each point by r(cos θ N + sin θ B) about the strand's smoothed axis in RMF frames
  (`look.slang:3604-3622`); θ = 2π·frequency·arc + phase. Defaults: `radius` 0.5 cm, `frequency`
  0.4 turns/cm (pitch 2.5 cm), `randomness` 0.3, `spacingRandom` 0, `profile` 0 → 1 over the first
  quarter (`curl_op.cpp:117-141`). Resolution independent (good: `curl_sweeps.md`).
- **Fibre length grows:** wire length per unit axis = √(1+(2πrf)²) (`curl_sweeps.md` §1.3). Default
  and curly preset: **×1.5-1.6**; a coil (r 0.1, f 2.5): ×1.86. Nothing shortens the axis.
- **Coil:** radius = `coilWidths` (3) × the strand's width (`curl_op.cpp:135`) ⇒ at 70 µm, r = 0.21 mm,
  CD 0.42 mm.
- **Weight:** local pitch multiplied by 1 + weight·load/10, load = max(0, tangent·down) × **the number of
  curl turns below** (`curlStretchOf`, `look.slang:3260-3274`); each turn keeps its wire length, so
  the radius narrows (`curlStretchedShare`, `look.slang:3247`).
- Handedness: one sign for every strand (sign of `frequency`); `plane` only sets the wave/zigzag plane.

### 2.3 Departures

1. **Weight scales the wrong way.** Load ∝ turns below = f × (length below). A coil at f = 5 turns/cm
   on a 30 cm strand has 150 turns below the root ⇒ pitch ×16 at weight 1 (fully straightened), while
   a loose wave at 0.2 turns/cm has 6 ⇒ ×1.6. Physically the coil should barely move and the wave
   should straighten (stretch ∝ length below × R², not × f). It is also independent of width and
   absolute length (ℓ). **High** for any groom mixing curl tightness, and for any curly preset that
   uses weight (the parameter currently cannot be "set to real" once).
2. **Curl lengthens the fibre by 50-90%.** Visible as: curly hair reaching as far as the straight
   version (should shrink to ~1/1.5 of it), heavier-looking ends, and Blend straight↔curly changing
   length. Medium-high, and it confuses artists matching reference ("the hair is too long").
3. **Coil radius ~5-10× too tight** at physical widths (0.2 mm vs 1-2.5 mm for VI-VIII). Medium for
   4A-4C looks (the default reads as a fuzzy rope, not coils).
4. **Uniform chirality, no irregularity by default** (`spacingRandom` 0). Low-medium; visible in
   ringlet clumps and back-lit coils.
5. Radius and pitch vary independently (randomness on each, `look.slang:3639-3640`): real curls keep
   a similar pitch angle (tight curls have short pitch). Low.

### 2.4 Fixes

- **Physical weight:** load(s) = hang(s) × (wire length below s) × R(s)² / ℓ³, with ℓ from width
  (section 3) and `weight` 1 = real hair. Same UI (one slider, now meaningful at 1); "loose waves fall
  out, coils hold" comes for free. Cite Miller 2014 in the node doc.
- **Keep fibre length (shrinkage):** new nodes default `keepLength` on: march the axis by
  ds_axis = ds_fibre / √(1+(2πr(s)f(s))²) so the fibre keeps its length and the curl draws in
  (the Curl already integrates the phase in closed form along a smoothed axis, so this is a
  reparameterisation of the same walk). Saved nodes keep the old behaviour.
- **Coil default:** express a coil by curve diameter in cm (default 0.4 cm ≈ type VII), or raise
  `coilWidths` to ~20 (r ≈ 1.4 mm at 70 µm).
- **Defaults:** `spacingRandom` 0.2; a `handedness` (right/left/random, default random for strand
  coherence) — one enum.
- Optional preset sliders "curl type I-VIII" mapping to CD and pitch (table above).

---

## 3. Mechanics: bending, droop, stand-up

### 3.1 Physical facts

- **Inextensible:** hair's own weight strains it by ρgL/E ≈ 1300·9.81·0.5/4e9 ≈ 2×10⁻⁶. Treat length as fixed.
- **Young's modulus:** ~4-6.6 GPa dry at 40-60% RH, ~2.3 GPa wet (single-fibre Raman/tensile study,
  arXiv:0706.0776); dry tests give 2-3× the wet modulus; bending and tensile moduli about equal on
  average (JSCC 29:8). Density ~1.32 g/cm³ (Robbins). Water regain ~30% of dry mass at saturation,
  radial swelling ~15%, longitudinal ~1-2% (Robbins; textbook values).
- **Bending stiffness** EI = E·π d⁴/64 ≈ **4.7×10⁻⁹ N·m²** at 70 µm, 4 GPa (∝ d⁴: a 100 µm Asian hair is
  4× stiffer than a 70 µm one).
- **Gravito-bending length** ℓ = (EI/ρgA)^(1/3) = (E d²/16ρg)^(1/3):
  | d | E 2 GPa (wet-ish) | E 4 GPa | E 6 GPa |
  | --- | --- | --- | --- |
  | 50 µm | 2.9 cm | 3.6 cm | 4.2 cm |
  | 70 µm | 3.6 cm | **4.6 cm** | 5.2 cm |
  | 100 µm | 4.6 cm | 5.8 cm | 6.6 cm |
  Goldstein, Warren & Ball 2012 (*PRL* 108:078101, "Shape of a ponytail"): the Rapunzel number
  Ra = L/ℓ with ℓ ≈ 5 cm decides whether hair fans out (Ra < 1) or hangs (Ra ≫ 1).
- **Why short hair stands:** a horizontal cantilever's tip slope under its weight is θ ≈ (L/ℓ)³/6 (small
  deflection): 1 cm → 0.02°, 2 cm → 0.5°, 5 cm → 13°, 10 cm → saturated (hangs). A vertical hair
  stands until the **Greenhill** self-buckling length 1.986 ℓ ≈ **7-12 cm**. Crew cuts and fur stand
  at their follicle angle; hair longer than ~10-15 cm hangs. Natural curvature and neighbours
  (support) shift this, but the (L/ℓ)³ scaling dominates.
- **Wet hair:** E falls ~2-3×, mass rises ~30% (+ adhered film) ⇒ ℓ falls ~30% ⇒ droop (∝ ℓ⁻³)
  rises ~3× (inferred).
- **Bundles:** N hairs that slide freely have EI_N = N·EI (ℓ unchanged); glued (wet, gel) EI_N ~ N²·EI,
  ℓ_N ~ N^(1/3) ℓ: a gelled spike of 1000 hairs has ℓ ~ 10× ⇒ it stands (inferred, beam theory).

### 3.2 What GroomLab computes

- `Gravity` (`deform_ops.cpp:362-424`, kernel `look.slang:4397-4440`): each segment turns toward
  gravity by share = 1 - exp(-strength·8·(1-stiff)·load·len/total), load = (length beyond)/total,
  stiffness default 1 × `stiffnessProfile` {0:1, 0.25:0.5, 1:0.5}. **Everything is normalised by the
  strand's own length; nothing reads width, absolute length or units.** The turns carry down the strand
  (curls hang whole: good) and lengths are kept (good).
- `Simulate`: Cosserat rods solved directly (Deul et al. 2018) — good choice; inextensible by default
  (`stretchStiffness` 1). `bend` 0-1 maps to a compliance 0.3(1/k-1)^2.4 **per unit of the orientation's
  inverse mass 1/(4l²)** (`simulation.cpp:134-137`, `:1121`, `:1650`); point masses are `mass` (1)
  per point, not per length or width; gravity physical (980).

### 3.3 Departures

1. **Gravity is scale-free.** A 2 cm fur coat and 50 cm hair droop identically at the same settings;
   short hair cannot stand without per-region strength maps; thick (Asian) and fine (blond) hair hang
   alike; wet hair cannot hang more. **High** — this is the most visible physical error in procedural
   grooms (fur that "hangs", short sides that sag, fringes with no lift), and it's the one artists
   fight most with maps.
2. **Simulate stiffness vs length (inferred from code, verify).** With fixed points per guide,
   compliance ∝ 1/l² against a gravity torque ∝ (points beyond) × lever, the static joint turn goes as
   ~c·g·n⁴/L (n points, L length): **shorter guides would be softer**, and the result depends on the
   point count. Physics says tip droop ∝ L³ and is resolution-free. In the default `preload` mode the
   groomed shape is the rest state under gravity, so this shows mostly in dynamics (short fur too
   floppy/slow, long hair too stiff). Recommended probe: guides of 2, 10, 40 cm at 8 and 32 points,
   `groomedUnderGravity` off, measure static tip drop and the first free-swing frequency; physical
   expectation: drop ratio ~ (L/ℓ)³ until saturation, frequency per section 7.

### 3.4 Fixes

- **Physical Gravity (top fix).** Per strand, ℓ = ℓ₀·(w/0.007 cm)^(2/3) with ℓ₀ = 4.6 cm (E 4 GPa),
  converted to scene units by `GroomFile::units`; read `wetness` if present (ℓ × 0.7 at wetness 1).
  Solve the discrete elastica: each segment's turn relative to its groomed (rest) turn is
  Δθᵢ = (Δsᵢ/ℓ³)·|Σ_{j>i} (xⱼ - xᵢ) × ĝ Δsⱼ|, iterated 3-5 relaxed fixed-point passes from the
  root (the Static node already bends strands as cantilevers under moments: `nodes.md` Static row,
  so the machinery exists). Params: `strength` (1 = real gravity; a multiplier on g/E), `stiffness`
  (1 = real hair; multiplies ℓ³), `stiffnessProfile`. Same param count as today, but "1, 1" is right
  for every length and creature. Optional `cohesion` 0-1 (ℓ × N^(cohesion/3) with N from the strand's
  clump size) for gelled or wet locks. Old nodes keep the current model (a `model` enum, new nodes
  `physical`).
- **Simulate:** derive per-joint compliance from EI (width, E) and segment length (α = l/EI in the
  Cosserat rod's units), per-point mass from ρ·A·l, keep `bend` as a multiplier with 0.5 → 1× real
  (e.g. `stiffness` = 2^(4(bend-0.5))). Add the same `cohesion` for "a guide is N hairs". This makes
  results resolution- and length-correct and makes `bend` mean the same on fur and long hair.

---

## 4. Clumping

### 4.1 Physical facts

- **Dry clumping** comes from: hairs sharing a growth direction and follicle pattern, natural curl
  making neighbours nest (ringlets form when similarly curved hairs lock phase), sebum and
  product cohesion, combing. It is weak for clean straight hair and strong for curly hair (inferred
  from mechanism; no quantitative source found).
- **Wet clumping is elastocapillary** (Bico, Roman, Moulin & Boudaoud 2004, *Nature* 432:690; Py et al.
  2007, *EPL* 77:44005): a meniscus pulls fibres together against bending; fibres spaced d coalesce only
  where the free length exceeds L_c ~ √(d·L_ec) with L_ec = √(B/γ) (B per unit width for plates; for
  fibres B/(γd_fibre)). For hair (EI 4.7e-9, γ 0.072, d 70 µm): L_ec ≈ 3 cm ⇒ neighbours (0.7 mm
  apart) join beyond ~0.5 cm, 3 mm-spaced groups beyond ~1 cm, 1 cm-spaced bundles beyond ~1.8 cm,
  3 cm-spaced beyond ~3 cm (**inferred** order-of-magnitude). The process cascades into a
  self-similar hierarchy, and bundles have a **maximal size**, mean ≈ 0.67 N_max (Boudaoud, Bico &
  Roman 2007, *PRE* 76:060102).
- **Packing:** hairs cannot overlap. A clump of N hairs at volume fraction φ has radius
  r = (d/2)·√(N/φ): N 30 → 0.5 mm, 330 → 1.6 mm, 3000 → 5 mm across at φ 0.6. A clump narrows toward
  the tip mainly because **fewer hairs remain** (staggered lengths) and tips are thinner, not because
  hairs are pulled closer than packing allows. Tips split where individual hairs are stiff enough
  (short free ends, L < L_c) or charged.
- Volume fractions (inferred): bound ponytail 0.5-0.8 (100k hairs, 3.85 cm² of fibre in a 2.5-3 cm
  band), combed hanging curtain ~0.15-0.3, hair layer on the crown ~0.05-0.1, afro/curly mass
  ~0.02-0.05.

### 4.2 What GroomLab computes

- `Clump`: each point lerps toward the center's point at the same share of its length by
  strength × profile (default 0.7, profile 0 → 0.5 at 0.4 → 1, `look_ops.cpp:1032-1036`); at strength 1
  the clump collapses to a line unless `volumize` gives it a fixed round thickness
  (`look_ops.cpp:1159`). Hierarchy via `upstreamClump`. Good art-directable model.
- `Wet` (`wet_op.cpp`): a Bico-motivated chain of Clumps: level k starts at
  t = √(r_k/clumpSize)·lerp(0.9, 0.3, wetness) **of the strand's length** (`wet_op.cpp:41-45, 54-62`);
  tightness 0.6 → 0.92. Nested levels. The √(size) scaling is right; the anchor is a share of t.
- `SelfCollide.packing` default 0.3, doc "real hair packs to about 0.2 to 0.5" (`self_collide_op.cpp:47-49`).

### 4.3 Departures

1. **Wet starts are relative, not absolute.** A 3 cm wet crop clumps from 0.9 cm (wetness 1, biggest
   level) just like 50 cm hair from 15 cm; physically short wet hair barely bundles (below L_c it
   cannot) and long wet hair is bundled from within a few cm of the root. Medium (wet fur and short
   wet hair look wrong; long wet hair keeps too much unclumped root).
2. **No packing floor in Clump.** strength 0.9-1 at the tips (common in presets: hair_basics 0.9,
   cinematic 1.0) packs hundreds of hairs into less than their own cross-section: a dense opaque
   "rope" that over-darkens (more fibres per pixel than physical). With `volumize` the lock is round
   and uniform; neither yields the physical narrowing by remaining-hair count. Medium.
3. SelfCollide's 0.3 is a reasonable default for combed straight hair; the doc's 0.2-0.5 range is too
   high for loose/curly volume (inferred 0.02-0.1). Low.

### 4.4 Fixes

- **Clump packing floor:** one param `packing` (φ, default 0.6; 0 = off/old behaviour) that clamps the
  pull so no point comes closer to the axis than r_min(s) = ½·√(Σ_{members present at s} wᵢ² / φ)
  (wᵢ widths; members whose length ends before s drop out). Pointed locks then emerge from Length
  variation and taper automatically, and strength 1 is safe. Medium cost (needs the per-clump member
  width sum along s; the GPU Clump already has per-clump tables).
- **Wet:** start_k = √(r_k · L_ec)·g(wetness) in **scene units**, L_ec ≈ 3 cm × (w/70 µm)^(3/2)
  (inferred from √(EI/γd)), converted to t per strand; strands shorter than start_k stay free. Also
  feed the `wetness` channel into physical Gravity (heavier, softer). No new params.
- SelfCollide doc: "real hair: ponytail 0.5-0.8, combed 0.15-0.3, curly volume 0.02-0.1" (inferred).

---

## 5. Frizz and flyaways

### 5.1 Physical facts

Mechanisms (Robbins 2012; JSCC humidity/frizz studies):
- **New growth** (section 1.1): ~5-15% of hairs shorter than 3-7 cm, shorter than ℓ, standing out of
  the mass, densest where the mass lies flat (crown, part, hairline). Inferred as the main source of
  the halo on healthy straight hair.
- **Humidity:** hair takes up water (regain rising with RH, ~30% at saturation), loses stiffness and
  its hydrogen-bond "set": styled shape reverts toward each fibre's own natural curvature; fibres with
  different natural curvature/damage leave alignment ⇒ frizz. Naturally curly/kinky and elliptical
  hair is the frizziest (JSCC 58:4). Frizz wavelengths therefore follow each fibre's **natural curl
  scale** (cm) — an absolute length, not a share of the strand.
- **Static** (dry, low RH): like charges repel; tips (dry, weathered) carry most.
- **Breakage/split ends:** short broken hairs mid-length and fibrillated tips.
- No published "fraction of frizz fibres" statistic found; image-analysis frizz indices are
  relative (tress photographs at 50% vs 80% RH).

### 5.2 What GroomLab computes

- `Flyaway` (`cinematic_ops.cpp:57-63`, `look.slang:4458-4490`): a `fraction` (0.01) of long strands
  leave the flow from `start` 0.25 in noise arcs of size `stray` 0.75 cm, `frequency` 1.5 **arcs per
  strand length**, lengthened by up to 15%.
- `Noise` frizz: `fraction` + high `frequency`, strand space = **per strand length**
  (`look_ops.cpp:2401-2408`); `kinky` mode.
- `Static`: a Poisson solve of charge and cantilever bending — physically grounded, keep.

### 5.3 Departures

1. **The dominant flyaway (new growth) is not modelled**; Flyaway models the rarer long stray. Medium-high
   for realism of "clean" hair renders (they look like wigs; the halo is a well-known realism cue).
2. **Frizz wavelength scales with strand length** (strand space): long strands get stretched-out
   frizz, short strands crunched frizz. Medium-low.
3. Strays lengthened by up to 15% — not physical (a stray is the same hair, out of the mass). Low.

### 5.4 Fixes

- `Length.newGrowth` (section 1.4) + physical Gravity: short hairs stand at their emergence angle
  and bend slightly: the halo with one share. Optionally a Flyaway `mode` `newGrowth` doing the same.
- Noise: add `space` `strandLength` ("per scene unit, independent per strand") and make it the frizz
  default (wavelength ~0.5-2 cm, inferred from type II-IV CDs).
- Flyaway `lengthen` default 0 for new nodes.

---

## 6. Partings, whorls, hair streams

### 6.1 Physical facts
- Most people have **one parietal (crown) whorl**; double whorls ~1.5-5% (1.5% of white newborns,
  2% of Nigerian men, reviews). Clockwise in ~51-84% depending on population/study (51% Japan to 69%
  Nigeria in a review; 83.9% of German children with one parietal whorl, Schmidt et al. 2008;
  counter-clockwise 8.4% in right-handers, Klar 2003, *Genetics* 165:269 — contested).
- Streams: from the crown whorl hair runs radially, then forward over the frontal scalp and down the
  sides and back; the emergence angle flattens toward the hairline (5-20°) and steepens mid-scalp
  (30-45°) (surgical guidance). A natural part forms where streams diverge (from the whorl forward,
  usually off-centre on the whorl's side, inferred).
- At a part, roots on each side leave the scalp at their follicle angle and are bent over by combing;
  hair near the part has lift then falls (cantilever over the ℓ scale, inferred), and a strip of skin
  1-3 mm wide shows (inferred from follicle angles).

### 6.2 GroomLab
`Part` turns segments away from the part by strength × (1 - d/width)² × profile (`look.slang:4007-4040`,
width default 1.5 cm, `deform_ops.cpp:226`). `Direction` inclination 45° (good default for mid-scalp).
Scatter grows along the normal. No whorl tool; Flow paints fur directions.

### 6.3 Departures / fixes
- Departures are mostly art-directable and minor. Two physical cues missing: **root lift at a part**
  (with physical Gravity, short-lever hair near the root holds its follicle angle automatically) and
  **hairline/crown emergence angles** (Scatter → Direction with a map does it, but nothing suggests it).
  Low-medium.
- Fix: a `Direction` preset "scalp follicles" (inclination map: 80° at the hairline to 50° mid-scalp,
  radial at a crown point) and an optional "whorl" guide helper (a spiral flow about a point, handedness
  default clockwise). Low priority.

---

## 7. Dynamics

### 7.1 Physical facts
- **Model:** hair is a Kirchhoff/Cosserat rod: inextensible, bending + twist with natural curvature,
  very low internal damping. Proven discretisations: Super-Helices (Bertails 2006), Discrete Elastic
  Rods (Bergou et al. 2008), position-based Cosserat rods (Kugelstadt & Schömer 2016; Deul et al. 2018,
  used here). Static equilibrium at the groomed shape needs rest-shape inversion (Derouet-Jourdan et
  al. 2013; "sag-free" initialisation, Hsu et al. 2023) — GroomLab's preload does this (capped at 14°,
  `simulation.cpp:145-152`).
- **Natural frequencies** (inferred, beam/chain theory, 70 µm, E 4 GPa): elastic cantilever
  f_e = 0.56·√(EI/ρA)/L²: 1 cm → 170 Hz, 2 cm → 43 Hz, 5 cm → 6.8 Hz, 10 cm → 1.7 Hz. Hanging long hair
  is a pendulum chain, f ≈ 0.19·√(g/L): 10 cm → 1.9 Hz, 30 cm → 1.1 Hz, 50 cm → 0.85 Hz. A usable
  blend: f ≈ √(f_e² + f_g²).
- **Air drag** on an isolated fibre (Re ≈ 2-25 for 0.5-5 m/s): drag per length 0.7e-4 N/m at 0.5 m/s,
  2.3e-3 at 5 m/s, against a weight of 5e-5 N/m: an isolated hair streams nearly horizontally in a
  light breeze; its velocity relaxation time is ~0.01-0.04 s (inferred, cylinder drag correlation).
  Inside a hair mass air is entrained, so the **collective** drag is far smaller and acts mostly on the
  outer layer (inferred; why production sims use low drag plus "exposure").
- **Friction:** hair-hair μ ~0.15 dry, ~0.3 wet (JSCC tables, OCR-uncertain); **directional** (cuticle
  "differential friction", with-scale ~50% lower than against-scale). Hair-hair contact and friction
  produce volume, stick-slip, and the coherent motion of locks (Bertails/Daviet et al. 2011
  "hybrid iterative solver for robustly capturing Coulomb friction in hair dynamics").
- **What reads as hair** (also in the owner's notes `sim-natural-hair`): root hold, bend, drag,
  inextensibility, collisions with friction, hair-hair volume, and length-dependent timing.

### 7.2 GroomLab
- `Simulate`: Cosserat direct solve (good), inextensible, preload (good), Coulomb friction against
  surfaces (`friction` 0.3 ⇒ μ 0.51, `simulation.cpp:163-170`), repulsion and volume grid (off by
  default), water/wetness. Drag: velocity relaxes toward the air by exp(-10·drag·h/mass) per point
  (`simulation.cpp:1349, 1420`), width-independent. **Damping relaxes velocity toward the root's
  velocity** (`simulation.cpp:1621`), i.e. a viscous drag in the head's frame, not strain-rate damping.
- `Jiggle`: one damped spring for every strand, `frequency` 2 Hz, damping ratio 0.3
  (`motion_ops.cpp:354-358`).
- `Wind`: each segment turned toward the wind by strength × gust × profile (`look.slang:4838-4905`),
  same for every length/width.

### 7.3 Departures
1. **Jiggle: one frequency for every strand.** Real 2 cm fur rings at tens of Hz with tiny lag; 30 cm
   hair swings at ~1 Hz with big lag. At 2 Hz fur "wobbles like jelly". **Medium-high** for creature
   work; zero UI cost to fix.
2. **Wind: length/width-blind.** Short fur should ripple slightly while long hair streams. Medium.
3. **Simulate damping in the root frame** suppresses pendulum swing physically carried by real hair
   (real swing decays by air drag and hair-hair friction, not by being dragged along with the head).
   Hair reads "glued to the head" when damping is raised to calm jitter. Medium (inferred visual).
4. Simulate stiffness/length scaling (section 3.3.2, to verify). Medium-high if confirmed.
5. Drag not tied to width (fine hair should flutter ~2× more than coarse; drag/mass ∝ 1/d). Low.
6. Hair-hair friction absent (repulsion/volume are frictionless). Low-medium; costly to add.

### 7.4 Fixes
- **Jiggle:** per-strand frequency f(L, w) = √(f_e² + f_g²) (formulas above, in scene units), with the
  existing `frequency` reinterpreted as a multiplier (rename in UI to `stiffness`, 1 = real) for new
  nodes; per-strand lag weights (spring kernels per frequency band: bucket strands into ~8 frequency
  bins to keep cost).
- **Wind:** a `speed` (m/s) mode: per-strand bend from the drag/stiffness ratio (L/ℓ_w)³ with
  ℓ_w = (EI/f_drag)^(1/3), f_drag = ½ρ_air U² d C_d, saturating at the gravity-drag balance
  tan θ = f_drag/(ρgA); an `exposure` mask (outer hair) default from a simple "distance to the hair
  surface" or 1. Strength stays as an art multiplier.
- **Simulate:** damping on relative velocities of neighbouring points (strain-rate), keep the
  root-frame term only as `followHead`; drag per point ∝ segment length × width (mass ∝ length ×
  width²), with `drag` 1 = real × an `exposure` factor; optional anisotropic hair-hair friction in the
  volume grid (McAdams et al. 2009 style velocity smoothing = cheap friction).

---

## 8. Color

### 8.1 Physical facts
- Pigment: eumelanin (brown-black) and pheomelanin (red-yellow) in the cortex. Total melanin
  (spectrophotometric) European 8.1 ± 3.5 µg/mg, Asian 20.3, African 23.2; eumelanin (HPLC) 9.1,
  21.4, 22.9 (Lasisi 2016). Red hair is high pheomelanin.
- Absorption models: d'Eon et al. 2011 and Chiang et al. 2016 use σ_a = c_eu·σ_eu + c_pheo·σ_pheo,
  σ_eu = (0.419, 0.697, 1.37), σ_pheo = (0.187, 0.4, 1.05) per unit concentration (per mm-scale fibre
  radius); η = 1.55; cuticle tilt α ≈ 2-3° (Marschner et al. 2003 measured R-lobe shifts of -5 to -10°,
  ≈ -2α); longitudinal widths β_R ≈ 5-10°.
- **Root to tip:** tips are older (long hair: years) and **photobleached**: UV/visible light
  oxidises melanin, eumelanin faster than pheomelanin, so brown hair lightens and warms toward
  red/orange at the ends (Nogueira & Joekes 2004, *J Photochem Photobiol B* 74:109). Weathering also
  roughens the cuticle (broader, dimmer highlight toward the tips).
- **Grey/white hair:** no melanin, but keratin itself absorbs in the blue, and photo-yellowing adds to
  it, so unpigmented hair is **slightly yellow**, not neutral white. Unpigmented hairs are reported
  thicker, more often medullated and faster-growing (Van Neste 2004, *Eur J Dermatol* 14:28;
  "grey hair fibre" studies, PubMed 21338374). Greying: only 6-23% of 50-year-olds have ≥50% grey hair
  (Panhard, Lozano & Loussouarn 2012, *BJD* 167:865; figure from secondary summaries); greying starts at
  the temples and spreads to the crown and occiput (clinical observation).
- Strand-to-strand: follicles differ in melanin output, so neighbouring hairs vary (salt-and-pepper
  in the extreme); siblings in a follicular unit are more alike (inferred).

### 8.2 GroomLab
HairColor (`color_ops.cpp:112-211`, `hair_color.cpp:98-106`): melanin 0-1 → concentration 6.6·m²
with the d'Eon/Chiang spectra (correct coefficients), redness mixes eu/pheo, `melaninRandom` 0.1,
`clumpShare` 0.5, `greys` (strands with m × 0.05 and redness 0, `color_ops.cpp:482-485`), an RGB
`tipColor` along `tipProfile`, specular/roughness/tilt (3°, physical).

### 8.3 Departures and fixes
1. **Greys are neutral white** (redness forced to 0, m × 0.05). Real grey hair is faintly yellow and
   coarser. Low-medium (visible in salt-and-pepper beards and white fur next to references). Fix: give
   unpigmented strands a fixed keratin absorption (a small yellow σ, e.g. the absorption of linear
   RGB ≈ (0.95, 0.92, 0.82), **inferred**) and optionally width × 1.1; ship a `greys` map preset
   "temples first".
2. **Tip lightening is an RGB blend**, not pigment loss with age. Fix (one slider): `sunBleach`
   (share of eumelanin lost per year of hair age, age = arc length / growth rate 1.1 cm/month), losing
   eumelanin faster than pheomelanin so tips warm. Physically consistent across lengths (short hair
   barely bleaches, long hair does), and it composes with dye. Medium value for long hair.
3. Clump-shared variation (`clumpShare` 0.5) is a reasonable proxy for follicle siblings; fine.
4. Roughness constant along the strand: weathered tips are rougher (roughnessProfile, low priority).

---

## 9. Physically grounded defaults to ship

Units cm; widths are diameters. "Hair density" = units × hairs/unit.

| Hair type | Units/cm² × hairs/unit (hairs/cm²) | Width (cm) | Width spread | Ellipticity | Curl (CD → radius, pitch) | ℓ (cm) | Growth (cm/month) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| European straight/wavy (I-III) | 95 × 2.3 (~220) | 0.0074 | 0.2 | 1.4 | I: none; II: r 3-5, pitch ~2-4·r (inferred); III: r 1.5-3 | 4.7 | 1.1 |
| East Asian straight (I) | 80 × 2.2 (~175) | 0.0095 | 0.15 | 1.35 | none (some II) | 5.7 | 1.2 |
| Curly (IV-V) | 85 × 2.3 | 0.0077 | 0.25 | 1.5 | IV: r 0.6-1.5; V: r 0.3-0.6; pitch ~2·CD | 4.8 | 0.9-1.1 |
| Coily (VI-VIII) | 70 × 2.4 (~165) | 0.0078 | 0.3 (also along strand) | 1.6-1.9 | VI: CD ≤ 0.2-0.5, pitch 0.3-0.5, ~2.5 twists/cm; VII-VIII: r 0.1-0.3 | 4.8 | 0.8 |
| Vellus / peach fuzz | 20-60 × 1 | 0.002-0.003 | 0.3 | 1.1 | none | ~2 | — |

Other defaults:
- Scatter `randomness` 0.3 (units blue-noise), `follicles` 1, `follicleRadius` 0.02-0.03 cm.
- Length `newGrowth` 0.1 with `newGrowthLength` 6 cm (scalp hair); 0 for trimmed fur.
- Width: constant shaft, `tipTaper` 0.5 cm (uncut) / 0 (cut, `cut` 1 for scalp); fur/vellus `cut` 0.
- Direction: inclination 80° at hairline/temples, 45-60° mid-scalp (from the normal: 90 - skin angle).
- Gravity/Simulate: E 4 GPa dry, 2 GPa wet; ρ 1.32 g/cm³; wet mass × 1.3.
- Simulate friction 0.15-0.3 hair-on-scalp/body (μ ~0.25-0.5; inferred), hair-hair 0.15 dry, 0.3 wet.
- Jiggle: per-strand f(L) (1 cm fur ~tens of Hz, 30 cm ~1 Hz), damping ratio ~0.2-0.4 (inferred: air).
- HairColor: tilt 2-3°, roughness ~0.3-0.4 (Arnold 0.22-0.26), melaninRandom 0.05-0.1, greys keratin-yellow.
- SelfCollide packing: 0.3 combed straight, 0.1 wavy, 0.03 curly/afro (inferred).

---

## 10. Ranked changes: physical accuracy gained per unit of artist complexity

1. **Length-aware Gravity** (ℓ from width and units; elastica solve; wetness-aware; `strength`/`stiffness`
   1 = real). Zero new required params; removes the most common map-painting chore. Biggest visible
   win (short hair stands, fur lies at its follicle angle, long hair hangs, thick hair holds more,
   wet hair hangs flatter).
2. **New-growth hair population** (`Length.newGrowth` share + length; defaults from the hair cycle:
   ~10% under ~6 cm). One param, immediate realism cue (halo, thinning ends); pairs with #1.
3. **Per-strand Jiggle frequency and length-aware Wind** from L and width. No new params; fixes "jelly
   fur" and uniform wind.
4. **Curl weight with the right scaling** (stretch ∝ length below × R² / ℓ³; weight 1 = real) and
   **Curl keeps fibre length** (shrinkage) for new nodes. Same params; tight vs loose curls behave
   correctly; curly hair stops being 50-90% longer.
5. **Width: absolute tip taper + cut share; randomness 0.2.** Two params replacing a ramp most users
   never get right; correct mid-length opacity and blunt bobs.
6. **Clump packing floor (φ)** so locks never compress below their hair count, pointed locks from
   length variation. One param.
7. **Scatter defaults:** fix the "80-120" comment; follicles on, blue-noise units for new nodes;
   per-hair-type presets (section 9). Defaults only.
8. **Wet in absolute lengths** (L_ec from width) and wetness coupled to Gravity/Simulate. No new params.
9. **Simulate physical stiffness/mass/drag** from EI, ρA and width, `cohesion` for bundle guides,
   strain-rate damping instead of root-frame damping; first run the 2/10/40 cm probe to confirm the
   suspected n⁴/L scaling. Larger engineering cost; high payoff for fur and mixed-length sims.
10. **Color physics:** keratin-yellow greys, age-based `sunBleach`, temples-first greys map, random
    curl handedness + `spacingRandom` 0.2, ellipticity channel for RenderMan. Small, mostly defaults.

Frizz in absolute wavelengths (Noise `strandLength` space) and a scalp emergence-angle preset are
cheap follow-ups.

---

## Sources

- Loussouarn G. et al. 2016, Diversity in human hair growth, diameter, colour and shape, *Eur J Dermatol* 26(2):144-154 (PubMed 27019510); review table summarising density/growth: PMC7187942 Table 1.
- Loussouarn G. et al. 2005, Diversity of hair growth profiles, *Int J Dermatol* 44 Suppl 1:6-9 (PubMed 16187948).
- De la Mettrie R. et al. 2007, Shape variability and classification of human hair: a worldwide approach, *Hum Biol* 79(3):265-281; Loussouarn G. et al. 2007, Worldwide diversity of hair curliness, *Int J Dermatol* 46 Suppl 1:2-6 (PubMed 17919196).
- Micro-CT curl study: "Quantifying whole human hair scalp fibres of varying curl: a micro-computed tomographic study", PMC11733847.
- Mkentane K. et al. 2017, Geometric classification of scalp hair, *PLoS ONE* 12:e0172834.
- Lasisi T., Ito S., Wakamatsu K., Shaw C.N. 2016, Quantifying variation in human scalp hair fiber shape and pigmentation, *Am J Phys Anthropol* 160:341-352.
- Headington J.T. 1984, Transverse microscopic anatomy of the human scalp, *Arch Dermatol* 120:449-456.
- Sick S. et al. 2006, WNT and DKK determine hair follicle spacing through a reaction-diffusion mechanism, *Science* 314:1447-1450.
- Paus R., Cotsarelis G. 1999, The biology of hair follicles, *NEJM* 341:491-497.
- Robbins C.R. 2012, *Chemical and Physical Behavior of Human Hair*, 5th ed., Springer.
- Single-fibre keratin nanomechanics (Raman), arXiv:0706.0776; JSCC 29(8) (bending vs tensile moduli), 33(8)/38(4) (equilibrium modulus), 37(3) (hanging-fibre bending stiffness).
- Goldstein R.E., Warren P.B., Ball R.C. 2012, Shape of a ponytail and the statistical physics of hair fiber bundles, *PRL* 108:078101.
- Bertails F. et al. 2006, Super-helices for predicting the dynamics of natural hair, *ACM TOG* 25(3):1180-1187.
- Miller J.T., Lazarus A., Audoly B., Reis P.M. 2014, Shapes of a suspended curly hair, *PRL* 112:068103.
- Audoly B., Pomeau Y. 2010, *Elasticity and Geometry*, OUP. Greenhill A.G. 1881 (self-buckling of a column; Timoshenko & Gere, *Theory of Elastic Stability*).
- Bico J., Roman B., Moulin L., Boudaoud A. 2004, Elastocapillary coalescence in wet hair, *Nature* 432:690; Py C. et al. 2007, *EPL* 77:44005; Boudaoud A., Bico J., Roman B. 2007, *PRE* 76:060102.
- Bergou M. et al. 2008, Discrete elastic rods, *ACM TOG* 27(3); Kugelstadt T., Schömer E. 2016, Position and orientation based Cosserat rods, SCA; Deul C. et al. 2018, Direct position-based solver for stiff rods, *CGF* 37(6); Derouet-Jourdan A. et al. 2013, Inverse dynamic hair modeling with frictional contact, *ACM TOG* 32(6); Hsu J. et al. 2023, Sag-free initialization for strand-based hybrid hair simulation, *ACM TOG* 42(4); McAdams A. et al. 2009, Detail preserving continuum simulation of straight hair, *ACM TOG* 28(3); Daviet G. et al. 2011, A hybrid iterative solver for robustly capturing Coulomb friction in hair dynamics, *ACM TOG* 30(6).
- Marschner S. et al. 2003, Light scattering from human hair fibers, *ACM TOG* 22(3); d'Eon E. et al. 2011, An energy-conserving hair reflectance model, *CGF* 30(4); Chiang M.J.-Y. et al. 2016, A practical and controllable hair and fur model for production path tracing, *CGF* 35(2); Khungurn P., Marschner S. 2017, Azimuthal scattering from elliptical hair fibers, *ACM TOG* 36(2).
- Nogueira A.C.S., Joekes I. 2004, Hair color changes and protein damage caused by UV radiation, *J Photochem Photobiol B* 74:109-117.
- Van Neste D. 2004, Thickness, medullation and growth rate of female scalp hair are subject to significant variation according to pigmentation and scalp location during ageing, *Eur J Dermatol* 14:28-32; grey-fibre study PubMed 21338374.
- Panhard S., Lozano I., Loussouarn G. 2012, Greying of the human hair: a worldwide survey, *BJD* 167:865-873.
- Whorls: Klar A.J.S. 2003, *Genetics* 165:269-276; Schmidt H. et al. 2008, *Sci World J* 8; review at udel.edu/~mcdonald/mythhairwhorl.html; Wunderlich R.C., Heerema N.A. 1975, Hair crown patterns of human newborns, *Clin Pediatr*.
- Emergence angles: hair-restoration surgical guidance (Bernstein Medical; clinic pages) — not peer reviewed.
- Hair friction: JSCC 14(9), 50(1), 57(1) (hair-on-hair μ, differential friction effect); Bhushan B. 2010, *Biophysics of Human Hair*, Springer.
