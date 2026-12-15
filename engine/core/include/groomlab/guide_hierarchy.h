// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "groomlab/frames.h"
#include "groomlab/guide_set.h"
#include "groomlab/length_field.h"
#include "groomlab/math.h"
#include "groomlab/strand_set.h"
#include "groomlab/transfer.h"
#include "groomlab/tube.h"

namespace groomlab {

class ScalpMesh;

using GuideId = std::uint64_t;
using GroupId = std::uint32_t;
constexpr GuideId kNoGuide = 0;
constexpr GroupId kNoGroup = 0;


// A named set of guides. Groups form a tree (GH-1): each child group's guides
// have their parents in the parent group. Depth 0 groups hold primary guides.
struct GuideGroup {
    GroupId id = kNoGroup;
    std::string name;
    GroupId parent = kNoGroup;
    // The color the group's guides draw in (a Sculpt node's editable guides take their ToGuides
    // node's): display only, not saved; a host's per-group color (guideGroupColors) wins.
    bool hasColor = false;
    std::array<float, 3> color{0, 0, 0};
    // The segments the group's new guides get (drawn, placed, from curves, baked, generated
    // children), and what Resample on the whole group sets: 0, the tool's own. Saved.
    int segments = 0;
    // Segments by length (issue #98): above 0, the length of a segment the group's guides were
    // resampled to (Resample with byLength on the whole group), so each guide's count follows its
    // length: a new guide gets its length over it (GuideHierarchy::segmentsFor), Reset Segments
    // gives every guide that. 0: the same count for every guide (`segments`). Saved.
    float segmentLength = 0.0f;
};

struct HierarchyGuide {
    GuideId id = kNoGuide;
    GroupId group = kNoGroup;
    GuideId parent = kNoGuide;  // kNoGuide for primary guides
    bool locked = false;        // locked children keep their own world shape (GH-6)
    // A primary that stays where it is when (re)bound to the scalp: bound to its root (the closest
    // scalp point to its first point when it has none) with its first point where it lies, never
    // shifted rigidly onto the scalp nor turned tip-first. A Sculpt node's guides (sculptHierarchy):
    // shown and brushed as the node outputs them, a Braid's sections starting off the scalp where
    // the weave does. Not saved.
    bool keepsPlace = false;
    // Resampled on its own (picked guides, not its whole group): its segments are its own, kept
    // when its group's are set (resample with groupWide skips it). Saved.
    bool ownSegments = false;
    // Its tube is a braid (issue 129, the Tube tool's Make Braid): a Braid node joining by tube
    // braids the hair of this tube and of every tube under it (tube_braids.h; the outermost
    // marked tube of a lineage wins). Its own mark, never inherited. Saved.
    bool braid = false;
    // Its tube's root pinned to the scalp (issue 116), as a root-first tube's is: the root
    // section's way across the scalp fixed in the scalp's own frame (ScalpMesh::acrossAt turned by
    // rootTurn about the normal), so brushing, posing or simulating the guide never turns its tube
    // (nor the hair inside it) round on the scalp; its sections carried from there along the guide
    // (TubeProfile::roll, one angle, as a root-first tube's), its authored twist on top. New guides
    // (addGuide) are pinned; guides saved before keep their sections as they were until pinned
    // (setRootPinned). Each evaluate sets its frame up (and frameUpLocal) from the scalp so; a
    // following child's frames are its parent's and are not pinned. Saved ("rootPinned",
    // "rootTurn").
    bool rootPinned = false;
    // The root's turn (radians, about the scalp's normal at the root) from the scalp's across, and
    // whether it is known yet: a guide pinned anew takes the way its root lies at its next evaluate
    // on a scalp, so pinning moves nothing.
    bool rootTurnSet = false;
    float rootTurn = 0.0f;
    // Its turn taken again from its frame up alone (no roll on the scalp added): a pinned guide
    // carried elsewhere (mirrored, transferred) whose frame up carries the way its root lay. Not
    // stored, not hashed.
    bool pinFromFrame = false;
    StrandRoot root;
    // A root-first tube's root outline as drawn (root_tubes.h): its CVs on the scalp the guides
    // root on (each a triangle and barycentrics, as `root`), in order round it, so it stays where
    // it was drawn whatever is done to the guide and moves with a deforming scalp. Saved. Empty
    // for every other guide.
    std::vector<StrandRoot> rootOutline;
    // A root-first tube cut from another (root_subdivision.h): how far (radians, about the scalp's
    // normal at its root) its footprint is turned from the scalp's own across there, so it lies as
    // the tube it was cut from did; and per point, the roll added to its sections
    // (TubeProfile::roll) so they turn as that tube's did there. So the cells of a cut tile it all
    // along. Saved; 0 and empty for any other.
    float acrossTurn = 0.0f;
    std::vector<float> rollOffsets;
    TubeProfile tube;  // tube.h: its shape and sections, the volume its children (and fillTubes' strands) fill
    // Reference direction for this guide's first frame normal (projected
    // perpendicular to the root tangent). Fixed at creation so the frame, and
    // with it every child, turns smoothly when the guide is reshaped.
    Vec3f frameUp{1, 0, 0};
    std::map<std::string, float> attributes;  // per-guide data for downstream operators (GH-7)
    // Per-point layers: one value per point of `points`, painted along the
    // guide (the pointwise Attribute brush). Children without their own take
    // the nearest ancestor's, resampled along it; Interpolate carries them
    // onto the strands as point channels.
    std::map<std::string, std::vector<float>> pointAttributes;

    // World-space shape. Authoritative for primary and locked guides until
    // they are bound to the scalp; for following children it is recomputed by
    // GuideHierarchy::evaluate.
    std::vector<Vec3f> points;

