// SPDX-License-Identifier: Apache-2.0
// The tools as functions of data (stroke.h): settings, Place, Draw, Part and Flow, map dabs.

#include "groomlab/stroke.h"
#include "place_preview.h"

#include <algorithm>
#include <map>
#include <optional>
#include <cctype>
#include <cmath>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "groomlab/curve.h"
#include "groomlab/param_conditions.h"
#include "groomlab/graph.h"
#include "groomlab/graph_controls.h"
#include "groomlab/graph_edit.h"
#include "groomlab/graph_io.h"
#include "groomlab/guide_selection.h"
#include "groomlab/scalp_maps.h"

namespace groomlab {

// ---- Settings ---------------------------------------------------------------------------------

std::array<float, 3> brushRingColor(const BrushToolSettings& s) {
    using Tool = BrushToolSettings::Tool;
    if (s.tool == Tool::Part) return {1.0f, 0.3f, 0.3f};
    if (s.tool == Tool::Flow) return {1.0f, 0.55f, 0.1f};
    if (s.tool == Tool::Lengths) return {0.35f, 0.75f, 1.0f};  // a new path's reach
    if (s.tool != Tool::Brush) return {0.3f, 1.0f, 0.4f};  // Place and Draw make guides
    if (s.brush.mode == BrushMode::Erase) return {1.0f, 0.3f, 0.3f};
    return {1.0f, 0.8f, 0.2f};
}

std::array<float, 3> brushPathColor(const BrushToolSettings&) { return {1.0f, 0.3f, 0.3f}; }

std::array<float, 3> brushHoverColor(const BrushToolSettings& s) {
    if (s.tool == BrushToolSettings::Tool::Place) return {0.35f, 0.88f, 1.0f};
    if (s.brush.mode == BrushMode::Erase) return {1.0f, 0.35f, 0.3f};
    return {1.0f, 1.0f, 1.0f};
}

void BrushToolSettings::setMode(const std::string& name) {
    if (name == "place" || name == "draw" || name == "part" || name == "flow" || name == "lengths" || name == "roots" ||
        name == "clone") {
        tool = name == "place" ? Tool::Place
               : name == "clone" ? Tool::Clone
               : name == "draw" ? Tool::Draw
               : name == "part" ? Tool::Part
               : name == "flow" ? Tool::Flow
               : name == "roots" ? Tool::Roots
                                : Tool::Lengths;
        return;
    }
    if (name == "width" || name == "density") throw std::invalid_argument(kRemovedParamBrushes);
    brush.mode = brushModeFromString(name);  // throws on unknown names
    if (name == "clump") brush.attribute = "clump";
    tool = Tool::Brush;
}

std::string BrushToolSettings::modeName() const {
    if (tool == Tool::Place) return "place";
    if (tool == Tool::Draw) return "draw";
    if (tool == Tool::Part) return "part";
    if (tool == Tool::Flow) return "flow";
    if (tool == Tool::Lengths) return "lengths";
    if (tool == Tool::Roots) return "roots";
    if (tool == Tool::Clone) return "clone";
    if (brush.mode == BrushMode::Attribute && brush.attribute == "clump") return "clump";
    return brushModeName(brush.mode);
}

void BrushToolSettings::setScreenRadius(float pixels) { screenRadius = std::max(1.0f, pixels); }

void BrushToolSettings::setSegments(int segments) { place.segments = std::max(1, segments); }

void BrushToolSettings::setPaintResolution(int pixels) { paintResolution = std::clamp(pixels, kMinPaintResolution, kMaxPaintResolution); }

void BrushToolSettings::setHardness(float value) { brush.hardness = std::clamp(value, 0.0f, 1.0f); }

namespace {

// A ramp from its JSON (graph_io.h's form), null for "".
std::shared_ptr<const Ramp> rampOf(const std::string& json, const char* what) {
    const bool blank = std::all_of(json.begin(), json.end(), [](unsigned char c) { return std::isspace(c); });
    if (blank) return nullptr;
    try {
        Ramp ramp = rampFromJson(json);
        if (ramp.keys.empty()) return nullptr;
        return std::make_shared<const Ramp>(std::move(ramp));
    } catch (const std::exception& e) {
        throw std::invalid_argument(std::string(what) + ": " + e.what());
    }
}

std::string rampJson(const std::shared_ptr<const Ramp>& ramp) {
    if (!ramp) return {};
    nlohmann::json keys = nlohmann::json::array();
    for (const auto& [t, v] : ramp->keys) keys.push_back({t, v});
    if (!ramp->straight) return keys.dump();
    return nlohmann::json{{"keys", keys}, {"linear", true}}.dump();
}

}  // namespace

void BrushToolSettings::setStrengthProfile(const std::string& json) {
    std::shared_ptr<const Ramp> ramp = rampOf(json, "strengthProfile");
    // 1 all along is the brush without a profile (and gives exactly its result).
    if (ramp && std::all_of(ramp->keys.begin(), ramp->keys.end(), [](const auto& k) { return k.second == 1.0f; })) ramp = nullptr;
    brush.strengthProfile = std::move(ramp);
}

void BrushToolSettings::setFalloffProfile(const std::string& json) { brush.falloffProfile = rampOf(json, "falloffProfile"); }

std::string BrushToolSettings::strengthProfileJson() const { return rampJson(brush.strengthProfile); }

std::string BrushToolSettings::falloffProfileJson() const { return rampJson(brush.falloffProfile); }

void BrushToolSettings::setSmoothStrength(float strength) { smoothStrength = std::max(0.0f, strength); }

void BrushToolSettings::setAlpha(const std::string& path) {
    if (path.empty()) {
        alpha.reset();
        alphaPath.clear();
        return;
    }
    alpha = loadBrushAlpha(path);
    alphaPath = path;
}

void BrushToolSettings::setAlphaRotation(const std::string& name) {
    if (name == "fixed") alphaRotation = AlphaRotation::Fixed;
    else if (name == "stroke") alphaRotation = AlphaRotation::Stroke;
    else if (name == "random") alphaRotation = AlphaRotation::Random;
    else throw std::invalid_argument("the alpha's rotation is fixed, stroke or random, not '" + name + "'");
}

std::string BrushToolSettings::alphaRotationName() const {
    switch (alphaRotation) {
        case AlphaRotation::Stroke: return "stroke";
        case AlphaRotation::Random: return "random";
        case AlphaRotation::Fixed: break;
    }
    return "fixed";
}

void BrushToolSettings::setAlphaSpacing(float fraction) {
    alphaSpacing = std::clamp(fraction, kMinAlphaSpacing, kMaxAlphaSpacing);
}

void BrushToolSettings::setPaintColor(const PaintColor& color) {
    for (std::size_t k = 0; k < paintColor.size(); ++k) paintColor[k] = std::clamp(color[k], 0.0f, 1.0f);
}

void BrushToolSettings::setTargets(const std::string& names) {
    bool guides = false, parts = false, flow = false;
    std::size_t start = 0;
    while (start <= names.size()) {
        const std::size_t end = std::min(names.find(',', start), names.size());
        std::string word = names.substr(start, end - start);
        word.erase(std::remove_if(word.begin(), word.end(), [](unsigned char c) { return std::isspace(c); }), word.end());
        if (word == "guides") guides = true;
        else if (word == "parts") parts = true;
        else if (word == "flow") flow = true;
        else if (!word.empty() && word != "none") throw std::invalid_argument("-targets takes guides, parts, flow (comma separated) or none");
        start = end + 1;
    }
    brushGuides = guides;
    brushParts = parts;
    brushFlow = flow;
}

std::string BrushToolSettings::targetsName() const {
    std::string out;
    for (const auto& [on, name] : {std::pair{brushGuides, "guides"}, std::pair{brushParts, "parts"}, std::pair{brushFlow, "flow"}}) {
        if (!on) continue;
        if (!out.empty()) out += ",";
        out += name;
    }
    return out.empty() ? "none" : out;
}

void BrushToolSettings::prepareMask(const GuideHierarchy& h, std::set<std::string> hiddenGroups,
                                    const std::vector<GuideId>& selection, float softRadius, const ScalpMesh* scalp) {
    brush.hiddenGroups = std::move(hiddenGroups);
    brush.mask = nullptr;
    if (!selectedOnly) return;
    std::map<GuideId, float> mask = softSelection(h, selection, softRadius);
    const StrokeSymmetry sym = StrokeSymmetry::of(brush, scalp);
    if (sym.on() && !mask.empty()) {
        std::vector<GuideId> ids;
        for (const auto& [id, w] : mask) ids.push_back(id);
        const std::vector<GuideId> mirrors = mirrorGuides(h, ids, sym);
        for (std::size_t i = 0; i < ids.size(); ++i) {
            if (mirrors[i] == kNoGuide) continue;
            float& m = mask[mirrors[i]];
            m = std::max(m, mask.at(ids[i]));
        }
    }
    selectionMask = std::make_shared<const std::map<GuideId, float>>(std::move(mask));
    brush.mask = selectionMask.get();  // empty selection: nothing to brush
}

int symmetryAxisFromName(const std::string& text) {
    if (text == "x") return 0;
    if (text == "y") return 1;
    if (text == "z") return 2;
    if (text.empty() || text == "none" || text == "off") return -1;
    throw std::invalid_argument("-symmetry takes x, y, z, topology or none");
}

void BrushToolSettings::setSymmetry(const std::string& name) {
    if (name == "topology") {
        brush.mirrorTopology = true;
        brush.mirrorAxis = -1;
        return;
    }
    brush.mirrorAxis = symmetryAxisFromName(name);  // throws for anything else
    brush.mirrorTopology = false;
}

std::string BrushToolSettings::symmetryName() const { return brush.mirrorTopology ? "topology" : symmetryAxisName(brush.mirrorAxis); }

const char* symmetryAxisName(int axis) { return axis == 0 ? "x" : axis == 1 ? "y" : axis == 2 ? "z" : "none"; }

std::optional<double> brushSettingValue(const BrushToolSettings& s, const std::string& id) {
    if (id == "radius") return s.screenRadius;
    if (id == "strength") return s.brush.strength;
    if (id == "falloff") return 1.0 - s.brush.hardness;
    if (id == "smoothStrength") return s.smoothStrength;
    if (id == "selectedOnly") return s.selectedOnly ? 1.0 : 0.0;
    if (id == "pressure") return s.pressure ? 1.0 : 0.0;
    if (id == "collide") return s.brush.collide ? 1.0 : 0.0;
    if (id == "frontFacingOnly") return s.maskByScalp ? 1.0 : 0.0;
    if (id == "stretch") return s.brush.stretch ? 1.0 : 0.0;
    if (id == "stretchAddsPoints") return s.brush.stretchAddsPoints ? 1.0 : 0.0;
    if (id == "straighten") return s.brush.straighten ? 1.0 : 0.0;
    if (id == "length") return s.place.length;
    if (id == "segments") return s.place.segments;
    if (id == "matchNeighbors") return s.place.matchNeighbors ? 1.0 : 0.0;
    if (id == "spacing") return s.place.spacing;
    if (id == "soloNewGuides") return s.place.soloNewGuides ? 1.0 : 0.0;
    if (id == "cloneReplace") return s.cloneReplace ? 1.0 : 0.0;
    if (id == "alphaAngle") return s.alphaAngle;
    if (id == "alphaSpacing") return s.alphaSpacing;
    if (id == "alphaInvert") return s.alphaInvert ? 1.0 : 0.0;
    return std::nullopt;
}

// ---- Place, Draw, Part, Flow ------------------------------------------------------------------

static std::string existingPlaceGroup(const GuideHierarchy& h, const BrushSettings& b) {
    if (!b.group.empty()) return b.group;
    const int level = std::max(b.level, 0);
    for (const GuideGroup& g : h.groups()) {
        if (h.groupDepth(g.id) == level) return g.name;
    }
    return {};
}

std::string placeGroup(GuideHierarchy& h, const BrushSettings& b) {
    const auto existing = existingPlaceGroup(h, b);
    if (!existing.empty()) return existing;
    const int level = std::max(b.level, 0);
    if (level == 0) return "primary";
    for (const GuideGroup& g : h.groups()) {
        if (h.groupDepth(g.id) == level - 1) {
            const std::string name = g.name + "_children";
            if (h.findGroup(name) == kNoGroup) h.addGroup(name, g.id);
            return name;
        }
    }
    throw std::invalid_argument("no guides at level " + std::to_string(level - 1) + " to be the parents");
}

namespace {

PlaceSettings placeSettings(GuideHierarchy& h, const BrushToolSettings& s) {
    PlaceSettings p = s.place;
    p.group = placeGroup(h, s.brush);
    p.collide = s.brush.collide;  // (Place's and Draw's Keep off scalp: the brushes' one setting)
    return p;
}

}  // namespace

std::vector<std::vector<Vec3f>> previewPlacement(const GuideHierarchy& source, const ScalpMesh& scalp,
                                                 const BrushToolSettings& settings, const SurfacePoint& at) {
    const auto group = source.findGroup(existingPlaceGroup(source, settings.brush));
    if (group != kNoGroup && source.groupDepth(group) == 0 && !StrokeSymmetry::of(settings.brush, &scalp).on()) {
        PlaceSettings p = settings.place;
        p.collide = settings.brush.collide;
        return {previewPrimary(source, group, scalp, p, scalp.closestPoint(at.position))};
    }
    // Child guides bind to a parent. The second mirrored guide can match the
    // first. Run those clicks on an isolated hierarchy, including group creation.
    GuideHierarchy scratch = source;
    const auto first = scratch.guides().size();
    placeWithSymmetry(scratch, scalp, settings, at, false);
    std::vector<std::vector<Vec3f>> lines;
    for (auto i = first; i < scratch.guides().size(); ++i) lines.push_back(scratch.guides()[i].points);
    return lines;
}

std::size_t placeWithSymmetry(GuideHierarchy& h, const ScalpMesh& scalp, const BrushToolSettings& s, const SurfacePoint& at,
                              bool spaced) {
    const PlaceSettings p = placeSettings(h, s);
    std::vector<Vec3f> points{at.position};
    const StrokeSymmetry sym = StrokeSymmetry::of(s.brush, &scalp);
    if (sym.on()) {
        const Vec3f mirrored = sym.point(at.position);
        if ((mirrored - at.position).length() > 1e-4f) points.push_back(mirrored);
    }
    if (spaced) return placeGuides(h, scalp, p, points).size();
    for (const Vec3f& pt : points) placeGuide(h, scalp, p, scalp.closestPoint(pt));
    return points.size();
}

void drawWithSymmetry(GuideHierarchy& h, const ScalpMesh& scalp, const BrushToolSettings& s, const std::vector<Vec3f>& path) {
    const PlaceSettings p = placeSettings(h, s);
    drawGuide(h, scalp, p, path);
    const StrokeSymmetry sym = StrokeSymmetry::of(s.brush, &scalp);
    if (sym.on()) {
        std::vector<Vec3f> mirrored;
        for (const Vec3f& pt : path) mirrored.push_back(sym.point(pt));
        if ((mirrored.front() - path.front()).length() > 1e-4f) drawGuide(h, scalp, p, mirrored);
    }
}

void addPartWithSymmetry(PartSet& set, const ScalpMesh& scalp, const BrushToolSettings& s, const std::vector<Vec3f>& path) {
    set.add(s.partName, path, scalp);
    const StrokeSymmetry sym = StrokeSymmetry::of(s.brush, &scalp);
    if (sym.on()) {
        std::vector<Vec3f> mirrored;
        for (const Vec3f& p : path) mirrored.push_back(sym.point(p));
        float apart = 0.0f;
        for (std::size_t i = 0; i < path.size(); ++i) apart = std::max(apart, (mirrored[i] - path[i]).length());
        if (apart > 1e-3f) set.add(s.partName, mirrored, scalp);  // a part on the seam is its own mirror
    }
}

void flowAlongStroke(FlowSet& set, const ScalpMesh& scalp, const BrushToolSettings& s, const std::vector<Vec3f>& path,
                     const FlowWeightFn& weight, float spacing, bool erase) {
    if (path.empty()) return;
    const float k = std::clamp(s.brush.strength, 0.0f, 1.0f);
    const StrokeSymmetry sym = StrokeSymmetry::of(s.brush, &scalp);
    std::vector<Vec3f> dirs(path.size());
    for (std::size_t i = 0; i < path.size(); ++i) {
        dirs[i] = path[std::min(i + 1, path.size() - 1)] - path[i > 0 ? i - 1 : 0];
    }
    // Each stroke (and its mirror image) lays one line of pins: drawn as a curve.
    int nextLine = 0;
    for (const FlowPin& pin : set.pins) nextLine = std::max(nextLine, pin.line + 1);
    auto pass = [&](bool mirrored) {
        const int line = nextLine++;
        int seq = 0;
        auto flip = [&](const Vec3f& p) { return mirrored ? sym.point(p) : p; };
        auto flipDir = [&](const Vec3f& at, const Vec3f& d) { return mirrored ? sym.vector(at, d) : d; };
        std::vector<FlowPin> kept;
        for (const FlowPin& pin : set.pins) {
            if (pin.root.face < 0 || static_cast<std::size_t>(pin.root.face) >= scalp.triangleCount()) {
                kept.push_back(pin);
                continue;
            }
            const Vec3f pos = scalp.position(pin.root);
            float w = 0.0f;
            std::size_t best = 0;
            for (std::size_t i = 0; i < path.size(); ++i) {  // pins are weighed against the stroke as drawn
                const float wi = weight(flip(pos), i);
                if (wi > w) w = wi, best = i;
            }
            if (w <= 0.0f) {
                kept.push_back(pin);
                continue;
            }
            if (erase) continue;
            const Vec3f target = flipDir(path[best], dirs[best]);
            if (target.length() < 1e-9f) {
                kept.push_back(pin);
                continue;
            }
            Vec3f x, y, z;
            surfaceFrame(scalp, pin.root, x, y, z);
            const Vec3f current = x * pin.local.x + y * pin.local.y + z * pin.local.z;
            const Vec3f turned = current * (1.0f - w * k) + target.normalized() * (w * k);
            try {
                FlowPin turnedPin = FlowSet::makePin(scalp, SurfacePoint{pin.root, pos, z}, turned);
                turnedPin.line = pin.line;  // still part of its own stroke's curve
                turnedPin.seq = pin.seq;
                kept.push_back(turnedPin);
            } catch (const std::invalid_argument&) {
                kept.push_back(pin);
            }
        }
        set.pins = std::move(kept);
        if (erase || spacing <= 0.0f) return;
        std::vector<Vec3f> positions;
        for (const FlowPin& pin : set.pins) {
            if (pin.root.face >= 0 && static_cast<std::size_t>(pin.root.face) < scalp.triangleCount()) {
                positions.push_back(scalp.position(pin.root));
            }
        }
        float travelled = spacing;  // the stroke's start gets an arrow
        for (std::size_t i = 0; i < path.size(); ++i) {
            if (i > 0) travelled += (path[i] - path[i - 1]).length();
            if (travelled < spacing || dirs[i].length() < 1e-9f) continue;
            const SurfacePoint at = scalp.closestPoint(flip(path[i]));
            if (at.root.face < 0) continue;
            const bool crowded = std::any_of(positions.begin(), positions.end(), [&](const Vec3f& q) {
                return (q - at.position).length() < 0.75f * spacing;
            });
            if (crowded) continue;
            try {
                FlowPin pin = FlowSet::makePin(scalp, at, flipDir(path[i], dirs[i]));
                pin.line = line;
                pin.seq = seq++;
                set.pins.push_back(pin);
                positions.push_back(at.position);
                travelled = 0.0f;
            } catch (const std::invalid_argument&) {
            }
        }
    };
    pass(false);
    if (sym.on()) pass(true);
}

void flowSinksAt(FlowSet& set, const ScalpMesh& scalp, const BrushToolSettings& s, const std::vector<Vec3f>& points,
                 float radius, bool erase) {
    const float angle = erase ? 0.0f : flowSinkAngle(s.flowSink);
    const StrokeSymmetry sym = StrokeSymmetry::of(s.brush, &scalp);
    for (const Vec3f& p : points) {
        for (int side = 0; side < (sym.on() ? 2 : 1); ++side) {
            const Vec3f at = side ? sym.point(p) : p;
            if (side && (at - p).length() < 0.25f * radius) continue;  // on the seam: its own mirror
            if (erase) {
                set.sinks.erase(std::remove_if(set.sinks.begin(), set.sinks.end(),
                                               [&](const FlowSink& sink) {
                                                   return sink.root.face >= 0 &&
                                                          static_cast<std::size_t>(sink.root.face) < scalp.triangleCount() &&
                                                          (scalp.position(sink.root) - at).length() <= radius;
                                               }),
                                set.sinks.end());
                continue;
            }
            const SurfacePoint hit = scalp.closestPoint(at);
            if (hit.root.face < 0) continue;
            FlowSink sink;
            sink.root = hit.root;
            sink.angle = side ? -angle : angle;
            sink.radius = radius;
            set.sinks.push_back(sink);
        }
    }
}

namespace {

void checkMirror(const StrokeSymmetry& sym, int fromSide) {
    if (!sym.on()) throw std::invalid_argument("Mirror to Other Side needs symmetry: pick an axis or Topology");
    if (fromSide != 1 && fromSide != -1) throw std::invalid_argument("Mirror to Other Side copies from side 1 or -1");
}

// A scalp point's side under `sym` (0 off the scalp: left as it is, as the seam's).
int rootSide(const ScalpMesh& scalp, const StrokeSymmetry& sym, const StrandRoot& root) {
    return scalp.contains(root) ? sym.side(scalp.position(root), &root) : 0;
}

}  // namespace

OverlayMirrorResult mirrorFlowToOtherSide(FlowSet& flow, const ScalpMesh& scalp, const StrokeSymmetry& sym, int fromSide) {
    checkMirror(sym, fromSide);
    OverlayMirrorResult out;
    int nextLine = 0;
    for (const FlowPin& pin : flow.pins) nextLine = std::max(nextLine, pin.line + 1);
    std::map<int, int> lineOf;  // a source stroke's line -> its mirror image's
    std::vector<FlowPin> pins, mirrored;
    for (const FlowPin& pin : flow.pins) {
        const int side = rootSide(scalp, sym, pin.root);
        if (side == -fromSide) {
            ++out.removed;
            continue;
        }
        pins.push_back(pin);
        if (side != fromSide) continue;
        Vec3f x, y, z;
        surfaceFrame(scalp, pin.root, x, y, z);
        const Vec3f at = scalp.position(pin.root);
        const Vec3f direction = x * pin.local.x + y * pin.local.y + z * pin.local.z;
        const SurfacePoint hit = scalp.closestPoint(sym.point(at));
        if (hit.root.face < 0) continue;
        try {
            FlowPin m = FlowSet::makePin(scalp, hit, sym.vector(at, direction));
            if (pin.line >= 0) {
                auto found = lineOf.find(pin.line);
                if (found == lineOf.end()) found = lineOf.emplace(pin.line, nextLine++).first;
                m.line = found->second;
                m.seq = pin.seq;
            }
            mirrored.push_back(m);
            ++out.copied;
        } catch (const std::invalid_argument&) {
            // (its mirrored direction along the normal there: no arrow)
        }
    }
    pins.insert(pins.end(), mirrored.begin(), mirrored.end());
    flow.pins = std::move(pins);

    std::vector<FlowSink> sinks, mirroredSinks;
    for (const FlowSink& sink : flow.sinks) {
        const int side = rootSide(scalp, sym, sink.root);
        if (side == -fromSide) {
            ++out.removed;
            continue;
        }
        sinks.push_back(sink);
        if (side != fromSide) continue;
        const SurfacePoint hit = scalp.closestPoint(sym.point(scalp.position(sink.root)));
        if (hit.root.face < 0) continue;
        FlowSink m = sink;
        m.root = hit.root;
        m.angle = -sink.angle;  // the mirror turns the other way round
        mirroredSinks.push_back(m);
        ++out.copied;
    }
    sinks.insert(sinks.end(), mirroredSinks.begin(), mirroredSinks.end());
    flow.sinks = std::move(sinks);
    return out;
}

OverlayMirrorResult mirrorPartsToOtherSide(PartSet& set, const ScalpMesh& scalp, const StrokeSymmetry& sym, int fromSide) {
    checkMirror(sym, fromSide);
    OverlayMirrorResult out;
    std::vector<Part> kept, sources;
    for (Part& part : set.parts) {
        std::vector<int> sides;
        bool source = false, other = false;
        for (const StrandRoot& r : part.points) {
            const int side = rootSide(scalp, sym, r);
            sides.push_back(side);
            source |= side == fromSide;
            other |= side == -fromSide;
        }
        if (other && !source) {
            ++out.removed;
            continue;
        }
        if (source && !other) sources.push_back(part);
        if (source && other) {
            // Crossing: the side changes once (seam points between belong to neither run)?
            int changes = 0, last = 0;
            for (int side : sides) {
                if (side == 0) continue;
                if (last != 0 && side != last) ++changes;
                last = side;
            }
            if (changes == 1) {
                // The source half (its run of points and the seam's next to it, up to the other side's
                // nearest point), in the part's order, and its mirror image joined on at the seam, the
                // line going on the way it went.
                const std::size_t n = sides.size();
                const std::size_t firstOther = static_cast<std::size_t>(std::find(sides.begin(), sides.end(), -fromSide) - sides.begin());
                const std::size_t firstSource = static_cast<std::size_t>(std::find(sides.begin(), sides.end(), fromSide) - sides.begin());
                const bool sourceFirst = firstSource < firstOther;
                std::size_t lastOther = n - 1;
                while (sides[lastOther] != -fromSide) --lastOther;
                const std::size_t begin = sourceFirst ? 0 : lastOther + 1, end = sourceFirst ? firstOther : n;
                std::vector<Vec3f> half;
                for (std::size_t i = begin; i < end; ++i) {
                    if (scalp.contains(part.points[i])) half.push_back(scalp.position(part.points[i]));
                }
                // Where the line crosses the seam, between the half's last point and the other side's
                // first (found by halving, on the scalp), so a coarse part still has a half to mirror.
                const std::size_t inner = sourceFirst ? firstOther - 1 : lastOther + 1, across = sourceFirst ? firstOther : lastOther;
                if (sides[inner] != 0 && scalp.contains(part.points[inner]) && scalp.contains(part.points[across])) {
                    Vec3f lo = scalp.position(part.points[inner]), hi = scalp.position(part.points[across]);
                    Vec3f seam = scalp.closestPoint((lo + hi) * 0.5f).position;
                    for (int k = 0; k < 24; ++k) {
                        seam = scalp.closestPoint((lo + hi) * 0.5f).position;
                        const int side = sym.side(seam);
                        if (side == 0) break;
                        (side == fromSide ? lo : hi) = (lo + hi) * 0.5f;
                    }
                    if (sourceFirst) half.push_back(seam);
                    else half.insert(half.begin(), seam);
                }
                std::vector<Vec3f> image;
                for (const Vec3f& p : half) image.push_back(sym.point(p));
                std::reverse(image.begin(), image.end());
                // The seam point's mirror image is itself: once in the line.
                if (half.size() >= 2) {
                    const float tiny = 1e-3f * arcLength(half.data(), half.size());
                    if (sourceFirst && (image.front() - half.back()).length() <= tiny) image.erase(image.begin());
                    if (!sourceFirst && (image.back() - half.front()).length() <= tiny) image.pop_back();
                }
                std::vector<Vec3f> line = sourceFirst ? half : image;
                const std::vector<Vec3f>& rest = sourceFirst ? image : half;
                line.insert(line.end(), rest.begin(), rest.end());
                if (half.size() >= 2) {
                    part = PartSet::fromPoints(part.name, line, scalp);
                    ++out.copied;
                }
            }
        }
        kept.push_back(part);
    }
    set.parts = std::move(kept);
    for (const Part& part : sources) {
        std::vector<Vec3f> image;
        for (const StrandRoot& r : part.points) {
            if (scalp.contains(r)) image.push_back(sym.point(scalp.position(r)));
        }
        try {
            set.add(part.name, image, scalp, image.size());
            ++out.copied;
        } catch (const std::invalid_argument&) {
            // (too short to stay a part)
        }
    }
    return out;
}

// ---- Painting a param's map -------------------------------------------------------------------

const char* const kRemovedParamBrushes =
    "the Width and Density brushes are gone: paint the param's map with the Paint brush instead (Paint tab > + New Map "
    "> for a setting > Width or Density makes, links and picks it; Ctrl paints toward 0, which removes hair on a density "
    "map)";

float grayCtrlTarget(float value) { return value > 0.0f ? 0.0f : 1.0f; }

std::string settingTargetsJson(const std::string& graphJson) {
    const nlohmann::json graph = nlohmann::json::parse(graphJson.empty() ? std::string("{}") : graphJson, nullptr, false);
    const nlohmann::json nodes = graph.is_object() ? graph.value("nodes", nlohmann::json::array()) : nlohmann::json::array();
    nlohmann::json settings = nlohmann::json::array();
    for (const PaintableSetting& s : paintableSettings()) {
        std::string node;
        for (const nlohmann::json& n : nodes) {
            if (n.is_object() && n.value("type", std::string()) == s.type) {
                node = n.value("name", std::string());
                break;
            }
        }
        settings.push_back({{"id", s.id}, {"label", s.label}, {"node", node}, {"param", s.param}, {"type", s.type},
                            {"hint", node.empty() ? std::string("Add a ") + s.type + " node first (Graph Editor)" : std::string(s.hint)},
                            {"kind", s.kind}, {"map", node.empty() ? std::string() : paramMapName(node, s.param)}});
    }
    std::map<std::string, nlohmann::json> specs;
    for (const nlohmann::json& op : nlohmann::json::parse(operatorSpecsJson())) specs[op.value("type", std::string())] = op.value("params", nlohmann::json::array());
    nlohmann::json others = nlohmann::json::array();
    for (const nlohmann::json& n : nodes) {
        if (!n.is_object()) continue;
        const std::string name = n.value("name", std::string()), type = n.value("type", std::string());
        const auto it = specs.find(type);
        if (it == specs.end()) continue;
        for (const nlohmann::json& p : it->second) {
            if (!p.value("mappable", false)) continue;
            const std::string key = name + "." + p.value("name", std::string());
            // The node's value of a param (its default when the graph leaves it out).
            auto valueOf = [&](const std::string& param) {
                const nlohmann::json values = n.value("params", nlohmann::json::object());
                if (values.is_object() && values.contains(param)) return values[param];
                for (const nlohmann::json& q : it->second) {
                    if (q.value("name", std::string()) == param) return q.value("default", nlohmann::json());
                }
                return nlohmann::json();
            };
            // One for each item of a list (Scales' share of each prototype): those the list names,
            // by the item's name.
            const nlohmann::json when = p.value("showWhen", nlohmann::json());
            if (when.is_object() && when.contains("names") && !conditionHolds(when, valueOf(when.value("param", std::string())))) continue;
            std::string label = key;
            if (p.contains("labelFrom")) {
                const std::string item = paramListLabel(p, valueOf(p["labelFrom"].value("param", std::string())));
                if (!item.empty()) label += " (" + item + ")";
            }
            others.push_back({{"id", key}, {"label", label}, {"node", name}, {"param", p.value("name", std::string())}, {"type", type},
                              {"hint", p.value("description", std::string())}, {"map", paramMapName(name, p.value("name", std::string()))}});
        }
    }
    return nlohmann::json{{"settings", settings}, {"others", others}}.dump();
}

const std::vector<PaintableSetting>& paintableSettings() {
    static const std::vector<PaintableSetting> settings = {
        {"density", "Density", "Scatter", "density", "Where hair grows: white the node's density, black no hair (Ctrl removes hair)"},
        {"width", "Width", "Width", "width", "How thick the hair is: white the node's width, black none (Ctrl thins it)"},
        {"length", "Length", "Length", "keep", "How much of each strand is kept: white all of it, black none (Ctrl shortens)"},
        {"clump", "Clump strength", "Clump", "strength", "How tightly strands clump: white the node's strength, black loose"},
        {"curl", "Curl", "Curl", "affect", "Where the curls go: white curled, black straight"},
        {"noise", "Noise amplitude", "Noise", "amplitude", "How much noise: white the node's amplitude, black smooth"},
        {"flyaways", "Flyaways", "Flyaway", "fraction", "Where strays leave the flow: white the node's share of strays, black none"},
        {"guideWeight", "Guide weight", "Interpolate", "guideWeight",
         "How strongly the guides rooted there pull the hair around them: white fully, black they give way to their neighbours"},
        {"regions", "Interpolation regions", "Interpolate", "regionMap",
         "Each value is a region: a strand blends only its own region's guides (on the guides: fill each group with a value "
         "of its own)",
         "guides"},
    };
    return settings;
}

const PaintableSetting* paintableSetting(const std::string& id) {
    for (const PaintableSetting& s : paintableSettings()) {
        if (id == s.id) return &s;
    }
    return nullptr;
}

namespace {

nlohmann::json graphOf(const std::string& graphJson) {
    nlohmann::json g = nlohmann::json::parse(graphOrDefault(graphJson), nullptr, false);
    if (g.is_discarded() || !g.is_object()) throw std::runtime_error("the graph is not valid JSON");
    return g;
}

nlohmann::json* firstNodeWith(nlohmann::json& g, const char* key, const std::string& value) {
    const auto nodes = g.find("nodes");
    if (nodes == g.end() || !nodes->is_array()) return nullptr;
    for (nlohmann::json& n : *nodes) {
        if (n.is_object() && n.value(key, std::string()) == value) return &n;
    }
    return nullptr;
}

nlohmann::json& nodeNamed(nlohmann::json& g, const std::string& node) {
    nlohmann::json* n = firstNodeWith(g, "name", node);
    if (!n) throw std::runtime_error("the graph has no node named " + node);
    return *n;
}

// What drives a param: the map it reads ("" none), whether it reads something no brush paints
// (`foreign`: why), and the map's kind.
struct ParamSource {
    std::string map, kind, foreign;
};

ParamSource sourceOf(nlohmann::json& g, const nlohmann::json& node, const ScalpMaps& maps, const GuideHierarchy* guides,
                     const std::string& param) {
    ParamSource out;
    const std::string name = node.value("name", std::string());
    auto kindOf = [&](const std::string& map) {
        const auto it = maps.maps.find(map);
        if (it != maps.maps.end()) return it->second.kind;
        if (guides) {
            const std::vector<std::string> layers = guides->attributeNames();
            if (std::find(layers.begin(), layers.end(), map) != layers.end()) return std::string("guides");
        }
        return std::string();
    };
    // A Map node wired to the param's input.
    const auto connections = g.find("connections");
    if (connections != g.end() && connections->is_array()) {
        for (const nlohmann::json& c : *connections) {
            if (!c.is_object() || c.value("to", std::string()) != name || c.value("input", std::string()) != param) continue;
            const std::string from = c.value("from", std::string());
            for (const nlohmann::json& n : g["nodes"]) {
                if (!n.is_object() || n.value("name", std::string()) != from) continue;
                if (n.value("type", std::string()) != "Map") {
                    out.foreign = "is wired to " + from + ", not a painted map";
                    return out;
                }
                const nlohmann::json params = n.value("params", nlohmann::json::object());
                out.map = params.is_object() ? params.value("name", std::string("mask")) : std::string("mask");
                out.kind = kindOf(out.map);
                if (out.kind.empty()) out.foreign = "reads " + out.map + ", which is no map of the groom";
                return out;
            }
        }
    }
    const nlohmann::json params = node.value("params", nlohmann::json::object());
    const auto value = params.is_object() ? params.find(param) : params.end();
    // A param naming a map (Interpolate's regionMap): the map of that name ("": none yet).
    if (params.is_object() && value != params.end() && value->is_string()) {
        out.map = value->get<std::string>();
        if (out.map.empty()) return out;
        out.kind = kindOf(out.map);
        if (out.kind.empty()) out.foreign = "names " + out.map + ", which is no map of the groom";
        return out;
    }
    if (!params.is_object() || value == params.end() || !value->is_object()) return out;  // a number: no map yet
    for (const char* key : {"colorSet", "guide"}) {
        if (value->contains(key) && (*value)[key].is_string()) {
            out.map = (*value)[key].get<std::string>();
            out.kind = kindOf(out.map);
            // A painted map named ("guide"): whatever kind the groom's map of that name is; a guide
            // layer not painted yet is one of the guides.
            if (out.kind.empty() && std::string(key) == "guide") out.kind = "guides";
            if (out.kind.empty()) out.foreign = "reads the color set " + out.map + ", which is no map of the groom";
            return out;
        }
    }
    if (value->contains("texture") && (*value)["texture"].is_string()) {
        const std::string file = (*value)["texture"].get<std::string>();
        for (const auto& [map, entry] : maps.maps) {
            if (entry.kind == "texture" && entry.texture == file) {
                out.map = map;
                out.kind = "texture";
                return out;
            }
        }
        out.foreign = "reads the image " + file + ", which is no map of the groom";
        return out;
    }
    out.foreign = "is driven by an expression or a channel";
    return out;
}

}  // namespace

std::string firstNodeOfType(const std::string& graphJson, const std::string& type) {
    nlohmann::json g = graphOf(graphJson);
    const nlohmann::json* n = firstNodeWith(g, "type", type);
    return n ? n->value("name", std::string()) : std::string();
}

ParamMapRef paramMapOf(const std::string& graphJson, const ScalpMaps& maps, const GuideHierarchy* guides, const std::string& node,
                       const std::string& param) {
    nlohmann::json g = graphOf(graphJson);
    const ParamSource source = sourceOf(g, nodeNamed(g, node), maps, guides, param);
    if (!source.foreign.empty()) throw std::runtime_error(node + "." + param + " " + source.foreign);
    return {source.map, source.kind};
}

std::optional<double> paramNumberOf(const std::string& graphJson, const std::string& node, const std::string& param) {
    try {
        const nlohmann::json complete = nlohmann::json::parse(completeGraphJson(graphJson), nullptr, false);
        if (!complete.is_object()) return std::nullopt;
        for (const nlohmann::json& c : complete.value("nodes", nlohmann::json::array())) {
            if (!c.is_object() || c.value("name", std::string()) != node) continue;
            const nlohmann::json params = c.value("params", nlohmann::json::object());
            if (params.is_object() && params.contains(param)) {
                if (params[param].is_number()) return params[param].get<double>();
                return std::nullopt;
            }
            // Not written: a param the node makes of its own (a compound's exposed one), its default.
            const std::unique_ptr<Operator> op = operatorFromJson(c.value("type", std::string()), params.dump());
            for (const ParamSpec& spec : nodeParamSpecs(*op)) {
                if (spec.name == param && std::holds_alternative<double>(spec.defaultValue)) return std::get<double>(spec.defaultValue);
            }
        }
    } catch (const std::exception&) {
        // A graph or node that cannot be read: no number.
    }
    return std::nullopt;
}

namespace {

// wireParamMap with mapNode: the map's Map node wired into the param.
std::string wireParamMapNode(const std::string& graphJson, const ScalpMaps& maps, const std::string& node, const std::string& param,
                             const std::string& map, const std::string& kind) {
    nlohmann::json g = graphOf(graphJson);
    nlohmann::json& n = nodeNamed(g, node);
    if (kind == "texture") {
        const auto it = maps.maps.find(map);
        if (it == maps.maps.end() || it->second.kind != "texture") throw std::runtime_error("the groom has no texture map named " + map);
    }
    bool names = false;  // a param naming a map (Interpolate's regionMap): it takes the map's name
    try {
        const nlohmann::json complete = nlohmann::json::parse(completeGraphJson(g.dump()), nullptr, false);
        if (complete.is_object() && complete.contains("nodes")) {
            for (const nlohmann::json& c : complete["nodes"]) {
                if (!c.is_object() || c.value("name", std::string()) != node) continue;
                const nlohmann::json params = c.value("params", nlohmann::json::object());
                if (params.is_object() && params.contains(param) && params[param].is_string()) names = true;
            }
        }
    } catch (const std::exception&) {
        // An incomplete graph: a number param.
    }
    if (!n.contains("params") || !n["params"].is_object()) n["params"] = nlohmann::json::object();
    if (!g.contains("connections") || !g["connections"].is_array()) g["connections"] = nlohmann::json::array();
    auto& list = g["connections"];
    auto unwire = [&] {
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [&](const nlohmann::json& c) {
                                      return c.is_object() && c.value("to", std::string()) == node &&
                                             c.value("input", std::string()) == param;
                                  }),
                   list.end());
    };
    if (names) {
        n["params"][param] = map;
        unwire();
        return g.dump();
    }
    // A number param: a Map node reading the map (one per map, made left of the node) wired into
    // the param's input, in the graph to see. The param keeps its number, the slider: the map's
    // 0-1 multiplies it (ScalarField), so white is the param as it was and the slider still scales
    // it. A map read in the param itself before ({guide|colorSet|texture, min, max}) gives way: the
    // param back to its number (its max).
    nlohmann::json& own = n["params"];
    if (own.contains(param) && own[param].is_object()) {
        const nlohmann::json& old = own[param];
        if (old.contains("max") && old["max"].is_number()) {
            own[param] = old["max"];
        } else {
            own.erase(param);
        }
    }
    unwire();
    GraphEdit edit(g.dump());
    std::string mapNode;
    for (const nlohmann::json& other : g["nodes"]) {
        if (!other.is_object() || other.value("type", std::string()) != "Map") continue;
        const nlohmann::json params = other.value("params", nlohmann::json::object());
        if (params.is_object() && params.value("name", std::string("mask")) == map) {
            mapNode = other.value("name", std::string());
            break;
        }
    }
    if (mapNode.empty()) {
        std::optional<double> x, y;
        if (n.contains("ui") && n["ui"].is_object()) {
            const nlohmann::json& ui = n["ui"];
            if (ui.contains("x") && ui["x"].is_number() && ui.contains("y") && ui["y"].is_number()) {
                x = ui["x"].get<double>() - 240.0;  // a column (graph_edit.cpp's) to its left, a little below
                y = ui["y"].get<double>() + 140.0;
            }
        }
        mapNode = edit.addNode("Map", edit.uniqueName(map), nlohmann::json{{"name", map}}.dump(), x, y);
    }
    exposeParam(edit, node, param);
    edit.connect(mapNode, node, param);
    return edit.toJson();
}

}  // namespace

