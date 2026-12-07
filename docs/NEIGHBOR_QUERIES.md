<!-- SPDX-License-Identifier: Apache-2.0 -->
# Neighbor queries in script nodes: design

Status: N1, N2 and N3 built 2026-12-06 (the query; lists kept on the node, incremental runs and
`passes`; point queries). N4 (GPU) not built: script nodes have no GPU path yet (look_chain.cpp
runs none), so it waits for scripts compiled to the GPU at all. This is the "next" item of docs/CUSTOM_NODES.md (open question 1). It replaces that page's first sketch, `neighbors(radius, count)` as a free function,
with a query the node declares once. Why is under "Decisions".

## Goal

A script node can read the strands near the one it is shaping: where they are, their shape, and
their channels. Clumping, spacing, coherence, density effects and group behaviours then become
scripts anyone can write and share, not C++ nodes.

The script rules stay as they are (CUSTOM_NODES.md, "Rules that keep it safe and stable").
Scripts stay sandboxed, bounded and deterministic, and a groom never fails to open because of one.
Three more rules follow from the engine:

- **Same in preview and render.** A preview at any density shows the render's own strands, only
  fewer (preview_core.h). Neighbors are therefore found only among **core strands**, as
  BlendNeighbors, Clump and `longest` already are.
- **Order-free.** Every neighbor is read from the node's **input**, as it came in. It is never
  read from this node's half-made output. Strands still run side by side on any thread count, and
  the result has the same bits.
- **No popping.** As a neighbor leaves the list (a root moves, `count` changes, a strand is
  added), its weight has reached 0 first. A built-in weight that fades out at the edge of the
  query does this for free. Scripts that use it never pop.

## What a script node declares

A node that reads neighbors says so in its header, next to `writes`:

