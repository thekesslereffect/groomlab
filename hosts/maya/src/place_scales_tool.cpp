// SPDX-License-Identifier: Apache-2.0
#include "place_scales_tool.h"

#include <algorithm>
#include <cmath>
#include <memory>

#include <nlohmann/json.hpp>

#include <maya/M3dView.h>
#include <maya/MArgParser.h>
#include <maya/MCursor.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MGlobal.h>
#include <maya/MPlug.h>
#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MSelectionList.h>
#include <maya/MStringArray.h>
#include <maya/MUIDrawManager.h>
#include <maya/MViewport2Renderer.h>

#include "active_groom.h"
#include "command_args.h"
#include "groom_shape.h"
#include "groomlab/graph.h"
#include "groomlab/instances.h"
#include "groomlab/operators.h"
#include "guarded.h"
#include "tool_view.h"

namespace groomlab::maya {

namespace {

const char* kGroomFlag[] = {"-g", "-groom"};
const char* kNodeFlag[] = {"-n", "-node"};
const char* kDebugStrokeFlag[] = {"-dbs", "-debugStroke"};
const char* kDebugRemoveFlag[] = {"-dbr", "-debugRemove"};
const char* kPlacedCountFlag[] = {"-pc", "-placedCount"};

std::string pythonString(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\\' || c == '\'') out += '\\';
        out += c;
    }
    return out + "'";
}

// The groom shape by name (its transform's shape too), else the active groom.
bool groomPath(const std::string& name, MDagPath& out) {
    if (!name.empty()) {
        MSelectionList list;
        if (list.add(name.c_str()) == MS::kSuccess && list.getDagPath(0, out) == MS::kSuccess) {
            out.extendToShape();
            return dynamic_cast<GroomShape*>(MFnDagNode(out).userNode()) != nullptr;
        }
        return false;
    }
    return activeGroom(out);
}

GroomShape* shapeOf(const MDagPath& path) { return dynamic_cast<GroomShape*>(MFnDagNode(path).userNode()); }

MPoint point(const Vec3f& v) { return MPoint(v.x, v.y, v.z); }

}  // namespace

PlaceScalesContext::PlaceScalesContext() { setTitleString("GroomLab Place Scales"); }

void PlaceScalesContext::getClassName(MString& name) const { name = "groomLabPlaceScales"; }

void PlaceScalesContext::toolOnSetup(MEvent&) {
    setCursor(MCursor::crossHairCursor);
    setHelpString("Place Scales: drag on the skin to draw a scale pointing down the screen (right or left: its length; "
                  "up or down: its turn); click: another like the last; Ctrl+click or Ctrl+drag: remove placed scales.");
    M3dView::scheduleRefreshAllViews();
}

void PlaceScalesContext::toolOffCleanup() {
    tool_.cancel();
    // The node's panel shows the tool off (its Place Scales button).
    MGlobal::executePythonCommand("import groomlab.scale_placing as _sp; _sp.tool_changed()", false, true);
    M3dView::scheduleRefreshAllViews();
}