std::string wireParamMap(const std::string& graphJson, const ScalpMaps& maps, const std::string& node, const std::string& param,
                         const std::string& map, const std::string& kind, bool mapNode) {
    if (mapNode) return wireParamMapNode(graphJson, maps, node, param, map, kind);
    nlohmann::json g = graphOf(graphJson);
    nlohmann::json& n = nodeNamed(g, node);
    // White: 1 x the param's value, as it was (its default when the node leaves it out).
    double top = 1.0;
    bool names = false;  // a param naming a map (Interpolate's regionMap): it takes the map's name
    try {
        const nlohmann::json complete = nlohmann::json::parse(completeGraphJson(g.dump()), nullptr, false);
        if (complete.is_object() && complete.contains("nodes")) {
            for (const nlohmann::json& c : complete["nodes"]) {
                if (!c.is_object() || c.value("name", std::string()) != node) continue;
                const nlohmann::json params = c.value("params", nlohmann::json::object());
                if (params.is_object() && params.contains(param) && params[param].is_number()) top = params[param].get<double>();
                if (params.is_object() && params.contains(param) && params[param].is_string()) names = true;
            }
        }
    } catch (const std::exception&) {
        // An incomplete graph: the map's white is 1.
    }
    // Not written (a compound's exposed param): its default. A param at 0 (a feather design's map,
    // painted nowhere yet): white 1, the map starting black (bindParamMap), so painting raises it
    // from nothing.
    if (!names) {
        if (const std::optional<double> number = paramNumberOf(g.dump(), node, param)) top = *number;
    }
    if (top == 0.0) top = 1.0;
    nlohmann::json value;
    if (names) {
        value = map;
    } else if (kind == "guides") {
        value = {{"guide", map}, {"min", 0.0}, {"max", top}};
    } else if (kind == "texture") {
        const auto it = maps.maps.find(map);
        if (it == maps.maps.end() || it->second.kind != "texture") throw std::runtime_error("the groom has no texture map named " + map);
        value = {{"texture", it->second.texture}, {"component", "r"}, {"min", 0.0}, {"max", top}};
    } else {
        value = {{"colorSet", map}, {"component", "r"}, {"min", 0.0}, {"max", top}};
    }
    if (!n.contains("params") || !n["params"].is_object()) n["params"] = nlohmann::json::object();
    n["params"][param] = std::move(value);
    // A Map node wired to the param would win over the map param: the wire goes.
    if (!g.contains("connections") || !g["connections"].is_array()) g["connections"] = nlohmann::json::array();
    auto& list = g["connections"];
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const nlohmann::json& c) {
                                  return c.is_object() && c.value("to", std::string()) == node && c.value("input", std::string()) == param;
                              }),
               list.end());
    // A guide layer read before the strands exist (Scatter's density: no strand channel yet) blends
    // the guides at each root: the node's guides input, when it is free, fed as the graph's guides
    // are (what feeds another node's guides, else its first Guides node).
    if (kind == "guides" && !names) {
        const std::string type = n.value("type", std::string());
        const OperatorRegistry& registry = OperatorRegistry::instance();
        if (registry.contains(type)) {
            const std::vector<PortSpec> ports = registry.create(type)->inputs();
            const bool beforeStrands =
                std::none_of(ports.begin(), ports.end(), [](const PortSpec& p) { return p.type == PortType::Strands; });
            const auto port = std::find_if(ports.begin(), ports.end(),
                                           [](const PortSpec& p) { return p.type == PortType::Guides; });
            const bool fed = port != ports.end() && std::any_of(list.begin(), list.end(), [&](const nlohmann::json& c) {
                return c.is_object() && c.value("to", std::string()) == node && c.value("input", std::string()) == port->name;
            });
            if (beforeStrands && port != ports.end() && !fed) {
                std::string source;
                for (const nlohmann::json& c : list) {
                    if (c.is_object() && c.value("input", std::string()) == "guides" && c.value("from", std::string()) != node) {
                        source = c.value("from", std::string());
                        break;
                    }
                }
                if (source.empty() && g.contains("nodes") && g["nodes"].is_array()) {
                    for (const nlohmann::json& other : g["nodes"]) {
                        if (other.is_object() && other.value("type", std::string()) == "Guides") {
                            source = other.value("name", std::string());
                            break;
                        }
                    }
                }
                if (!source.empty()) list.push_back({{"from", source}, {"to", node}, {"input", port->name}});
            }
        }
    }
    return g.dump();
}