```json
"neighbors": {
  "count": 8,
  "radius": "reach",
  "space": "rest",
  "respectParts": true,
  "within": "clumpId"
}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `count` | 8 | The most neighbors per strand, 1 to 32. Either a whole number written out, or the name of an `int` param with a `max` of 32 or less. A loop over neighbors is then bounded when the script compiles, as every loop is. |
| `radius` | none | Optional. Strands whose roots are farther than this are not neighbors. Either a number in scene units, or the name of a `length` param, which may be mappable (so the radius varies per strand). With no radius, the `count` nearest are kept, however far. |
| `space` | `rest` | Where roots are compared. `rest`: the roots on the scalp's rest pose, as BlendNeighbors does, so a deforming or animated scalp keeps the same neighbors on every frame. `current`: the roots where they are now. |
| `respectParts` | `true` | Never a neighbor across a part line (the groom's parts, as BlendNeighbors reads them). |
| `within` | none | Optional channel name. Only strands with the same value of this strand channel are neighbors: a clump's own strands (`clumpId`), a region's (`region`), a lock's. |

A node without `neighbors` builds nothing and costs nothing, as today.

The query runs once per strand, before its strand block. It finds the `count` nearest **other**
core strands by root, kept by `radius`, `respectParts` and `within`. Those with equal distance
come in PointIndex's fixed order. Every block of that strand then reads the same list.

## What a script reads

### The list

| Name | Kind | Meaning |
| --- | --- | --- |
| `neighborsFound` | number | How many were found: 0 to `count`. |
| `neighborCount` | number | The header's `count`. It is fixed when the script compiles, so it can bound a loop: `for $i in 0 .. neighborCount { if ($i < neighborsFound) { ... } }`. |

### One neighbor, by its place `i` (0 is the nearest)

| Function | Gives |
| --- | --- |
| `neighborPoint(i, s)` | Its point at arc share `s` (0 root to 1 tip), as it came in. |
| `neighborRoot(i)`, `neighborTip(i)` | Its root and its tip. |
| `neighborTangent(i, s)` | Its direction at `s`. |
| `neighborDistance(i)` | Root to root, in the query's `space`. |
| `neighborWeight(i)` | Its share of the group (see below). The weights sum to 1, or to 0 when none was found. |
| `neighborLength(i)` | Its length along the strand. |
| `neighborRand(i)`, `neighborId(i)` | Its `rand` and `id`, as the strand reads its own. |
| `neighborChannel(i, "name")` | Its strand channel. The name is written out, as `map("name")` is, and bound when the script compiles. |
| `neighborPointChannel(i, "name", s)` | Its point channel at arc share `s`. |

A place at or past `neighborsFound` reads 0 (a zero vector for the vector functions). It is never an
error, so a loop to `neighborCount` is safe.

### The group, weighted (no loop needed)

The common cases are built in, so most scripts never write a loop. Each one sums the neighbors in
their order, closest first, with `neighborWeight`. The sums are therefore deterministic.

| Function | Gives |
| --- | --- |
| `neighborMean(s)` | The weighted mean of their points at arc share `s`: the middle of the group. |
| `neighborShape(s)` | Their mean shape carried onto this strand: `root +` the weighted mean of `neighborPoint(i, s) - neighborRoot(i)`, each offset turned from that neighbor's root normal to this strand's (BlendNeighbors' rule). |
| `neighborAverage("name")` | The weighted mean of a strand channel. |
| `nearestDistance` | `neighborDistance(0)`: how alone this strand is. |
| `neighborSpacing` | The mean root distance to the neighbors found. |
| `neighborDensity` | Core strands per unit area around the root: `neighborsFound / (π d²)`, where `d` is the farthest neighbor's distance (or `radius`, when one is set). In core strands, so a preview reads the render's value. |

### The weight

`neighborWeight(i)` is the normalized value of `w_i = (1 - d_i / R)²`, where `d_i` is that
neighbor's root distance. `R` is `radius` when set. Without one, `R` is the distance to the
**next** strand past the list: the query finds `count + 1` strands and keeps `count`. A neighbor
about to drop off the list therefore already has a weight near 0, and nothing pops as roots move.
Inverse-distance weights over the k nearest (BlendNeighbors' rule) do pop. That is why scripts get
this weight and not that one.

## Examples

These are short enough to ship as example nodes. The first two are the first version's.

**Separate**: pushes strands apart where they bunch up (`writes: ["P"]`, params `gap` (length) and
`strength`):

```
per point {
    $push = [0, 0, 0];
    for $i in 0 .. neighborCount {
        if ($i < neighborsFound) {
            $away = P - neighborPoint($i, t);
            $d = length($away);
            if ($d < $gap && $d > 0) { $push += normalize($away) * ($gap - $d) * neighborWeight($i); }
        }
    }
    P += $push * $strength * t;
}
```

**Stray marker**: writes a `stray` channel (1 where a strand's tip sits apart from every
neighbor's tip: left out of the clumps) for Color, Width or a Flyaway's mask downstream
(`writes: ["channel.stray"]`, param `apart`). Root distances alone cannot tell (the nearest root is
never farther than the mean), so it compares tips, in root spacings:

```
per strand {
    $alone = 1e9;
    for $i in 0 .. neighborCount {
        if ($i < neighborsFound) { $alone = min($alone, length(neighborTip($i) - tip)); }
    }
    channel.stray = neighborsFound > 0 ? smoothstep($alone / max(neighborSpacing, 1e-6), $apart, 2 * $apart) : 0;
}
```

**Coherent frizz**: noise whose phase is averaged over neighbors, so nearby strands frizz
together and far ones differ:

```
per strand {
    $shared = 0;
    for $i in 0 .. neighborCount { $shared += neighborRand($i) * neighborWeight($i); }
    $phase = mix(rand, neighborsFound > 0 ? $shared : rand, $coherence) * 6.2832;
}
per point {
    $side = normalize(cross(tangent, N));
    P += $side * $amplitude * sin(t * $frequency * 6.2832 + $phase) * t;
}
```

**Gather by any rule**: a clump toward the group's middle, with the group chosen by `within`
(a channel any upstream node wrote):

```
per point { P = mix(P, neighborMean(t), $amount * smoothstep(t, 0, 1)); }
```

**Thin where sparse**: lighter and finer where hair is thin on the scalp
(`writes: ["width", "color"]`):

```
per strand {
    $sparse = 1 - clamp(neighborDensity / $fullDensity, 0, 1);
    width *= 1 - 0.5 * $sparse;
    color = mix(color, color * 1.2, $sparse);
}
```

## How it runs

**Index.** One PointIndex (point_index.h) is built over the core strands' roots, in the query's
`space`. With `within`, one index is built per group (BlendNeighbors' `group.index`). With
`respectParts`, more candidates are searched and those across a hard part skipped; across a soft
part a neighbor's weight is scaled by what the part lets through (`PartLines::crossing`), as
BlendNeighbors does. Strand arc shares are worked out once for all core strands, so `neighborPoint` is
a lookup and an interpolation (`pointAlong`, as `guidePoint` does).

**Lists.** Before any block runs, every strand's list is found in parallel into flat arrays:
`offsets[strand]`, then `index` and `weight` for each entry (CSR). Scripts read those arrays
through the frame (`script::Frame`), as they read the guide arrays today. The same arrays can later
go to the GPU unchanged.

**Budget.** A neighbor function counts as one step, an aggregate too (as built: its work is
bounded by the count, 32 at most, so it cannot run away).
The step budget per block run (kScriptStepBudget) is unchanged, so a script looping over 32
neighbors per point still stops long before a hang.

**Cost.** For 100k strands with `count` 8 and 16 points each: the index build is about
O(n log n), and the queries are 100k kNN lookups in parallel. Both are small next to the script's
own per-point work. The cost that grows is a per-point loop over neighbors, which is `count`
times the point block. The docs say so, and point at the aggregates.

**Caching (built).** The lists depend only on the core roots (in `space`; with parts, the rest
roots too), the `within` values, the parts (`contentHash`, `sideHash`), the count and every
strand's radius. `ScriptNeighborLists::key` hashes those; the node keeps its last lists
(`ScriptOp::lists_`) and `Script::neighborLists` hands them back, the same pointer, while the key
holds. A shape edit (sculpt, a Curl upstream) moves points, not roots, so it reuses them. What
reads points (arc shares, lengths, root normals, channels, the point index) is bound per run.

**Incremental updates (built).** A script node remakes only the strands the input changed
(`evaluateIncremental`). With neighbors, a strand's result also depends on the strands in its
list. When the lists were reused (the roots held), the node remakes the changed strands **and every
strand whose list holds one of them** (`Script::neighborReaders`, through the reverse lists built
with the lists) and reports those as changed. When the roots changed, the node runs in full. Either
way the result has the same bits as a full run, and a test checks that.

**Reading the input, not the output.** A neighbor's point is where it came in, never where this
node moved it. One pass of Separate therefore uses the input's spacing. Spacing that settles needs
a few passes, so the header may take `"passes": 1-8` (built). The node then runs that many times,
each pass reading the last one's output (its lists found again only if the roots moved). Each
pass is order-free, so the result is still deterministic. A node of more than one pass always
runs in full.

**Point queries (built).** With `"points": true` in the query, each run builds a PointIndex per
`within` group over every core strand's points as they came in. `nearestStrandPoint(p)` is the
nearest of them on another strand (p itself when there is none); `pointDensity(p, r)` counts the
other strands with a point within `r` of `p`, per unit area (π r²), among the 256 points nearest
`p` (so it saturates where hair is that dense). Parts are not read here (they are a root idea).
Without `"points": true` both are compile errors that say to ask for them.

## Phases

1. **N1: the query, CPU, full runs.** This covers the header block, the list variables, the
   per-neighbor functions, the aggregates and the fading weight. Scripts that read neighbors
   always run in full (no incremental update), and their index is rebuilt on every evaluation.
   Example nodes: Separate and Stray Marker. It also covers editor support: the new names in
   `scriptFunctions()` and `scriptBuiltinNames()`, and the header's `neighbors` in Maya's script
   editor and in the app's. The user docs page (custom-nodes.mdx) gets a section.
2. **N2: speed.** Lists and index cached on the node, incremental updates through the reverse list,
   and `passes`.
3. **N3: point queries.** A second index over every core point, for questions a root cannot
   answer. `nearestStrandPoint(p)` (the closest point of another strand near `p`) and
   `pointDensity(p, r)` serve separation and collision-like scripts. These are heavier (an index of
   points, not roots), so the header asks for them separately (`"points": true`).
4. **N4: GPU.** With script-to-Slang compilation (the Slang CPU pilot's path), the CSR lists go up
   as buffers and the same script runs in the viewport.

## Tests

- **Determinism:** a neighbor script gives the same bits on 1 thread and on all threads, and on a
  second run.
- **Preview is render:** a strand shown at preview density 0.1 is bit-identical to the render's
  strand of that ID.
- **Incremental is full (N2):** after a sculpt of a few strands, the incremental result equals a
  full run.
- **No popping:** moving one root across the edge of another strand's list changes that strand's
  result continuously (a small step in, a small step out).
- **Bounds:** places past `neighborsFound` read 0; `count` 33 or an unbounded int param is a header
  error with its message; a channel name that does not reach the node gets the usual "reads 0"
  note.
- **Parts and within:** no neighbor is ever across a part, or from another `within` group.
- **Example nodes:** Separate raises the minimum root-to-root gap at the tip on the test groom;
  Stray Marker marks a planted stray strand and no others.

## Decisions to take

1. **Max `count`.** 32 keeps a per-point loop cheap. Raise it only if a real script needs more.
2. **Guides as neighbors.** Today a script reads its own nearest guide (`guidePoint`). A
   `"source": "guides"` field could make the query search the guides input instead, which would
   allow custom interpolation scripts. This is cheap to add with N1, but a different kind of node.
   Defer unless asked.
3. **Adding strands.** Strays and fill-in strands would need scripts that add strands, which is a
   separate decision (CUSTOM_NODES.md, "Decisions": later).

## Decisions taken in this design

- **American spelling** (decided 2026-12-06): `neighborPoint` and so on, as the built-in
  BlendNeighbors node and its `neighbors` param, XGen and Houdini spell it. Fixed before anything
  ships, since renaming afterwards would break shared nodes.
- **Every name starts `neighbor`** (or `nearest`), decided when built: the plain `neighbors`,
  `spacing` and `density` first written here would have taken names node writers give their
  params (a param may not take a built-in's name). So: `neighborsFound`, `neighborSpacing`,
  `neighborDensity`.
- **Declared, not called.** The first sketch made `neighbors(radius, count)` a function a script
  calls anywhere. Declaring the query in the header instead means one search per strand, not one per
  call, and that cost is known before the node runs. Loops over neighbors get a bound fixed when
  the script compiles. The lists are flat arrays that cache, update incrementally and go to the GPU
  as they are. A node that does not declare it costs nothing.
- **By root, core only, input only.** These three are what BlendNeighbors, Clump and `longest`
  already do, for the same reasons: preview equals render, and the result does not depend on
  order. Point queries come later and are opt-in.
- **The fading weight is built in,** so a script writer gets "no popping" without knowing why it
  matters.
