// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

#include <maya/MPxContext.h>
#include <maya/MPxContextCommand.h>

#include "groomlab/scale_placement.h"

namespace groomlab::maya {

// The Scales node's Place Scales tool (issue 181): a crosshair over the groom's scalp; a press on the
// skin and a drag draw one scale pointing down the screen (the core's ScalePlacingTool: its run across
// the screen the length, its rise the turn about the base), a click places another like the last
// drag, Ctrl+click removes the nearest placed one and Ctrl+drag every one along its path (on
// release). Each stroke sets the node's `placed` param through groomlab.scale_placing.set_placed (one
// undo step), then the groom is evaluated and drawn at once. It draws the scale being drawn and a dot at each
// placed scale's base.
class PlaceScalesContext : public MPxContext {
public:
    PlaceScalesContext();
    void getClassName(MString& name) const override;  // "groomLabPlaceScales"
    void toolOnSetup(MEvent& event) override;
    void toolOffCleanup() override;

    MStatus doPress(MEvent& event, MHWRender::MUIDrawManager& draw, const MHWRender::MFrameContext& ctx) override;
    MStatus doDrag(MEvent& event, MHWRender::MUIDrawManager& draw, const MHWRender::MFrameContext& ctx) override;
    MStatus doRelease(MEvent& event, MHWRender::MUIDrawManager& draw, const MHWRender::MFrameContext& ctx) override;
    MStatus drawFeedback(MHWRender::MUIDrawManager& draw, const MHWRender::MFrameContext& ctx) override;

    // A stroke as the mouse would make it (view coordinates, y up): press at (x0, y0), drag to
    // (x1, y1), release. Returns the scales the node holds after it (-1: no groom, node or skin).
    int stroke(short x0, short y0, short x1, short y1, bool remove);
    int placedCount() const;

    std::string groom;  // the groom shape (empty: the active groom)
    std::string node;   // its Scales node

private:
    bool readNode(std::string* placed, PlacingSettings* settings) const;
    bool begin(short x, short y, bool remove);
    void end();

    ScalePlacingTool tool_;
    PlacingSettings settings_;  // the node's, read at the press
};

// groomLabPlaceScalesCtx: creates and edits Place Scales contexts.
//   groomLabPlaceScalesCtx -e -groom <groomShape> -node <Scales node> ctxName
//   groomLabPlaceScalesCtx -e -debugStroke "x0 y0 x1 y1" [-debugRemove] ctxName   (tests: view coordinates)
//   groomLabPlaceScalesCtx -q -placedCount ctxName | -q -node | -q -groom
class PlaceScalesContextCmd : public MPxContextCommand {
public:
    static const char* kName;
    static void* creator();
    MPxContext* makeObj() override;
    MStatus appendSyntax() override;
    MStatus doEditFlags() override;
    MStatus doQueryFlags() override;

private:
    PlaceScalesContext* context_ = nullptr;
};

}  // namespace groomlab::maya