ParamMapBinding bindParamMap(const std::string& graphJson, const ScalpMaps& maps, const GuideHierarchy* guides,
                             std::size_t vertexCount, const std::string& node, const std::string& param) {
    ParamMapBinding out;
    out.node = node;
    const ParamMapRef source = paramMapOf(graphJson, maps, guides, node, param);
    if (!source.map.empty()) {
        out.map = source.map;
        out.kind = source.kind;
        return out;
    }
    // The param's own map (paramMapName): one of that name already is linked again, its painting back.
    out.map = paramMapName(node, param);
    const std::vector<std::string> layers = guides ? guides->attributeNames() : std::vector<std::string>{};
    const auto existing = maps.maps.find(out.map);
    if (existing != maps.maps.end() || std::find(layers.begin(), layers.end(), out.map) != layers.end()) {
        out.kind = existing != maps.maps.end() ? existing->second.kind : std::string("guides");
        out.maps = maps;
        out.graphJson = wireParamMap(graphJson, out.maps, node, param, out.map, out.kind);
        return out;
    }
    if (vertexCount == 0) throw std::runtime_error("no scalp to paint the " + param + " map on");
    // A new map, white: 1 x the param's value, as it was; black for a param at 0 (wireParamMap's
    // white then 1).
    const std::optional<double> number = paramNumberOf(graphJson, node, param);
    const float start = number && *number == 0.0 ? 0.0f : 1.0f;
    out.kind = "vertices";
    out.maps = withVertexMap(maps, out.map, std::vector<float>(vertexCount, start), kGrayMap);
    out.graphJson = wireParamMap(graphJson, out.maps, node, param, out.map, out.kind);
    return out;
}

