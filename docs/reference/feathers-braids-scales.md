# Feathers, braids and scales

Braids, scales and feathers.

User guide: [Fur, feathers & scales](https://www.getgroomlab.com/docs/fur-and-feathers), [Color patterns](https://www.getgroomlab.com/docs/color-patterns).

## Braids

Draw curves from the scalp along where each braid should run (the Draw tool, group `braids`) and
add a **Braid** node (Groom Tools or the Graph Editor). By script:

```python
groomlab.add_braid(groom, ["braidCurve1"], style="three", width=0.25, frequency=1.0, region=0.3)
```

- **Paths:** the curves become the guide group `braids`, and a Guides node reads it into a
  Braid node placed after Interpolate. Noise and frizz later in the graph add flyaways.
- **The weave:** a pattern of crossings, as a braider makes it. The hair is split into sections,
  each with a slot across the braid; each step takes an outer section across the others, over
  one and under the next, and the sections it passes shift one slot to fill the gap. Each
  section is a band along its own course, so sections pass over and under each other instead of
  through.
- **Styles:** `three` (right over the middle, then left), `four` and `five` (an outer section to
  the middle, over then under: the four- and five-strand flat braids), `fishtail` (thin strips,
  `sections` a side, six by default: the outer strip of one half crosses over to the other's
  inner edge), `rope` (`sections` plies twisted round each other, two by default) and `cornrow`
  (three crossing under, raised off the scalp it lies on). `dutch` crosses under instead of over
  (a raised braid; a rope twists the other way).
- **Size and look:** `width` is the braid's width (along a `widthProfile` curve), `frequency`
  how close the crossings are (1 a natural braid, 2 twice as many in the same length). A
  crossing is a share of the width long, so a tapering braid's crossings shrink with it, at any
  scene scale. `flatness` goes from round sections (0) to flat bands (1). The braid faces out of
  the scalp at its root, or (a path leaving along the scalp normal, a ponytail) away from the
  head; `roll` turns its face about the path.
- **Which strands:** those rooted within `region` of a braid's root. They leave the scalp over
  the first `gather` of their length, sweeping over the scalp into the braid (a quarter of its
  width above it) instead of through the head, and over the last `tail` the sections let go and
  the ends fan out. The hair is parted into the sections as it lies: a strand goes into the
  section on its side of the braid, so the sections leave the scalp without crossing each other.
- **Points:** a braided strand gets the points its weave needs (four a crossing, at most 1024),
  however few it came with. A Resample later in the graph treats braided strands by a mode of
  their own, whatever the others' (`braidMode`): `keep` (the default) leaves the weave's points;
  `even` gives each `braidSegments`; `curvature` fewer on their straight runs, about one per
  `braidMaxAngle` they turn (at least `braidMinSegments`, at most `braidSegments`); `length`
  `braidSegments` for the longest braided strand and the rest in proportion. The points it adds lie
  on the smooth curve through the weave (Resample version 2), so the braid stays round.
- **Seeing the weave:** `display` paths shows each braid's path and the center curve of each
  of its sections in place of the hair (a `braidSection` channel tells them apart: -1 the path),
  handy for tuning `frequency`, `width` and the feed; set it back to hair before rendering.
- **Seeing the sections:** **Show Tubes**, the button on the Braid node's header in the Graph
  Editor (Maya, Blender and the app; where a Clump node has Clump Colors), draws the tube each
  section's hair runs in: solid, lit, each section in its own color, in the viewport over the
  hair (the woven hair lies inside its tube; fed and loose hair stay in view). Handy while tuning
  `inflate`, `flatness`, `frequency` and `width`: the tubes follow every
  edit, and a version 2 node's are its pressed tubes: rings square to each section's own course,
  flat where two sections touch. A version 1 node has no `separate` or `inflate` (its panel lists
  them after **Upgrade**). Click it again to hide them. Several Braid nodes can show theirs at once; a node with
  hundreds of braids draws coarser tubes. It is a viewport display only (renders and exports
  never show the tubes) and is saved with the groom (Maya: with the scene). In the app the
  lookdev view steps aside for plain lit strands while tubes show, as it does for the strand
  color modes.
- **Paths output:** the node's second output, `paths`, hands on the paths it braids along as
  guides (the braids input's, evenly resampled, or those it picked for box braids), for nodes
  downstream: a second Braid, a Twist's axes, cards. One curve a braid, along its middle.
- **Sections output:** the fourth output, `sections`, hands on the woven curves themselves: each
  section's center curve as it passes over and under the others (what `display` paths draws
  beside the path), from where the weave starts (past the gather, where its hair has come in: the
  curves run through their sections' hair) and letting go down the tail as the hair does, as guides with `braidId` and
  `braidSection` attributes: clump centers that follow the weave (a Clump with `clumpBy`
  centers), tubes or curves of the braid itself.
- **Shaping the sections (Sculpt Sections):** the Braid node's **Sculpt Sections** button (every
  host's Graph Editor) makes its sections guides you brush, its hair following them: a SculptGuides node
  reads the `sections` output (its strokes are kept as bends of what it is fed, so they stay when
  the braid above changes: the path drawn again, the width, the weave) and a **FollowGuides** node
  right after the Braid carries each section's hair along its own section's change (`rest` the
  sections, `guides` the Sculpt's), the hair still on its way in from the scalp following as it
  comes in (`braidWoven`), the roots staying. The brushes pick the SculptGuides node (Brush This Node's
  Guides); comb a section aside, lift a crossing, bend the tail. The sections are shown and brushed
  where the braid has them, curving paths too. The strokes are kept in the braid path's frame (each
  section point carries its place on the path: `braidPathAt`, `braidPath*`, `braidNormal*`,
  `braidTangent*`), so moving or bending the braid's path carries them along. While they are brushed the button reads **Done
  Sculpting Sections**: it (or Esc in the brush tool) goes back to brushing the guides, the braid's
  path among them, the strokes kept; Sculpt Sections again brushes the same nodes. The sections are not pressed against each other again after a brush: a section pushed into
  another passes through it.
  Each section guide carries its section's tube (the ellipse the weave lays it in: width across its band,
  aspect through it, twist from the guide's frame), so the Tube tool and Show Tubes draw the sections
  while they are brushed, and the **Tube brush** shapes them too: its width, flatness and twist strokes
  are kept in the Sculpt node as factors and turns on top of the tube it is fed (a section made 1.5
  times wider stays so when the braid's width changes), and FollowGuides lays each section's hair
  across its new section (the same place in it), so the hair spreads, flattens and turns with it. A
  section tube is an ellipse, not the pressed outline; edited sections are not pressed again.
- **Braids among root tubes (`join` tube, issue 129):** select tubes in the Tube brush (any level of
  the tube hierarchy, or a root in Select root) and click **Make braid** (also in the Tube brush's
  marking menu; Maya for now, Blender and the app to follow). Each marked tube is braided with every
  tube under it; every other tube's hair stays as its tube shapes it, so plain locks and braids sit
  side by side. The first Make braid adds a Braid node joining by tube right after the Interpolate
  filling the tubes (its `fillTubes` turned on), its `braids` input reading the same Guides node:
  the braid's path is its tube's guide (comb the tube, the braid follows; a braid inside a bigger
  tube moves with it), its hair the strands Interpolate gives to its tube or a tube under it (the
  `tubeBraid` channel), its width `tubeWidth` times the tube's root width. Marks nest: the outermost
  marked tube of a lineage makes the braid, a mark under it waits until it is unbraided. Each braid's
  `braidId` comes from its tube's ID, so marking, adding or deleting other tubes leaves Sculpt
  Sections' strokes on their braids; re-cutting a tube (Subdivide) makes new tubes under it, which
  stay in its braid when it is the one marked. **Unbraid** takes the mark off. The mark is saved with
  the groom's guides. With a braid, the Tube card's level row ends in **Braid**: the braid's sections as a level under its tubes
  (Sculpt Sections on the tube Braid, its nodes made the first time); brush their curves, and with the
  Tube brush their width, flatness and twist; a level button (or Esc in the brush tool) goes back to
  the guides. The `braids_and_tubes` preset is this graph ready to use (two Clumps after the Braid:
  `hairClump` for the plain tubes' hair, `braidClump` for the locks inside the braids' sections).
- **Feed** (`feed`, on for cornrows by default in `add_braid`): strands within `region` of
  anywhere along a path join it, as hair is picked up into cornrows and French braids; each
  strand goes to the nearer braid, so two rows part halfway. A strand is drawn from its root
  along the scalp, swept on as a braider pulls hair into the next crossing: it joins about as far
  along the path as its root lies off it, and on a flat braid (three, four, five, cornrow) at the
  next crossing made from its side, into the outer section there. Every crossing so takes in a
  band of hair from its own side, the look of cornrows and French braids. `feedUntil` (0-1) picks
  up strands along that first share of the path only: past it the braid hangs free, a French
  braid becoming a plain braid off the head (0: only the root region joins); hair that would join
  past it (or in the `tail`) joins the last crossing before. The braid thickens with the hair it
  has picked up (narrow where it starts, its full `width` where it holds all its hair), and each
  strand is fitted to the path: however long it is and wherever it joined, it ends within the
  braid's last stretch (staggered over `tail`).
- **Ponytail braids:** draw the path from the ponytail base and give it a large `region`
  (0.45, say): the hair sweeps over the scalp into the base.
- **Box braids:** no drawn paths: leave the Braid's `braids` input open and it picks its own
  paths among the strands, about `region` apart, and every strand joins the path nearest it (the
  `braids` preset).
- **Channels:** the node writes `braidId` per strand (the path's index in the paths group, or
  for paths of its own a number from the picked strand's ID, so an edit elsewhere renumbers no
  braid; -1 for strands not braided), `braidFlat` (1 for a cornrow, lying on the
  scalp), `braidSection` (the section the strand runs in, -1 when not braided) and, per point,
  `braidTail` (rising down a fanned or tufted end), `braidWoven` (0 on the way in from the
  root, rising to 1 in the braid) and `braidPress` (below); the Cards node uses them to build braid cards (a tube per
  section by default: [game export](game-export.md)).
- **Braid paths are not hair:** the other Guides nodes list the paths group in `exclude`, so
  Interpolate never uses a path as a hair guide.
- **Clumps before the braid** (`clumpChannel`, `clumpId` by default): build clumps as usual,
  small ones first, and put the Braid after them: strands sharing a clump number stay together,
  each clump in the section its roots lie on (the whole clump, never split between two), at one
  spot of it, its strands round that spot as much of the section as its hair takes, times how
  tight the clump came in (its strands' spread halfway along against their roots'): tight clumps
  stay thin locks with gaps between them, loose ones spread. The locks then show inside the
  woven sections, as hair braided from clumped hair does. Empty: each strand
  takes its own spot and earlier clumps blend away. Fed braids (`feed`) place each strand on its
  own still. Larger clumps can follow the Braid as well (a Clump with `regionChannel`
  braidSection, its `strength` mapped by `1 - $braidPress`).
- **Smooth starts and ends** (`gatherSmoothness`, `tailSmoothness`, 0-1): 0, the weave starts
  at full strength where the hair has gathered and stops where the tail begins. More, the
  sections begin as one round bundle and their crossings grow over up to four weave steps (and
  at the other end shrink into one bundle before the tail, which then fans, tufts or goes free
  from it), so there is no hard first or last crossing. Loose hair is the job of the nodes after
  the Braid: a Noise or a Flyaway, masked by `braidWoven` or `braidTail` where wanted.
- **Sections pressed against each other** (Braid version 2: `separate`, `inflate`): each section
  is a tube swept along its own course, its rings square to that course, and the tubes lie against
  each other: flat where one touches another (the surface halfway between the two), round where it
  lies free (the grooves between a braid's strands), never inside another, so no hair of one runs
  through another's. The hair of a section runs along its tube like the tube's own lengthwise
  lines, and the tube's surface is where the section's outermost hair lies. Where two courses
  cross closer than the sections' thickness lets them, they are moved apart in depth first (that
  depth eased in and out over about a weave step, so a tube never bends at a corner where a
  crossing starts or ends), so a section keeps its hair's room all along instead of being pinched
  where it passes under another:
  a ring's area stays within a few percent of the tube's mean at `inflate` 0, within about a tenth
  at 0.5, and dips by up to three tenths at 1, where three sections lie side by side.
  `inflate` (0 to 1 on the slider, 0.5 by default; typed up to 4) is how fat the sections are:
  at 0 their own size, touching only where they would overlap (gaps stay
  where they lie apart); at 1 grown until, pressed, they fill the braid, the grooves shallow (a
  three-strand section's mean radius is 0.148 of the braid's width at 0, 0.166 at 0.5 and 0.174
  at 1); above 1 overdriven: pressed, the fat sections bulge into chunky lobes and squeeze the one
  passing between them. Pressed, the braid stays as wide and as deep as its `width`
  and `flatness` say, whatever `inflate`: the sections grow fat for their spacing, the braid no
  bigger. From Braid version 3 the sections always press, as real ones do; a version 2 node keeps
  its `separate` (how far they are pressed: at 0 plain round tubes, as fat as `inflate` makes
  them, that pass through each other where they cross). Ties, the taper and a fed braid's
  pick-up read the same tubes. The scalp collides with the braid, fed or not: a braid is raised
  only as far as keeps its underside out of the scalp, so one drawn along the scalp lies on it and
  one whose guide is drawn above the scalp or leaves the head stays on its guide (version 1 raised
  a fed braid alone, by its whole underside, all along the pick-up, and let one not fed sink in).
  A guide below the scalp (a simulation let it sink in) counts, down to a braid width: the braid
  comes out all the same. Simulated, the braid follows its simulated guides frame by frame; for
  body colliders (shoulders) give the Simulate node's `collisionOffset` half the braid's width
  (mappable per guide and along it, for braids of other widths or a taper). Version 2 also plaits the four- and five-strand braids as hands do:
  every section runs from one edge of the braid to the other and back, over one section and
  under the next (version 1 takes an outer section two places in a step, through the ones it
  passes); the braid is as wide and as deep as version 1's. It gives the strands of four- and
  five-strand braids and ropes eight points a weave step (the others keep four). A fishtail is
  the exception: its thin strips cross too fast for tubes swept along them (the hair inside a
  strip's turn would fold), so its strips are pressed in the braid's cross-section as before
  (their outlines there, the halves taking turns), and Show Tubes draws its rings in that plane.
  **A Braid node saved before version 2 stays as it was** (version 1: plain sections,
  `separate` and `inflate` do nothing on it) until you click **Upgrade** on the node (in every
  host's Graph Editor, beside the node's name). The shipped braid presets are version 2. What is not solved: hair at a section's rim still turns more than in plain
  tubes where another section comes to lie on it (a three-strand's sharpest turn from point to
  point is about 32 degrees, against 15); along a curving, tapering or fed braid the tubes lie
  a little in each other (a tenth of a section's width or so) where the weave's steps stretch; a fishtail's strip bridges the hollow front of its half
  while it crosses, clear of the other strips for a moment.
- **Ends** (`end`): `fan` (over the last `tail` the sections let go and the ends spread),
  `tuft` (they let go into a gathered tuft, as below a hair tie), `free` (the hair leaves its sections
  for one plain bundle along the path: below) or `bound` (woven right to the
  tip, narrowing: sealed box-braid ends, no tail).
- **Ties, beads, cuffs** (`ties`): that many ties along each braid, the last where the weave ends,
  the rest spread back toward where the braid forms (or `tieSpacing` braid widths apart), each
  `tieLength` braid widths long. The braid tightens inside each (`cinch`) and its hair is held
  within it. The node's third output, `ties`, hands them on as short strands along the braid, as
  wide as it is there: connect it to an Instance node's `along` input (its `strands` input the
  braided hair) with `sizeMode` fitStrand, `fitScale` 1, `tMin` = `tMax` = 0, `fitWidth` on and
  `aspect` 1, and a mesh goes round each tie: the built-in `groomlab:bead`, `groomlab:cuff` and
  `groomlab:hairTie`, or a mesh of your own modelled round a bore of radius 0.5 up +Y from 0 to 1
  (the `braids_beaded` preset).
- **A free end** (`end` free, `release`): past the weave (`tail` is the share of the path it
  leaves) the hair lets go of its sections and runs on along the braid's own path as one plain
  round bundle, a ponytail: the Braid gives it no shape of its own (no fan, no tuft), so the
  nodes after it style it as ordinary hair. `release` (braid widths, 1.5 by default) is how long
  the letting go takes: at 0 the weave stops at once, as under a hair tie; more, and over that
  length the weave flattens out (its crossings no tighter) while each strand moves from its place
  in its section to its place in the bundle. The bundle is as thick as the sections' hair
  together, each section in its own sector of it, so the tail is one body and neighbours stay
  neighbours. It never reaches past the path's end, and a tie (`ties` 1) still sits where the
  weave ends. Every style, fed braids and version 1 nodes take it. With `display` paths the
  section curves run onto the path there; Show Tubes' tubes close onto it at the release's end.
  Letting go bends the hair a little more than a gentle weave does (a rope: about 31 degrees a
  point against 20).
- **Shaping the ends** (`braidTail`): the node writes a per-point channel, 0 within the braid and
  rising to 1 down its tail (free: over the release, 1 in the free tail), so nodes after it can
  work on the ends alone: a Curl whose `radius` is mapped by the expression `$braidTail` curls
  the ends (the `braids_curly_ends` preset), a Clump whose `strength` is mapped by it gathers
  them (the `braids_free_ends` preset), a Noise with `affect` set to `$braidTail` frizzes them.
  (`affect` mixes per point only for nodes that keep the points: for Curl, map its per-point
  `radius` instead.) Read per point, in the viewport's GPU preview as on the CPU: Clump's
  `strength`, Curl's `radius`, Noise's `amplitude`, Width's `width`, Displace's `distance`,
  Blend's `mix`; a Length's `keep` and `fraction`, a Clump's `volumize` and a Noise's `fraction`
  are one value a strand.
- **Recipe: a braid into a ponytail, the ends clumped.** Draw the braid's path to where the
  ponytail should end. On the Braid set `end` to free and `tail` to the share of the path the
  ponytail takes (0.4, say), `ties` to 1 for a hair tie where the weave stops. Add a Clump after
  the Braid, right-click its `strength`, choose Expression and type `$braidTail`, with the
  largest strength as its max: the weave stays as it is and the ponytail gathers into locks. A
  Curl after it with `radius` mapped the same way curls it.
- **Clumps that keep the crossings** (`braidPress`): with the sections pressed (`separate`) the
  node writes a per-point channel, 0 where a strand lies free in its section, rising to 1 where
  it lies against another section's flat facet (most at the section's rim, none in its middle,
  `separate` of it, none on the way in, in a free tail or under a tie). A Clump after the Braid
  pulls hair toward its centers whatever the sections' outlines are, across a contact as well:
  right-click the Clump's `strength`, choose Expression and type `1 - $braidPress` (the largest
  strength as its max) and it clumps where the hair lies free and leaves the contacts as the
  Braid pressed them. Set its `regionChannel` to `braidSection` as well, so each clump gathers one
  section's hair only. The contacts fade in and out over a short stretch, so the clumping changes
  quickly there: a **SmoothChannel** between the Braid and the Clump (`channel` braidPress,
  `length` about a crossing's length) spreads the change along the hair, without kinks.
- **Seams and bulge** (`braidIntersection`, `bulge`, issue 148): the node writes a per-point
  channel, 1 where a strand lies at or inside another section (the seams where the sections meet
  and run into each other), falling to 0 `intersectionFalloff` braid widths from every other
  section (the free bulk of each lobe), none on the way in or down a tail. `bulge` swells the
  sections where that mask is low: round, puffed lobes between tight seams, as a sculpted braid
  (the section tubes too); it is a factor on the section's size with no upper limit (1: twice as
  big at the most). `bulgeOffsetAlong` moves the bulge's center along the braid, in crossings
  (above 0 toward the end, below toward the root); `bulgeOffsetOut` pushes it through the braid's
  thickness, out of the scalp (below 0: toward it), times the section's size. Noise after the Braid: its **Hold at Braid
  Seams** switch, with `seamHold` (how much less at a seam, 1: none) and `seamFalloff` (how far
  from the seams, on the mask), holds its amplitude back at the seams, so a big noise lifts the
  lobes and leaves the seams tight (the same on the GPU preview: its amplitude's per-point values
  held back). Any node reads the mask as `$braidIntersection`.
- **Maps on the braid's guides** (issue 148): a guide map painted on a braid's guide (the
  braids input's, which Interpolate does not blend the hair from) reaches the hair braided along it:
  each braided point takes the map's value where it lies along the braid (a point channel of the
  map's name; its value at the root as a strand channel), so a Noise, Clump or any node reading
  that map works on the braid's hair. Hair in no braid keeps what it had.
- **Along the braid** (issue 148): `frequencyProfile` sets how close the crossings are from start
  to end (0.5 as `frequency` says, 1 twice as many, 0 half); `twist` (degrees) turns the braid
  about its path, spread by `twistProfile`. Layers painted on a braid's guide scale it along its
  length: `braidWidth`, `braidFrequency`, `braidTwist` (a share of `twist`), `braidThickness`
  (darker: flatter) and `braidBulge`; white leaves it as set.
  The braid follows its tube's own width, flatness and twist along it, as the Tube brush painted
  them, against the tube's root, on top of its settings (`tubeFollow`; a Braid made before
  version 3 doesn't until it is upgraded): joined by tube, the marked tube's; joined by region,
  its guide's tube, against an untouched tube (the default width, round, no twist): Fill and the
  Tube brush scale the braid's own width, flatness and twist, and the node's sliders still work on
  top. A guide a region braid grows along draws its tube as the braid is (the
  braid's width, flatness and turn along it: GroomSession::braidParentTubes), so with the Tube
  tool its tube shows the braid, and brushing it reshapes the braid.


## Buns

**Add > Bun...** (every host) makes buns of the hair: each guide of the `buns` group (Maya: each
selected curve joins it) places one, its root where the bun sits and its way out of the scalp the
way the bun stands; draw them from the scalp with the Draw tool. It adds a **Bun** node reading that
group and a **Braid** after the Interpolate whose paths are the Bun's: the Braid gathers the hair
into each bun's stem (every strand into the nearest bun, so several make bantu knots: `region` on
the Braid says how far a bun reaches) and plaits (`three`) or twists (`rope`: a twist bun) it along
the coil, its end bound, the hair's length fitted to the path. By script:

```python
groomlab.add_bun(groom, ["bunCurve1"], style="rope", shape="coil")
```

- **The path** (the Bun node, one a guide): up the bun's middle `lift` (the stem the hair is
  gathered into, a ponytail's base), then `turns` times round it: `coil` (wound round the stem at
  `radius`, each turn `rise` higher, the last `shrink` as wide as the first: a wrapped bun, a top
  knot) or `flat` (a snail spiral out to `radius`, lying low). `tuck` turns the end in under the
  coil toward the middle; `clockwise` and `startAngle` say which way and from where it winds
  (0: world forward turned onto the bun's axis, smoothly as the axis turns; a top knot starts at the
  front);
  `axis` `normal` stands the bun out of the scalp whatever way its guide points. `radius`,
  `turns`, `rise`, `lift` and `startAngle` are mappable, read at each bun's root.
- **The braid** is the Braid node's: its width, style, frequency, ties and the rest. Keep `rise`
  about the braid's width so the turns sit on each other. Sculpt Sections works on it like any
  braid.

## Scales

Scales (dragons, reptiles, pangolins) are rigid plates, not hair, and the strands lay them out:
Scatter, Flow, Bend and maps decide where each scale sits and which way it points, its HairColor
its color. Every grooming tool works on them unchanged. The `Scales` node (Look) holds everything
else about them: it puts one scale at each strand's root, sized by its own `Length` and `breadth`.
The preset `dragon_scales` is the whole chain, `scales_from_guides` and `scales_from_flow` point
them by guides and by flow arrows, `swept_spikes` bends them along the strands, `voronoi_scales`
fits cells together. The plate presets start regular, every variation at 0 (roots evenly spread, no
random size, spin, roll, stack or color, no offset), for you to add.

- **Shape:** `plates` (the default: a plate mesh at each root along its strand, overlapping like
  roof tiles; the rest of this list) or `voronoi` (cells fitted tight round each root: Voronoi
  scales below).
- **Placement:** at the root, its **+Y** along the strand's direction laid onto the skin, **+Z**
  the skin's normal, X across. `sizeBy` `node` (the default) sizes each plate by the node:
  `plateLength` (Length) along and `breadth` across, scene units, both mappable; `sizeBy`
  `strands` (Scales nodes saved before version 2) takes the strand's rest length (steady while
  strands stretch) and its root width instead, so a Width, Transform or guides upstream size them
  (without widths the breadth is `aspect` of the length). `size` (mappable) scales both. `scaleRandom` varies the size, `spinRandom` turns each about
  the normal (1: half a turn either way). `offset` is the height above the skin. One scale per
  strand. `lift`, `tile`, `stack`, `maxTilt`, `offset`, `scaleRandom` and `spinRandom` are mappable, read at
  each scale's strand.
- **Which way:** `aim` `tip` (the default) points each scale along its strand's chord, root to
  tip: where a strand as long as its plate puts the plate's tip, and steady under the noise and
  curl strands pick up toward their tips. `aim` `root` takes the strand's direction near its root
  (to the point a tenth of its length along, at least its first segment), for strands that curl
  back over their root.
- **Follow the strand:** `follow` `skin` (the default) lays each plate flat on the skin;
  `follow` `strand` bends it along its strand's curve: the base on the skin, then (blended in over
  the first quarter of the plate) every vertex about the strand's path at its distance along the
  plate, the plate's width axis carried along the strand without twist, its thickness kept, past
  the strand's tip straight on. Swept scales, spikes and quills bend with the guides, Flow's lift
  or a Curl; `conform` still keeps every vertex above the skin, and `follow` `strand` always aims
  by the root. A scale following its strand is kept per scale until its strand moves.