    // Primary and locked guides, once rooted (GH-2): the shape and frameUp in
    // the root's surface frame (x along the root face's first edge, y along
    // the surface normal). evaluate() rebuilds world points from these, so
    // guides move and turn with a deforming scalp. Empty until first rooted;
    // cleared by setPoints so the next evaluate re-binds.
    std::vector<Vec3f> rootLocal;
    Vec3f frameUpLocal{1, 0, 0};
    // A primary's frame up as it was when a brush first reshaped it (setPoints, pose), in its
    // root's scalp frame (its frameUpLocal then), saved ("anchorUp"): the frame its plain tube's
    // children root round (guide_hierarchy.cpp rootAnchor). Reshaping it carries its frame up
    // round with its root's turn; this stays, so its children's roots never turn on the scalp, not
    // by a rounding. Unset (anchored false: never reshaped, or its frame set anew, as a mirror or a
    // transfer sets it): its frame up as it is.
    bool anchored = false;
    Vec3f anchorUpLocal;
    // That frame up in the world (anchorUpLocal on the scalp, else frameUp), from the last evaluate
    // on a scalp. Not stored, not hashed.
    Vec3f anchorUp;
    // Its frame is laid across the scalp at the next evaluate (setTube gave its tube a shape; a
    // new primary with a shaped tube is laid so when first rooted). Not stored, not hashed.
    bool layFrame = false;
    // The scalp's normal at its root, from the last evaluate on a scalp (zero before): where its
    // children root on a shaped tube's footprint (generateChildren). Not stored, not hashed.
    Vec3f rootNormal;
    // A root-first tube's (or a slice of one's: a tube of its hierarchy taking a root shape of its
    // own) direction across the scalp at its root (ScalpMesh::acrossAt), from the last evaluate on
    // a scalp (zero before): what lays its footprint on the scalp where it draws (display.h, issue
    // 86). Not stored, not hashed.
    Vec3f rootAcross;
    // A slice of a drawn root's tube: its footprint's center, its place in its level 1 root's
    // footprint (GuideHierarchy::placeInRoot of its middle), so its footprint is exactly its part
    // of the root's and the hair rooted there is its. Unset for any other guide. Not stored.
    Vec3f rootFoot;
    bool rootFootSet = false;
    // Such a tube's root loop on the scalp: each point of its shape's outline (tubeOutline) on its
    // footprint, taken onto the scalp along the footprint's normal, from the last evaluate on a
    // scalp (empty before, and for any other tube). What its drawn tube starts from, so it sits on
    // the root drawn with no gap however the scalp curves (display.h, issue 86). Not stored, not
    // hashed.
    std::vector<Vec3f> rootRing;
    // The same points of its footprint taken straight onto the scalp (before the drawn outline's
    // edges were followed): how far its root loop was pulled to the root drawn, which its slices
    // follow too. Not stored, not hashed.
    std::vector<Vec3f> rootRingFlat;

    // Following children only (GH-5): shape relative to the parent, one entry
    // per parent sample t = i / (n - 1). x and y are the parent tube's section
    // coordinates (tube.h: in its rotation-minimizing frame, turned by the
    // section's twist, in units of its width across and width times aspect up),
    // so children follow the tube as it flattens, twists and tapers; z is along
    // the parent's tangent, in scene units (offsetsAlongCurve: along its curve).
    std::vector<Vec3f> offsets;
    // The offsets' z slides along the parent's curve (bound so in a root tube's hierarchy:
    // followsAlongCurve), not out along each parent point's tangent: the child follows the parent
    // round a bend keeping its shape. Offsets bound before (false) keep their meaning.
    bool offsetsAlongCurve = false;
    // A following child's own point count (it was resampled, drawn or its group has segments of
    // its own): its shape, rebuilt from its parent's, respaced to that many points. 0: its
    // parent's count.
    std::uint32_t pointCount = 0;