// ---- Map strokes ------------------------------------------------------------------------------

MapDab MapDab::of(const BrushToolSettings& s, const BrushSettings& b, int channels, bool inverted, float smoothScale) {
    MapDab d;
    d.smoothing = b.mode == BrushMode::Smooth;
    d.fromStrokeStart = !d.smoothing && b.paintMode != PaintMode::Replace;
    // Smoothing past strength 1 runs in passes (each a full blur at most).
    const float amount = d.smoothing ? s.smoothStrength * smoothScale : 0.0f;
    d.passes = d.smoothing ? std::max(1, static_cast<int>(std::ceil(amount - 1e-4f))) : 1;
    d.perPass = d.smoothing ? amount / static_cast<float>(d.passes) : b.strength;
    d.strength = b.strength;
    // A color map takes the paint color in the chosen channels; a gray map the value.
    d.target = channels == kColorMap ? s.paintTarget(inverted) : PaintColor{b.value, b.value, b.value, b.value};
    d.mask = s.paintChannels;
    d.mode = b.paintMode;
    d.falloff = falloffOf(b);
    d.mirrorAxis = b.mirrorAxis;
    d.mirrorCenter = b.mirrorCenter;
    d.mirrorTopology = b.mirrorTopology;
    d.wholeFaces = s.paintWholeFaces && !d.smoothing;
    return d;
}