- **Prototypes:** the built-in plates need no scene mesh: `groomlab:scale` (keeled and pointed,
  slightly domed, bevelled), `groomlab:scaleRound` (a rounded tip, no keel) and
  `groomlab:scaleShield` (broad and blunt, the belly's): each one closed piece of quads for
  subdivision (`scalePlate`), the top and the underside alike: loops round the outline (from the
  rim's middle, a crease loop at each edge and a support loop holding it) and a 4 x 4 grid filling
  the middle. Or a mesh of your own (Prototype from
  Selection): model it 1 unit long up **+Y** from its base at the origin, 1 unit wide along X,
  lying on the XY plane with its top up **+Z**. Its base is its lowest +Y and its underside its
  lowest +Z, wherever the origin is: a mesh modelled about the origin lies as one modelled from
  it. Several names are variants (above): the preset
  takes the keeled plate on the back and the shield on the belly by a map of the normal.
- **Each prototype's share:** with several prototypes the node shows a slider for each,
  labelled by its name (`share1`, `share2`... up to eight; a ninth and later count as 100%). Each
  scale picks a prototype with odds as its share is of all of theirs: 100%, 50%, 50% gives the
  first half the scales. They are mappable: paint a share higher where that plate should be more
  common, 0 where it should not be at all. All the same, the picks are as without them. With
  `variantBy` `map`, the `variant` value picks within the shares (0-1 across them, each as wide as
  its share).
- **Overlap like roof tiles:** density and the strands' length make the overlap; `lift` tilts
  each scale up about its base by that many degrees; `tile` (1 by default, 0 in the presets)
  tilts it further, so its tip rises by its own plate height over the next scale's base: the
  typical plate's height (the median of the groom's), so every scale turns by the same angle,
  narrow or broad (a scale's height follows its breadth). `stack` raises each by a random fraction of its plate's
  height, so overlapping scales never share a depth (no z-fighting). Overlapping scales on the
  skin stack as shingles: the one upstream along the flow lies on top and turns about the line
  across its root, its tip up over those under it (at most `maxTilt` degrees, 35 by default; never
  rolled to a side, so the rows stay even). Broad scales crowded side by side climb over one
  another, each tipped further than the one under it, up to that limit: a lower `maxTilt` (a few
  degrees) holds them all at an even angle, cutting into their neighbours where they overlap
  instead; 0 lays them flat at `tile`'s angle. `lift` is added after that, about the same line: every scale
  turns up by the same angle over how it rests, whatever its size or the size of the one under
  it. A root never leaves the skin: where no
  tilt clears the scales under it (roots nearer together than the plates are thick over that tilt,
  side by side or crowded), it cuts into them a little at its root, mostly under the scales over
  it, rather than floating over them.
- **Conform:** `conform` (on) bends each scale onto the skin: every vertex laid onto the skin
  under it along the normal, at its height above the skin plus the offset. The skin under a scale
  is smoothed first (a curved surface fitted under its footprint), so a scale bends with the
  body's curve but not with each crease and vein of a sculpted skin. It is pushed out where a
  fold would leave it inside, through the skin's signed distance field (the one Collide uses).
  The bent scales are kept per scale and bent again only when their strand, the skin or the
  prototype changed (about 0.75 s for 50,000 scales of ~100 vertices on 24 threads; a rebuild
  that keeps them all, 0.14 s).
- **Shader data:** each scale carries its strand's color along it (base to tip: a darker tip
  from HairColor's `tipStrength`), a random ID, the scalp's uv at its root (a place along the body)
  and its variant. Arnold gets them as user data on the scales' polymesh: `scaleColor` (per
  vertex), `scaleRootColor`, `scaleId` (0-1), `scaleUV` and `scaleVariant` (per face), for any
  surface shader (an `aiUserDataColor` reading `scaleColor` into an `aiStandardSurface`'s base
  color). `material` names the shading group they render with; empty, a mesh prototype's own,
  and the built-in plates a `standard_surface` reading `scaleColor`.
- **Strands:** they only lay the scales out, so neither the viewport nor Arnold shows them
  (`showStrands` on: both do).
- **Voronoi scales:** `shape` `voronoi` makes non-directional cells fitted to their neighbours
  (a lizard's head, a crocodile's back): each strand's root is a cell's site, and the cells tile
  the skin (a power diagram on each site's tangent plane, against its 24 nearest sites) with `gap`
  between them (a share of the distance between neighbours). `size` (mappable) is the spacing the
  cells ask for, times the scattered strands' (2: a quarter as many cells, each larger; 0.5: four
  times as many): the sites are a blue-noise sample about the strands' roots, so cells grow and
  shrink everywhere a size or its map says, still fitted to their neighbours. Cells stay inside the
  skin's open edges (cut along them, half a gap in). With `respectParts` (on by default) drawn
  parts are borders too, and the cells arrange themselves round them: no part ever cuts a cell.
  Each part is sampled along its length about a cell apart, with a disc about each sample; where
  two neighbouring discs cross sit a pair of cells, one either side, mirrored across the part, so
  the part is the edge the two share, and each sample is a corner where the pairs meet. At an
  open end one more cell sits straight on past it, so the end is a corner where three cells meet:
  no cell cut, no slit, no hole round the end. No other cell's site lies in a disc, so no other
  cell reaches the part (a Voronoi diagram conforming to the parts). Where parts come closer than
  a cell, the cells along them get smaller to fit between (one cell where two parts' cells would
  sit on each other); where a part bends tightly it is sampled closer. `relax` evens the rest
  round them. A cell along a part reaches as far as any cell its size where nothing else bounds
  it (to the skin's edge, into an open space), though it is only a step wide along the part. Parts
  drawn to meet end to end (their ends within most of a cell) are one line, the cells passing the
  meeting as anywhere along it. A part drawn round to its start is a closed loop. A part ending on
  another's side (a line drawn to a loop, a T) ends exactly on it, and the place is a corner of
  both: the cells round it are spread evenly between the parts, whole cells, each part still on
  cells' edges. A part's steps are shorter where it bends tightly, so it keeps to the cells' edges
  round a small loop. Scraps the
  skin's edge would cut a cell to get no plate.
  `partsGap` (mappable: paint it to open or close the gap along a part) is the gap at a part, a share of the distance between the cells across it as `gap` is
  between neighbours (0: the two rows meet on the part). With `partsGapUniform` (Uniform Gap, on
  by default) the gap is one width all along a part, whatever the cells' sizes there: a share of the
  cells' typical spacing, each side off the part by half of it; off, it is a share of the distance
  between the two cells across it, so wider where the cells are larger. `cellType` `classic` (straight edges),
  `stretched` (`stretch` times as long along the flow as across) or `organic` (edges wavering by
  `wobble`, both sides of an edge alike, so the cells still fit); `relax` evens them out toward a
  honeycomb (up to 8 Lloyd steps). Each cell is a closed plate: its outline with `smoothCorners` rounded
  (0 sharp to 1 round all the way; edges much shorter than the cell merge into a corner first), a
  wall `thickness` high (over the cell's radius), a top domed by `bulge` (0 by default: flat; its
  outline evenly spaced, its rings rounding off toward a patch of quads at the peak, so no crease
  runs up from a corner; the patch's corners at the cell's own; the rings scaled about a middle that
  sees the whole outline, so they never cross it or each other, even in a cell bent round a part;
  rings between the bevel and the patch on a flat top too; the loops from the dome's edge to its
  peak spread evenly up its slope, so a dome bulging high keeps its density to the tip, its rings
  running on up and the patch shrinking to its apex; the bevel's band cut as often), then a
  `bevel` cut into the top's edge (0: a sharp edge, sharp normals; above 0 the edge's normals
  soften with it), a wall with loops round it evenly (at least one, more as `thickness` grows),
  and with a bulge the whole scale tilted down the flow about its foot by `bulgeLean` (0 upright, 1
  80 degrees: nearly lying on the skin, still rooted where it stands; the strands' direction at
  their roots: flow arrows, guides, a Bend after the Flow node; a strand a part or a Bend curls
  away further out does not turn its cell), an underside with a loop inset just inside its edge (holding the edge where it
  meets the skin), laid onto the skin vertex by vertex; colors run from the
  strand's root color in the middle to its tip color at the rim. `gap`, `thickness`,
  `smoothCorners`, `bulge`, `bulgeLean`, `bevel` and `size` are mappable. **Symmetry:** with `symmetry` on, the cells on the
  negative side of `symmetryAxis` mirror those on its positive side (about the plane through the
  origin); along the plane `centerLine` of the cells sit on it, the rest pair across it (1: the line
  is one row of single cells sitting on it, at any size: every cell near enough to reach the plane
  sits on it, any gap left in the row is filled, and pairs stay a spacing or more off it, so no pair
  meets or nearly meets across it); `symmetryAffect` (mappable, paintable) is where the symmetry
  holds (0: random cells there). The cells' mesh is made again only when a cell, the skin or the
  strands' colors change (about 0.1 s per 1,000 cells).
  `uvUp` (UV Up, a world direction, +Y by default; Blender's +Z) is the way each plate's UVs keep
  up (seen from outside its top): its shells upright as the scales stand, a tall dome's seam on
  its side facing the other way (To Mesh's UVs, Keep and as laid out). That seam is one straight
  line from the rim up to the peak: the outline's sides are even, so a spoke runs straight through
  the peak's patch, and the cut follows the spoke facing down most. The back shell (the underside)
  always lies within the front's outline: its middle at the front's deepest place, shrunk where it
  must be (never grown). **Maya's own unfold:** Mesh in Scene and Export Mesh first unfold each
  plate's shells with Maya's Unfold3D (`groomLabUnfoldPlates`), each laid back onto the core's
  layout (turned and moved onto it, one texel density, the back within the front) before the
  plates are laid out in tiles; kept per plate while Maya runs (only new plates unfold again), so
  the live mesh and the exports use them. The app keeps the core's unfold; Blender is to use its
  own unwrap the same way (`plate_uvs.h`: `finishPlateUvs`, `storePlateUvs`).
- **Viewport:** the scales draw as lit meshes in their own colors (DirectX 11 and OpenGL).
  `preview` `auto` draws flat quads instead past the instances' two-million-triangle budget,
  `quads` always (fast while grooming); renders always take the meshes.
- **Motion blur:** on a deforming body (with a rest mesh) the scales' mesh gets a key of points
  and normals per motion step, in the MtoA translator and the procedural.
- **Exports:** the core's `ScaleMesh` (`engine/core/include/groomlab/scales.h`, Python
  `groomlab_core.build_scale_mesh`) holds every scale's frame, its bent mesh and its data, and
  every export reads it:
  - **Alembic** (`export_alembic`, `scales="mesh"` by default): `<groom>/scales/scalesShape`, an
    animated polymesh, normals and uvs per corner, arbitrary params `scaleColor` (per vertex),
    `scaleRootColor`, `scaleId`, `scaleUV`, `scaleVariant` (per face).
  - **USD** (`export_usd`, `scales="mesh" | "instancer" | "both" | "none"`): a `Mesh` with the
    same primvars, and/or a `PointInstancer` (`scaleInstances`) of the plates (written as meshes
    inside it) with each scale's tilted frame as position, orientation and scale and the data as
    per-instance primvars (`scaleRootColor`, `scaleId`, `scaleUV`, `scaleVariant`). Unreal 5's
    USD Importer turns it into instanced static meshes. An instancer loses the bend onto the skin:
    the mesh is the exact export. The whole USD layer is a versioned layout
    (`web/content/docs/usd-layout.mdx`, held by `tests/engine/core/test_usd_layout.cpp`).
  - **FBX** (`export_scales`, Export > Scales Mesh): a static mesh for Unreal (uv sets map1,
    scaleUV, scaleData; color sets scaleColor, scaleRootColor), from `scale_mesh(groom)`, which
    also leaves the mesh in the scene to skin; `export_unreal_groom` writes it beside the groom.
  - **Baked skin maps** (`bake_scale_maps`, Utilities > Bake Scale Maps, `groomlab-cli
    bake-scales`): tangent-space normal, 16-bit height and color (with coverage) on the body's
    uvs, 16 to 8192 texels, a tile each for UDIM uvs (`engine/core/include/groomlab/scale_maps.h`).
  - **Groom files** keep the Scales and Instance nodes' own meshes (`"prototypes"`), so the procedural and
    `groomlab-cli` build custom plates without the scene.

### Placing scales by hand

The Scales node's last section, **Manual Placement** (after Advanced, plates only), places scales
one at a time beside the scattered ones (`engine/core/include/groomlab/scale_placement.h`):

- **Meshes** (`placeMeshes`): the meshes the tool lays down (several separated by commas; **Selected**
  fills it from the scene). Empty: the node's own prototype(s), each placed scale picking one as the
  scattered scales do (variantBy, the node's shares).
- **Order** (`placeOrder`) with two meshes or more: **Cycle** (the default) gives each scale placed
  the list's next mesh, round the list; **Randomize** picks one at random, weighed by its **Share**
  (`placeShare1`..`placeShare8`, not paintable, shown with Randomize).
- **Tilt** (`placeTilt`, degrees): added to the node's Lift for the placed scales alone, turning their
  tips further up.

A placed scale is planted among the scattered ones: those rooted within half its breadth of its base
make room for it (they are left out), and it lies where they were, at the angle the scattered scales
around it take (plus Tilt). The scattered scales stack exactly as they do without it, so none of
them moves for it: those up the flow still lie over its base, those down the flow under it.

- **Place Scales** turns the tool on: a crosshair over the skin. Press where the scale's base goes:
  it points down the screen from there. Drag right or left: the run across the screen is its length;
  going up or down turns it about its base (half a degree a pixel, up counter-clockwise). A click
  without a drag places another as the last drag made it. Ctrl+click removes the placed scale
  nearest the click; Ctrl+drag paints over placed scales (marked red) and removes them all on
  release. Each stroke is one undo step, drawn at once; Esc or another tool ends it. In Maya, Blender
  and the app alike (the core's placing tool; the app's in its brush mode, Blender's a modal tool
  over the 3D view, where right-click also ends it).
- **Clear Placed Scales** removes them all (Maya, Blender and the app).

Each placed scale keeps its root on the scalp, its turn, its length and its mesh in the node's
`placed` param (a stored param: saved with the graph and the groom file, no row in the panel). It
is as long as it was drawn (not times `size`), its breadth in the node's proportions (`breadth`
over `plateLength`, or `aspect` with sizeBy strands), and it reads the node's lift, tile, stack,
maxTilt and offset at its root; it stacks with the scattered scales. On a scalp of another
topology (a render subdivided differently) each is rooted at the point nearest where it was placed.

## Feathers

Feathers are grown, not modelled (as in Yeti): every strand fed to a **Propagate** node is a
**shaft**, and barbs grow off it. Barbs are ordinary strands, so the nodes after Propagate (Noise,
Curl, Width, HairColor, Clump, Cards...) shape and color them like hair.

- **Shafts from a scatter or from guides.** Any strands are shafts: a Scatter shaped by guides
  through Interpolate (feathers lie the way the guides are combed), or guides placed by hand (a
  Guides node, one feather per guide; Propagate takes guides as they are). Brush, comb and
  shape the shafts like any hair before Propagate.
- **The design.** Barbs grow from `start` to `end` along each shaft, `count` a side
  (`sides`: both, left, right, or `around`: twice the count spiralling round the shaft, for down
  and plumes), `segments` each. Each is `length` times `lengthProfile` long (the ramp along the
  shaft, root to tip, is the vane's outline; `asymmetry` makes the left vane shorter and the
  right longer, as in flight feathers), leans `angle` degrees from the shaft (times
  `angleProfile`), bends `curl` degrees within the vane over its length (times `curlProfile`,
  positive toward the tip), rises `lift` degrees out of the vane at the shaft and bends
  `droop` degrees down over its length (a cupped vane). `splits` gathers neighbouring barbs into
  about that many groups per vane (cut at random), the barbs near each cut gathering at their tips
  `splitAmount` of the way to the barb half a usual group in from it (in a group no longer than
  usual, its middle barb): the gaps of a ruffled feather, while a long group's barbs between keep
  the way the flow lines and angle give them. `lengthRandom` and `angleRandom` vary each barb (seeded by its
  ID); `width` sets the barbs' width (0: the shaft's where the barb grows); `keepShaft` keeps
  the shafts in the output.
- **A drawn shape** (`shape`, issue 178: what the Feather Designer edits). `lengthProfile` is how
  long each barb is, not where the vane's edge falls: once `angle` and `curl` bend a barb its tip
  lands elsewhere. A shape is the feather drawn flat instead, in shaft lengths (`along` the shaft
  from its root, `out` from it), so it scales with every shaft it grows on
  (`engine/core/include/groomlab/feather_shape.h`, as text:
  `{"left": [[along, out], ...], "right": [...], "flow": [{"side": 1, "points": [...]}], "notches": [{"side": -1, "at": 0.4, "width": 0.04}], "down": 0.2}`):
  - **Outlines** (`left`, `right`): each vane's edge, a smooth curve through its points, from
    where it leaves the shaft (where the vane's barbs begin) to where it ends (past the shaft's tip
    or back on it). Each barb is exactly as long as puts its tip, curled and drooped as designed,
    on its vane's outline laid flat (a barb keeps its shape at any length, so the length is where
    a ray from its root, its tip's way, crosses the outline). A side without an outline takes the
    other's; barbs `around` take the right's. `lengthRandom` still varies them.
  - **Flow lines** (`flow`): barbs drawn on a vane from the shaft out (the smooth curve through
    their points, `featherFlowCurve`). A barb leaving the shaft where a line does runs along it,
    turning as the line turns along its length, and on straight past its end to the outline. The
    lines bend the params' `angle` and `curl` (with their profiles) rather than replace them: a
    line sets the barbs where it leaves the shaft; between two lines the params are moved by what
    each moves them, blended linearly; past the first and the last, moved as much as the nearest
    line moves them, so one line turns the whole vane as it turns the barbs near it, and they keep
    changing root to tip as the params have them. A vane without lines takes the other's. No
    lines: `angle` and `curl` as ever.
  - **Notches** (`notches`): places on a vane's outline (0 its start .. 1 its end, by arc
    length) where it parts as a V: the barbs whose tips reach the outline near one turn away
    from it about their roots, their tips staying on the outline, leaving a gap of `width` (a
    share of the outline's length, 0.04 when left out; 0 closed) that closes over three
    widths either side. The barbs near it also gather at their tips away from it, toward the
    barb half a usual split in on their side (as a random split's cut does; a usual split of
    `splits`, or of 4 without), by `splitAmount` times how open it is: in step with its width
    up to 0.05, fully from there, so the V opens smoothly as the width grows. The barbs on
    either side fall into different splits (`clumpId`); random `splits` gather by their own
    cuts alone.
  - **Down** (`down`): the down zone runs from the vane's start up to there along the shaft; down
    barbs are `downLength` times the vane's barb there.
  With a shape, `start`, `end`, `length`, `lengthProfile`, `asymmetry` and `down` are its own and
  not read. Empty (the default): the params shape the feather, as before.
- **Feathers in motion.** Motion on the shafts before Propagate (Wind, Jiggle, a Simulate on
  the guides they follow) moves whole feathers: the barbs grow along the moved shafts every
  frame. Wind or Jiggle after Propagate is the barbs' own flutter: each barb turns about its
  root on the shaft and the shafts hold still, as their rachis tubes do. Use both for a feather
  that sways and flutters.
- **A down zone.** `down` (0: none) turns the shaft's base, from `start` up to `down` along it,
  into down (an afterfeather: plumulaceous barbs): `downCount` barbs a side (around: twice),
  `downLength` times the vane's length there, `downSegments` segments, curling `downCurl` degrees
  over their length (each between 0.6 and 1.4 times it) and kinked `downFrizz` degrees at every
  segment in and out of the vane, more varied in length and angle than the vane's; the vane's
  barbs then run from `down` to `end`. Down barbs gather into no split (`clumpId`: one of their
  own per vane) and carry `isDown` 1 (the channel exists only with a down zone), which
  FeatherColor's `downColor` reads. Without one the feathers are as before, to the bit.
- **The vane plane.** Barbs spread in the plane of the shaft and the scalp's tangent across it
  at the shaft's root, so feathers lie flat on the body; the plane follows a curving shaft
  (parallel transport). A shaft standing straight along the normal faces world up (+Y, else +Z);
  a curve rooted nowhere faces away from the way it bends.
- **What a barb carries.** An ID hashed from its shaft's ID, side and place (unique, the same
  every run), its shaft's root (so textures, color sets and painted maps read at the root sample
  the feather's base: one color per feather), its shaft's channels (HairColor's colors,
  `guideInfluence`, painted guide maps...; point channels at the point it grows from), and
  `featherId` (a number from the shaft's ID: an edit elsewhere renumbers no feather), `shaftU` (0 root .. 1 tip along the
  shaft), `side` (-1 left, +1 right, 0 around), `barbIndex` (its place along its side),
  `isShaft` (1 on the shafts, 0 on barbs: mask them with an attribute map) and `clumpId` (its
  vane, or its split, numbered from the shaft's ID too: HairColor's `clumpShare` varies color per vane; Cards makes a card per feather, see
  Feather cards), and its place in the feather laid flat (**vane space**, `color_patterns.h`):
  `vaneU` where it leaves the shaft and `vaneTipU`, `vaneTipV` where its tip reaches, u along the
  shaft (0 its root .. 1 the feather's farthest reach toward its tip), v out from it (0 on it ..
  1 the vane's widest reach, either side), as designed (curl and droop included, before splits,
  Noise and the rest move it); a point between sits at its place along the barb. A shaft runs
  up the middle (v 0). FeatherColor's patterns are drawn there. And the vane's normal where
  it grows (`vaneNormalX/Y/Z`), which the hosts take as a feather's strands' normal (their
  shading frames, the iridescence's angle) rather than the scalp's under the root.
  With a `groupId` above 0, every strand the node makes gets that `groupId` (the groom group
  engines split by; `groupName` names it), as `add_feathers` sets per design.
- **The rachis.** `shaftWidth` (0: none) makes each shaft a tube of that width at the root, times
  `shaftWidthProfile` along it (tapering to a quarter by default, never under 5%), with
  `shaftSides` sides (6; 2: a flat ribbon in the vane plane) and a ring at every shaft point, or
  `shaftSegments` segments evenly along the smooth curve through the shaft's points (0: off), so
  a shaft of few points still makes a round rachis: geometry to skin into the
  character for game engines ([Feathers in Unreal](game-export.md#feathers-in-unreal-the-meerkat-eagle-workflow)). With a rachis the barbs start on its
  surface instead of its center line (`rootOnShaft`, on): each barb moves, as designed, to where
  its first segment leaves the tube, so the closest triangle to its root is its own rachis's.
  The feather presets give their designs a rachis width (exposed as `shaftWidth`).
- **Nodes after Propagate.** Shaping nodes (Noise, Curl, Bend, Smooth, Length, Width,
  Resample, Collide, Flyaway, Cull, HairColor, Bands, FeatherColor, Merge, Cards) work on barbs as on any strand; a
  barb's root is where it grows from the shaft (Length cuts, Bend turns and Collide walks from
  there). **Clump** clumps barbs within their own vane: picking its own centers it shares its
  `count` over the vanes, or by `size` puts as many on each vane as fit that far apart along it
  (at least one center each, spread along the vane by barb index), and
  pulls each barb toward the nearest center of its vane (the centers carry `featherId` and
  `side`), never across the shaft; shafts do not clump. Merge numbers b's feathers
  (`featherId`) after a's (from the next block of 2^22), as it does clumps. Nodes that find neighbours by root position
  (BlendNeighbors, Tangle, Braid's region, Interpolate) see every barb of a feather at its
  shaft's root: use them on the shafts, before Propagate.
- **Preview.** The viewport's point budget thins barbs by ID when needed (the render has them
  all); Scatter's preview density thins whole feathers.

| Operator | What it does | Main parameters |
| --- | --- | --- |
| `Propagate` | Grows barbs off every strand or guide it is fed (the shafts): feathers, ferns, plumes. Outputs strands: the shafts (`keepShaft`) and their barbs, with vane space; a down zone at the base | `sides`, `count`, `start`, `end` (both mappable, per shaft), `segments`, `length` (mappable, per shaft), `lengthProfile` (ramp), `asymmetry`, `angle` (both mappable, per shaft), `angleProfile`, `curl` (mappable, per shaft), `curlProfile`, `lift`, `droop`, `shape` (a drawn feather: outlines, flow lines, notches, down), `morphDesigns` (other designs' vanes it morphs toward on a transition: shape and plumage), `splits`, `splitAmount`, `lengthRandom`, `angleRandom`, `down` (all mappable, per shaft), `downCount`, `downLength`, `downCurl`, `downFrizz` (all mappable, per shaft), `downSegments`, `width` (mappable, per shaft), `keepShaft`, `shaftWidth` (mappable, per shaft), `shaftWidthProfile` (ramp), `shaftSides`, `shaftSegments`, `rootOnShaft`, `groupId`, `groupName`, `seed` |
| `Plume` | Lays feathers (Propagate's output, by `featherId`) over one another and off the body (Yeti's Plume): ranks them (`rankBy` `rootDistance` along `direction`, or with none each neighbouring pair against its own mean direction, `length`, `channel` or `random`; `invert`) and turns each up about its root, lowest first, until it lies `offset` above every lower feather under it (each a height map of its vane) and `bodyOffset` above the scalp and the `collider` input. `stiffness` 1 rigid, lower bends; roots stay on the skin; deterministic on any thread count; full evaluation | `offset` (mappable, per feather: the gap kept over it), `bodyOffset` (mappable, per feather), `rankBy`, `direction`, `rankChannel`, `invert`, `iterations`, `stiffness`, `maxAngle`, `depth` (all mappable, per feather: its shaft's), `strength` (mappable, per feather), `seed` |
| `Split` | Routes each strand (or guide: guides in, guides out) to one of four outputs `a`, `b`, `c`, `d`, by their weights' shares: in `random` mode by strand ID (stable: a thinner preview keeps each strand's output), in `map` mode by `select`, a 0-1 value per strand (a painted map, a channel) that picks the share it falls in (weights 1 1 0 0: under 0.5 to a, the rest to b). Every strand goes to exactly one output. Several feather designs on one set of shafts, or any look split by a map | `mode`, `weightA`-`weightD` (mappable: each strand's shares where it is), `select` (mappable), `seed` |

**Grow Feathers and Feather Design nodes (design IDs, issue 178).** Each design is a **Feather
Design** node: a Compound whose definition is marked `{"featherDesign": 1}` (`kFeatherDesignMark`;
its inner graph Input `shafts` -> the parts of the feather). It takes no input and gives its params
(exposed values included) as one `FeatherDesign` value: a port type of its own, so it wires only
into a **Grow Feathers** node's design inputs (`design1`, `design2`... as many as its `designs`).
The input a design is wired into is its ID: every shaft grows the design whose ID it carries
(`featherDesign`), however many designs there are. Grow Feathers picks each shaft's design (as
PickDesign does: `pickDesigns`), then grows each design wired in on its own shafts through a
Compound the core writes (`feather_designs.h` `featherGrowParams`, kept between evaluations so only
what changed runs again):

`shafts` (Input) -> `keep_<design>` (**KeepDesign**) -> `<design>` (the design's parts, unmarked)
-> `merge`, `merge2`... -> the output.

- **PickDesign** writes `featherDesign` on every shaft: `pickBy` `random` (by shaft ID, by the
  `designs` shares, `id:share` each: `1:3 2:1`), `map` (`select`, a 0-1 value per shaft, falls
  among the shares), `maps` (one map a design, `map<id>`, the designs layers in their order, the last on top:
  each covers the ones under it as far as its map is white, the first, the base, 1 everywhere
  and the others 0 until painted; each shaft grows the design that covers the most there, none
  where no layer covers it; the shares not read) or `channel` (the ID a channel of the shafts holds, rounded: a guide
  attribute, a painted value). Grow Feathers has `pickBy`, `select`, `channel`, `blend`, `shapeBlend`, `plumageBlend`,
  `shadingBlend`, `seed`, and for each design input its share `share<id>` (`random`, `map`) and
  map `map<id>` (`maps`: 1 for the first, 0 for the others; mappable, a Map node wired in; the
  designer's edits move a design's share and Map node with it).
  **Painting a design** (the Feather Designer's **Paint where it grows**: every host's Paint on a
  setting, the editor's `paintParam` with a Map node): its map (`<design>Map`) made as the design
  shows now (white for the base, black for the others: a param at 0 starts black,
  `paramNumberOf`), a Map node of it wired into `map<id>` (the param then 1: the map alone says
  where it grows) and the node set to `pickBy` `maps`. A stroke on a design's gray vertex map
  lowers the maps of the designs after it by each dab's own weight (`featherDesignCovers`;
  BrushTool's covers, previewed live through `StrokeHost::previewCoverMaps`), so the design shows
  through them; Ctrl (painting it away) and smoothing leave them be. An exposed param's
  showWhen holds on the compound too when the param it reads is exposed (any compound).
- **Transitions** (`blend`, 0-1, in `map`, `maps` and `channel` modes). In `maps` mode, where
  two designs meet (any two: 1 and 3 with 2 painted nowhere), `blend` 1 makes the whole
  overlap a transition (as far across as the other covers of the two) and less narrows it
  to around where both cover as much; where three meet, the two that cover the most blend; where
  a layer fades over nothing, its feathers thin out. With `blend` 0 each border between
  two designs is sharp. With more, the border widens into a zone `blend` of `select` wide (at most
  half of each design's share on either side; in `channel` mode around each half-way value, so a
  painted 1.5 is halfway from design 1 to 2): across it the shafts mix the two designs (the farther
  across, the more of them the next one's, by shaft ID) and each feather morphs toward the other
  design as far as it is across, three parts each by its own amount (0-1, 0 off): `shapeBlend`
  (its drawn shape), `plumageBlend` (its vane's grow params) and `shadingBlend` (its color nodes'
  channels). PickDesign writes the other design (`featherMorphTo`) and each part's amount
  (`featherMorphShape`, `featherMorphPlumage`, `featherMorphShading`, 0-1) on each shaft, only with
  a blend and that part's amount above 0. Each design's vane holds the other designs' vanes as they
  grow them (`morphDesigns` on its Propagate, `{id: Propagate params}`, exposed values put in;
  written by the core, never read back as the design's own):
  - **Shape** (two drawn designs): `featherShapeBlend(own, other, featherMorphShape)`: outlines
    resampled and mixed, notches fading in and out, down mixed, the own flow lines bent part way
    toward the other's.
  - **Plumage**: the per-shaft numbers (start, end, asymmetry, curl, lift, droop, splits, the
    randoms, the down's), barb length and angle, their profiles along the shaft, and the barb and
    down counts (rounded) mixed `featherMorphPlumage` of the way. Nodes after the vane in the
    design (a ruffle's Noise, Curl, Width) stay the design's own.
  - **Shading**: after the designs' Merges, for each design with color nodes (category color:
    HairColor, Bands, FeatherColor, RenderData) three nodes: `toward_<design>` (KeepDesign `keep`
    shading: the strands whose shading morphs toward it, the channels any design's color nodes
    write taken off), `look_<design>` (the design's Compound with every node that grows or shapes
    strands spliced out, its color nodes left) and `shade_<design>` (**BlendShading**: each of
    those strands mixed `featherMorphShading` of the way toward its own, by ID, in the look; a
    side without a look gets the default one, as a Merge gives it). A design without color nodes
    has no look of its own: the feathers morphing toward it keep theirs.
- **KeepDesign** passes on the shafts of design `id` alone.
- A design's ID stays when others are added or taken away (`nextFeatherDesignId`: one above the
  highest). Its barbs carry it (Propagate copies the shaft's channels), so nodes after can tell the
  designs apart (`$featherDesign`); Merge numbers each design's feathers on from the last's.

| Operator | What it does | Main parameters |
| --- | --- | --- |
| `PickDesign` | Gives every shaft the design it grows (`featherDesign`), and with a `blend` the design it morphs toward and how far (`featherMorphTo`, `featherMorphShape`, `featherMorphPlumage`, `featherMorphShading`) | `pickBy`, `designs`, `select` (mappable), `map<id>` (mappable, one a design), `channel`, `blend`, `shapeBlend`, `plumageBlend`, `shadingBlend`, `seed` |
| `KeepDesign` | Keeps the shafts of one design, for its chain; or (`keep` shading) the strands whose shading morphs toward it, their own shading's channels (`strip`) taken off | `id`, `keep`, `strip` |
| `BlendShading` | Mixes another design's shading (its `shading` input: the same strands through that design's color nodes) into the feathers on a transition toward it | `id` |

**The Feather Designer (GroomLab > Utilities > Feather Designer..., in the app, Maya and Blender; or
the Designer button on a Grow Feathers or Feather Design node's settings in the app, Feather
Designer... among its actions in Maya's and Blender's Graph Editor; from a design, the Grow Feathers
node it is wired into, `featherDesignGrower`, with it picked).** A window of its own, never modal (Maya and Blender:
on the current groom; Blender's drawn over the 3D view, as the GroomLab window is), that draws a
Grow Feathers node's designs flat: the shaft up the middle (root at the bottom), the picked
design's barbs as it grows them on one shaft as long as the node's shafts (`featherShaftLength`:
the Scatter's length, so a design shaped by its params shows as it grows on the groom, in any
scene's units; in its own colors), and its drawn shape over them. The drawing shapes the design's
vane (`withFeatherShape`: its first Propagate growing off the design's own shafts); its other
Propagates (the afterfeather's fluff, barbules on it) keep their params, and Trace reads the vane's
barbs alone (the preview's `vane`). Every drag shows its barbs as it
goes and is one undo step when released; Esc (or a right-click) during a drag puts it back. The
part under the pointer is lit; Delete (or Backspace; X in Blender) removes it, as a right-click
does. Ctrl+Z and Ctrl+Shift+Z in the window are the host's Undo and Redo.

- **Outline:** drag a handle (red) to shape a vane; click the outline to add a handle, right-click
  one to remove it (three stay). On a design with no drawn shape, a click starts one.
- **Flow:** draw a stroke out from the shaft: the barbs near it bend along it (blue; its first
  point stays on the shaft). Right-click it to remove it.
- **Notch:** click the outline for a V gap between the barbs (orange); drag it along the outline,
  right-click removes it. The notch pressed or added is picked (drawn bold): **Notch width** under
  the canvas widens it (or the wheel over it), 0 closes it (the vane whole there again: no gap, no
  split).
- **Down:** click or drag where the down zone ends (the dashed line); right-click it for none.
- **Mirror** draws one vane for both (off: the left drawn on its own, from a copy). **Trace** draws
  the shape from the barbs the design's params grow (`traceFeatherShape`: the outline through
  their tips from where the down zone starts, three flow lines along barbs over each vane to bend
  from there, the down line); **Clear** goes back to those params.
- The side column picks the node and the design; **+** adds a plain feather (the next ID, the
  `feathers_plain` preset fitted to the scalp), the bin removes the picked one (the last stays);
  the picked design's **Name** and **Share** (its weight in PickDesign's `designs`) are edited
  under the list. **Start from** sets every part of the picked design from a feather preset
  (`startFeatherDesignFrom`: the preset's values, the design's drawing and groom groups kept).
- **The parts.** Under the design, its parts, a folding block each: **Shaft** (length, width, where
  the barbs start and end), **Vane** (sides, barbs, length, asymmetry, angle, curl, lift, droop,
  splits, ruffle, frizz, barb width), **Down** (how far up, its barbs, length, curl, frizz, color),
  **Afterfeather** (the fluff at the base: barbs, length, reach, curl, frizz, barbules, the vane's
  base unzipping, its color), **Color** (melanin, redness, dye, tip color, shine), **Underside** (the color
  seen from below, the vane's side toward the skin, and how far it goes to it: pale flight
  feather undersides, a grey belly side; every host's shading shows it), **Pattern**
  (none, bars, chevrons, spots, a fringe, an eye: its color, count, width, angle) and
  **Iridescence** (structural color in the highlight alone, the body keeping its own color: it
  reads over a dark, high-melanin feather, as real iridescent feathers are). A slider's drag
  shows its barbs as it goes and is one undo step when released.
  Every design is the same feather, its parts set by these controls, not a type picked once: a
  part turned off (count 0, radius or amplitude 0) costs nothing.

Everything the canvas does is core (`engine/core/include/groomlab/feather_designer.h`: what a
press hits, `featherShapeHit`; every edit, `moveFeatherOutlinePoint`, `addFeatherFlowLine`,
`addFeatherNotch`, `setFeatherDown`...; the preview, `featherDesignPreview`; the trace,
`traceFeatherShape`), so every host's canvas edits alike: the app's window, Maya's
(`groomlab.ui.feather_designer_window`, through Python's `groomlab_core.feather_shape_hit`, `feather_flow_curves`,
`feather_shape_edit`, `feather_design_preview`, `trace_feather_design`) and Blender's
(`feather_window.py`, through the helper's `feather_canvas` command) only draw it and send the
edits through the Grow Feathers edits below. Maya scripts edit the designs with
`groomlab.feather_designs_nodes`, `feather_design_grower`, `feather_designs_in`, `set_feather_design_shape`,
`add_feather_design`, `rename_feather_design`, `set_feather_design_weight`,
`set_feather_design_value`, `start_feather_design_from`, `feather_design_controls`,
`remove_feather_design` and `feather_shaft_length`, each edit one undo step; Blender's add-on has
the same names in `pipeline.py` (the helper's `feather_designs` command and its `edit_graph` ops
`add_feather_design`, `remove_feather_design`, `rename_feather_design`,
`set_feather_design_weight`, `set_feather_design_shape`, `set_feather_design_value`,
`start_feather_design_from`).

**The standard design.** Every design the Feather Designer makes is one Compound
(`feather_designs.h` `standardFeatherDesignParams`), the same nodes for every feather, only their
values differ: the shafts' **Length** (`shaftLength`), the vane's **Propagate** (`vane`), a
**Noise** (`ruffle`), a **Curl** (`frizz`), a **Curl** whose radius an Expression scales to the
feather's base (`unzip`), **HairColor** (`color`), **FeatherColor** (`pattern`) and **Width**;
beside them the afterfeather's Propagate (`afterfeather`, count 0: none), Curl, Noise, its barbules'
Propagate, HairColor and Width; a Merge joins the two. Its exposed params are the controls
(`featherDesignControls`: each one's part, label, kind, range and value), set through
`setFeatherDesignValue` (checked against its kind: an int rounded, a color held to 0-1, a choice
one of its own). The feather presets are starting values for it, the same Compound with their own
values. A design of a graph of its own (edited by hand in the Graph Editor) still grows, its drawn
shape still shapes it, but it has no parts in the designer until Start from makes it the standard
one.

**Designs and presets.** The presets `feathers_contour` (a rounded vane lying on the body, a few
splits), `feathers_down` (short shafts, fluffy curly barbs all around), `feathers_flight` (a
long, stiff, asymmetric vane) and `feathers_afterfeather` (a contour vane whose base turns to
fluff: a second Propagate grows loose, curly barbs at the base and a third grows barbules on
them, each branch with its own HairColor, joined by Merge) and `feathers_barred` (a contour
feather with a down zone, white bars across its left vane and an iridescent green right one: see
Color patterns) are whole grooms of feathers; each design in them is a Compound
(Propagate and the nodes shaping its barbs) with its main params exposed (`count`, `length`,
`angle`, `splits`, `width`...). Fitted to a scalp, the lengths inside the compound scale too.
`groomlab.add_feathers` puts a design into an existing groom:

```python
groomlab.add_feathers(groom, "contour")                                  # shafts: a Scatter shaped by the guides
groomlab.add_feathers(groom, "flight", source="guides", curves=curves)   # hand-placed: guide group "feathers"
made = groomlab.add_feathers(groom, ["contour", "down"], weights=[3, 1])  # Grow Feathers: 3/4 contour, 1/4 down
groomlab.feather_designs()                                               # ["afterfeather", "barred", "contour", ...]
```

It returns the nodes it made (`shafts`, `designs`: the one Grow Feathers node, `merge`;
`split` is None, kept for scripts of before) and is one undo step. The designs, any number, are
Feather Design nodes wired into one Grow Feathers node (see above); the core's edits of its designs
(`graph_inserts.h`: `addFeatherDesign`, `removeFeatherDesign`, `renameFeatherDesign`,
`setFeatherDesignWeight`, `setFeatherDesignShape`; Python's `GraphEdit.add_feather_design`...)
make, rename and remove the design nodes (their names unique in the graph) and wire them again in
the designs' order, each one's share and map going with it. Each
design is a groom group of its own (its Propagate's `groupId` 1, 2, ... and `groupName` the
design's name; the same design added again joins its group; `groomlab.feather_groups(groom)`
lists them), so the Unreal export gives hair and each design their own group. The
feathers are merged with the hair before the output (`keep_hair=False`: they replace it);
`density` sets the scattered shafts' density (default: the design's). Hand-placed shafts' guide
group (`group`, default `feathers`) is left out of the Guides nodes growing the hair. Save your
own design as a preset named `feathers_<name>` (a graph whose first Compound is the design) and
`add_feathers(groom, "<name>")` uses it.

**Hand-placed flight feathers (one feather per guide).** Add > Feathers... (every host) asks
"Scattered feathers (shaped by the guides)" or "One feather per guide (hand-placed)" (the words
of `engine/ui/choices.json`'s `featherSource`) and, for one per guide, the **Guide group**: the
groom's groups or a new name (`flight_left`, `flight_right`, `tail`), its feathers group first
(default `feathers`). One per guide is the default when curves are selected or the groom has a
feathers group already (`groomlab.feather_guide_groups(groom)`: the groups of the Guides nodes
feeding a feather design, and a `feathers` group). Each group gets its own Guides node and is left
out of the hair's guides; selected curves join it; a group without guides gets the Draw tool
drawing into it (Maya with a viewport, the app, Blender outside background mode). The preset
`hand_placed_feathers` ("Flight feathers (hand-placed)") is the same workflow from scratch: a
Guides node on group `feathers` into the flight design, its `"requires": {"groups": [{"name":
"feathers", "draw": true}]}` making the group empty when the groom lacks it and picking the Draw
tool drawing into it, so every guide drawn is one feather (a Guides node on groups that are made
but hold no guides gives an empty set, even on a groom with no guides at all, so the design grows
nothing instead of missing its input):

```python
groomlab.add_feathers(groom, "flight", source="guides", curves=left, group="flight_left")
groomlab.add_feathers(groom, "flight", source="guides", curves=tail, group="tail")
groomlab.feather_guide_groups(groom)            # ["flight_left", "tail"]
presets.apply_preset(groom, "hand_placed_feathers")  # the feathers group made, empty
```