    bool isChild() const { return parent != kNoGuide; }
    bool followsParent() const { return isChild() && !locked; }
    // The guide's rotation-minimizing frames along `points`, starting from frameUp.
    std::vector<Frame> frames() const;
};

// Settings for GuideHierarchy::generateChildren (GH-4).
// Children are placed inside the parent tube's shape (a round tube: a disc; other shapes: their
// outline, uniformly over its area), spread over rootSpread of it at the root and tipSpread at the
// tip. A child of a shaped tube (TubeProfile::shaped) starts its frames from its parent's root
// frame, so its own tube (the parent's, narrower) lies the same way. On a scalp, a child of a
// guide leaving the scalp at a slant has its root on the parent's root footprint (the root section
// laid flat on the scalp, as TubeSpine::setRootSurface lays it for strands): spread over the
// section's area rather than squeezed onto a line, its point joining the section over a few
// section widths along the parent. Leaning up to 30 degrees from the scalp's normal: the root
// section snapped onto the scalp as it always was; the footprint in full from 60 degrees.
// Segments a Resample may ask for, every host's.
constexpr int kMaxGuideSegments = 256;
// Children per parent guide a Generate Children may ask for, every host's.
constexpr std::size_t kMaxChildrenPerGuide = 1000;

struct ChildGenerationParams {
    std::size_t count = 5;         // children per parent guide
    float rootSpread = 0.8f;       // share of the parent's section the roots spread over
    float tipSpread = 1.0f;        // share of the parent's section the tips spread over
    float twist = 0.0f;            // radians, extra rotation of each child around the parent, root to tip
    float jitter = 0.1f;           // random tip offset, in section units of the parent's tube
    float childTubeScale = 0.35f;  // child tube width as a fraction of the parent's (its shape, aspect and twist the parent's)
    std::uint64_t seed = 0;
    // Split the parent's tube instead (the Tube hierarchy's Add, Tonic's subdivided tubes): the
    // `count` children cut its section into equal slices across its longer side at the root (its
    // width, or its height where the root's aspect is above 1), each child's tube that slice (the
    // parent's shape drawn in it: its width or its aspect divided by count), centered in it from
    // root to tip. Spreads, twist, jitter, childTubeScale and seed are not read. The children's
    // frames start from the parent's root frame, so each slice lies across the parent as cut.
    bool split = false;
};

// A guide group's name as it is kept: one word. The hosts' lists of group names (hidden groups,
// group colors, a Guides node's exclude) part names at spaces and commas, and a color from its
// name at ':', so each of those and any other whitespace becomes '_' (the ends trimmed first):
// "Left brow" is Left_brow. addGroup, renameGroup and generateChildren name groups so; a host
// that goes on to use the name it was given takes it from here.
std::string guideGroupName(const std::string& text);

// Tonic-style guide hierarchy: primary guides, children generated inside
// their parents' tubes, grandchildren inside the children's tubes, and so on.
// Children store offsets in their parent's frame, so editing a parent carries
// every descendant with it.
// The tube a root cut was made from, as it lay then (its cells are slices of it: a cut again makes
// its new cells of it too, so they tile with the cells kept). World points; lists as its tube's.
struct RootSubdivisionSource {
    std::vector<Vec3f> points;  // empty: none kept (a cut from before it was)
    Vec3f frameUp{1, 0, 0}, normal, across;
    std::vector<float> width, aspect, twist, roll;
    StrandRoot root;
    bool operator==(const RootSubdivisionSource& o) const;
};

// A root tube cut into cells (root_subdivision.h, issue 85), remembered so painting its density
// again cuts again only where it changed. Points on the scalp the guides root on (as
// HierarchyGuide::root). Saved with the hierarchy.
struct RootSubdivisionRecord {
    std::uint32_t id = 0;
    std::string map;                  // the density map it was cut by
    std::vector<StrandRoot> outline;  // the root it cut, as drawn
    std::vector<StrandRoot> sites;    // each cell's site ...
    std::vector<GuideId> cells;       // ... and its root tube (kNoGuide: gone)
    std::vector<StrandRoot> samples;  // where the density was read ...
    std::vector<float> density;       // ... and what it was
    float sizeAtZero = 0.0f, sizeAtOne = 0.0f;  // the cells' size (scene units) at density 0 and 1
    float multiplier = 1.0f;                    // how dense overall it was cut (RootSubdivisionOptions)
    RootSubdivisionSource source;               // the tube it cut
    std::uint64_t seed = 0;
    bool operator==(const RootSubdivisionRecord& o) const;
};

// A root on a mesh's mirror image, each triangle's first two corners swapped (they face out again).
inline StrandRoot mirrorRoot(const StrandRoot& r) { return {r.face, 1.0f - r.u - r.v, r.v}; }

class GuideHierarchy {
public:
    // ---- Groups ---------------------------------------------------------
    GroupId addGroup(const std::string& name, GroupId parent = kNoGroup);
    // A group's own draw color (GuideGroup::color; display only).
    void setGroupColor(GroupId id, const std::array<float, 3>& linearRgb);
    const std::vector<GuideGroup>& groups() const { return groups_; }
    const GuideGroup* group(GroupId id) const;
    // kNoGroup if absent; a name as typed finds the group it made (guideGroupName).
    GroupId findGroup(const std::string& name) const;
    // A group name not yet taken: `base`, else base2, base3... (every host's New Group).
    std::string freeGroupName(const std::string& base) const;
    // The group Generate Children adds to under `parent`, every host's: its existing child group,
    // else a new one's free name (freeGroupName of "<parent>_children").
    std::string childGroupFor(GroupId parent) const;
    int groupDepth(GroupId id) const;                   // 0 for root groups, -1 if unknown
    int maxDepth() const;                               // -1 when there are no groups
    // The deepest groups of each family: those holding guides (2 points or more) with no group
    // below them that does. What level -1 takes (flatten): a group without children is its own
    // family's deepest, and a group whose child groups are empty keeps its guides.
    std::set<GroupId> deepestGroups() const;

    // A group's segments for new guides (GuideGroup::segments, 0 to 256; 0: none of its own).
    void setGroupSegments(GroupId id, int segments);
    // A group's segment length (GuideGroup::segmentLength: 0 or above; 0 off).
    void setGroupSegmentLength(GroupId id, float length);
    // The segments a new guide `length` long gets in group `id`: its length over the group's
    // segment length when the group goes by length, else the group's segments (0: none of its own:
    // the tool's).
    int segmentsFor(GroupId id, float length) const;
    // `points` (a new guide's for group `id`) along the smooth curve through them at the group's
    // segments (segmentsFor their length); as they are when it has none.
    std::vector<Vec3f> withGroupSegments(GroupId id, std::vector<Vec3f> points) const;

    // Removes a group, its descendant groups and all their guides.
    void removeGroup(GroupId id);
    // Throws std::invalid_argument when the name is empty or taken (as guideGroupName makes it).
    void renameGroup(GroupId id, const std::string& name);

    // ---- Guides ---------------------------------------------------------
    // Adds a primary guide to a root group. IDs are assigned when id is kNoGuide.
    GuideId addGuide(GroupId group, std::vector<Vec3f> points, TubeProfile tube = {}, GuideId id = kNoGuide);
    // Adds every guide of a flat set (a node's Guides output, ToGuides say) as
    // primaries of a root group, with their attributes as painted layers.
    // Guides keep their IDs when free, else get new ones; guides with fewer
    // than 2 points are skipped. Returns the IDs added. Call evaluate after,
    // to root them on the scalp.
    std::vector<GuideId> addGuides(GroupId group, const GuideSet& guides, TubeProfile tube = {});
    // Bake Node to Guides, every host's: the root group `name` (made when missing; a child group's
    // name refused with std::invalid_argument), then `guides` added to it as primaries, each at the
    // group's own segments (withGroupSegments). Their IDs.
    std::vector<GuideId> addBakedGuides(const std::string& name, const GuideSet& guides, TubeProfile tube = {});
    const std::vector<HierarchyGuide>& guides() const { return guides_; }
    const HierarchyGuide* guide(GuideId id) const;
    // Primary `id` keeps its place when bound (HierarchyGuide::keepsPlace); unbinds it so the next
    // evaluate binds it so. std::invalid_argument for an unknown guide.
    void setKeepsPlace(GuideId id, bool keeps = true);
    std::vector<GuideId> guidesInGroup(GroupId group) const;
    std::vector<GuideId> childrenOf(GuideId parent) const;