namespace {

// One dab: what it reaches and its weights found once, for all its passes.
std::size_t dabOnce(MapCanvas& map, const ScalpMesh& scalp, const MapDab& d, const Vec3f& c, float radius,
                    const BrushWeightFn& w, bool threadSafe) {
    std::size_t changed = 0;
    if (d.wholeFaces && (map.vertices || map.texture)) {
        // The faces under the dab, every one of their vertices or texels at full weight.
        const std::vector<std::uint8_t> faces = polygonsUnderDab(scalp, c, radius);
        const std::vector<std::uint32_t> corners = trianglesVertices(scalp, faces);
        if (corners.empty()) return 0;
        if (map.vertices) {
            VertexReach reach;
            reach.reserve(corners.size());
            for (const std::uint32_t v : corners) reach.emplace_back(v, 1.0f);
            return stampVertexReach(*map.vertices, map.channels, d.mask, scalp, reach, d.strength, d.target, d.mode,
                                    d.fromStrokeStart ? map.strokeStartVertices : nullptr);
        }
        // A texture: the faces' texels, found in the sphere around their corners.
        Vec3f mid{0.0f, 0.0f, 0.0f};
        for (const std::uint32_t v : corners) mid = mid + scalp.points()[v];
        mid = mid * (1.0f / static_cast<float>(corners.size()));
        float reachOut = 0.0f;
        for (const std::uint32_t v : corners) reachOut = std::max(reachOut, (scalp.points()[v] - mid).length());
        return map.texture->stampReach(map.texture->reachOfTriangles(faces, mid, reachOut * 1.001f + 1e-6f), d.strength, d.target,
                                       d.mask, d.mode, d.fromStrokeStart);
    }
    if (map.vertices) {
        const VertexReach reach = vertexReach(scalp, c, radius, w);
        static const VertexNeighbors none;
        const VertexNeighbors& neighbors = map.neighbors ? *map.neighbors : none;
        for (int pass = 0; pass < d.passes; ++pass) {
            changed += d.smoothing ? smoothVertexReach(*map.vertices, map.channels, d.mask, scalp, neighbors, reach, d.perPass)
                                   : stampVertexReach(*map.vertices, map.channels, d.mask, scalp, reach, d.strength, d.target, d.mode,
                                                      d.fromStrokeStart ? map.strokeStartVertices : nullptr);
        }
    } else if (map.texture) {
        TexturePaint& paint = *map.texture;
        const TexturePaint::Reach reach = paint.reachOf(c, radius, w, threadSafe);
        for (int pass = 0; pass < d.passes; ++pass) {
            changed += d.smoothing ? paint.smoothReach(reach, d.perPass, d.mask)
                                   : paint.stampReach(reach, d.strength, d.target, d.mask, d.mode, d.fromStrokeStart);
        }
    }
    return changed;
}

}  // namespace