bool PlaceScalesContext::readNode(std::string* placed, PlacingSettings* settings) const {
    MDagPath path;
    if (node.empty() || !groomPath(groom, path)) return false;
    MStatus status;
    const MPlug plug = MFnDependencyNode(path.node()).findPlug("graph", true, &status);
    if (!status) return false;
    const nlohmann::json graph = nlohmann::json::parse(plug.asString().asChar(), nullptr, false);
    if (!graph.is_object() || !graph.contains("nodes") || !graph["nodes"].is_array()) return false;
    const nlohmann::json* found = nullptr;
    for (const nlohmann::json& n : graph["nodes"]) {
        if (n.is_object() && n.value("name", std::string()) == node && n.value("type", std::string()) == op::kScales) found = &n;
    }
    if (!found) return false;
    const nlohmann::json params = found->value("params", nlohmann::json::object());
    // A param's number as saved, else its spec default (a map: the default, the tool's preview only).
    const std::unique_ptr<Operator> defaults = OperatorRegistry::instance().create(op::kScales);
    auto number = [&](const char* name) {
        const auto it = params.find(name);
        return it != params.end() && it->is_number() ? it->get<double>() : defaults->params().getDouble(name);
    };
    auto text = [&](const char* name) {
        const auto it = params.find(name);
        return it != params.end() && it->is_string() ? it->get<std::string>() : defaults->params().getString(name);
    };
    *placed = text("placed");
    std::vector<std::string> meshes = instancePrototypeNames(text("placeMeshes"));
    meshes.erase(std::remove_if(meshes.begin(), meshes.end(), [](const std::string& m) { return m.empty(); }), meshes.end());
    if (meshes.empty()) meshes = instancePrototypeNames(text("prototype"));
    settings->meshes = std::max<int>(1, static_cast<int>(meshes.size()));
    const auto order = params.find("placeOrder");
    settings->random = (order != params.end() && order->is_string() ? order->get<std::string>() : defaults->params().getString("placeOrder")) == "random";
    settings->shares.clear();
    for (int i = 0; i < 8; ++i) settings->shares.push_back(static_cast<float>(number(("placeShare" + std::to_string(i + 1)).c_str())));
    const bool byNode = text("sizeBy") == "node";
    const double length = byNode ? number("plateLength") : 1.0;
    settings->breadthRatio = static_cast<float>(byNode ? number("breadth") / std::max(length, 1e-6) : number("aspect"));
    settings->firstLength = static_cast<float>(std::max(length, 1e-4));
    const auto seed = params.find("seed");
    settings->seed = seed != params.end() && seed->is_number_integer() ? seed->get<std::uint64_t>() : 0;
    return true;
}

bool PlaceScalesContext::begin(short x, short y, bool remove) {
    MDagPath path;
    std::string placed;
    if (!groomPath(groom, path) || !readNode(&placed, &settings_)) {
        MGlobal::displayWarning("GroomLab Place Scales: pick a Scales node of a groom (its Place Scales button)");
        return false;
    }
    GroomShape* shape = shapeOf(path);
    const MeshPtr scalp = shape ? shape->evaluatedScalp() : nullptr;
    if (!scalp) return false;
    return tool_.press(activeToolView(), *scalp, x, y, remove);
}

void PlaceScalesContext::end() {
    if (!tool_.active()) return;
    MDagPath path;
    std::string placed;
    PlacingSettings settings;
    if (!groomPath(groom, path) || !readNode(&placed, &settings)) {
        tool_.cancel();
        return;
    }
    GroomShape* shape = shapeOf(path);
    const MeshPtr scalp = shape ? shape->evaluatedScalp() : nullptr;
    if (!scalp) {
        tool_.cancel();
        return;
    }
    const bool removing = tool_.removing();
    const std::string next = tool_.release(*scalp, placed, settings);
    if (next.empty()) {
        if (removing) MGlobal::displayInfo("GroomLab Place Scales: no placed scale there to remove");
        return;
    }
    MGlobal::executePythonCommand(MString("import groomlab.scale_placing as _sp; _sp.set_placed(") +
                                      pythonString(path.fullPathName().asChar()).c_str() + ", " + pythonString(node).c_str() +
                                      ", " + pythonString(next).c_str() + ", " + (removing ? "True" : "False") + ")",
                                  false, true);
    // Shown at once: the groom evaluated with the new scales, then drawn now (a scheduled refresh
    // from inside a tool's release waits for the next camera move; the brushes do the same).
    if (GroomShape* after = shapeOf(path)) {
        after->ensureEvaluated();
        MHWRender::MRenderer::setGeometryDrawDirty(path.node());
    }
    if (MGlobal::mayaState() == MGlobal::kInteractive) M3dView::active3dView().refresh(false, true);
}

