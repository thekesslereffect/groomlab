// SPDX-License-Identifier: Apache-2.0
#include "groomlab/modifier_stack.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <vector>

#include <nlohmann/json.hpp>

#include "groomlab/graph.h"
#include "groomlab/graph_inserts.h"
#include "groomlab/graph_io.h"

namespace groomlab {

std::string modifierStackJson(const std::string& graph, const std::string& action, const std::string& name,
                              const std::string& type, std::optional<double> groomSize, const std::string& target) {
    using nlohmann::json;
    json g = json::parse(graphOrDefault(graph));
    const std::string output = g.value("output", "");
    std::map<std::string, json*> nodes;
    std::map<std::string, std::string> before;
    std::map<std::string, int> inputs, uses;
    bool valid = !output.empty();
    for (auto& n : g.at("nodes")) {
        if (!nodes.emplace(n.at("name").get<std::string>(), &n).second) valid = false;
    }
    for (const auto& link : g.at("connections")) {
        const std::string from = link.at("from"), to = link.at("to");
        ++inputs[to];
        ++uses[from];
        const std::string port = link.value("output", "");
        if (link.at("input") == "strands" && (port.empty() || port == "strands")) {
            if (!before.emplace(to, from).second) valid = false;
        }
    }
    // Stop at the first fork, multi-input effect, compound or non-strand link.
    // No edit may change what feeds a second branch, even indirectly.
    std::vector<std::string> path;
    std::set<std::string> seen{output};
    bool partial = true;
    std::string cursor = output;
    valid = valid && nodes.count(output) && nodes.at(output)->at("type") == "Output" && inputs[output] == 1;
    while (valid && before.count(cursor)) {
        cursor = before.at(cursor);
        if (!seen.insert(cursor).second || !nodes.count(cursor)) {
            valid = false;
            break;
        }
        const auto& op = nodes.at(cursor)->at("type");
        if (op == "Interpolate" || op == "Scatter") {
            partial = uses[cursor] > 1;
            break;
        }
        if (uses[cursor] != 1 || inputs[cursor] != 1 || !before.count(cursor)) break;
        // These nodes carry edits outside the node itself. Leave copying and deleting
        // them to the graph editor, which can also retarget the brush and its edits.
        if (op == "Compound" || op == "SculptStrands" || op == "SculptGuides" || op == "Braid") break;
        path.push_back(cursor);
    }
    valid = valid && before.count(output);
    if (!valid) path.clear();
    // Walking back from Output already gives screen order. The top row runs last,
    // so moving an effect up moves it downstream in the graph.
    const auto count = path.size();
    if (action.empty()) {
        json rows = json::array();
        for (const auto& id : path) {
            const auto& n = *nodes.at(id);
            rows.push_back({{"name", id}, {"type", n.at("type")}, {"bypass", n.value("bypass", false)},
                            {"up", id != path.front()}, {"down", id != path.back()}});
        }
        return json{{"rows", rows}, {"canAdd", valid}, {"partial", partial || !valid}}.dump();
    }
    const auto index = static_cast<std::size_t>(std::find(path.begin(), path.end(), name) - path.begin());
    if (!valid || (action != "add" && index == count)) throw GraphError("Open the node graph to edit this connection.");
    GraphEdit edit(g.dump());
    std::size_t destination = index;
    std::string selected = name;
    if (action == "add") {
        selected = edit.addNode(type, {}, {}, {}, {}, groomSize);
        // Keep final resampling at the end when adding from the toolbar.
        const auto anchor = count && nodes.at(path.front())->at("type") == "Resample" ? path.front() : output;
        insertBefore(edit, anchor, selected, "strands", "strands");
    } else if (action == "duplicate") {
        selected = edit.duplicateNodes({name}, 0, kInsertRow).at(0).first;
        edit.disconnect(selected, "strands");
        insertAfter(edit, name, selected, "strands");
    } else if (action == "toggle") {
        auto& node = *nodes.at(name);
        if (node.value("bypass", false)) node.erase("bypass");
        else node["bypass"] = true;
        edit = GraphEdit(g.dump());
    } else if (action == "remove") {
        edit.removeNodeKeepingFlow(name);
        selected = index + 1 < count ? path[index + 1] : index ? path[index - 1] : "";
    } else {
        if (action == "up" && index > 0) destination = index - 1;
        else if (action == "down" && index + 1 < count) destination = index + 1;
        else if (action == "move") {
            const auto it = std::find(path.begin(), path.end(), target);
            if (it == path.end()) throw GraphError("That effect is no longer in the stack.");
            destination = static_cast<std::size_t>(it - path.begin());
            if (destination == index) return json{{"graph", g}, {"selected", name}}.dump();
        } else {
            throw GraphError("That stack operation is unavailable.");
        }
        // Close the old gap, then split exactly one link at the destination.
        // The other effects retain their wiring regardless of the distance moved.
        const auto above = [&](std::size_t i) -> const std::string& { return i ? path[i - 1] : output; };
        const auto& anchor = path[destination];
        const auto& upstream = destination < index ? anchor : before.at(anchor);
        const auto& downstream = destination < index ? above(destination) : anchor;
        edit.disconnect(name, "strands");
        edit.connect(before.at(name), above(index), "strands");
        edit.connect(upstream, name, "strands");
        edit.connect(name, downstream, "strands");
    }
    // Repeated inserts at one anchor would otherwise occupy the same canvas position.
    if (action == "add" || action == "duplicate") {
        if (const auto at = nodePosition(edit, selected)) {
            double y = at->second;
            std::vector<double> occupied;
            for (const auto& node : g.at("nodes")) {
                if (!node.contains("ui")) continue;
                const auto& ui = node.at("ui");
                if (ui.contains("x") && ui.contains("y") && std::abs(ui.at("x").get<double>() - at->first) < kInsertColumn * 0.75)
                    occupied.push_back(ui.at("y").get<double>());
            }
            std::sort(occupied.begin(), occupied.end());
            for (double row : occupied) {
                if (std::abs(row - y) < kInsertRow) y = row + kInsertRow;
            }
            if (y != at->second) setNodePosition(edit, selected, at->first, y);
        }
    }
    const auto problems = edit.problems();
    if (!problems.empty()) throw GraphError(problems.front());
    json result = json::parse(edit.toJson());
    if (destination != index) {
        // Exchange only saved positions as the effect crosses each neighbor.
        // An unplaced node must neither take a slot nor leave a duplicate.
        std::map<std::string, json*> positions;
        for (auto& node : result.at("nodes")) {
            if (!node.contains("ui")) continue;
            auto& ui = node.at("ui");
            if (ui.contains("x") && ui.contains("y")) positions.emplace(node.at("name").get<std::string>(), &ui);
        }
        const auto moving = positions.find(name);
        if (moving != positions.end()) {
            auto& pos = *moving->second;
            for (auto i = index; i != destination;) {
                i = i < destination ? i + 1 : i - 1;
                const auto other = positions.find(path[i]);
                if (other == positions.end()) continue;
                pos.at("x").swap(other->second->at("x"));
                pos.at("y").swap(other->second->at("y"));
            }
        }
    }
    return json{{"graph", std::move(result)}, {"selected", selected}}.dump();
}

}  // namespace groomlab