std::size_t paintMapDab(MapCanvas& map, const ScalpMesh& scalp, const MapDab& d, const Vec3f& center, float radius,
                        const BrushWeightFn& weight, bool threadSafe) {
    std::size_t changed = dabOnce(map, scalp, d, center, radius, weight, threadSafe);
    if (d.mirrorTopology) {  // at the partner spot on the painted mesh: a world sphere
        BrushSettings topology;
        topology.mirrorTopology = true;
        const StrokeSymmetry sym = StrokeSymmetry::of(topology, &scalp);
        const Vec3f m = sym.on() ? sym.point(center) : center;
        if ((m - center).length() > 1e-6f) {
            if (d.mirrorWeight && weight) {  // the dab's own weight at each point's partner
                changed += dabOnce(map, scalp, d, m, radius, [&weight, &sym](const Vec3f& p) { return weight(sym.point(p)); }, threadSafe);
            } else {
                changed += dabOnce(map, scalp, d, m, radius, sphereWeight(m, radius, d.falloff), true);
            }
        }
    } else if (d.mirrorAxis >= 0) {  // the mirrored dab: a world sphere (a screen circle is the cursor's)
        const Vec3f m = mirrorPoint(center, d.mirrorAxis, d.mirrorCenter);
        if ((m - center).length() > 1e-6f) {
            if (d.mirrorWeight && weight) {  // the dab's own weight at each point's mirror image
                const int axis = d.mirrorAxis;
                const float plane = d.mirrorCenter;
                changed += dabOnce(map, scalp, d, m, radius, [&weight, axis, plane](const Vec3f& p) { return weight(mirrorPoint(p, axis, plane)); },
                                   threadSafe);
            } else {
                changed += dabOnce(map, scalp, d, m, radius, sphereWeight(m, radius, d.falloff), true);
            }
        }
    }
    return changed;
}