    // Generates `params.count` children for each of `parents` (default: every
    // guide of `parentGroup`) into the group `childGroupName` under
    // parentGroup, which is created if missing and added to otherwise. A parent
    // that already has children there gets new ones in their place (their own
    // descendants go too), so artists can pick, parent by parent, which guides
    // have children. Returns the child group. Parent shapes must be current
    // (call evaluate first after editing).
    GroupId generateChildren(GroupId parentGroup, const std::string& childGroupName,
                             const ChildGenerationParams& params, const std::vector<GuideId>* parents = nullptr);

    // Adds a child of `parent` to `group` (a child group of the parent's group)
    // with the given world shape, e.g. placed by hand. It follows its parent
    // from then on, keeping this shape relative to it. Without a tube (or with
    // one of no widths) it takes the parent's, its width scaled by 0.35. Returns its ID.
    GuideId addChildGuide(GroupId group, GuideId parent, std::vector<Vec3f> points,
                          std::optional<TubeProfile> tube = std::nullopt);

    // ---- Evaluation and editing -----------------------------------------
    // Binds unbound primary and locked guides to the scalp (flipping tip-first
    // primaries, then rooting at the closest point) and rebuilds bound ones
    // from their root frames, so they follow the scalp. Then recomputes every
    // following child top-down from its parent's frames and snaps its root
    // onto the scalp. Without a scalp, guides keep their current shapes.
    // A scalp with other triangles than the one the guides were bound on (a
    // re-meshed or subdivided head) unbinds them first: each keeps its world
    // shape and re-roots at the closest point, instead of being rebuilt on
    // the wrong face.
    void evaluate(const ScalpMesh* scalp);
    // The size the guides are shown at, as a groom scaled with its scalp is (GroomSession::
    // groomScale): evaluate rebuilds each bound guide's shape (rootLocal) times it about its root,
    // following children sit at their offsets times it (tube widths and the distance along the
    // parent: tubes are that much wider), and binding (a guide edited or added in world space)
    // divides it out, so what is stored (rootLocal, offsets, tube widths) stays at the groom's own
    // size whatever size it is shown at. 1 by default; copies keep it; not stored (toJson). Call
    // evaluate after.
    void setScale(float scale);
    float scale() const { return scale_; }
    // The topology (ScalpMesh::topologyHash) the bound guides' root frames
    // belong to; 0 until bound.
    std::uint64_t boundTopology() const { return boundTopology_; }

    // Same as evaluate, restricted to the given guides and their descendants:
    // the cheap path after editing a few guides (brush strokes). The scalp
    // must be the one the rest of the hierarchy was last evaluated on.
    void evaluateSubtrees(const ScalpMesh* scalp, const std::vector<GuideId>& changed);

    // Sets a guide's world points for this evaluation only, e.g. a simulated
    // pose. Its binding and offsets are kept, so the next evaluate() restores
    // the authored shape. Follow with evaluateDescendants.
    void pose(GuideId id, std::vector<Vec3f> points);
    // The same with the frame reference given (a guide moved rigidly, follow_scalp.h) rather than
    // carried along with the root direction.
    void pose(GuideId id, std::vector<Vec3f> points, const Vec3f& frameUp);
    // Re-evaluates the descendants of `guides`, not the guides themselves.
    void evaluateDescendants(const ScalpMesh* scalp, const std::vector<GuideId>& guides);

    // Hierarchy tools. Every guide keeps its current world shape; what changes
    // is what it follows. Throw std::invalid_argument on a bad request.
    //
    // Moves guides under another parent guide, which must be in their
    // group's parent group.
    void reparent(const std::vector<GuideId>& guides, GuideId newParent);
    // Moves a group one level up: its guides follow their grandparents (a
    // group reaching the root: its guides become primaries rooted on the
    // scalp at the next evaluate). Sub-groups move with it.
    void promoteGroup(GroupId group);
    // Moves a group one level down, under `newParent`, a group with the same
    // parent; each guide follows the guide of newParent whose root is nearest.
    void demoteGroup(GroupId group, GroupId newParent);
    // Mirrors a root group across the plane where coordinate `axis` (0 x,
    // 1 y, 2 z) equals `center`: guides whose roots are on the source side
    // (positive: above center) are copied to the other side, replacing the
    // guides there (and their descendants). A copy's frames (frameUp) are the
    // mirror image of its source's, as in mirrorAll. Returns the new guide IDs.
    std::vector<GuideId> mirrorGroup(GroupId group, int axis, float center, bool fromPositive);
    // Symmetry sync: makes the whole groom symmetric across the plane. Every
    // root group is mirrored as mirrorGroup does, and each copied guide takes
    // mirror images of its descendants (children, grandchildren... in their
    // own groups, attributes and locks kept), so hand-edited children survive.
    // Guides on the plane are left alone. Needs an evaluated hierarchy (the
    // children's world shapes). Returns the new guide IDs.
    std::vector<GuideId> mirrorAll(int axis, float center, bool fromPositive);