MStatus PlaceScalesContext::doPress(MEvent& event, MHWRender::MUIDrawManager&, const MHWRender::MFrameContext&) {
    return guarded("PlaceScalesContext::doPress", [&]() -> MStatus {
        if (event.mouseButton() != MEvent::kLeftMouse) return MS::kSuccess;
        short x = 0, y = 0;
        event.getPosition(x, y);
        begin(x, y, event.isModifierControl());
        return MS::kSuccess;
    });
}

MStatus PlaceScalesContext::doDrag(MEvent& event, MHWRender::MUIDrawManager&, const MHWRender::MFrameContext&) {
    return guarded("PlaceScalesContext::doDrag", [&]() -> MStatus {
        if (!tool_.active()) return MS::kSuccess;
        short x = 0, y = 0;
        event.getPosition(x, y);
        MDagPath path;
        GroomShape* shape = groomPath(groom, path) ? shapeOf(path) : nullptr;
        const MeshPtr scalp = shape ? shape->evaluatedScalp() : nullptr;
        if (scalp) tool_.drag(activeToolView(), *scalp, x, y);
        M3dView::active3dView().refresh(false, true);
        return MS::kSuccess;
    });
}

MStatus PlaceScalesContext::doRelease(MEvent&, MHWRender::MUIDrawManager&, const MHWRender::MFrameContext&) {
    return guarded("PlaceScalesContext::doRelease", [&]() -> MStatus {
        end();
        return MS::kSuccess;
    });
}

int PlaceScalesContext::stroke(short x0, short y0, short x1, short y1, bool remove) {
    if (!begin(x0, y0, remove)) return -1;
    MDagPath path;
    GroomShape* shape = groomPath(groom, path) ? shapeOf(path) : nullptr;
    const MeshPtr scalp = shape ? shape->evaluatedScalp() : nullptr;
    if (scalp) tool_.drag(activeToolView(), *scalp, x1, y1);
    end();
    return placedCount();
}

int PlaceScalesContext::placedCount() const {
    std::string placed;
    PlacingSettings settings;
    if (!readNode(&placed, &settings)) return -1;
    return static_cast<int>(placedScalesFromJson(placed).size());
}

MStatus PlaceScalesContext::drawFeedback(MHWRender::MUIDrawManager& draw, const MHWRender::MFrameContext&) {
    return guarded("PlaceScalesContext::drawFeedback", [&]() -> MStatus {
        MDagPath path;
        GroomShape* shape = groomPath(groom, path) ? shapeOf(path) : nullptr;
        const MeshPtr scalp = shape ? shape->evaluatedScalp() : nullptr;
        if (!scalp) return MS::kSuccess;
        draw.beginDrawable(MUIDrawManager::kNonSelectable);
        draw.beginDrawInXray();
        // A dot at each placed scale's base (what Ctrl+click removes).
        std::string placed;
        PlacingSettings settings;
        if (readNode(&placed, &settings)) {
            std::uint64_t topology = 0;
            const std::vector<PlacedScale> scales = placedScalesOn(*scalp, placedScalesFromJson(placed, &topology), topology);
            if (!scales.empty()) {
                // Those a removing stroke has taken so far in red, the rest orange.
                const std::vector<int> gone = tool_.removing() ? tool_.removing(*scalp, scales) : std::vector<int>{};
                MPointArray dots, marked;
                for (std::size_t i = 0; i < scales.size(); ++i) {
                    const bool going = std::binary_search(gone.begin(), gone.end(), static_cast<int>(i));
                    (going ? marked : dots).append(point(scalp->position(scales[i].root)));
                }
                draw.setPointSize(5.0f);
                draw.setColor(MColor(1.0f, 0.62f, 0.15f));
                if (dots.length()) draw.mesh(MHWRender::MUIDrawManager::kPoints, dots);
                draw.setPointSize(8.0f);
                draw.setColor(MColor(1.0f, 0.25f, 0.25f));
                if (marked.length()) draw.mesh(MHWRender::MUIDrawManager::kPoints, marked);
            }
        }
        if (tool_.removing()) {
            // The reach of the removing stroke, where it is now.
            draw.setColor(MColor(1.0f, 0.3f, 0.3f));
            draw.setLineWidth(2.0f);
            const Vec3f c = tool_.currentPoint();
            const Vec3f n = scalp->normal(scalp->closestPoint(c).root);
            draw.circle(point(c), MVector(n.x, n.y, n.z), tool_.removeRadius(), false);
        } else {
            const std::vector<Vec3f> outline = tool_.previewOutline(*scalp, settings_);
            if (outline.size() == 4) {
                MPointArray loop;
                for (const Vec3f& p : outline) loop.append(point(p));
                loop.append(point(outline[0]));
                draw.setColor(MColor(1.0f, 0.9f, 0.4f));
                draw.setLineWidth(2.0f);
                draw.mesh(MHWRender::MUIDrawManager::kLineStrip, loop);
                // Base to tip down the middle: which way it points.
                MPointArray spine;
                spine.append(point((outline[0] + outline[1]) * 0.5f));
                spine.append(point((outline[2] + outline[3]) * 0.5f));
                draw.mesh(MHWRender::MUIDrawManager::kLines, spine);
            }
        }
        draw.endDrawInXray();
        draw.endDrawable();
        return MS::kSuccess;
    });
}

