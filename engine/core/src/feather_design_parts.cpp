// SPDX-License-Identifier: Apache-2.0
// The parts of a feather (feather_designs.h): every design one standard Compound, its controls its
// exposed params, part by part.
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>

#include "groomlab/feather_designs.h"
#include "groomlab/graph.h"
#include "groomlab/graph_io.h"
#include "groomlab/operators.h"

namespace groomlab {

namespace {

using nlohmann::json;

// One control: its part, its exposed name, the inner node.param it sets, its label and (optional)
// its own tip (else the inner param's description).
struct DesignControl {
    const char* group;
    const char* name;
    const char* target;
    const char* label;
    const char* tip;
};

// The designer's controls in order, part by part.
const DesignControl kParts[] = {
    {"Shaft", "shaftLength", "shaftLength.keep", "Length", "How much of each shaft the feather grows on, 0-1"},
    {"Shaft", "shaftLengthRandom", "shaftLength.randomness", "Length random", "How much the shafts' lengths vary, 0-1"},
    {"Shaft", "shaftWidth", "vane.shaftWidth", "Width", "The shaft's (rachis') width at its root, scene units (0: none)"},
    {"Shaft", "keepShaft", "vane.keepShaft", "Show shaft", "The shaft grows with the barbs"},
    {"Shaft", "shaftWidthProfile", "vane.shaftWidthProfile", "Width along",
     "The shaft's width from root to tip (times Width): a real one tapers to the tip"},
    {"Shaft", "barbStart", "vane.start", "Barbs from", "Where along the shaft the barbs start, 0-1 (a drawn outline: where it starts)"},
    {"Shaft", "barbEnd", "vane.end", "Barbs to", "Where along the shaft the barbs end, 0-1 (a drawn outline: where it ends)"},

    {"Vane", "sides", "vane.sides", "Sides", "Which sides the barbs grow on: both (a vane), one, or around the shaft (a plume)"},
    {"Vane", "count", "vane.count", "Barbs", "Barbs on each side"},
    {"Vane", "barbLength", "vane.length", "Barb length", "How long the barbs are, a fraction of the shaft (a drawn outline sets it)"},
    {"Vane", "lengthProfile", "vane.lengthProfile", "Length along",
     "The barbs' length from root to tip (times Barb length): the vane's outline when none is drawn"},
    {"Vane", "asymmetry", "vane.asymmetry", "Asymmetry", "The left vane shorter than the right (a flight feather), 0-1"},
    {"Vane", "angle", "vane.angle", "Angle", "The barbs' angle from the shaft, degrees (flow lines bend it)"},
    {"Vane", "angleProfile", "vane.angleProfile", "Angle along",
     "The barbs' angle from root to tip (times Angle): real barbs stand out more at the base"},
    {"Vane", "curl", "vane.curl", "Curl",
     "How far the barbs curve within the vane, degrees: toward the tip, or away from it below 0"},
    {"Vane", "curlProfile", "vane.curlProfile", "Curl along", "The barbs' curl from root to tip (times Curl)"},
    {"Vane", "lift", "vane.lift", "Lift", "How far the barbs rise out of the vane at the shaft, degrees"},
    {"Vane", "droop", "vane.droop", "Droop", "How far the barbs bend down out of the vane over their length, degrees (a cupped vane)"},
    {"Vane", "splits", "vane.splits", "Splits", "About how many groups each vane parts into (0: none)"},
    {"Vane", "splitAmount", "vane.splitAmount", "Split gather", "How far the barbs near each split gather together at their tips, 0-1"},
    {"Vane", "lengthRandom", "vane.lengthRandom", "Length random", nullptr},
    {"Vane", "angleRandom", "vane.angleRandom", "Angle random", nullptr},
    {"Vane", "ruffle", "ruffle.amplitude", "Ruffle", "Noise on the barbs, scene units (0: none)"},
    {"Vane", "ruffleFrequency", "ruffle.frequency", "Ruffle frequency", nullptr},
    {"Vane", "frizz", "frizz.radius", "Frizz", "The barbs curled, scene units (0: none)"},
    {"Vane", "frizzFrequency", "frizz.frequency", "Frizz frequency", nullptr},
    {"Vane", "barbWidth", "width.width", "Barb width", "The barbs' width at the shaft, scene units"},
    {"Vane", "segments", "vane.segments", "Barb segments", "Points along each barb: more bend smoother"},

    {"Down", "down", "vane.down", "Down", "How far up the vane the down grows, 0-1 (a drawn down line sets it; 0: none)"},
    {"Down", "downCount", "vane.downCount", "Barbs", "Down barbs on each side"},
    {"Down", "downLength", "vane.downLength", "Length", "The down's length, times the vane's barbs there"},
    {"Down", "downCurl", "vane.downCurl", "Curl", "How far the down's barbs curl, degrees"},
    {"Down", "downFrizz", "vane.downFrizz", "Frizz", "How unruly the down's barbs are, degrees"},
    {"Down", "downColor", "pattern.downColor", "Color", "The down's color"},
    {"Down", "downColorAmount", "pattern.downStrength", "Color amount", "How much of the down's color it takes, 0-1"},

    {"Afterfeather", "fluffCount", "afterfeather.count", "Barbs",
     "Barbs on each side of the afterfeather, the small downy second feather under the vane's base (0: none)"},
    {"Afterfeather", "fluffLength", "afterfeather.length", "Length", "How long its barbs are, a fraction of its own shaft"},
    {"Afterfeather", "fluffReach", "afterShaft.length", "Reach",
     "How far up the feather it reaches: its own shaft's length, a fraction of the feather's"},
    {"Afterfeather", "fluffCurl", "fluff.radius", "Curl", "The fluff curled, scene units"},
    {"Afterfeather", "fluffFrizz", "fluffFrizz.amplitude", "Frizz", "Noise on the fluff, scene units"},
    {"Afterfeather", "barbules", "barbules.count", "Barbules", "Tiny barbs on each of the fluff's barbs (0: none)"},
    {"Afterfeather", "barbuleLength", "barbules.length", "Barbule length", nullptr},
    {"Afterfeather", "unzip", "unzip.radius", "Unzip vane base", "The vane's barbs at the base curl apart into fluff, scene units (0: none)"},
    {"Afterfeather", "fluffMelanin", "fluffColor.melanin", "Melanin", "The fluff's darkness, 0-1"},
    {"Afterfeather", "fluffDye", "fluffColor.dye", "Dye", "The fluff's tint"},

    {"Color", "melanin", "color.melanin", "Melanin", "How dark the feather is, 0-1"},
    {"Color", "redness", "color.redness", "Redness", nullptr},
    {"Color", "dye", "color.dye", "Dye", "The feather's tint"},
    {"Color", "tipColor", "color.tipColor", "Tip color", nullptr},
    {"Color", "tipAmount", "color.tipStrength", "Tip amount", "How much of the tip color the barbs take toward their tips, 0-1"},
    {"Color", "melaninRandom", "color.melaninRandom", "Melanin random", nullptr},
    {"Color", "specular", "color.specular", "Shine", nullptr},
    {"Color", "roughness", "color.roughness", "Roughness", nullptr},

    {"Underside", "underAmount", "pattern.underStrength", "Amount",
     "How far the feather goes to its underside color seen from below (the vane's side toward the skin), 0-1 (0: the same both sides)"},
    {"Underside", "underColor", "pattern.underColor", "Color", "The feather's color seen from below: pale flight feather undersides, a grey belly side"},

    {"Pattern", "pattern", "pattern.pattern", "Pattern", "A pattern on the vane: bars, chevrons, spots, a fringe, an eye (none: one color)"},
    {"Pattern", "patternAmount", "pattern.strength", "Amount", nullptr},
    {"Pattern", "patternMelanin", "pattern.melanin", "Melanin", "The pattern's darkness, 0-1"},
    {"Pattern", "patternDye", "pattern.dye", "Dye", "The pattern's tint"},
    {"Pattern", "patternVanes", "pattern.vanes", "On", "Which vanes take the pattern"},
    {"Pattern", "patternCount", "pattern.count", "Count", nullptr},
    {"Pattern", "patternWidth", "pattern.width", "Width", nullptr},
    {"Pattern", "patternAngle", "pattern.angle", "Angle", nullptr},
    {"Pattern", "patternSharpness", "pattern.sharpness", "Sharpness", nullptr},
    {"Pattern", "patternOffset", "pattern.offset", "Offset", nullptr},

    {"Iridescence", "iridescence", "pattern.iridescence", "Amount", "How much the feather's color shifts with the view, 0-1 (0: none)"},
    {"Iridescence", "iridescenceColor", "pattern.iridescenceColor", "Color", nullptr},
    {"Iridescence", "iridescenceShift", "pattern.iridescenceShift", "Shift", nullptr},
    {"Iridescence", "iridescenceOn", "pattern.iridescenceOn", "On", nullptr},
};

// The vane's base, where `unzip` curls its barbs apart: 1 at the base, 0 from halfway up.
constexpr const char* kUnzipMask =
    "# 1 at the feather's base, 0 up the vane: where the vane's barbs unzip into fluff\n"
    "(1 - smoothstep($shaftU, 0.2, 0.5)) * (1 - $isShaft)";

// A node at (x, y) in the graph editor (its column and row: the vane's chain on top, the
// afterfeather's under it).
json node(const char* name, const char* type, json params, int column, int row) {
    return {{"name", name}, {"type", type}, {"params", std::move(params)}, {"ui", {{"x", 240 * column}, {"y", 200 * row}}}};
}

json link(const char* from, const char* to, const char* input) { return {{"from", from}, {"to", to}, {"input", input}}; }

// The standard Compound's definition (its plain feather's values).
json standardDefinition() {
    json nodes = json::array({
        node("shafts", "Input", {{"name", "shafts"}, {"type", "Curves"}}, 0, 0),
        node("shaftLength", "Length", {{"keep", 1.0}, {"fraction", 1.0}, {"randomness", 0.0}}, 1, 0),
        node("vane", "Propagate",
             {{"shaftWidth", 0.012}, {"sides", "both"}, {"count", 40}, {"start", 0.12}, {"segments", 8}, {"length", 0.22},
              {"lengthProfile", json::array({json::array({0, 0.35}), json::array({0.45, 1}), json::array({0.9, 0.65}), json::array({1, 0.4})})},
              {"angle", 55.0},
              {"angleProfile", json::array({json::array({0, 1.2}), json::array({0.7, 0.9}), json::array({1, 0.4})})},
              {"curl", 18.0}, {"droop", 10.0}, {"splits", 0.0}, {"splitAmount", 0.5}, {"lengthRandom", 0.08},
              {"angleRandom", 3.0}, {"down", 0.0}, {"downCount", 22}, {"downLength", 0.9}, {"downCurl", 160.0}}, 2, 0),
        node("ruffle", "Noise", {{"amplitude", 0.006}, {"frequency", 14.8}, {"profile", json::array({json::array({0, 0}), json::array({1, 1})})}}, 3, 0),
        node("frizz", "Curl", {{"radius", 0.0}, {"frequency", 18.2}, {"randomness", 0.6}}, 4, 0),
        node("unzipMask", "Expression", {{"expression", kUnzipMask}, {"min", 0.0}, {"max", 1.0}}, 4, -1),
        [] {  // (its radius scaled by unzipMask, wired in)
            json n = node("unzip", "Curl", {{"radius", 0.0}, {"frequency", 5.93}, {"randomness", 0.8}}, 5, 0);
            n["paramInputs"] = json::array({"radius"});
            return n;
        }(),
        node("color", "HairColor",
             {{"melanin", 0.45}, {"redness", 0.2}, {"dye", json::array({1.0, 1.0, 1.0})}, {"melaninRandom", 0.05},
              {"specular", 0.55}, {"roughness", 0.35}}, 6, 0),
        node("pattern", "FeatherColor",
             {{"pattern", "none"}, {"melanin", 0.0}, {"dye", json::array({0.95, 0.95, 0.92})}, {"vanes", "both"}, {"count", 6.0},
              {"width", 0.42}, {"angle", 12.0}, {"sharpness", 0.75}, {"offsetRandom", 0.25}, {"scaleRandom", 0.08},
              {"angleRandom", 4.0}, {"downColor", json::array({0.92, 0.91, 0.88})}, {"downStrength", 1.0}, {"underStrength", 0.0},
              {"underColor", json::array({0.8, 0.78, 0.72})}, {"iridescence", 0.0},
              {"iridescenceColor", json::array({0.04, 0.45, 0.12})}, {"iridescenceShift", 0.22}, {"iridescenceOn", "all"}}, 7, 0),
        node("width", "Width", {{"width", 0.004}, {"profile", json::array({json::array({0, 1}), json::array({1, 0.3})})},
                                {"randomness", 0.0}, {"tipTaper", 0.0}}, 8, 0),
        // The afterfeather: a small second feather from one point under the vane's base (where the
        // quill meets the vane), its own shaft (the hyporachis) running up under the vane, its
        // downy barbs on both sides of that.
        node("afterShaft", "Propagate",
             {{"sides", "right"}, {"count", 1}, {"start", 0.1}, {"end", 0.1}, {"segments", 8}, {"length", 0.38},
              {"lengthProfile", json::array({json::array({0, 1}), json::array({1, 1})})}, {"angle", 8.0}, {"curl", 0.0},
              {"lift", -12.0}, {"droop", 0.0}, {"lengthRandom", 0.1}, {"angleRandom", 6.0}, {"keepShaft", false}}, 2, 1),
        node("afterfeather", "Propagate",
             {{"shaftWidth", 0.0}, {"sides", "both"}, {"count", 0}, {"start", 0.0}, {"end", 1.0}, {"segments", 24}, {"length", 0.6},
              {"lengthProfile", json::array({json::array({0, 0.7}), json::array({0.4, 1}), json::array({0.75, 0.6}), json::array({1, 0.1})})},
              {"angle", 45.0}, {"curl", 25.0}, {"lift", 10.0}, {"droop", 15.0}, {"splits", 8.0}, {"splitAmount", 0.25},
              {"lengthRandom", 0.35}, {"angleRandom", 25.0}, {"keepShaft", false}}, 3, 1),
        node("fluff", "Curl", {{"radius", 0.004}, {"frequency", 5.93}, {"randomness", 0.8}}, 4, 1),
        node("fluffFrizz", "Noise", {{"amplitude", 0.02}, {"frequency", 15.8}, {"profile", json::array({json::array({0, 0.1}), json::array({1, 1})})}}, 5, 1),
        node("barbules", "Propagate",
             {{"sides", "both"}, {"count", 0}, {"start", 0.1}, {"segments", 2}, {"length", 0.025},
              {"lengthProfile", json::array({json::array({0, 1}), json::array({1, 0.5})})}, {"angle", 30.0}, {"curl", 0.0},
              {"droop", 0.0}, {"lengthRandom", 0.6}, {"angleRandom", 25.0}, {"keepShaft", true}}, 6, 1),
        node("fluffColor", "HairColor",
             {{"melanin", 0.12}, {"redness", 0.15}, {"dye", json::array({0.9, 0.85, 0.6})}, {"melaninRandom", 0.08},
              {"specular", 0.15}, {"roughness", 0.7}}, 7, 1),
        node("fluffWidth", "Width", {{"width", 0.0012}, {"profile", json::array({json::array({0, 1}), json::array({1, 0.15})})},
                                     {"randomness", 0.0}, {"tipTaper", 0.0}}, 8, 1),
        node("merge", "Merge", json::object(), 9, 0),
    });
    json links = json::array({
        link("shafts", "shaftLength", "strands"), link("shaftLength", "vane", "shafts"), link("vane", "ruffle", "strands"),
        link("ruffle", "frizz", "strands"), link("frizz", "unzip", "strands"), link("unzipMask", "unzip", "radius"),
        link("unzip", "color", "strands"), link("color", "pattern", "strands"), link("pattern", "width", "strands"),
        link("shaftLength", "afterShaft", "shafts"), link("afterShaft", "afterfeather", "shafts"),
        link("afterfeather", "fluff", "strands"), link("fluff", "fluffFrizz", "strands"),
        link("fluffFrizz", "barbules", "shafts"), link("barbules", "fluffColor", "strands"), link("fluffColor", "fluffWidth", "strands"),
        link("width", "merge", "a"), link("fluffWidth", "merge", "b"),
    });
    json expose = json::object();
    for (const DesignControl& p : kParts) expose[p.name] = p.target;
    return {{"graph", {{"nodes", nodes}, {"connections", links}, {"output", "merge"}}},
            {"inputs", json::array({{{"name", "shafts"}, {"type", "Curves"}}})},
            {"expose", expose},
            {kFeatherDesignMark, 1}};
}

const json& standard() {
    static const json made = standardDefinition();
    return made;
}

json parsedParams(const std::string& text) {
    json j = json::parse(text.empty() ? std::string("{}") : text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) throw GraphError("a feather design's params are not valid text");
    if (j.contains("definition") && j["definition"].is_string()) {
        j["definition"] = json::parse(j["definition"].get<std::string>(), nullptr, false);
    }
    return j;
}

// The (node, type) pairs and links of a definition, to tell a standard one.
std::set<std::pair<std::string, std::string>> nodeTypes(const json& definition) {
    std::set<std::pair<std::string, std::string>> out;
    const json graph = definition.is_object() ? definition.value("graph", json::object()) : json::object();
    for (const json& n : graph.value("nodes", json::array())) {
        if (n.is_object()) out.emplace(n.value("name", std::string()), n.value("type", std::string()));
    }
    return out;
}

std::set<std::string> linkSet(const json& definition) {
    std::set<std::string> out;
    const json graph = definition.is_object() ? definition.value("graph", json::object()) : json::object();
    for (const json& c : graph.value("connections", json::array())) {
        if (c.is_object()) out.insert(c.value("from", std::string()) + ">" + c.value("to", std::string()) + "." + c.value("input", std::string()));
    }
    return out;
}

bool standardParams(const json& params) {
    if (!params.is_object() || !params.contains("definition") || !params["definition"].is_object()) return false;
    const json& d = params["definition"];
    if (nodeTypes(d) != nodeTypes(standard()) || linkSet(d) != linkSet(standard())) return false;
    // Its controls the standard's (one made before a part was added lacks that part's: an edit adds it).
    const json expose = d.value("expose", json());
    const json& all = standard()["expose"];
    if (!expose.is_object()) return false;
    for (const auto& [name, target] : expose.items()) {
        if (!all.contains(name) || all[name] != target) return false;
    }
    return true;
}

json standardOrThrow(const std::string& designParams) {
    json params = parsedParams(designParams);
    if (!standardParams(params)) {
        throw GraphError("this feather design has a graph of its own: edit it through its node (only a standard design has the "
                         "designer's controls)");
    }
    return params;
}

const DesignControl* partNamed(const std::string& name) {
    for (const DesignControl& p : kParts) {
        if (name == p.name) return &p;
    }
    return nullptr;
}

// The inner node of a target ("vane.count": vane's params) and its param name.
const json* innerNode(const json& params, const std::string& target, std::string* param) {
    const std::size_t dot = target.find('.');
    const std::string name = target.substr(0, dot);
    *param = target.substr(dot + 1);
    for (const json& n : params["definition"]["graph"]["nodes"]) {
        if (n.is_object() && n.value("name", std::string()) == name) return &n;
    }
    return nullptr;
}

// The inner param's spec (its operator's, as the node is).
std::optional<ParamSpec> innerSpec(const json& n, const std::string& param) {
    try {
        const std::unique_ptr<Operator> op = operatorFromJson(n.value("type", std::string()), n.value("params", json::object()).dump());
        for (const ParamSpec& s : nodeParamSpecs(*op)) {
            if (s.name == param) return s;
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

std::string kindOf(const ParamSpec& s) {
    if (std::holds_alternative<bool>(s.defaultValue)) return "bool";
    if (std::holds_alternative<std::int64_t>(s.defaultValue)) return "int";
    if (std::holds_alternative<double>(s.defaultValue)) return "float";
    if (std::holds_alternative<Vec3f>(s.defaultValue)) return "color";
    if (std::holds_alternative<Ramp>(s.defaultValue)) return "ramp";
    return s.choices.empty() ? "text" : "choice";
}

json defaultJson(const ParamSpec& s) {
    if (const auto* b = std::get_if<bool>(&s.defaultValue)) return *b;
    if (const auto* i = std::get_if<std::int64_t>(&s.defaultValue)) return *i;
    if (const auto* d = std::get_if<double>(&s.defaultValue)) return *d;
    if (const auto* v = std::get_if<Vec3f>(&s.defaultValue)) return json::array({v->x, v->y, v->z});
    if (const auto* t = std::get_if<std::string>(&s.defaultValue)) return *t;
    if (const auto* r = std::get_if<Ramp>(&s.defaultValue)) return json::parse(rampToJson(*r));
    return json();
}

}  // namespace

std::string standardFeatherDesignParams() { return json({{"definition", standard()}}).dump(); }

bool isStandardFeatherDesign(const std::string& designParams) {
    try {
        return standardParams(parsedParams(designParams));
    } catch (const std::exception&) {
        return false;
    }
}

namespace {

// The length controls a feather's details are fine against (their params' own ranges are a
// head's): the share of the shaft their slider reaches (FeatherDesignControl::softMax).
double reachOf(const std::string& name) {
    static const std::pair<const char*, double> kReach[] = {
        {"shaftWidth", 0.06}, {"ruffle", 0.05},     {"frizz", 0.05},       {"barbWidth", 0.025}, {"fluffCurl", 0.05},
        {"fluffFrizz", 0.06}, {"unzip", 0.05},      {"barbuleLength", 0.12}, {"barbLength", 0.6}, {"fluffLength", 0.6},
    };
    for (const auto& [n, reach] : kReach) {
        if (name == n) return reach;
    }
    return 0.0;
}

}  // namespace

std::vector<FeatherDesignControl> featherDesignControls(const std::string& designParams, double shaftLength) {
    const json params = standardOrThrow(designParams);
    std::vector<FeatherDesignControl> out;
    for (const DesignControl& p : kParts) {
        std::string param;
        const json* n = innerNode(params, p.target, &param);
        if (!n) continue;
        const std::optional<ParamSpec> spec = innerSpec(*n, param);
        if (!spec) continue;
        FeatherDesignControl c;
        c.group = p.group;
        c.name = p.name;
        c.label = p.label;
        c.description = p.tip ? std::string(p.tip) : spec->description;
        c.kind = kindOf(*spec);
        c.unit = spec->unit;
        c.choices = spec->choices;
        c.min = spec->min;
        c.max = spec->max;
        c.softMin = spec->softMin ? spec->softMin : spec->min;
        c.softMax = spec->softMax ? spec->softMax : spec->max;
        if (const double reach = reachOf(p.name); reach > 0.0 && shaftLength > 0.0) {
            c.softMin = 0.0;
            c.softMax = reach * shaftLength;
        }
        const json inner = n->value("params", json::object());
        json value = params.contains(p.name) ? params[p.name] : inner.contains(param) ? inner[param] : defaultJson(*spec);
        c.value = value.dump();
        out.push_back(std::move(c));
    }
    return out;
}

std::string withFeatherDesignValue(const std::string& designParams, const std::string& name, const std::string& valueJson) {
    json params = standardOrThrow(designParams);
    const DesignControl* part = partNamed(name);
    if (!part) throw GraphError("a feather design has no control '" + name + "'");
    std::string param;
    const json* n = innerNode(params, part->target, &param);
    const std::optional<ParamSpec> spec = n ? innerSpec(*n, param) : std::nullopt;
    if (!spec) throw GraphError("a feather design has no control '" + name + "'");
    const json value = json::parse(valueJson, nullptr, false);
    const std::string kind = kindOf(*spec);
    auto bounded = [&](double v) {
        if (spec->min) v = std::max(v, *spec->min);
        if (spec->max) v = std::min(v, *spec->max);
        return v;
    };
    json set;
    if (kind == "float" || kind == "int") {
        if (!value.is_number() || !std::isfinite(value.get<double>())) throw GraphError("'" + name + "' takes a number");
        const double v = bounded(value.get<double>());
        set = kind == "int" ? json(static_cast<std::int64_t>(std::llround(v))) : json(v);
    } else if (kind == "bool") {
        if (!value.is_boolean()) throw GraphError("'" + name + "' takes true or false");
        set = value;
    } else if (kind == "color") {
        if (!value.is_array() || value.size() != 3 || !std::all_of(value.begin(), value.end(), [](const json& x) { return x.is_number(); })) {
            throw GraphError("'" + name + "' takes a color, [r, g, b]");
        }
        set = json::array();
        for (const json& x : value) set.push_back(std::clamp(x.get<double>(), 0.0, 1.0));
    } else if (kind == "ramp") {
        try {
            set = json::parse(rampToJson(rampFromJson(value.dump())));
        } catch (const std::exception&) {
            throw GraphError("'" + name + "' takes a curve, [[position, value], ...]");
        }
    } else {
        if (!value.is_string()) throw GraphError("'" + name + "' takes a name");
        if (!spec->choices.empty() && std::find(spec->choices.begin(), spec->choices.end(), value.get<std::string>()) == spec->choices.end()) {
            throw GraphError("'" + name + "' takes one of its choices, not '" + value.get<std::string>() + "'");
        }
        set = value;
    }
    params[name] = set;
    params["definition"]["expose"][name] = part->target;  // (a design made before its part lacks it)
    return params.dump();
}

std::string featherDesignStartedFrom(const std::string& designParams, const std::string& fromParams) {
    const json own = standardOrThrow(designParams);
    json made = parsedParams(fromParams);
    if (!standardParams(made)) throw GraphError("a feather design starts only from a standard design (a feather preset's)");
    // The groom groups each of its Propagates is in, as they were.
    std::map<std::string, json> groups;
    for (const json& n : own["definition"]["graph"]["nodes"]) {
        if (!n.is_object() || n.value("type", std::string()) != "Propagate") continue;
        const json p = n.value("params", json::object());
        json kept = json::object();
        for (const char* key : {"groupId", "groupName"}) {
            if (p.contains(key)) kept[key] = p[key];
        }
        groups[n.value("name", std::string())] = kept;
    }
    for (json& n : made["definition"]["graph"]["nodes"]) {
        if (!n.is_object() || n.value("type", std::string()) != "Propagate") continue;
        if (!n.contains("params") || !n["params"].is_object()) n["params"] = json::object();
        for (const char* key : {"groupId", "groupName"}) n["params"].erase(key);
        for (const auto& [key, value] : groups[n.value("name", std::string())].items()) n["params"][key] = value;
    }
    return withFeatherShape(made.dump(), featherShapeOf(own.dump()));
}

}  // namespace groomlab