    // ---- Regrouping (every host's Move to Group, New Group from Selection, Copy and Paste
    // Guides, Duplicate to Group) ----
    // The groups `guides` can move or be duplicated to: those beside their group (the same parent
    // group, so the same level and the same parent guides), in the hierarchy's order, their own
    // groups too. Empty when the guides are at different levels (or none).
    std::vector<GroupId> groupsBeside(const std::vector<GuideId>& guides) const;
    // Moves `guides` into `target`, a group beside theirs (groupsBeside; std::invalid_argument
    // otherwise). Each keeps its shape and its parent; its descendants follow into the target's
    // child groups (the one at their own child group's place among its siblings, made where the
    // target has none there, named after the target, with the segments of the group they leave).
    void moveGuidesToGroup(const std::vector<GuideId>& guides, GroupId target);
    // A new group beside the guides' group (a free name from `base`, "group" when empty; the
    // segments of the first guide's group), and the guides moved into it (moveGuidesToGroup).
    // Returns it; std::invalid_argument for guides at different levels or none.
    GroupId newGroupFromGuides(const std::vector<GuideId>& guides, const std::string& base);
    // Copy Guides: `guides` (those whose ancestor is among them go with it) and their descendants
    // as text (JSON, "groomlab.guides"): each one's world shape, tube, frame and painted layers,
    // the level they came from. Hierarchy-independent: it pastes into another groom too.
    std::string copyGuidesJson(const std::vector<GuideId>& guides) const;
    // Paste Guides: copyGuidesJson's guides added to `target`, a group at the level they came from
    // (std::invalid_argument otherwise, or for text that is not copied guides), their descendants
    // into the target's child groups as moveGuidesToGroup places them. Copies of child guides
    // follow the guide they followed where it is in the target's parent group (a duplicate beside
    // its source), else the guide there whose root is nearest theirs. New IDs; shapes as copied
    // (primaries root on the scalp at the next evaluate). Returns the new guides, parents first.
    std::vector<GuideId> pasteGuidesJson(const std::string& text, GroupId target);
    // Duplicate to Group: pasteGuidesJson(copyGuidesJson(guides), target).
    std::vector<GuideId> duplicateGuidesToGroup(const std::vector<GuideId>& guides, GroupId target);
    // The whole hierarchy mirrored across the plane through 0 square to `axis`, from scalp `from`
    // onto its mirror image `onto` (the same triangles in order, each's first two corners swapped:
    // mirrorRoot): every guide keeps its ID, group, parent, layers and lock. Left evaluated on `onto`.
    void mirrorOnto(const ScalpMesh& from, const ScalpMesh& onto, int axis);
    // A symmetry, for mirrorShapes: a point's mirror image, a direction at a point mirrored, and
    // the side a guide's root is on (1 or -1; 0 on the seam).
    struct Mirror {
        std::function<Vec3f(const Vec3f&)> point;
        std::function<Vec3f(const Vec3f& at, const Vec3f& v)> vector;
        std::function<int(const HierarchyGuide&)> side;
    };
    struct MirrorShapesResult {
        std::vector<GuideId> reshaped;  // the other side's guides given their partners' mirror images
        std::vector<GuideId> created;   // made where a source had no partner
        std::vector<GuideId> removed;   // (a whole side) the other side's guides no source matched
    };
    // One side copied onto the other in place (issue 74): each source guide's mirror guide (of its
    // group, on the other side, its root the nearest to the source's mirrored root and within half
    // the source's spacing to its nearest neighbor) takes the mirror image of the source's shape,
    // its frame, tube, segments and painted layers, and keeps its own ID, group, parent and lock
    // (what refers to it stays), its children following. A source with no such guide gets a new
    // primary (a child source with none is left). Sources: `sources` (primaries and locked guides
    // among them, off the seam; `fromSide` unread), or with none every primary and locked guide on
    // `fromSide`, and then the other side's primaries and locked guides no source matched go
    // (a mirror image of the side); `group`, when given, only that root group's (its children
    // follow). Needs evaluated guides (world shapes).
    MirrorShapesResult mirrorShapes(const Mirror& mirror, const std::vector<GuideId>& sources, int fromSide,
                                    GroupId group = kNoGroup);
    // Moves every guide onto another scalp (GH-8). Evaluates on `from`, then
    // each primary and locked guide keeps its shape, turned with the surface
    // normal, and is re-rooted at the closest point of `to` to fit.apply(its
    // root). Children follow their parents. Both meshes at their current
    // positions; the hierarchy is left evaluated on `to`.
    void transfer(const ScalpMesh& from, const ScalpMesh& to, const ScalpFit& fit = {});
    // The same by any mapping (transfer.h) between the two meshes it was built on: each primary
    // and locked guide re-rooted where the mapping takes its root, its shape carried by the
    // mapping's local rotation and scale there (closest and bounds: as above); tube widths and
    // children's offsets along scale with the guide they hang from (keepLengths: they keep theirs).
    void transfer(const ScalpMapping& mapping);
    // Removes guides and their descendants. `dropEmptiedGroups` (a user's delete: the erase brush,
    // a delete command): a child group (a tube hierarchy's level, generated children's group) left
    // with no guides by it goes too, so no empty levels stay behind; a top-level group stays (the
    // graph's Guides nodes read it by name), as does a group that was empty before.
    void removeGuides(const std::vector<GuideId>& guides, bool dropEmptiedGroups = false);