const char* PlaceScalesContextCmd::kName = "groomLabPlaceScalesCtx";

void* PlaceScalesContextCmd::creator() { return new PlaceScalesContextCmd(); }

MPxContext* PlaceScalesContextCmd::makeObj() {
    context_ = new PlaceScalesContext();
    return context_;
}

MStatus PlaceScalesContextCmd::appendSyntax() {
    MSyntax s = syntax();
    s.addFlag(kGroomFlag[0], kGroomFlag[1], MSyntax::kString);
    s.addFlag(kNodeFlag[0], kNodeFlag[1], MSyntax::kString);
    s.addFlag(kDebugStrokeFlag[0], kDebugStrokeFlag[1], MSyntax::kString);
    s.addFlag(kDebugRemoveFlag[0], kDebugRemoveFlag[1]);
    s.addFlag(kPlacedCountFlag[0], kPlacedCountFlag[1]);
    return MS::kSuccess;
}

MStatus PlaceScalesContextCmd::doEditFlags() {
    return guarded("PlaceScalesContextCmd::doEditFlags", [&]() -> MStatus {
        if (!context_) return MS::kFailure;
        MArgParser args = parser();
        MString text;
        if (args.isFlagSet(kGroomFlag[0]) && args.getFlagArgument(kGroomFlag[0], 0, text)) context_->groom = text.asChar();
        if (args.isFlagSet(kNodeFlag[0]) && args.getFlagArgument(kNodeFlag[0], 0, text)) context_->node = text.asChar();
        if (args.isFlagSet(kDebugStrokeFlag[0]) && args.getFlagArgument(kDebugStrokeFlag[0], 0, text)) {
            MStringArray words;
            text.split(' ', words);
            if (words.length() != 4) return fail(kName, "-debugStroke takes \"x0 y0 x1 y1\" (view coordinates)");
            context_->stroke(short(words[0].asInt()), short(words[1].asInt()), short(words[2].asInt()), short(words[3].asInt()),
                             args.isFlagSet(kDebugRemoveFlag[0]));
        }
        M3dView::scheduleRefreshAllViews();
        return MS::kSuccess;
    });
}

MStatus PlaceScalesContextCmd::doQueryFlags() {
    return guarded("PlaceScalesContextCmd::doQueryFlags", [&]() -> MStatus {
        if (!context_) return MS::kFailure;
        MArgParser args = parser();
        if (args.isFlagSet(kGroomFlag[0])) setResult(MString(context_->groom.c_str()));
        else if (args.isFlagSet(kNodeFlag[0])) setResult(MString(context_->node.c_str()));
        else if (args.isFlagSet(kPlacedCountFlag[0])) setResult(context_->placedCount());
        return MS::kSuccess;
    });
}

}  // namespace groomlab::maya
