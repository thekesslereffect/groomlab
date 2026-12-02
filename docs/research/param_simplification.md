# Param simplification review (2026-12-02)

## Contents
- [Applied (2026-12-02)](#applied-2026-12-02)
- [Scope](#scope)
- [Tier 1: no look change](#tier-1-no-look-change)
- [Tier 2: a param doing another node's job](#tier-2-a-param-doing-another-nodes-job)
- [Tier 3: owner calls](#tier-3-owner-calls)
- [Looked at and kept](#looked-at-and-kept)

## Applied (2026-12-02)

The owner approved tiers 1 and 2. What landed, and what was looked at again and kept.

**New mechanism: `ParamSpec::retiredIn(version)`.**
- From that version of its operator on, the param is left out of every panel: the app, Maya, Blender and the attribute listing (`paramInVersion`; "retiredIn" in the spec JSON).
- It still loads, saves, fits and evaluates, so saved nodes and inner nodes keep using it.
- Applied to:
  - Jiggle `frequency` (2)
  - Interpolate `take` (3)
  - Clump `repelRadius` (3; Repel sets it)
  - Clump `hairWidth` (1: never shown, still fitted with the groom)

**Tier 1, done:**
- Jiggle `stiffness`, `hairScale` and `byWidth`, and Wind `hairScale` and `byWidth`: `addedIn(2)`.
- Advanced: Direction `along`; Lay `softness`, `offset` and `keepLength`; Interpolate `keepClearance`; Length `newGrowth`; Simulate `mass` and `gravityDirection`; Propagate `shaftSegments`; Scales `aspect` and `stack`.
- Show-when: Braid bulge offsets only while `bulge` > 0; HairColor `hueRandom` in color mode only.
  - `saturationRandom` stays: a melanin-mode preset uses it.
- Renames (saved scenes load):
  - FieldRemap `min`/`max`
  - Simulate `stiffness` and `windGustSize`
  - GuideCache `strength`
  - Braid `frequency`
  - Part `minPartLength`
- Removed:
  - Braid's five `*Layer` params (the layer names are fixed)
  - Cards `separationIterations` (8) and `padding` (always dilated)

**Tier 2, done:**
- Clump `strandStrengthRandom`: a mapped strength of `rand` does the same. Removed from the GPU kernel too. The Yeti importer maps `weightRandom` to a strength expression.
- Propagate `width`: barbs take the shaft's width, and a Width node sets their own.
- SmoothChannel `strength`: `affect` does the same.
- Cards: `braids` became braidCards `clumps`; the feather segment twins became `segmentsByLength` and `minSegments`.
- Interpolate `keepLength`: always on.
- Instance `pinToRest`: always pinned from version 2.
- Simulate `stretchStiffness`: fixed at 1. Hair does not stretch.

**Kept after a second look:**
- **Clump `hairWidth`:** real hair's width in scene units, scaled when a groom is fitted. A constant changed every Clump preset at another scale, so it is hidden instead (retiredIn 1).
- **SelfCollide `mode` and the lock params:** the lock params already show only in locks mode, and `mode` is advanced. Hiding it would need a version bump; SelfCollide was already version 2 in 0.52.
- **Resample braid twins:** `minSegments` and `maxAngle` show by `mode`, but braids pick `braidMode`. Merged, they would be hidden while in use.
- **Instance `orient: random`:** uniform on the sphere, which `spinRandom` is not. Saved scenes using it would fail to load.
- **Scatter `gridRandom` into `randomness`:** `randomness` defaults to 1, so every new uvGrid would come out fully random.

**Tier 3, done (the owner's go):**
- **Simulate `realHair` on by default** for new nodes (`formerDefault(2, false)`: saved Simulates keep bend and twist). The "fur" sim preset, everyday_sim and the underwater test preset were tuned on `bend`, so they say `realHair: false`. Retuning them to real hair needs renders.
- **HairColor `map` removed.** Painted color is `color` (mode color) or `dye` (mode melanin) holding the map itself (a texture, a color set, a guide layer; read on the scalp now) or a Map node's `rgb` output, times the param's own color.
- **MeshDistance version 2:** `min`/`max` (far, at the mesh); version 1 nodes keep `invert` (retiredIn 2).
- **Bands version 2:** `melaninRandom` scales the band's melanin by a share of itself, as HairColor's does (version 1: an offset of melanin and redness).
- **FieldCombine modes:** `darken`/`lighten` (Layers' names); saved `min`/`max` still read.
- **Braid `separate`** retired at version 3: new Braids always press their sections, as real ones do; version 2 Braids keep theirs.
- **Noise's note** now counts by arc length (frequency per scene unit since Noise 3). Before, it almost never fired. It warns once the waves fade by a quarter and says how many Resample segments draw them.

**Layer panel (the owner's ask):** Layers and ColorLayers show a paint program's layer panel in every host: the layers top first (on toggle, name, value), the selected layer's Mode and Opacity in a header, and +, −, up and down. The edits are the core's (`GraphEdit::addLayer`, `removeLayer`, `moveLayer`): a layer moves with its params, exposed ports, links, keyed controls and a compound's exposes.

**Tier 3, not done:**
- **Noise braid-seam params:** held off by the owner.
- **Simulate repulsion:** kept. It is an exact guide-to-guide push within a radius (guides colliding); volume is a smoothed grid density. They act at different scales.
- **One groom-level hairScale:** none of the five per-node copies shipped in 0.52.1, so merging them costs saved scenes nothing. Where the one setting lives (the Scalp node, or a groom attribute in each host) is the owner's call; the GPU preview reads each node's copy today. Curl's `weight` assumes centimetres until then.

**Preset looks:** every shipped preset makes the same bits except cinematic_hair. It lost its 0.089 per-strand pull spread and was re-recorded. Its clump strength is exposed, so it stays a number.

## Scope

**What was reviewed.** Every registered node (85) and every param (859), exported from `operator_specs()`. Each param was read in its operator and kernel source. Five read-only passes split the work:
- sources, grow and shape
- deform, collide and look
- braid, feathers and color
- motion, convert and cards
- fields and utility

**How each param was judged.** By whether it is needed, not by preset use. A param is a candidate when it:
- does another node's job,
- means something different from a param of the same name elsewhere,
- is dead or edge-case only,
- is a solver internal,
- or fights the physical model.

**Ground rules (the owner's):**
- Single-job primitives. Never remove a node.
- Physical params stay.
- No format migrations.

**How to change a param without migrating:**
- A param that has to go out of sight but still has saved users becomes *internal*: kept, hidden from the panel, still read. Saved scenes keep working, and no load conversion is needed.
- Renames use `ParamSpec::renamed`.

**Related:** [node_audit.md](node_audit.md) (2026-10-28) and [node_review.md](node_review.md).

## Tier 1: no look change

### Hide by node version
- **Jiggle:** `frequency` is read only by version 1 (motion_ops.cpp:626). `stiffness`, `hairScale` and `byWidth` do nothing on version 1.
- **Wind:** `hairScale` and `byWidth` do nothing on version 1.
- **How:** add `.addedIn(2)` and a matching `retiredIn(2)` for frequency.
- Also drop the dead `"frequency": 2.0` from wind_and_jiggle.json.

### Make internal (the job now has its own node)
- **Clump `repelRadius`:** acts only at negative strength. Repel sets it on its inner Clump (look_ops.cpp:3884).
- **Interpolate `take`:** `take=length` is GuideLength (interpolate.cpp:3506). Hiding it removes 7 show-conditions from the main grow node.
- **SelfCollide `mode` and the 4 lock params:** mode=locks runs PressLocks' own code (self_collide_op.cpp:86). The panel goes from 9 to 4.

### Advanced or show-when
- **Move to Advanced:**
  - Direction `along`: tangent is the version 1 former default.
  - Lay `softness`, `offset`, `keepLength`.
  - Interpolate `keepClearance`.
  - Length `newGrowth`.
  - Simulate `mass`, `gravityDirection`.
  - Propagate `shaftSegments`.
  - Scales `aspect` and `stack`.
- **Show only when relevant:**
  - Braid `bulgeOffsetAlong` and `bulgeOffsetOut`: only when bulge > 0.
  - HairColor `hueRandom` and `saturationRandom`: in color mode only. In melanin mode, hue comes from redness.

### Renames to the naming rules (`renamed`, saved scenes load)

| Node | Now | New | Why |
|---|---|---|---|
| FieldRemap | `outMin`/`outMax` | `min`/`max` | field output range rule |
| Simulate | `hairStiffness` | `stiffness` | Gravity and Jiggle call it that |
| Simulate | `windFrequency` | `windGustSize` (Reciprocal) | Wind already did this |
| GuideCache | `blend` | `strength` | intensity rule |
| Braid | `tightness` | `frequency` | the UI label already says Frequency |
| Part | `minLength` | `minPartLength` | a scalp share, while Length's is scene units |

### Pure removals with no users
- **Braid's five `*Layer` name params:** hard-code braidWidth, braidFrequency and the rest. No host, preset or test sets another name.
- **Cards `separationIterations`:** a solver setting, fixed at 8.
- **Cards `padding`:** always Full. None breaks mipmaps; only empty texels change.

## Tier 2: a param doing another node's job

Each item changes the look only in saved scenes that set the param.

| Node | Param | Replace with | Cost |
|---|---|---|---|
| Clump | `strandStrengthRandom` | mapped `strength` with a `rand` expression | cinematic_hair (0.089); Yeti importer writes the expression |
| Clump | `hairWidth` | one shared no-Width fallback (70 µm) plus a note | Gravity uses 70 µm, Curl uses 1: unify all three |
| Propagate | `width` | the Width node (feather presets already use one) | scenes with no Width |
| SmoothChannel | `strength` | the common `affect` (same lerp, per point) | one test |
| Resample | `braidMinSegments`, `braidMaxAngle` | `minSegments`, `maxAngle` | braid scenes with non-default values |
| Cards | `featherSegmentsByLength`, `featherMinSegments` | the hair twins (same defaults) | only where the twins differ |
| Cards | `braids` (bool) | a "clumps" choice on `braidCards` | version gate |
| Interpolate | `keepLength` | always on | off pulls strands short, which is not physical |
| Instance | `orient: random` | strand plus `spinRandom` 1 (the default) | map random to strand on load |
| Instance | `pinToRest` | always pin (version 1 keeps sliding) | braids.py; 8 asserts |
| Scatter | `gridRandom` | `randomness` (the uvGrid jitter) | load mapping keyed on layout |
| Simulate | `stretchStiffness` | fixed 1: hair does not stretch | paintable, so painted scenes change |

## Tier 3: owner calls

1. **Simulate `realHair` on by default for new nodes.** This is the biggest physical gain. A default Simulate droops 2 cm guides 72-92°. With realHair, `bend` and `twist` leave the panel. The built-in and fur presets need retuning. realHair lacks `byWidth` and paintable stiffness.
2. **One groom-level `hairScale` instead of five per-node copies** (Gravity, Wind, Jiggle, Wet, Simulate).
   - **Curl `weight` is a bug today:** it hard-codes 4.6 cm with no hairScale (look_stage_params.cpp:481).
   - **Simulate's `gravity`** (980) is also separate from hairScale.
3. **HairColor `map`:** a Map node plugged into `color` or `dye` does the same. Saved painted colors would be lost, and Maya's panel and tests touch it.
4. **Noise `holdAtBraidSeams`, `seamHold`, `seamFalloff` (issue #148):** an `amplitude` expression on `$braidIntersection` does the same. The braid presets would carry it.
5. **Simulate `repulsion`/`repulsionRadius` vs `volume`:** both push hair apart. Remove repulsion only after a render comparison.
6. **Braid `separate`:** below 1, sections pass through each other, which is not physical. Heavy test churn.
7. **MeshDistance `invert`:** breaks the no-invert rule. Changing it to `min`/`max` needs version 2.
8. **Bands `melaninRandom`:** an offset here, a share in HairColor. Unify under a version gate.
9. **FieldCombine vs Layers mode names:** min/max vs darken/lighten. Pick one vocabulary.

## Looked at and kept

- **Layers and ColorLayers' 33 slots:** dynamic ports would touch three panels, and show-when already hides unused slots. Separate trap: a field plugged into layer 1's value gives 0. Worth a host fix.
- **Clump `copyAmount`:** the XGen importer uses it.
- **Flow `rollRandom`:** acts before the trace.
- **Direction `liftRandom`:** skin-clamped.
- **Noise `fraction`:** the frizz workflow.
- **Gravity `strength`/`stiffness`/`hairScale`:** physically distinct, even though they trade off.
- **Spectrum, Plume, Direction, Smooth, Lay `strength`:** direction blends that keep length, which `affect` is not.
- **Wind, Bun, Roll, FeatherColor, RenderData, SkinResponse, DriveGuides:** already lean.
- **Map, Expression, Value, Switch, Split, Merge, Compound, Script:** already lean.
- **The Cards hair/feather twins and atlas settings:** deferred by the owner. Only the two twins with identical defaults are proposed above.