    // Rebuilds guides with `segments` segments (1 to 256) evenly along the smooth curve through
    // their points, as the viewport draws it, keeping their shape (the Segments slider). Frozen
    // guides (the freeze layer, their own or inherited) and guides of fewer than 2 points are
    // left as they are. Picked guides (not `groupWide`) get segments of their own
    // (HierarchyGuide::ownSegments), unless it is their group's count (they follow the group
    // again); `groupWide` (a whole group, a level, every guide) leaves guides with their own as
    // they are. Returns how many were rebuilt.
    std::size_t resample(const std::vector<GuideId>& ids, int segments, bool groupWide = false);
    // Segments by length (issue #98): each guide gets its length over `length` segments (1 to 256),
    // so the points are as far apart on every guide; otherwise as resample.
    std::size_t resampleByLength(const std::vector<GuideId>& ids, float length, bool groupWide = false);
    // The segment length `segments` gives the guides `ids` by length: their mean length (frozen
    // guides and those of fewer than 2 points left out) over `segments`; 0 when none counts.
    float segmentLengthFor(const std::vector<GuideId>& ids, int segments) const;
    // Resample as every host's Resample does: `ids` to `segments`; `groupWide` (a whole group, a
    // level or every guide) also gives their groups' new guides the count: `group` alone, else the
    // groups at `level` (-1: every group). `byLength`: a guide of the guides' mean length gets
    // `segments`, each other its length's share (resampleByLength), and a whole group keeps the
    // segment length for its new guides; without it a whole group goes back to one count. How many
    // guides changed.
    std::size_t resampleGuides(const std::vector<GuideId>& ids, int segments, bool groupWide, GroupId group = kNoGroup, int level = -1,
                               bool byLength = false);
    // Every guide of a group back to the group's segments, those with their own too (they follow
    // the group again); frozen guides are left as they are. A group without segments of its own
    // takes its guides' most common count first. Returns the segments (0: the group has no
    // guides).
    int resetGroupSegments(GroupId id);

    // Detaches a child: it keeps its current world shape from now on.
    void lock(GuideId id);
    // Re-attaches a child: its current world shape becomes offsets.
    void unlock(GuideId id);
    // Replaces a guide's world shape (brush edits). Following children convert
    // it to offsets; their children follow on the next evaluate. Per-point
    // layers are resampled to the new point count.
    void setPoints(GuideId id, std::vector<Vec3f> points);
    // A root-first tube's root outline (HierarchyGuide::rootOutline: its CVs on the scalp).
    void setRootOutline(GuideId id, std::vector<StrandRoot> outline);
    // A root tube's footprint turn and section roll per point (HierarchyGuide::acrossTurn, rollOffsets).
    void setRootFrame(GuideId id, float acrossTurn, std::vector<float> rollOffsets);
    // The direction across the scalp a root-first tube's footprint is laid along (unit, flat on the
    // scalp at its root): a slice's its parent's (HierarchyGuide::rootAcross, onto the scalp here),
    // a cell's the scalp's turned by its acrossTurn, any other's the scalp's own (ScalpMesh::acrossAt).
    Vec3f rootAcrossOf(const HierarchyGuide& g, const ScalpMesh& scalp) const;
    // A guide's tube. A primary without children given a shape (another shape, or round to
    // shaped) has its frame laid across the scalp at its next evaluate: the new shape lies flat on
    // the head at twist 0, across the way the guide lies over the scalp. A library shape (tube.h:
    // TubeProfile::custom) is the library's entry of that name; one the library lacks is added.
    void setTube(GuideId id, TubeProfile tube);
    // Marks (or unmarks) these guides' tubes as braids (HierarchyGuide::braid; tube_braids.h).
    // Returns how many changed.
    std::size_t setBraid(const std::vector<GuideId>& ids, bool braid);
    // Pins (or unpins) these guides' tube roots to the scalp (HierarchyGuide::rootPinned, issue
    // 116): pinned, each keeps the way its root lies now (taken at the next evaluate); unpinned,
    // its frame carries on from the frame up its pin set, so neither turns the tube at the root.
    // Returns how many changed.
    std::size_t setRootPinned(const std::vector<GuideId>& ids, bool pinned);

    // ---- Tube shape library ---------------------------------------------
    // Custom tube shapes (tube.h: CustomTubeShape), saved with the hierarchy (toJson). Guides take
    // one by name (TubeProfile::custom) as they take a built-in shape: children, Interpolate's
    // fillTubes, clumps and the display fill and draw its outline.
    const TubeShapeLibrary& tubeShapes() const { return tubeShapes_; }
    CustomTubeShapePtr tubeShape(const std::string& name) const;  // null when absent
    // The library as artists see it (every host's Shape pickers and library menu): the custom
    // shapes by name, without the owned ones (isOwnedTubeShape: a root tube's drawn root).
    std::vector<CustomTubeShapePtr> libraryTubeShapes() const;
    // Adds a shape, or gives the one of that name new points: every guide taking it takes the new
    // outline (call evaluate after). Throws std::invalid_argument as makeCustomTubeShape does, and
    // for an owned name (isOwnedTubeShape: the root tools' own, setOwnedTubeShape).
    CustomTubeShapePtr setTubeShape(const std::string& name, const std::vector<SectionPoint>& points, bool smooth = true);
    // setTubeShape for an owned shape (a root tube's drawn root: the root tools' and their scripts'
    // only). Throws std::invalid_argument for a name that is not an owned one.
    // `origin`: its points' (0, 0) kept as its center (CustomTubeShape::origin: a cut's cell).
    CustomTubeShapePtr setOwnedTubeShape(const std::string& name, const std::vector<SectionPoint>& points, bool smooth = false,
                                         bool origin = false);
    // Renames a shape; the guides taking it keep it. Throws std::invalid_argument on an unknown
    // name, or a new one taken or not allowed (checkTubeShapeName), or an owned one either way (a
    // root tube's drawn root keeps its name; no library shape becomes one).
    void renameTubeShape(const std::string& from, const std::string& to);
    // Removes a shape (throws std::invalid_argument on an unknown name, or an owned one: it goes
    // with its last guide): the guides taking it become round. Returns how many did.
    std::size_t removeTubeShape(const std::string& name);
    // How many guides take the shape.
    std::size_t tubeShapeUsers(const std::string& name) const;
    // ---- Length keys ----------------------------------------------------
    // The Length Keys tool's keys (length_field.h), saved with the hierarchy (toJson) so they can
    // be placed again. They change no guide by themselves.
    const LengthKeySet& lengthKeys() const { return lengthKeys_; }
    void setLengthKeys(LengthKeySet keys);
    // ---- Root subdivisions ----------------------------------------------
    // The root tubes cut into cells (root_subdivision.h), saved with the hierarchy (toJson).
    const std::vector<RootSubdivisionRecord>& rootSubdivisions() const { return rootSubdivisions_; }
    void setRootSubdivisions(std::vector<RootSubdivisionRecord> records);

