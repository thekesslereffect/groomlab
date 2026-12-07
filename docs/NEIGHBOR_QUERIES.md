<!-- SPDX-License-Identifier: Apache-2.0 -->
# Neighbor queries in script nodes: design

Status: N1, N2 and N3 built 2026-12-06 (the query; lists kept on the node, incremental runs and
`passes`; point queries). N4 scoped 2026-12-06 ("N4: GPU (scope)" below): N4a built the same
day (color-only scripts hand the GPU's points on); N4b-N4c (a GPU script stage) parked, the CPU
being enough until a shape script low in a chain drags slowly. This is the "next" item of docs/CUSTOM_NODES.md (open question 1). It replaces that page's first sketch, `neighbors(radius, count)` as a free function,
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
4. **N4: GPU.** A script stage in the GPU look preview, then the neighbor lists as its buffers.
   Scoped in the next section.

## N4: GPU (scope)

**Where it stands.** The GPU look preview (engine/gpu) runs a chain of stages, each a kernel in
look.slang, from a base the CPU evaluated. A Script node is no stage: `roleOf` makes it the run's
end, so a script anywhere below Clump, Noise and the rest leaves every one of them on the CPU while
a param is dragged (look_chain.cpp: "a script node runs on the CPU"). The only script-like code on
the GPU is the expression field interpreter (`fieldProgram`, look.slang `FieldCS`): numbers only,
one value per strand, 16 stack slots, 256 ops, and only the functions with a GPU code (26 of 93).
Scripts need much more: vectors, slots kept from point to point, jumps and loops, a per-point block
along each strand, writes to P and width, ramps, and the script functions.

**Not runtime Slang.** Compiling each script to Slang text and that to a kernel would run scripts at
full speed, but the hosts ship no Slang compiler (slangc runs at build time), and a compile per
edit would stall the viewport. So the GPU interprets the script's ops, as the field interpreter
does. Compiling to Slang can come later if the interpreter is too slow.

**Phases.**

1. **N4a: channel-only scripts hand on (built 2026-12-06).** A script writing only color or
   channels changes no point. Make it `Role::PassOn`, as HairColor is (`channelsOnly`): the stages
   above it then run on the GPU. ScriptOp's output shares its input's points (StrandSet copies
   share positions until written), so the pass-on check holds. One catch, as Bands has: a script
   whose color reads the shape (P, tangent, strandPoint, the neighbors) would show the color of the
   CPU's last evaluation while the shape is dragged. Such scripts end the run as before (the
   CPU's, with what is above them). The compiler records this as `Program::readsShape`
   (`Script::readsShape`; look_chain.cpp asks `scriptHandsPointsOn`). `t` does not count: a
   reshape moves the arc shares only a little, as for HairColor's along-length colors. Stray
   Marker and the crowding example read neighbors, so they still end the run; a tint by `t`,
   `rand`, the root or a param passes on.
2. **N4b: the script stage (the bulk, about 4 to 6 days).** `StageKind::Script` and `ScriptCS` in
   look.slang, interpreting the program's ops.
   - **One thread per strand.** A strand's run is serial: locals keep their values from one point
     to the next, and `prevP` is this run's point before. Each thread runs the per strand block,
     then the per point block along its strand.
   - **Encoding.** The ops of both blocks go up as one buffer, one `uint4` per op (kind, code,
     args, results, slot or jump target, value bits). Ramps and curves go up as sampled tables
     (256 entries), params as the slots' starting values. Dragging a script's param is then a new
     constant, with no new program: the script node's own sliders drag on the GPU.
   - **Limits, each a refusal with a why.** 64 slots and a 32-float stack per thread (slots past
     that would spill to memory), the CPU's step budget per block (kScriptStepBudget; a strand past
     it is handed on unchanged, and the CPU's evaluation reports the error when the drag ends).
   - **Variables.** The point variables (t, pt, px, py, pz, pointIndex) are made in the kernel. The
     strand variables the program reads (root, UV, rand, id, shape...) are made on the CPU once per
     base and go up as a table holding only those the program reads.
   - **Functions.** Number functions use `fieldCall`'s codes. The rest get GPU codes in turn,
     starting with what shipped nodes use: the vector functions (dot, cross, length, normalize,
     rotate...), then the noise family (noise, snoise, vnoise, fbm, turbulence, cellnoise,
     voronoi). The expression noise is not the Noise node's lattice noise, so it is ported to Slang
     beside it, bit for bit as the Slang CPU pilot did. A script calling a function without a GPU
     code refuses and names it.
   - **Script functions.** `strandPoint` reads the stage's input buffer (with arc shares from a
     small pre-pass). `rampParam` reads its table. `guidePoint`, `scalpNormal`, `closestOnScalp` and
     `map()` refuse at first ("reads the guides", "reads the scalp"); guides can go up later as
     Interpolate's do.
   - **Writes.** P and width go to the run's buffers. Color and channel writes of a script that
     also moves points stay the CPU's last (the N4a rule).
3. **N4c: neighbors on the GPU (about 2 to 3 days).** The stage takes the node's kept lists
   (`ScriptOp::lists_`) the way BlendNeighbors takes `blendNeighborsState`: offsets, found,
   distances, weights, reach and groupOf as buffers. The lists hold for the whole drag, because the
   roots come from the base, which the CPU made. Arc shares and lengths per strand come from the
   pre-pass, on the stage's input (the neighbor functions read the strands as they came in, as on
   the CPU). Root normals and neighbor channels go up from the CPU. The aggregates loop over at most
   32 entries. `passes` runs the stage that many times, ping-ponging two buffers. When the node has
   no kept lists yet (never evaluated), it refuses with a why.
4. **N4d: point queries stay on the CPU.** A script with `"points": true` ends the run. A GPU point
   index (a hashed grid built per pass) is possible but not worth it until a script needs it live.

**Tests.**
- The CPU engine runs look.slang as C++, so ScriptCS has a CPU twin. A conformance test runs every
  shipped script node and a set of test scripts (loops, ramps, vectors, every function with a GPU
  code, the neighbor functions, passes) through both `expression.cpp` and ScriptCS on the CPU engine,
  equal within a small tolerance.
- GPU tests (label `gpu`): the D3D11 and OpenGL runs match the CPU engine within the tolerance the
  other stages use.
- Look chain tests: a channel-only script passes on, a shape-reading color script refuses with its
  why, a script below Clump lets Clump run on the GPU, and each refusal (slots, functions, guides,
  scalp, points) names its reason.

**Risks.**
- **Two interpreters.** expression.cpp stays the reference (the node evaluates there; it has the
  whole language), and ScriptCS runs a subset. They can drift. The conformance test is the guard,
  and every new function lands with its GPU code or a refusal.
- **Divergence and registers.** Each thread (a strand) takes its own branches, and 64 slots
  with a 32-float stack is heavy. Expect script stages to be slower per point than built-in ones.
  This is fine for a preview; slow cases stay on the CPU by refusal.
- **Metal.** No Metal backend yet (look_engine_none.cpp), so macOS keeps the CPU preview, as for
  every stage.

**Total:** about 1.5 to 2 weeks. N4a alone is worth shipping first: script color nodes stop cutting
the GPU preview of everything above them.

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
