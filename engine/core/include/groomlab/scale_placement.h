// SPDX-License-Identifier: Apache-2.0
#pragma once

// Scales placed by hand (the Scales node's Manual Placement): each one a point on the skin, a turn
// about the skin's normal there, a length and which of the node's placing meshes it is. They are
// kept in the node's own `placed` param (JSON), so they save with the graph in every host and the
// groom file; the node lays them out as it lays its other scales (each on a strand of its own the
// set carries as an anchor: InstanceSet::anchors). The tool that places them (every host's) is a
// click-drag on the skin: placeScaleByDrag turns the drag into a scale, pickPlacingMesh picks its
// mesh.

#include <cstdint>
#include <string>
#include <vector>

#include "groomlab/math.h"
#include "groomlab/strand_set.h"
#include "groomlab/view_projection.h"

namespace groomlab {

class ScalpMesh;

struct PlacedScale {
    StrandRoot root;      // where its base sits on the scalp (rest-pose barycentrics: it rides the skin)
    float angle = 0.0f;   // radians about the skin's normal from the scalp's fixed direction there (acrossAt)
    float length = 1.0f;  // its plate's length, scene units (the breadth follows the node's proportions)
    int mesh = 0;         // which of the node's placing meshes (its place in the list)
    std::uint64_t id = 0; // stable, unique within the node (the next free one when placed)
    Vec3f position;       // where its base was on the skin when placed (found again on another mesh)
};

// The node's `placed` param as scales: {"scalp": the topology its roots are on
// (ScalpMesh::topologyHash), "scales": [[face, u, v, angle, length, mesh, id, x, y, z], ...]} (a bare
// list of scales too). `scalp` gets the topology (0: unknown). Malformed or empty text: none.
// Entries that do not read are left out.
std::vector<PlacedScale> placedScalesFromJson(const std::string& text, std::uint64_t* scalp = nullptr);
std::string placedScalesJson(const std::vector<PlacedScale>& scales, std::uint64_t scalp);
// `scales` (rooted on the mesh of topology `topology`) on `mesh`: as they are when it is that mesh,
// else each rooted at the point of `mesh` nearest where it was placed (a scalp subdivided another
// way: the render's), its angle kept. Those that find no root are left out.
std::vector<PlacedScale> placedScalesOn(const ScalpMesh& mesh, std::vector<PlacedScale> scales, std::uint64_t topology);

// The direction on the skin a placed scale points along (unit, flat on the skin at its root), as the
// scalp lies now; zero when its root is not on `scalp`.
Vec3f placedScaleDirection(const ScalpMesh& scalp, const PlacedScale& scale);
// The angle (placed scales' terms) that points along `direction` (laid flat on the skin) at `root`.
float placedScaleAngle(const ScalpMesh& scalp, const StrandRoot& root, const Vec3f& direction);

// A drag of the placing tool as a scale: pressed on the skin at `root`, `length` long (scene units)
// and turned `turnDegrees` about the root (the drag's rise on screen), `screenDown` the view's down in
// world space. The scale points down the screen (screenDown laid on the skin), turned about the
// normal by turnDegrees (positive: counter-clockwise seen from outside). `mesh` and `id` are left
// for the caller.
PlacedScale placeScaleByDrag(const ScalpMesh& scalp, const StrandRoot& root, const Vec3f& screenDown, float length,
                             float turnDegrees);

// The degrees a drag's rise turns a placed scale by: per pixel up the screen.
constexpr float kPlaceTurnPerPixel = 0.5f;
// Pixels a drag must go before it is one (shorter: a click, reusing the last drag's scale).
constexpr float kPlaceDeadZone = 4.0f;

// Which placing mesh the next scale takes: with `random`, one drawn by `shares` (each mesh's weight,
// missing ones 1, all 0: even) from `draw` (0-1); else `current` (clamped into the list). `count`:
// the meshes listed (at least 1).
int pickPlacingMesh(int count, bool random, const std::vector<float>& shares, float draw, int current = 0);

// The next free id among `scales` (one past the largest; 1 for none).
std::uint64_t nextPlacedScaleId(const std::vector<PlacedScale>& scales);

// The index of the placed scale whose base is nearest `point` within `radius` (scene units), -1
// when none is (the tool's Ctrl+click removes it).
int nearestPlacedScale(const ScalpMesh& scalp, const std::vector<PlacedScale>& scales, const Vec3f& point, float radius);

// A placed scale's footprint as the tool previews it: the four corners of its plate flat on the
// skin (base left, base right, tip right, tip left), `breadthRatio` its breadth over its length.
std::vector<Vec3f> placedScaleOutline(const ScalpMesh& scalp, const PlacedScale& scale, float breadthRatio);

// What the placing tool reads of its Scales node.
struct PlacingSettings {
    int meshes = 1;              // the meshes it places (placeMeshes, else the node's prototypes)
    bool random = false;         // placeOrder "random" (else cycle: each the list's next)
    std::vector<float> shares;   // placeShare1..: each mesh's weight
    float breadthRatio = 0.6f;   // the node's breadth over its length (the preview's footprint)
    float firstLength = 1.0f;    // a click before any drag: the node's plate length
    std::uint64_t seed = 0;      // the node's seed (the random mesh of each id)
};

// What the placing tool reads of Scales node `node` in a graph (its JSON: a host's stored graph, the
// groom file's), every param as saved else its spec default (a map: the default; the preview only):
// `placed`, its `placed` param, and the settings. False when the graph has no Scales node of that
// name. Every host's tool reads its node through this.
bool placingSettingsOf(const std::string& graphJson, const std::string& node, std::string* placed, PlacingSettings* settings);

// The placing tool (every host's): press on the skin, drag, release. In view coordinates (pixels, x
// right, y up from the bottom: ToolView's). A scale points down the screen from where it was
// pressed; the drag's run across the screen (either way) is its length, its rise turns it about its
// root (kPlaceTurnPerPixel). A click without a drag (under kPlaceDeadZone) places one as the last
// drag made it (before any: firstLength, straight down). With `remove` (the host's Ctrl) a click
// takes away the placed scale whose base is nearest within kRemovePixels, and a drag paints over
// them: every one whose base is within that reach of its path goes, on release.
class ScalePlacingTool {
public:
    static constexpr float kRemovePixels = 16.0f;