std::size_t paintMapStroke(MapCanvas& map, const ScalpMesh& scalp, const MapDab& d, const std::vector<Vec3f>& path, float radius) {
    std::vector<float> vertexStart;
    const std::vector<float>* oldStart = map.strokeStartVertices;
    if (d.fromStrokeStart && map.vertices && !map.strokeStartVertices) {
        vertexStart = *map.vertices;
        map.strokeStartVertices = &vertexStart;
    }
    const bool beganTextureEdit = d.fromStrokeStart && map.texture && !map.texture->editing();
    if (beganTextureEdit) map.texture->beginEdit();
    // Dabs spaced a quarter radius apart along the path, in world space (as guide strokes).
    std::vector<Vec3f> dabs;
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (i == 0) {
            dabs.push_back(path[0]);
            continue;
        }
        const Vec3f from = path[i - 1], to = path[i];
        const float length = (to - from).length();
        const int steps = std::max(1, static_cast<int>(std::ceil(length / (0.25f * radius))));
        for (int k = 1; k <= steps; ++k) dabs.push_back(from + (to - from) * (static_cast<float>(k) / static_cast<float>(steps)));
    }
    std::size_t changed = 0;
    for (const Vec3f& c : dabs) changed += paintMapDab(map, scalp, d, c, radius, sphereWeight(c, radius, d.falloff), true);
    map.strokeStartVertices = oldStart;
    if (beganTextureEdit) map.texture->endEdit();
    return changed;
}

int scalpMapChannels(const ScalpMaps& maps, const std::string& name) {
    const auto it = maps.maps.find(name);
    return it != maps.maps.end() && it->second.channels == kColorMap ? kColorMap : kGrayMap;
}

std::vector<float> vertexMapToPaint(const ScalpMaps& maps, const std::string& name, int channels, std::size_t pointCount,
                                    bool* restarted) {
    std::vector<float> values;
    const auto it = maps.maps.find(name);
    if (it != maps.maps.end() && it->second.kind == "vertices") values = it->second.values;
    if (restarted) *restarted = false;
    if (values.size() != pointCount * static_cast<std::size_t>(channels)) {
        if (restarted) *restarted = !values.empty();
        // Black (alpha 1 on a color map).
        values = convertMapChannels(std::vector<float>(pointCount, 0.0f), kGrayMap, channels);
    }
    return values;
}

ScalpMaps withVertexMap(ScalpMaps maps, const std::string& name, std::vector<float> values, int channels) {
    ScalpMapEntry entry{"vertices", std::move(values), ""};
    entry.channels = channels;
    maps.maps[name] = std::move(entry);
    return maps;
}

}  // namespace groomlab
