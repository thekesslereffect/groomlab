// SPDX-License-Identifier: Apache-2.0
#include "groomlab/feather_designs.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <locale>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>

#include "groomlab/graph.h"
#include "groomlab/graph_io.h"
#include "groomlab/operators.h"

namespace groomlab {

namespace {

using nlohmann::json;

// The inner graph's own nodes.
const std::string kShafts = "shafts";
const std::string kPick = "pick";
const std::string kKeepPrefix = "keep_";
const std::string kMergePrefix = "merge";
// The shading transitions: the strands morphing toward a design (kept), given its look, mixed in.
const std::string kShadingKeepPrefix = "toward_";
const std::string kShadingLookPrefix = "look_";
const std::string kShadingBlendPrefix = "shade_";
// The definition's mark: a Feather Designs compound's (the version of its layout).
const char* const kMark = "featherDesigns";

bool takenName(const std::string& name) {
    for (const std::string& prefix : {kKeepPrefix, kMergePrefix, kShadingKeepPrefix, kShadingLookPrefix, kShadingBlendPrefix}) {
        if (name.rfind(prefix, 0) == 0) return true;
    }
    return name == kShafts || name == kPick;
}

bool nodeName(const std::string& name) {
    if (name.empty() || std::isdigit(static_cast<unsigned char>(name[0]))) return false;
    return std::all_of(name.begin(), name.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

json parsed(const std::string& text, const char* what) {
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded()) throw GraphError(std::string("Feather Designs: ") + what + " is not valid text");
    return j;
}

// A compound's definition among its params (an object, or text of one).
json definitionOf(const json& params) {
    if (!params.is_object() || !params.contains("definition")) return json();
    const json& d = params["definition"];
    if (d.is_string()) return json::parse(d.get<std::string>(), nullptr, false);
    return d;
}

}  // namespace

std::string designWeightsText(const std::vector<std::pair<int, double>>& weights) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    for (std::size_t i = 0; i < weights.size(); ++i) {
        if (i) out << ' ';
        out << weights[i].first << ':' << weights[i].second;
    }
    return out.str();
}

std::vector<std::pair<int, double>> parseDesignWeights(const std::string& text) {
    std::string spaced = text;
    std::replace(spaced.begin(), spaced.end(), ',', ' ');
    std::istringstream in(spaced);
    in.imbue(std::locale::classic());
    std::vector<std::pair<int, double>> out;
    std::string word;
    while (in >> word) {
        const std::size_t colon = word.find(':');
        try {
            std::size_t used = 0;
            const std::string idText = word.substr(0, colon);
            const int id = std::stoi(idText, &used);
            if (used != idText.size()) throw std::invalid_argument(word);
            double weight = 1.0;
            if (colon != std::string::npos) {
                const std::string weightText = word.substr(colon + 1);
                weight = std::stod(weightText, &used);
                if (used != weightText.size()) throw std::invalid_argument(word);
            }
            if (id < 1) throw GraphError("a design's ID is 1 or more, not " + idText);
            if (!(weight >= 0.0) || !std::isfinite(weight)) throw GraphError("a design's share is 0 or more: '" + word + "'");
            out.emplace_back(id, weight);
        } catch (const GraphError&) {
            throw;
        } catch (const std::exception&) {
            throw GraphError("'" + word + "' is not id:share (designs are listed as 1:3 2:1)");
        }
    }
    return out;
}

namespace {

// The Propagates' params in a Compound's params (and its compounds'), to read or set in place.
void propagatesIn(json& params, std::vector<json*>* out) {
    if (!params.is_object() || !params.contains("definition") || !params["definition"].is_object()) return;
    json& graph = params["definition"]["graph"];
    if (!graph.is_object() || !graph.contains("nodes") || !graph["nodes"].is_array()) return;
    for (json& node : graph["nodes"]) {
        if (!node.is_object()) continue;
        const std::string type = node.value("type", std::string());
        if (type != "Propagate" && type != "Compound") continue;
        if (!node.contains("params") || !node["params"].is_object()) node["params"] = json::object();
        if (type == "Propagate") out->push_back(&node["params"]);
        else propagatesIn(node["params"], out);
    }
}

// The design's vane's params (featherShapeOf): its Propagate named vane (a standard design's),
// else the first Propagate of its own graph whose shafts come straight from one of its Inputs,
// else its first Propagate (nullptr: none).
json* vaneIn(json& params) {
    std::vector<json*> propagates;
    propagatesIn(params, &propagates);
    if (propagates.empty()) return nullptr;
    json& graph = params["definition"]["graph"];
    for (json& node : graph["nodes"]) {
        if (node.is_object() && node.value("type", std::string()) == "Propagate" && node.value("name", std::string()) == "vane") {
            return &node["params"];
        }
    }
    std::set<std::string> inputs;
    for (const json& node : graph["nodes"]) {
        if (node.is_object() && node.value("type", std::string()) == "Input") inputs.insert(node.value("name", std::string()));
    }
    std::set<std::string> fed;  // the Propagates whose shafts an Input feeds
    if (graph.contains("connections") && graph["connections"].is_array()) {
        for (const json& c : graph["connections"]) {
            if (!c.is_object() || !inputs.count(c.value("from", std::string()))) continue;
            if (c.value("input", std::string("shafts")) == "shafts") fed.insert(c.value("to", std::string()));
        }
    }
    for (json& node : graph["nodes"]) {
        if (node.is_object() && node.value("type", std::string()) == "Propagate" && fed.count(node.value("name", std::string()))) {
            return &node["params"];
        }
    }
    return propagates.front();
}

// A design's vane's params as it grows them: its own, with the design's exposed values that set
// them (a preset's count: propagate.count) put in; its own morphDesigns left out.
json effectiveVane(const std::string& designParams) {
    json params = parsed(designParams.empty() ? std::string("{}") : designParams, "a design's params");
    json definition = definitionOf(params);
    if (!definition.is_object()) return json();
    params["definition"] = definition;
    json* vane = vaneIn(params);
    if (!vane) return json();
    json out = *vane;
    out.erase("morphDesigns");
    std::string name;
    for (const json& node : params["definition"]["graph"]["nodes"]) {
        if (node.is_object() && node.contains("params") && &node["params"] == vane) name = node.value("name", std::string());
    }
    if (params["definition"].contains("expose") && params["definition"]["expose"].is_object()) {
        for (const auto& [exposed, target] : params["definition"]["expose"].items()) {
            if (!target.is_string() || !params.contains(exposed)) continue;
            const std::string t = target.get<std::string>();
            const std::size_t dot = t.find('.');
            if (dot != std::string::npos && t.substr(0, dot) == name) out[t.substr(dot + 1)] = params[exposed];
        }
    }
    return out;
}

// An operator's category and what it writes, made from its type and params (empty: no such type).
std::unique_ptr<Operator> operatorOf(const json& node) {
    try {
        return operatorFromJson(node.value("type", std::string()), node.value("params", json::object()).dump());
    } catch (const std::exception&) {
        return nullptr;
    }
}

// A design's shading alone: its graph with every node that grows or shapes strands (Propagate,
// Noise, Curl, Width...) taken out, its color nodes (HairColor, FeatherColor...) left, fed the
// strands of another design's feathers. The channels those write go in `writes`; false when it
// has no color node (its feathers shaded as any uncolored strands).
bool shadingOf(const json& designParams, json* out, std::set<std::string>* writes) {
    json params = designParams;
    json definition = definitionOf(params);
    if (!definition.is_object() || !definition.contains("graph")) return false;
    json& graph = definition["graph"];
    json kept = json::array();
    std::map<std::string, std::string> firstInput;  // a spliced node -> its first input's name
    bool colors = false;
    for (const json& node : graph.value("nodes", json::array())) {
        const std::string type = node.value("type", std::string());
        const std::unique_ptr<Operator> op = operatorOf(node);
        const bool strands = op && (op->output().type == PortType::Strands || op->output().type == PortType::Curves);
        const bool color = op && op->category() == "color";
        if (color) {
            colors = true;
            for (const ChannelWrite& w : op->channelWrites()) writes->insert(w.name);
        }
        if (!strands || color || type == "Input" || type == "Output" || type == "Merge" || type == "Split" || op->inputs().empty()) {
            kept.push_back(node);
            continue;
        }
        firstInput[node.value("name", std::string())] = op->inputs()[0].name;
    }
    if (!colors) return false;
    // Each spliced node's consumers fed what fed it.
    json links = graph.value("connections", json::array());
    auto sourceOf = [&](const std::string& node, const std::string& input) -> const json* {
        for (const json& l : links) {
            if (l.value("to", std::string()) == node && l.value("input", std::string()) == input) return &l;
        }
        return nullptr;
    };
    json rewired = json::array();
    for (const json& l : links) {
        if (firstInput.count(l.value("to", std::string()))) continue;
        json link = l;
        std::set<std::string> seen;
        while (firstInput.count(link.value("from", std::string())) && seen.insert(link.value("from", std::string())).second) {
            const std::string from = link.value("from", std::string());
            const json* up = sourceOf(from, firstInput[from]);
            if (!up) break;
            link["from"] = (*up)["from"];
            if (up->contains("output")) link["output"] = (*up)["output"];
            else link.erase("output");
        }
        if (firstInput.count(link.value("from", std::string()))) continue;  // (fed nothing)
        rewired.push_back(link);
    }
    std::string output = graph.value("output", std::string());
    std::set<std::string> seen;
    while (firstInput.count(output) && seen.insert(output).second) {
        const json* up = sourceOf(output, firstInput[output]);
        output = up ? (*up)["from"].get<std::string>() : std::string();
    }
    graph["nodes"] = kept;
    graph["connections"] = rewired;
    graph["output"] = output;
    // Its exposed params on the nodes taken out go too.
    if (definition.contains("expose") && definition["expose"].is_object()) {
        json expose = json::object();
        for (const auto& [exposed, target] : definition["expose"].items()) {
            const std::string t = target.is_string() ? target.get<std::string>() : std::string();
            if (!firstInput.count(t.substr(0, t.find('.')))) expose[exposed] = target;
            else params.erase(exposed);
        }
        definition["expose"] = expose;
    }
    params["definition"] = definition;
    *out = params;
    return true;
}

}  // namespace

std::string featherDesignsParams(const std::vector<FeatherDesignSlot>& designs, const FeatherDesignsSettings& settings) {
    if (designs.empty()) throw GraphError("Feather Designs: no design");
    std::set<std::string> names;
    std::set<int> ids;
    for (const FeatherDesignSlot& d : designs) {
        if (!nodeName(d.name)) throw GraphError("Feather Designs: '" + d.name + "' is not a design name (letters, digits, _)");
        if (takenName(d.name)) throw GraphError("Feather Designs: '" + d.name + "' is a name the node uses itself");
        if (!names.insert(d.name).second) throw GraphError("Feather Designs: two designs named '" + d.name + "'");
        if (d.id < 1) throw GraphError("Feather Designs: design '" + d.name + "' needs an ID of 1 or more");
        if (!ids.insert(d.id).second) throw GraphError("Feather Designs: two designs numbered " + std::to_string(d.id));
    }

    json nodes = json::array();
    json links = json::array();
    nodes.push_back({{"name", kShafts}, {"type", "Input"}, {"params", {{"name", kShafts}, {"type", "Curves"}}}});
    std::vector<std::pair<int, double>> weights;
    for (const FeatherDesignSlot& d : designs) weights.emplace_back(d.id, std::max(d.weight, 0.0));
    json pickParams = {{"designs", designWeightsText(weights)},
                       {"pickBy", settings.pickBy},
                       {"channel", settings.channel},
                       {"seed", settings.seed},
                       {"blend", settings.blend},
                       {"shapeBlend", settings.shapeBlend},
                       {"plumageBlend", settings.plumageBlend},
                       {"shadingBlend", settings.shadingBlend}};
    // Each design's map (pickBy maps), exposed under its name.
    json expose = {{"pickBy", kPick + ".pickBy"},
                   {"select", kPick + ".select"},
                   {"channel", kPick + ".channel"},
                   {"blend", kPick + ".blend"},
                   {"shapeBlend", kPick + ".shapeBlend"},
                   {"plumageBlend", kPick + ".plumageBlend"},
                   {"shadingBlend", kPick + ".shadingBlend"},
                   {"seed", kPick + ".seed"}};
    json maps = json::object();
    for (const FeatherDesignSlot& d : designs) {
        expose[designMapExposed(d.name)] = kPick + "." + designMapParam(d.id);
        if (d.map.empty()) continue;
        const json map = parsed(d.map, "a design's map");
        pickParams[designMapParam(d.id)] = map;
        maps[designMapExposed(d.name)] = map;
    }
    nodes.push_back({{"name", kPick}, {"type", "PickDesign"}, {"params", pickParams}});
    links.push_back({{"from", kShafts}, {"to", kPick}, {"input", "strands"}});
    for (const FeatherDesignSlot& d : designs) {
        json params = parsed(d.params.empty() ? std::string("{}") : d.params, "a design's params");
        const json definition = definitionOf(params);
        if (!definition.is_object() || !definition.contains("graph")) {
            throw GraphError("Feather Designs: design '" + d.name + "' has no definition (a Compound's params)");
        }
        params["definition"] = definition;
        // Its vane morphs toward the other designs' vanes on a transition (PickDesign's blend):
        // their drawn shapes and grow params, by ID.
        if (json* vane = vaneIn(params)) {
            json others = json::object();
            for (const FeatherDesignSlot& o : designs) {
                if (o.id == d.id) continue;
                json other = effectiveVane(o.params);
                if (other.is_object()) others[std::to_string(o.id)] = other;
            }
            if (others.empty()) vane->erase("morphDesigns");
            else (*vane)["morphDesigns"] = others.dump();
        }
        std::string input = kShafts;  // its first input (the presets' designs: shafts)
        if (definition.contains("inputs") && definition["inputs"].is_array() && !definition["inputs"].empty()) {
            input = definition["inputs"][0].value("name", kShafts);
        }
        const std::string keep = kKeepPrefix + d.name;
        nodes.push_back({{"name", keep}, {"type", "KeepDesign"}, {"params", {{"id", d.id}}}});
        nodes.push_back({{"name", d.name}, {"type", "Compound"}, {"params", params}});
        links.push_back({{"from", kPick}, {"to", keep}, {"input", "strands"}});
        links.push_back({{"from", keep}, {"to", d.name}, {"input", input}});
    }
    // The designs' feathers joined four at a time, each Merge's first side the one before.
    std::string output = designs.front().name;
    std::size_t next = 1, merges = 0;
    while (next < designs.size()) {
        const std::string merge = merges == 0 ? kMergePrefix : kMergePrefix + std::to_string(merges + 1);
        ++merges;
        nodes.push_back({{"name", merge}, {"type", "Merge"}, {"params", json::object()}});
        links.push_back({{"from", output}, {"to", merge}, {"input", "a"}});
        for (const char* side : {"b", "c", "d"}) {
            if (next >= designs.size()) break;
            links.push_back({{"from", designs[next++].name}, {"to", merge}, {"input", side}});
        }
        output = merge;
    }
    // The shading transitions (PickDesign's shadingBlend): for each design with color nodes, the
    // feathers morphing toward it, given its shading alone, mixed into theirs; with each one's
    // own shading taken off first (the channels any design's color nodes write).
    if (designs.size() > 1) {
        std::vector<std::pair<const FeatherDesignSlot*, json>> shadings;
        std::set<std::string> writes;
        for (const FeatherDesignSlot& d : designs) {
            json shading;
            if (shadingOf(parsed(d.params.empty() ? std::string("{}") : d.params, "a design's params"), &shading, &writes)) {
                shadings.emplace_back(&d, shading);
            }
        }
        std::string strip;
        for (const std::string& w : writes) strip += (strip.empty() ? "" : " ") + w;
        for (const auto& [d, shading] : shadings) {
            const std::string toward = kShadingKeepPrefix + d->name, look = kShadingLookPrefix + d->name;
            const std::string shade = kShadingBlendPrefix + d->name;
            std::string input = kShafts;
            const json def = definitionOf(shading);
            if (def.contains("inputs") && def["inputs"].is_array() && !def["inputs"].empty()) {
                input = def["inputs"][0].value("name", kShafts);
            }
            nodes.push_back({{"name", toward}, {"type", "KeepDesign"}, {"params", {{"id", d->id}, {"keep", "shading"}, {"strip", strip}}}});
            nodes.push_back({{"name", look}, {"type", "Compound"}, {"params", shading}});
            nodes.push_back({{"name", shade}, {"type", "BlendShading"}, {"params", {{"id", d->id}}}});
            links.push_back({{"from", output}, {"to", toward}, {"input", "strands"}});
            links.push_back({{"from", toward}, {"to", look}, {"input", input}});
            links.push_back({{"from", output}, {"to", shade}, {"input", "strands"}});
            links.push_back({{"from", look}, {"to", shade}, {"input", "shading"}});
            output = shade;
        }
    }

    json definition = {{"graph", {{"version", 1}, {"nodes", nodes}, {"connections", links}, {"output", output}}},
                       {"inputs", json::array({{{"name", kShafts}, {"type", "Curves"}}})},
                       {"expose", expose},
                       {kMark, 1}};
    json params = {{"definition", definition},
                   {"pickBy", settings.pickBy},
                   {"channel", settings.channel},
                   {"seed", settings.seed},
                   {"blend", settings.blend},
                   {"shapeBlend", settings.shapeBlend},
                   {"plumageBlend", settings.plumageBlend},
                   {"shadingBlend", settings.shadingBlend}};
    params.update(maps);
    return params.dump();
}

bool isFeatherDesigns(const std::string& compoundParams) {
    const json params = json::parse(compoundParams, nullptr, false);
    const json definition = definitionOf(params);
    return definition.is_object() && definition.contains(kMark);
}

namespace {

// The vertex map a Feather Designs node's param reads: {"colorSet": name} in the param, or a Map
// node's map wired into it ("" none).
std::string designMapRead(const json& graph, const std::string& node, const json& params, const std::string& param) {
    if (params.is_object() && params.contains(param) && params[param].is_object()) {
        return params[param].value("colorSet", std::string());
    }
    for (const json& c : graph.value("connections", json::array())) {
        if (!c.is_object() || c.value("to", std::string()) != node || c.value("input", std::string()) != param) continue;
        const std::string from = c.value("from", std::string());
        for (const json& n : graph.value("nodes", json::array())) {
            if (n.is_object() && n.value("name", std::string()) == from && n.value("type", std::string()) == "Map") {
                return n.value("params", json::object()).value("name", std::string("mask"));
            }
        }
    }
    return {};
}

void coversIn(const json& graph, const std::string& map, std::vector<std::string>& out) {
    for (const json& n : graph.value("nodes", json::array())) {
        if (!out.empty()) return;
        if (!n.is_object() || n.value("type", std::string()) != "Compound") continue;
        const json params = n.value("params", json::object());
        const std::string text = params.dump();
        if (!isFeatherDesigns(text)) {
            const json definition = definitionOf(params);
            if (definition.is_object()) coversIn(definition.value("graph", json::object()), map, out);
            continue;
        }
        const std::string name = n.value("name", std::string());
        bool above = false;
        for (const FeatherDesignSlot& d : featherDesignsOf(text)) {
            const std::string read = designMapRead(graph, name, params, designMapExposed(d.name));
            if (above && !read.empty() && read != map) out.push_back(read);
            if (read == map) above = true;
        }
    }
}

}  // namespace

std::vector<std::string> featherDesignCovers(const std::string& graphJson, const std::string& map) {
    std::vector<std::string> out;
    if (map.empty()) return out;
    const json graph = json::parse(graphJson.empty() ? std::string("{}") : graphJson, nullptr, false);
    if (!graph.is_object()) return out;
    try {
        coversIn(graph, map, out);
    } catch (const std::exception&) {
        out.clear();  // a node it cannot read: the map paints alone
    }
    return out;
}

std::vector<FeatherDesignSlot> featherDesignsOf(const std::string& compoundParams, FeatherDesignsSettings* settings) {
    const json params = parsed(compoundParams, "the node's params");
    const json definition = definitionOf(params);
    if (!definition.is_object() || !definition.contains(kMark)) throw GraphError("not a Feather Designs node");
    const json graph = definition.value("graph", json::object());
    const json nodes = graph.value("nodes", json::array());
    const json links = graph.value("connections", json::array());
    std::map<std::string, const json*> byName;
    for (const json& n : nodes) {
        if (n.is_object() && n.contains("name") && n["name"].is_string()) byName[n["name"].get<std::string>()] = &n;
    }
    const json* pick = byName.count(kPick) ? byName[kPick] : nullptr;
    const json pickParams = pick ? pick->value("params", json::object()) : json::object();
    std::map<int, double> weights;
    for (const auto& [id, weight] : parseDesignWeights(pickParams.value("designs", std::string()))) weights[id] = weight;
    if (settings) {
        auto text = [&](const char* key, const std::string& fallback) {
            if (params.contains(key) && params[key].is_string()) return params[key].get<std::string>();
            if (pickParams.contains(key) && pickParams[key].is_string()) return pickParams[key].get<std::string>();
            return fallback;
        };
        *settings = FeatherDesignsSettings{};
        settings->pickBy = text("pickBy", settings->pickBy);
        settings->channel = text("channel", settings->channel);
        if (params.contains("seed") && params["seed"].is_number_integer()) settings->seed = params["seed"].get<std::int64_t>();
        else if (pickParams.contains("seed") && pickParams["seed"].is_number_integer()) settings->seed = pickParams["seed"].get<std::int64_t>();
        auto number = [&](const char* key, double* out) {
            if (params.contains(key) && params[key].is_number()) *out = params[key].get<double>();
            else if (pickParams.contains(key) && pickParams[key].is_number()) *out = pickParams[key].get<double>();
        };
        number("blend", &settings->blend);
        number("shapeBlend", &settings->shapeBlend);
        number("plumageBlend", &settings->plumageBlend);
        number("shadingBlend", &settings->shadingBlend);
    }
    std::vector<FeatherDesignSlot> out;
    for (const json& n : nodes) {
        if (!n.is_object() || n.value("type", std::string()) != "KeepDesign") continue;
        const std::string keep = n.value("name", std::string());
        if (keep.rfind(kKeepPrefix, 0) != 0) continue;  // (a shading transition's)
        std::string design;
        for (const json& l : links) {
            if (l.is_object() && l.value("from", std::string()) == keep) design = l.value("to", std::string());
        }
        const auto it = byName.find(design);
        if (it == byName.end()) continue;  // (a keep feeding nothing)
        FeatherDesignSlot slot;
        slot.name = design;
        const json keepParams = n.value("params", json::object());
        slot.id = keepParams.contains("id") && keepParams["id"].is_number() ? keepParams["id"].get<int>() : 1;
        slot.weight = weights.count(slot.id) ? weights[slot.id] : 0.0;
        json designParams = it->second->value("params", json::object());
        // (Its vane's morphDesigns: the others', made again from them.)
        if (json* vane = vaneIn(designParams)) vane->erase("morphDesigns");
        slot.params = designParams.dump();
        // Its map: the node's own value, else the pick's.
        const std::string exposed = designMapExposed(design), own = designMapParam(slot.id);
        if (params.contains(exposed)) slot.map = params[exposed].dump();
        else if (pickParams.contains(own)) slot.map = pickParams[own].dump();
        out.push_back(std::move(slot));
    }
    return out;
}


std::string featherShapeOf(const std::string& designParams) {
    json params = parsed(designParams, "the design's params");
    const json* vane = vaneIn(params);
    return vane && vane->contains("shape") && (*vane)["shape"].is_string() ? (*vane)["shape"].get<std::string>() : std::string();
}

std::string withFeatherShape(const std::string& designParams, const std::string& shapeJson) {
    json params = parsed(designParams, "the design's params");
    json* vane = vaneIn(params);
    if (!vane) throw GraphError("the design grows no barbs (no Propagate) to shape");
    std::vector<json*> propagates;
    propagatesIn(params, &propagates);
    for (json* p : propagates) {
        if (p != vane && p->contains("shape")) p->erase("shape");
    }
    (*vane)["shape"] = shapeJson;
    return params.dump();
}

std::string withFeatherVaneGroup(const std::string& designParams, int groupId) {
    json params = parsed(designParams, "the design's params");
    json* vane = vaneIn(params);
    if (!vane) throw GraphError("the design grows no barbs (no Propagate) to shape");
    (*vane)["groupId"] = groupId;
    return params.dump();
}

int nextFeatherDesignId(const std::vector<FeatherDesignSlot>& designs) {
    int most = 0;
    for (const FeatherDesignSlot& d : designs) most = std::max(most, d.id);
    return most + 1;
}

std::string featherDesignName(const std::vector<FeatherDesignSlot>& designs, const std::string& name) {
    std::string base;
    for (const char c : name) base += std::isalnum(static_cast<unsigned char>(c)) || c == '_' ? c : '_';
    if (base.empty()) base = "design";
    if (std::isdigit(static_cast<unsigned char>(base[0]))) base = "_" + base;
    if (takenName(base)) base = "design_" + base;
    auto used = [&](const std::string& n) {
        return std::any_of(designs.begin(), designs.end(), [&](const FeatherDesignSlot& d) { return d.name == n; });
    };
    if (!used(base)) return base;
    for (int k = 2;; ++k) {
        const std::string candidate = base + std::to_string(k);
        if (!used(candidate)) return candidate;
    }
}

}  // namespace groomlab