    // False when (x, y) misses the skin: nothing starts.
    bool press(const ToolView& view, const ScalpMesh& scalp, float x, float y, bool remove);
    void drag(const ToolView& view, const ScalpMesh& scalp, float x, float y);
    // The node's `placed` param after the stroke (`placed`: before it), or empty when the stroke
    // changes nothing (removing none). Ends the stroke.
    std::string release(const ScalpMesh& scalp, const std::string& placed, const PlacingSettings& settings);
    void cancel() { active_ = false; }

    bool active() const { return active_; }
    bool removing() const { return active_ && remove_; }
    // The scale the stroke would place now (not while removing), its mesh not yet picked.
    PlacedScale preview(const ScalpMesh& scalp, const PlacingSettings& settings) const;
    // Its footprint (placedScaleOutline), empty while removing or idle.
    std::vector<Vec3f> previewOutline(const ScalpMesh& scalp, const PlacingSettings& settings) const;
    // While removing: which of `scales` (rooted on `scalp`) the stroke takes away so far (ascending).
    std::vector<int> removing(const ScalpMesh& scalp, const std::vector<PlacedScale>& scales) const;
    // Where it was pressed on the skin, and where the stroke is now (removing: the last hit).
    Vec3f pressPoint() const { return hit_; }
    Vec3f currentPoint() const { return current_; }
    // The world radius a removing stroke reaches.
    float removeRadius() const { return removeRadius_; }

private:
    bool active_ = false, remove_ = false, dragged_ = false;
    float pressX_ = 0.0f, pressY_ = 0.0f, x_ = 0.0f, y_ = 0.0f;
    StrandRoot root_;
    Vec3f hit_, current_, down_;  // the press on the skin, the stroke now, the screen's down in world space (unit)
    std::vector<Vec3f> path_;     // a removing stroke's path on the skin
    float perPixel_ = 0.0f;       // scene units a pixel across the screen at the press
    float removeRadius_ = 0.0f;
    // The last drag (a click places its like): length and turn.
    bool hasLast_ = false;
    float lastLength_ = 0.0f, lastTurn_ = 0.0f;
};

}  // namespace groomlab
