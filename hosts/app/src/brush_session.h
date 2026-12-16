// SPDX-License-Identifier: Apache-2.0
#pragma once

// The interactive tools on the open groom, without a window: the core's BrushTool (stroke.h)
// over a host that reads the document's session and hands each stroke's edit to the document's
// history, driven in widget pixels (y down) of the view the host sets (the viewport's camera and
// size, tool_view.h); the hover's lines and the brush ring as overlay geometry the renderer
// draws; guide picking for the Select tool (guide_selection.h). No Qt widgets: the tests drive
// it as the viewport does, and the CLI's --stroke runs through it.

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <QPointF>
#include <QVector3D>

#include "camera.h"
#include "groomlab/editor/tool_overlay.h"
#include "groomlab/editor/tool_select.h"
#include "groomlab/editor/tool_settings.h"
#include "groomlab/display.h"
#include "groomlab/groom_session.h"
#include "groomlab/guide_selection.h"
#include "groomlab/scale_placement.h"
#include "groomlab/stroke.h"
#include "tool_view.h"

namespace groomlab::app {

class GroomDocument;
class DocumentStrokeHost;

class BrushSession {
public:
    BrushSession();
    ~BrushSession();
    BrushSession(const BrushSession&) = delete;
    BrushSession& operator=(const BrushSession&) = delete;

    // The groom to brush (null: none); a stroke in flight is dropped.
    void setDocument(GroomDocument* document);
    GroomDocument* document() const { return document_; }
    // The view the mouse positions are in: the camera over a widget of this size, and where the
    // ring sits when the cursor is off the scalp (the camera's target: that depth).
    void setView(const OrbitCamera& camera, int width, int height);
    const ToolView& view() const { return view_; }
    int width() const { return width_; }
    int height() const { return height_; }

    BrushToolSettings& settings() { return tool_.settings; }
    const BrushToolSettings& settings() const { return tool_.settings; }
    // The core's tool itself: Clone's source (clip, armCapture, clearClip) for the card.
    BrushTool& tool() { return tool_; }
    // The rail's tools by the catalog's ids (brush_catalog.h): a brush mode (BrushToolSettings::
    // setMode) or "freeze", the Paint brush on the guides' freeze mask toward 1 (Ctrl: toward 0,
    // unfreeze), as Maya's freeze_tool starts it; the other brushes leave frozen guides alone
    // (brush.h's BrushSettings::freeze) and the display draws them in the theme's frozen color.
    // Leaving Freeze puts back what Paint painted before. Throws std::invalid_argument for an
    // unknown id, leaving the settings as they were.
    void setTool(const std::string& id);
    // The catalog id of the tool the settings make: "freeze" while they paint the freeze mask on
    // the guides, "shape" in the Tube tool's root mode (its card stays), else settings().modeName().
    std::string toolId() const;
    // The view's density while a stroke is live (ViewRequest::sculptDensity): the strands step
    // back to this fraction so each dab evaluates fast; the release evaluates them all again.
    float sculptDensity = 1.0f;
    // The most segments a strand carries while a stroke is live (ViewRequest::sculptSegments; 0: all).
    int sculptSegments = kSculptSegments;
    // The Select tool hides what the selection leaves out instead of freezing it (select()); the
    // window clears it when the tool changes.
    bool selectHides = false;
    // The radial menu's Selects (its Select tool item): a pick takes any guide shown, whatever group
    // or level the brushes work on (as Visibility > Select's does). Off when the tool changes.
    bool selectAnyGroup = false;
    // Shot sculpting (the core's, as Maya's Sculpt tab): with `on`, strokes reshape the groom as
    // shown at `seconds` (frame `frame`) and record the difference into the corrective layer
    // `layer` (made at that time when the groom has none of the name) instead of the guides.
    void setShotSculpt(bool on, double seconds = 0.0, long frame = 0, const std::string& layer = {});
    bool shotSculpt() const { return shot_; }
    const std::string& shotLayer() const { return shotLayer_; }