    // What fromJson could not read as saved, said for the user: guides whose library shape was
    // missing (each loads round).
    const std::vector<std::string>& loadWarnings() const { return loadWarnings_; }
    void setAttribute(GuideId id, const std::string& name, float value);
    // Sets a per-point layer: `values` are resampled to the guide's point count
    // when they differ. Empty values remove the layer from the guide.
    void setPointAttribute(GuideId id, const std::string& name, std::vector<float> values);

    // ---- Output ---------------------------------------------------------
    // Guides of every group at `level` (-1: each family's deepest, deepestGroups), as a flat set
    // for operators such as Interpolate. Each carries its tube (widths at the
    // size shown, scale()) and frameUp, for Interpolate's fillTubes.
    GuideSet flatten(int level = -1) const;
    // A guide's attributes over those it inherits from its ancestors.
    std::map<std::string, float> effectiveAttributes(const HierarchyGuide& g) const;
    // One attribute as effectiveAttributes would give it (the nearest guide up
    // the chain that sets it); false when none does. No map is built.
    bool effectiveAttribute(const HierarchyGuide& g, const std::string& name, float* value) const;
    bool hasAttributes() const;  // any guide carries an attribute
    // Per-point layers (one value per guide point). A guide's effective layers
    // are its own over those of its ancestors, each resampled along the guide
    // to its point count (a child follows its parent point for point).
    std::map<std::string, std::vector<float>> effectivePointAttributes(const HierarchyGuide& g) const;
    // One per-point layer as effectivePointAttributes gives it, resampled to
    // g's point count; false when no guide up the chain carries it.
    bool effectivePointAttribute(const HierarchyGuide& g, const std::string& name, std::vector<float>* values) const;
    bool hasPointAttributes() const;  // any guide carries a per-point layer
    std::vector<std::string> pointAttributeNames() const;
    // Attribute layers of both kinds: every name any guide carries, sorted;
    // removing one from every guide; renaming one (throws if `to` exists).
    std::vector<std::string> attributeNames() const;
    void removeAttribute(const std::string& name);
    void renameAttribute(const std::string& from, const std::string& to);
    GuideSet flattenGroup(GroupId group) const;
    // The root of the guide `g`'s line of parents starts from (its own for a guide with none).
    StrandRoot baseRootOf(const HierarchyGuide& g) const;
    // That guide's ID (its own for a guide with none).
    GuideId baseIdOf(const HierarchyGuide& g) const;
    // Whether a child follows its parent along the parent's curve (a root tube's hierarchy: its
    // along offset slides along the parent, resolveFollower), not along each parent point's tangent.
    bool followsAlongCurve(const HierarchyGuide& child) const;
    // The root-first tubes (primaries whose tube takes a kOwnedTubeShapePrefix shape: a root
    // outline drawn on the scalp), in ID order: root tube k's color is rootTubeColor(k).
    std::vector<GuideId> rootTubeIds() const;

    // Everything the hierarchy holds, hashed. Worked out once and kept until the next change:
    // every non-const member clears it (a new one must too), so hosts may call it on every
    // evaluation. computeContentHash works it out now, without the memo (tests check the two).
    std::uint64_t contentHash() const;
    std::uint64_t computeContentHash() const;

    // Guides that stand for strands (a SculptStrands node's, shown for the brushes to shape them:
    // GroomSession::sculptHierarchy): drawn without tubes. Display only: not saved, not hashed.
    void setStandsForStrands(bool on) { standsForStrands_ = on; }
    bool standsForStrands() const { return standsForStrands_; }

    // JSON round trip, for storage on the Maya node.
    std::string toJson() const;
    static GuideHierarchy fromJson(const std::string& text);  // throws std::runtime_error

private:
    HierarchyGuide* mutableGuide(GuideId id);
    GuideId nextGuideId();
    // Whether `child` is a slice of a drawn root's tube `parent` (both root tubes): kept in the
    // parent's sections all along by resolveFollower, its root section its part of the parent's.
    static bool isSliceOf(const HierarchyGuide& child, const HierarchyGuide& parent);
    // A slice's section point (u, v) (its own section coordinates) in its level 1 root's: through
    // each level's place in its parent (the middle it was cut around, its offsets at the root, and
    // its size there against its parent's). Null when `g` is no slice of a drawn root's tube.
    const HierarchyGuide* placeInRoot(const HierarchyGuide& g, SectionPoint* q) const;
    // `parentFrames`: the parent's rotation-minimizing frames when already known (null: computed).
    void resolveFollower(HierarchyGuide& child, const HierarchyGuide& parent, const ScalpMesh* scalp,
                         const std::vector<Frame>* parentFrames = nullptr);
    // Evaluates guides in `order` (parents first), computing each parent's frames once for all its followers.
    void evaluateInOrder(const std::vector<std::size_t>& order, const ScalpMesh* scalp);
    void evaluateGuide(HierarchyGuide& g, const ScalpMesh* scalp, const std::vector<Frame>* parentFrames = nullptr);
    // evaluateGuide's shape and rooting, before what it reads of the scalp for its children and tube.
    void placeGuide(HierarchyGuide& g, const ScalpMesh* scalp, const std::vector<Frame>* parentFrames);
    std::vector<std::size_t> depthOrder(const std::vector<std::size_t>& indices) const;
    std::vector<std::size_t> subtrees(const std::vector<GuideId>& roots, bool includeRoots) const;
    std::vector<Vec3f> offsetsFromWorld(const HierarchyGuide& child, const HierarchyGuide& parent) const;
    // A following child bound to `parent` as it is now: its offsets, and its own point count when
    // it differs from the parent's.
    void bindOffsets(HierarchyGuide& child, const HierarchyGuide& parent) const;
    // A tube's library shape made this hierarchy's entry of that name (added when it has none).
    void adoptTubeShape(TubeProfile& tube);
    // A drawn root's tube (or a slice) given a new tube: its slices (children taking root shapes of
    // their own) follow what changed, along them: widths and flatness scaled as the parent's
    // changed there, the twist turned as much, their own edits kept; and theirs, level by level.
    void carryToSlices(GuideId id, const TubeProfile& before, const TubeProfile& after);
    // A drawn root's (or a slice's) root loop on the scalp (HierarchyGuide::rootRing, rootRingFlat),
    // its footprint laid on normal `n` along `across`.
    void layRootRing(HierarchyGuide& g, const ScalpMesh& scalp, const Vec3f& n, const Vec3f& across) const;
    void rebuildIndex();
    void invalidateHash() { hashMemo_.valid.store(false, std::memory_order_relaxed); }

