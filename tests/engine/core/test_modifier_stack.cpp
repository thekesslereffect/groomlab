// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "groomlab/graph.h"
#include "groomlab/graph_io.h"
#include "groomlab/modifier_stack.h"

namespace groomlab {
using nlohmann::json;

TEST(ModifierStack, EditsRealGraphFromBottomToTop) {
    std::string graph = defaultGraphJson();
    auto rows = [&] { return json::parse(modifierStackJson(graph)).at("rows"); };
    auto change = [&](std::string action, std::string name) {
        auto result = json::parse(modifierStackJson(graph, action, name));
        graph = result.at("graph").dump();
        return result.at("selected").get<std::string>();
    };
    const auto initial = rows();
    ASSERT_EQ(initial.size(), 5u);
    EXPECT_EQ(initial.front()["name"], "resample");
    EXPECT_EQ(initial.front()["up"], false);
    EXPECT_EQ(initial.front()["down"], true);
    EXPECT_EQ(initial.back()["name"], "length");
    EXPECT_EQ(initial.back()["up"], true);
    EXPECT_EQ(initial.back()["down"], false);
    EXPECT_THROW(change("up", "resample"), GraphError);
    EXPECT_THROW(change("down", "length"), GraphError);
    change("up", "length");
    EXPECT_EQ(rows()[3]["name"], "length");
    EXPECT_EQ(rows()[4]["name"], "noise");
    change("down", "length");
    EXPECT_EQ(rows(), initial);
    change("up", "width");
    EXPECT_EQ(rows()[0]["name"], "width");
    change("down", "width");
    EXPECT_EQ(rows(), initial);
    change("toggle", "length");
    EXPECT_EQ(rows()[4]["bypass"], true);
    const auto copy = change("duplicate", "length");
    EXPECT_EQ(rows()[4]["name"], copy);
    EXPECT_EQ(rows()[4]["bypass"], true);
    EXPECT_EQ(rows()[5]["name"], "length");
    EXPECT_EQ(change("remove", copy), "length");
    change("toggle", "length");
    EXPECT_EQ(rows(), initial);
    for (const auto* type : {"Clump", "Curl", "Noise", "Length", "Flyaway", "Wet", "HairColor", "Width"}) {
        graph = json::parse(modifierStackJson(defaultGraphJson(), "add", "", type, 1.5)).at("graph").dump();
        ASSERT_EQ(rows().size(), 6u) << type;
        EXPECT_EQ(rows()[0]["name"], "resample");
        EXPECT_EQ(rows()[1]["type"], type);
    }
}

TEST(ModifierStack, DragToAnyRowKeepsNodeIdentityAndSettings) {
    auto graph = json::parse(defaultGraphJson());
    const std::vector<std::string> names{"resample", "width", "color", "noise", "length"};
    for (auto& n : graph["nodes"]) {
        const auto it = std::find(names.begin(), names.end(), n["name"].get<std::string>());
        if (it == names.end()) continue;
        n["ui"] = {{"x", it - names.begin()}, {"y", 200}, {"label", *it}};
        if (*it == "noise") n["bypass"] = true;
    }
    for (int from = 0; from < 5; ++from) {
        for (int to = 0; to < 5; ++to) {
            SCOPED_TRACE(std::to_string(from) + " -> " + std::to_string(to));
            const auto result = json::parse(modifierStackJson(graph.dump(), "move", names[from], {}, {}, names[to]));
            EXPECT_EQ(result.at("selected"), names[from]);
            const auto& edited = result.at("graph");
            if (from == to) EXPECT_EQ(edited, graph);
            auto expected = names;
            expected.erase(expected.begin() + from);
            expected.insert(expected.begin() + to, names[from]);
            const auto rows = json::parse(modifierStackJson(edited.dump())).at("rows");
            ASSERT_EQ(rows.size(), names.size());
            for (int i = 0; i < 5; ++i) {
                EXPECT_EQ(rows[i]["name"], expected[i]);
                EXPECT_EQ(rows[i]["bypass"], expected[i] == "noise");
            }
            for (const auto& n : edited.at("nodes")) {
                const auto it = std::find(expected.begin(), expected.end(), n["name"].get<std::string>());
                if (it == expected.end()) continue;
                EXPECT_EQ(n["ui"]["x"], it - expected.begin());
                EXPECT_EQ(n["ui"]["label"], *it);
            }
        }
    }
    EXPECT_THROW(modifierStackJson(graph.dump(), "move", "length", {}, {}, "missing"), GraphError);
}

TEST(ModifierStack, DragAcrossUnplacedNodesKeepsCanvasSlotsDistinct) {
    auto graph = json::parse(defaultGraphJson());
    for (auto& node : graph["nodes"]) {
        node.erase("ui");
        if (node["name"] == "length") node["ui"] = {{"x", 10}, {"y", 20}};
        if (node["name"] == "width") node["ui"] = {{"x", 70}, {"y", 80}};
    }
    const auto result = json::parse(modifierStackJson(graph.dump(), "move", "length", {}, {}, "width"));
    for (const auto& node : result.at("graph").at("nodes")) {
        if (node["name"] == "length") EXPECT_EQ(node.at("ui").at("x"), 70);
        else if (node["name"] == "width") EXPECT_EQ(node.at("ui").at("x"), 10);
        else EXPECT_FALSE(node.contains("ui"));
    }
}

TEST(ModifierStack, RepeatedAddsHaveDistinctPositionsAndRespectLinkedInputs) {
    auto g = json::parse(defaultGraphJson());
    for (auto& n : g["nodes"]) {
        if (n["name"] == "resample") n["ui"] = {{"x", 100}, {"y", 400}};
    }
    const auto first = json::parse(modifierStackJson(g.dump(), "add", "", "Curl"));
    const auto second = json::parse(modifierStackJson(first["graph"].dump(), "add", "", "Curl"));
    auto graph = second.at("graph");
    EXPECT_NE(graph["nodes"].back()["ui"], first["graph"]["nodes"].back()["ui"]);
    graph["connections"].push_back({{"from", "scalp"}, {"to", "width"}, {"input", "extra"}});
    auto stack = json::parse(modifierStackJson(graph.dump()));
    EXPECT_EQ(stack["partial"], true);
    EXPECT_THROW(modifierStackJson(graph.dump(), "remove", "width"), GraphError);
}

TEST(ModifierStack, StopsAtBranchesAndPreservesCustomData) {
    auto graph = json::parse(defaultGraphJson());
    graph["nodes"].push_back({{"name", "other"}, {"type", "Noise"}});
    graph["connections"].push_back({{"from", "noise"}, {"to", "other"}, {"input", "strands"}});
    graph["custom"] = 42;
    auto stack = json::parse(modifierStackJson(graph.dump()));
    EXPECT_EQ(stack["partial"], true);
    EXPECT_EQ(stack["rows"].size(), 3u);
    EXPECT_THROW(modifierStackJson(graph.dump(), "toggle", "noise"), GraphError);
    EXPECT_EQ(stack["rows"].back()["name"], "color");
    EXPECT_THROW(modifierStackJson(graph.dump(), "down", "color"), GraphError);
    EXPECT_THROW(modifierStackJson(graph.dump(), "move", "noise", {}, {}, "width"), GraphError);
    EXPECT_THROW(modifierStackJson(graph.dump(), "move", "width", {}, {}, "noise"), GraphError);
    auto edited = json::parse(modifierStackJson(graph.dump(), "up", "color"));
    EXPECT_EQ(edited["graph"]["custom"], 42);
    EXPECT_EQ(json::parse(modifierStackJson(edited["graph"].dump()))["rows"].size(), 3u);
}
}  // namespace groomlab