    // ---- Strokes (widget pixels) --------------------------------------------------------------
    // A press starts a stroke (Shift: waits for a drag or a click); false when none could (no
    // groom, no scalp: lastError says). Moves continue it (each dab previews through the
    // session: the host evaluates and redraws after one); the release commits it to the document.
    bool press(const QPointF& at, float pressure, unsigned modifiers);
    void move(const QPointF& at, float pressure);
    StrokeRelease release();
    void cancel();  // drops the stroke without committing it
    bool stroking() const { return tool_.stroking(); }
    // The Length Keys tool (Tool::Lengths, length_key_tool.h): an edit of its keys through the
    // session's host (the Keys box: a key's scale, Apply...), false when no groom is open or it
    // threw (lastError says). The overlay draws its keys while it is the tool.
    LengthKeyTool& lengths() { return tool_.lengths(); }
    bool editLengths(const char* what, const std::function<void(LengthKeyTool&, StrokeHost&, const BrushToolSettings&)>& fn);
    // Unfreeze All ("unfreeze_all") or Invert Frozen ("invert") on the Sculpt or SculptStrands node
    // the brushes shape (stroke.h sculptFreezeEdit: kept in the node, one undo step); false when no
    // node is targeted (the caller unfreezes the groom's guides) or it threw (lastError says).
    bool sculptFreeze(const std::string& op);
    // The Roots brush's root mode (Tool::Roots, root_tube_tool.h): its buttons through the
    // session's host (start, Finish edit, Undo CV, Duplicate, Delete...), false when no groom is
    // open or it threw (lastError says); the overlay's root outlines follow. startRoots makes it
    // the tool ("place", "edit" or "select"); leaveRoots puts the root tool away, the Roots brush
    // still picked (its next click starts Draw root: the core's BrushTool::press).
    RootTubeTool& roots() { return tool_.roots(); }
    bool rootMode() const { return tool_.settings.tool == BrushToolSettings::Tool::Roots && tool_.roots().active(); }
    bool startRoots(RootTubeTool::Mode mode);
    void leaveRoots();
    bool editRoots(const char* what, const std::function<void(RootTubeTool&, StrokeHost&)>& fn);
    // The root outlines read again (after an undo or redo: the tool takes the groom as it is).
    void refreshRoots();
    // What the root mode draws (RootOverlayGeometry: fills, edges, dots), with the overlay's version.
    const RootOverlayGeometry& rootOverlay() const { return rootOverlay_; }
    // A whole stroke through press, moves and release (tests, the CLI): true when it changed something.
    bool stroke(const std::vector<QPointF>& points, float pressure = 1.0f, unsigned modifiers = 0);
    // The level (and group) of the guide under the cursor becomes the brush's; -2 when no guide
    // is there.
    int pickLevel(const QPointF& at);
    // Whether the document's history moved since the last press (the root mode commits on a
    // press, a release or neither: the host evaluates only when it did).
    bool committedSincePress() const;
    // What went wrong in the last press, move or release ("" when nothing): the stroke was dropped.
    const std::string& lastError() const { return error_; }
    // The core's warnings since the last clear (a stroke that touched nothing says why).
    std::vector<std::string> takeWarnings();

    // ---- Place Scales (the Scales node's Manual Placement, issue #181) ---------------------------
    // While on, the mouse places scales on Scales node `node` instead of brushing: the core's
    // ScalePlacingTool (every host's) through press, move and release (Ctrl removes), each stroke
    // one undo step on the node's `placed` param; the overlay draws the placed scales' bases (red:
    // a removing stroke's), the footprint a drag would place, a removing stroke's reach. Picking
    // a brush (setTool) or leaving the brush mode ends it.
    void startPlacingScales(const std::string& node);
    void stopPlacingScales();
    const std::string& placingScales() const { return placing_; }