    // contentHash's memo. Copies carry it (the same content).
    struct HashMemo {
        mutable std::atomic<bool> valid{false};
        mutable std::atomic<std::uint64_t> value{0};
        HashMemo() = default;
        HashMemo(const HashMemo& o) : valid(o.valid.load(std::memory_order_acquire)), value(o.value.load()) {}
        HashMemo& operator=(const HashMemo& o) {
            const bool known = o.valid.load(std::memory_order_acquire);  // before the value (stored after it)
            value.store(o.value.load());
            valid.store(known);
            return *this;
        }
    };

    HashMemo hashMemo_;
    std::vector<GuideGroup> groups_;
    std::vector<HierarchyGuide> guides_;
    std::unordered_map<GuideId, std::size_t> index_;
    GroupId nextGroupId_ = 1;
    GuideId nextGuideId_ = 1;
    std::uint64_t boundTopology_ = 0;
    float scale_ = 1.0f;  // setScale
    bool standsForStrands_ = false;  // setStandsForStrands
    // The library's owned shapes (kOwnedTubeShapePrefix) no guide takes any more, removed.
    void pruneOwnedTubeShapes();
    // setTubeShape's and setOwnedTubeShape's work, once the name is checked.
    CustomTubeShapePtr storeTubeShape(const std::string& name, const std::vector<SectionPoint>& points, bool smooth, bool origin = false);
    TubeShapeLibrary tubeShapes_;
    LengthKeySet lengthKeys_;
    std::vector<RootSubdivisionRecord> rootSubdivisions_;
    std::vector<std::string> loadWarnings_;
};

// The guides a host's Tubes section edits (every host's: Maya's groomLabGuides -tubeTargets,
// Blender's helper's tube_targets, the app's): the selected ones (`selection`, those in the groom),
// else the soloed ones (some guides frozen by `freeze`, these not, nor their parents: the brushes'
// solo), else a groom's only guide. With the profiles among them (each different root, mid and tip
// shape, "" an unset mid or tip) and the groom's (each shape any guide takes, root, mid or tip, and
// how many guides take it, in the order first met; not the owned ones, a root tube's drawn root,
// which no picker offers).
struct TubeTargets {
    std::string source = "none";  // "selection", "solo" or "none"
    std::vector<GuideId> guides;
    std::vector<std::string> shapes, midShapes, tipShapes;
    std::vector<std::pair<std::string, int>> inUse;
    // Of the guides: the root tubes (isRootTube: their Root profile is their drawn root, which a
    // Root profile given does not replace, editTubes), and those in a tube hierarchy's split levels
    // (a split tube, or one split into them: a Mid or Tip profile does not carry into the levels,
    // sliceTube).
    std::size_t rootTubes = 0;
    std::size_t splitTubes = 0;
};
TubeTargets tubeTargetsOf(const GuideHierarchy& hierarchy, const std::vector<GuideId>& selection,
                          const std::string& freeze = "freeze");

// Root tube k's color (in GuideHierarchy::rootTubeIds' order): hues a golden step apart, three
// brightnesses, none black (root_tubes.region_colors in the Maya scripts reads it).
std::array<float, 3> rootTubeColor(std::size_t k);

// The point (u, v) carried by the map a closed polygon `cage` (section coordinates) makes onto
// `to` (a world point per cage point): mean value coordinates (Floater), so a point on the cage
// lands on `to` (linearly along each edge) and one inside moves smoothly with it. (A slice's root
// loop on its root's drawn loop: GuideHierarchy::layRootRing.)
Vec3f cageMap(const std::vector<SectionPoint>& cage, const std::vector<Vec3f>& to, const SectionPoint& q);

// Guides hidden one by one (the app's radial menu > Visibility): a guide layer, 1 hidden, inherited
// as the freeze mask is. A hidden guide is not drawn, cannot be picked and no brush touches it (it is
// locked as well as hidden); the hair it guides still grows. The freeze helpers set it (brush.h:
// soloGuides(h, keep, kHiddenLayer) hides the rest, unfreezeAll(h, kHiddenLayer) shows every guide,
// invertHidden(h) swaps the shown and the hidden).
inline constexpr const char* kHiddenLayer = "hidden";
// Whether a guide is hidden: its hidden layer (its own, else inherited) 0.5 or more.
bool guideHidden(const GuideHierarchy& hierarchy, const HierarchyGuide& guide);
// Whether any guide is hidden.
bool anyGuideHidden(const GuideHierarchy& hierarchy);

}  // namespace groomlab
