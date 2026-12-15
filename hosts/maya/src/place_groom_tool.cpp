// SPDX-License-Identifier: Apache-2.0
#include "place_groom_tool.h"

#include <maya/M3dView.h>
#include <maya/MArgParser.h>
#include <maya/MCursor.h>
#include <maya/MGlobal.h>
#include <maya/MPoint.h>
#include <maya/MStringArray.h>
#include <maya/MUIDrawManager.h>
#include <maya/MVector.h>

#include "command_args.h"
#include "guarded.h"

namespace groomlab::maya {

namespace {
const char* kRingsFlag[] = {"-rg", "-rings"};
const char* kDebugEventFlag[] = {"-dbe", "-debugEvent"};
}  // namespace

PlaceGroomContext::PlaceGroomContext() { setTitleString("GroomLab Place Groom"); }

void PlaceGroomContext::getClassName(MString& name) const { name = "groomLabPlaceGroom"; }

void PlaceGroomContext::toolOnSetup(MEvent&) {
    setCursor(MCursor::crossHairCursor);
    setHelpString("Place Groom: click to set it down; drag: move; Ctrl+drag: turn; Shift+drag: size; Enter: done; Esc: cancel.");
    send("on", 0, 0, false, false);
}

void PlaceGroomContext::toolOffCleanup() {
    rings.clear();
    send("off", 0, 0, false, false);
    M3dView::scheduleRefreshAllViews();
}

void PlaceGroomContext::completeAction() { send("done", 0, 0, false, false); }
void PlaceGroomContext::abortAction() { send("cancel", 0, 0, false, false); }

void PlaceGroomContext::send(const char* kind, short x, short y, bool turn, bool size) {
    MString command("import groomlab.library_placing as _lp; _lp.event('");
    command += MString(kind) + "', " + int(x) + ", " + int(y) + ", '" + (turn ? "turn" : size ? "size" : "move") + "')";
    MGlobal::executePythonCommand(command, false, false);
}

void PlaceGroomContext::sendMouse(const char* kind, MEvent& event) {
    short x = 0, y = 0;
    event.getPosition(x, y);
    send(kind, x, y, event.isModifierControl(), event.isModifierShift());
    // Drawn now: a scheduled refresh waits for the mouse to stop.
    M3dView::active3dView().refresh(false, true);
}

MStatus PlaceGroomContext::doPtrMoved(MEvent& event, MHWRender::MUIDrawManager&, const MHWRender::MFrameContext&) {
    return guarded("PlaceGroomContext::doPtrMoved", [&]() -> MStatus {
        sendMouse("hover", event);
        return MS::kSuccess;
    });
}

MStatus PlaceGroomContext::doPress(MEvent& event, MHWRender::MUIDrawManager&, const MHWRender::MFrameContext&) {
    return guarded("PlaceGroomContext::doPress", [&]() -> MStatus {
        if (event.mouseButton() == MEvent::kLeftMouse) sendMouse("press", event);
        return MS::kSuccess;
    });
}

MStatus PlaceGroomContext::doDrag(MEvent& event, MHWRender::MUIDrawManager&, const MHWRender::MFrameContext&) {
    return guarded("PlaceGroomContext::doDrag", [&]() -> MStatus {
        sendMouse("drag", event);
        return MS::kSuccess;
    });
}

MStatus PlaceGroomContext::doRelease(MEvent& event, MHWRender::MUIDrawManager&, const MHWRender::MFrameContext&) {
    return guarded("PlaceGroomContext::doRelease", [&]() -> MStatus {
        sendMouse("release", event);
        return MS::kSuccess;
    });
}

MStatus PlaceGroomContext::drawFeedback(MHWRender::MUIDrawManager& draw, const MHWRender::MFrameContext&) {
    return guarded("PlaceGroomContext::drawFeedback", [&]() -> MStatus {
        if (rings.size() < 7) return MS::kSuccess;
        draw.beginDrawable(MUIDrawManager::kNonSelectable);
        draw.beginDrawInXray();
        draw.setColor(MColor(1.0f, 0.9f, 0.4f));
        draw.setLineWidth(2.0f);
        for (std::size_t i = 0; i + 6 < rings.size(); i += 7) {
            const double* r = &rings[i];
            draw.circle(MPoint(r[0], r[1], r[2]), MVector(r[3], r[4], r[5]), r[6], false);
        }
        draw.endDrawInXray();
        draw.endDrawable();
        return MS::kSuccess;
    });
}

const char* PlaceGroomContextCmd::kName = "groomLabPlaceGroomCtx";

void* PlaceGroomContextCmd::creator() { return new PlaceGroomContextCmd(); }

MPxContext* PlaceGroomContextCmd::makeObj() {
    context_ = new PlaceGroomContext();
    return context_;
}

MStatus PlaceGroomContextCmd::appendSyntax() {
    MSyntax s = syntax();
    s.addFlag(kRingsFlag[0], kRingsFlag[1], MSyntax::kString);
    s.addFlag(kDebugEventFlag[0], kDebugEventFlag[1], MSyntax::kString);
    return MS::kSuccess;
}

MStatus PlaceGroomContextCmd::doEditFlags() {
    return guarded("PlaceGroomContextCmd::doEditFlags", [&]() -> MStatus {
        if (!context_) return MS::kFailure;
        MArgParser args = parser();
        MString text;
        if (args.isFlagSet(kRingsFlag[0]) && args.getFlagArgument(kRingsFlag[0], 0, text)) {
            MStringArray words;
            text.split(' ', words);
            context_->rings.clear();
            for (unsigned i = 0; i < words.length(); ++i) context_->rings.push_back(words[i].asDouble());
        }
        if (args.isFlagSet(kDebugEventFlag[0]) && args.getFlagArgument(kDebugEventFlag[0], 0, text)) {
            MStringArray words;
            text.split(' ', words);
            if (words.length() < 3) return fail(kName, "-debugEvent takes \"kind x y [turn|size]\" (view coordinates)");
            const MString how = words.length() > 3 ? words[3] : MString();
            context_->send(words[0].asChar(), short(words[1].asInt()), short(words[2].asInt()), how == "turn", how == "size");
        }
        return MS::kSuccess;
    });
}

}  // namespace groomlab::maya