    // ---- Hover and the overlay -----------------------------------------------------------------
    // Whether the hover outlines the guides a press would touch: the guides shown (their eye) and
    // their Highlight on (the guides display's).
    void setHighlightsGuides(bool on);
    // The cursor at `at` (not pressed): the guides the brush would touch and the ring under it
    // go into the overlay. The ring alone while a stroke is live; clearHover empties it.
    void hover(const QPointF& at);
    // The ring's look: the theme's tone for the shaping brushes (linear RGB; unset: the core's), and
    // what a held key makes of the stroke (0 none, 1 Reverse: a warm dashed ring, 2 Smooth: its own tone).
    void setRingTone(const std::array<float, 3>& linear) { ringTone_ = linear; ringToneSet_ = true; }
    void setHoverState(int state) { hoverState_ = state; }
    void clearHover();
    // The Select tool's box between two widget corners, drawn at the camera target's depth.
    void showBox(const QPointF& a, const QPointF& b);
    // The lines the renderer draws over the view (colored, no depth test): the hovered guides,
    // the brush ring on the scalp, a Part or Flow stroke's path so far. The version moves when
    // they change.
    const DisplayGeometry& overlay() const { return overlay_; }
    std::uint64_t overlayVersion() const { return overlayVersion_; }
    // Where the ring sits and how big it is (world units), from the last hover or move; valid
    // while the cursor is over the view.
    bool ringValid() const { return ringValid_; }
    const Vec3f& ringCenter() const { return ringCenter_; }
    float ringRadius() const { return ringRadius_; }

    // ---- Guide selection (the Select tool) -------------------------------------------------------
    // A click (one point) or a box (two corners) in widget pixels: the guides of the brush's
    // level or group (not hidden) picked, combined with the selection by `mode`, set on the
    // document. Returns how many guides the pick found.
    // `solo` (the Select tool): every guide not selected frozen, an undo step when that changed
    // anything (a plain pick of nothing unfreezes every guide). With selectHides (the radial menu's
    // Visibility > Select) the pick, of any group or level, decides only what shows (hideToPick:
    // the rest hidden and locked; a plain pick of nothing shows every guide); the selection and the
    // freeze mask are left as they are.
    std::size_t select(const std::vector<QPointF>& lasso, SelectMode mode, bool solo = false);
    // The hierarchy guides are picked from (as shown); null without a groom.
    std::shared_ptr<const GuideHierarchy> shownHierarchy() const;

    // The stroke document evaluated ahead with the view's request (idle time before a stroke).
    void warm(const ViewRequest& request);

private:
    std::array<float, 2> port(const QPointF& at) const { return toPort(at, height_); }
    void appendLengths(const std::array<float, 2>& p);  // the Length Keys tool's keys
    void rebuildOverlay(const QPointF& at, bool withLines);
    // The world point under a port pixel at the camera target's depth; false off the view.
    bool atTargetDepth(const std::array<float, 2>& pixel, Vec3f& out) const;
    bool linked();  // the groom follows the library (GroomDocument::linkRefusal, its words the error): not brushed here
    void guard(const char* what, const std::function<void()>& fn);
    void showPlacing(const QPointF& at);  // Place Scales' overlay
    std::string placing_;                    // the Scales node Place Scales is on ("" off)
    ScalePlacingTool placer_;
    PlacingSettings placingSettings_;        // read at its press (the preview's footprint)

    GroomDocument* document_ = nullptr;
    std::unique_ptr<DocumentStrokeHost> host_;
    bool highlights_ = true;  // setHighlightsGuides
    BrushTool tool_;
    ToolView view_;
    int width_ = 0, height_ = 0;
    QVector3D target_;
    DisplayGeometry overlay_;
    RootOverlayGeometry rootOverlay_;
    std::uint64_t overlayVersion_ = 0;
    bool ringValid_ = false;
    std::array<float, 3> ringTone_{1.0f, 1.0f, 1.0f};
    bool ringToneSet_ = false;
    int hoverState_ = 0;
    Vec3f ringCenter_;
    float ringRadius_ = 0.0f;
    // The scalp's line of symmetry (symmetrySeam), drawn red while symmetry is on; kept until the
    // scalp or the symmetry changes.
    SeamCache seam_;  // the scalp's line of symmetry while it stays the same (tool_overlay.h)
    std::string error_;
    std::size_t pressIndex_ = 0;
    std::string pressText_;
    bool shot_ = false;
    double shotSeconds_ = 0.0;
    long shotFrame_ = 0;
    std::string shotLayer_;
    // What Paint painted before Freeze took the brush (setTool puts it back).
    FreezeKept beforeFreeze_;  // what Paint painted before Freeze took the brush (tool_settings.h)
};


}  // namespace groomlab::app
