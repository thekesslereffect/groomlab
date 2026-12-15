// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

#include <maya/MPxContext.h>
#include <maya/MPxContextCommand.h>

namespace groomlab::maya {

// The viewport side of placing a library groom by hand (groomlab.library_placing, the core's
// PatchPlacer): the mouse, Enter and Esc go to library_placing.event, which moves the groom; drawn
// here are the rings round it.
class PlaceGroomContext : public MPxContext {
public:
    PlaceGroomContext();
    void getClassName(MString& name) const override;  // "groomLabPlaceGroom"
    void toolOnSetup(MEvent& event) override;
    void toolOffCleanup() override;
    void completeAction() override;  // Enter
    void abortAction() override;     // Esc

    MStatus doPtrMoved(MEvent& event, MHWRender::MUIDrawManager& draw, const MHWRender::MFrameContext& ctx) override;
    MStatus doPress(MEvent& event, MHWRender::MUIDrawManager& draw, const MHWRender::MFrameContext& ctx) override;
    MStatus doDrag(MEvent& event, MHWRender::MUIDrawManager& draw, const MHWRender::MFrameContext& ctx) override;
    MStatus doRelease(MEvent& event, MHWRender::MUIDrawManager& draw, const MHWRender::MFrameContext& ctx) override;
    MStatus drawFeedback(MHWRender::MUIDrawManager& draw, const MHWRender::MFrameContext& ctx) override;

    // "hover", "press", "drag", "release", "done", "cancel", "on" or "off" at a view position (y up).
    void send(const char* kind, short x, short y, bool turn, bool size);

    // Each 7 numbers: a middle, a way out, a radius.
    std::vector<double> rings;

private:
    void sendMouse(const char* kind, MEvent& event);
};

// groomLabPlaceGroomCtx: creates and edits Place Groom contexts.
//   groomLabPlaceGroomCtx -e -rings "x y z nx ny nz r ..." ctxName
//   groomLabPlaceGroomCtx -e -debugEvent "press 300 200 [turn|size]" ctxName   (tests: view coordinates)
class PlaceGroomContextCmd : public MPxContextCommand {
public:
    static const char* kName;
    static void* creator();
    MPxContext* makeObj() override;
    MStatus appendSyntax() override;
    MStatus doEditFlags() override;

private:
    PlaceGroomContext* context_ = nullptr;
};

}  // namespace groomlab::maya
