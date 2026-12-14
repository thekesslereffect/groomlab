// SPDX-License-Identifier: Apache-2.0
// Feather designs (issue 178): Feather Design nodes wired into a Grow Feathers node, each shaft
// growing the design whose ID it carries; PickDesign and KeepDesign, which it runs.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <nlohmann/json.hpp>
#include <set>

#include "groomlab/feather_designer.h"
#include "groomlab/feather_designs.h"
#include "groomlab/graph_edit.h"
#include "groomlab/graph_inserts.h"
#include "groomlab/graph_io.h"
#include "groomlab/presets.h"
#include "groomlab/groom_session.h"
#include "groomlab/operators.h"
#include "groomlab/scalp_maps.h"
#include "groomlab/stroke.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

using nlohmann::json;

// A design: an Input for the shafts, then a Propagate of `count` barbs a side (no shaft kept).
std::string designParams(int count) {
    const json definition = {
        {"graph",
         {{"version", 1},
          {"nodes",
           json::array({{{"name", "shafts"}, {"type", "Input"}, {"params", {{"name", "shafts"}, {"type", "Curves"}}}},
                        {{"name", "propagate"},
                         {"type", "Propagate"},
                         {"params", {{"count", count}, {"keepShaft", false}, {"length", 0.1}}}}})},
          {"connections", json::array({{{"from", "shafts"}, {"to", "propagate"}, {"input", "shafts"}}})},
          {"output", "propagate"}}},
        {"inputs", json::array({{{"name", "shafts"}, {"type", "Curves"}}})},
        {"expose", {{"count", "propagate.count"}}}};
    return json{{"definition", definition}, {"count", count}}.dump();
}

// `rows` x `rows` short shafts on a 2 x 2 plane scalp (normal +Y), along +X.
// A design that also colors its barbs `rgb` (HairColor): its own shading.
std::string coloredDesignParams(int count, const std::array<double, 3>& rgb) {
    json params = json::parse(designParams(count));
    json& graph = params["definition"]["graph"];
    graph["nodes"].push_back({{"name", "color"},
                              {"type", "HairColor"},
                              {"params", {{"mode", "color"}, {"color", {rgb[0], rgb[1], rgb[2]}}, {"melaninRandom", 0.0}}}});
    graph["connections"].push_back({{"from", "propagate"}, {"to", "color"}, {"input", "strands"}});
    graph["output"] = "color";
    return params.dump();
}

struct Shafts {
    MeshPtr scalp;
    StrandsPtr shafts;
    ExternalInputs ext;

    explicit Shafts(int rows = 8) {
        scalp = test::makePlane(8, 2.0f);
        auto s = std::make_shared<StrandSet>();
        StrandId id = 1;
        for (int i = 0; i < rows; ++i) {
            for (int j = 0; j < rows; ++j) {
                const Vec3f root{0.1f + 1.6f * static_cast<float>(i) / static_cast<float>(rows), 0.0f,
                                 0.1f + 1.8f * static_cast<float>(j) / static_cast<float>(rows)};
                std::vector<Vec3f> pts;
                for (int k = 0; k <= 4; ++k) pts.push_back(root + Vec3f{0.05f * static_cast<float>(k), 0.0f, 0.0f});
                s->addStrand(id++ * 7919u, pts, std::vector<float>(pts.size(), 0.01f), scalp->closestPoint(root).root);
            }
        }
        shafts = s;
        ext.set("scalp", scalp, 1);
    }
    StrandsPtr run(const Operator& op, const Value& input) const {
        EvalContext ctx;
        ctx.externals = &ext;
        return valueAs<StrandsPtr>(op.evaluate(ctx, {input}));
    }
    StrandsPtr run(const Operator& op) const { return run(op, shafts); }
};

// A Feather Design node's params: `params` marked a design.
std::string marked(const std::string& params) {
    json p = json::parse(params);
    p["definition"][kFeatherDesignMark] = 1;
    return p.dump();
}

// A Grow Feathers node growing `designs` (each on its input design<id>) by `settings`, and its
// inputs: the shafts, then each design's value on its input.
struct Grow {
    std::unique_ptr<Operator> node;
    std::vector<Value> inputs;

    Grow(const StrandsPtr& shafts, const std::vector<FeatherDesignSlot>& designs, const FeatherDesignsSettings& settings = {}) {
        node = OperatorRegistry::instance().create(op::kGrowFeathers);
        int most = 1;
        for (const FeatherDesignSlot& d : designs) most = std::max(most, d.id);
        node->params().set("designs", static_cast<std::int64_t>(most));
        node->params().set("pickBy", settings.pickBy);
        node->params().set("channel", settings.channel);
        node->params().set("seed", settings.seed);
        node->params().set("blend", settings.blend);
        node->params().set("shapeBlend", settings.shapeBlend);
        node->params().set("plumageBlend", settings.plumageBlend);
        node->params().set("shadingBlend", settings.shadingBlend);
        inputs.assign(static_cast<std::size_t>(most) + 1, Value{});
        inputs[0] = shafts;
        for (const FeatherDesignSlot& d : designs) {
            node->params().set(designShareParam(d.id), d.weight);
            inputs[static_cast<std::size_t>(d.id)] = FeatherDesignPtr(std::make_shared<const FeatherDesignValue>(FeatherDesignValue{marked(d.params)}));
        }
    }
    StrandsPtr run(const Shafts& f) const {
        EvalContext ctx;
        ctx.externals = &f.ext;
        return valueAs<StrandsPtr>(node->evaluate(ctx, inputs));
    }
};

TEST(FeatherDesigns, WeightsText) {
    EXPECT_EQ(designWeightsText({{1, 3.0}, {4, 0.5}}), "1:3 4:0.5");
    const auto parsed = parseDesignWeights(" 1:3, 4:0.5 7 ");
    ASSERT_EQ(parsed.size(), 3u);
    EXPECT_EQ(parsed[0], (std::pair<int, double>{1, 3.0}));
    EXPECT_EQ(parsed[1], (std::pair<int, double>{4, 0.5}));
    EXPECT_EQ(parsed[2], (std::pair<int, double>{7, 1.0}));
    EXPECT_TRUE(parseDesignWeights("").empty());
    EXPECT_THROW(parseDesignWeights("0:1"), GraphError);
    EXPECT_THROW(parseDesignWeights("1:-2"), GraphError);
    EXPECT_THROW(parseDesignWeights("a:1"), GraphError);
    EXPECT_THROW(parseDesignWeights("1:2x"), GraphError);
}

TEST(FeatherDesigns, GrowParams) {
    // What a Grow Feathers node runs: each design's chain on its shafts (keep_<name> -> <name>),
    // the merges chained past a Merge's four sides; a design's mark taken off inside (it grows).
    std::vector<FeatherDesignSlot> designs;
    for (int i = 0; i < 6; ++i) {
        FeatherDesignSlot d;
        d.name = "design" + std::to_string(i);
        d.id = 2 * i + 1;
        d.weight = 1.0 + i;
        d.params = marked(designParams(3 + i));
        designs.push_back(d);
    }
    EXPECT_TRUE(isFeatherDesign(designs[0].params));
    EXPECT_FALSE(isFeatherDesign(designParams(3)));
    EXPECT_TRUE(isFeatherDesign(standardFeatherDesignParams()));
    const json params = json::parse(featherGrowParams(designs));
    EXPECT_FALSE(isFeatherDesign(params.dump()));
    std::set<std::string> names;
    for (const json& n : params["definition"]["graph"]["nodes"]) {
        names.insert(n["name"].get<std::string>());
        if (n["name"] == "design0") EXPECT_FALSE(n["params"]["definition"].contains(kFeatherDesignMark));
    }
    for (const char* name : {"shafts", "keep_design0", "design0", "keep_design5", "design5", "merge", "merge2"}) {
        EXPECT_EQ(names.count(name), 1u) << name;
    }
    EXPECT_EQ(names.count("pick"), 0u) << "the node picks before it";
    EXPECT_EQ(nextFeatherDesignId(designs), 12);
    EXPECT_EQ(featherDesignName(designs, "design0"), "design02");
    EXPECT_EQ(featherDesignName(designs, "flight left"), "flight_left");
    EXPECT_EQ(featherDesignName(designs, "2tail"), "_2tail");
    // A design named as the inner graph's own nodes: its inner node renamed.
    std::vector<FeatherDesignSlot> merge = {designs[0]};
    merge[0].name = "merge";
    EXPECT_NE(featherGrowParams(merge).find("\"design_merge\""), std::string::npos);

    // What is not a design list.
    EXPECT_THROW(featherGrowParams({}), GraphError);
    std::vector<FeatherDesignSlot> twice = {designs[0], designs[0]};
    twice[1].id = 9;
    EXPECT_THROW(featherGrowParams(twice), GraphError);  // one name twice
    twice[1].name = "other";
    twice[1].id = designs[0].id;
    EXPECT_THROW(featherGrowParams(twice), GraphError);  // one ID twice
    std::vector<FeatherDesignSlot> bad = {designs[0]};
    bad[0].params = "{}";
    EXPECT_THROW(featherGrowParams(bad), GraphError);
}

TEST(FeatherDesigns, ADesignNodeGivesItsParams) {
    // A Feather Design node (a Compound marked a design) takes no input and gives its params,
    // exposed values set on it included, as a FeatherDesign value.
    const std::unique_ptr<Operator> design = operatorFromJson(op::kCompound, standardFeatherDesignParams());
    EXPECT_TRUE(design->inputs().empty());
    EXPECT_EQ(design->output().type, PortType::FeatherDesign);
    design->params().set("count", std::int64_t{17});
    EvalContext ctx;
    const FeatherDesignPtr value = valueAs<FeatherDesignPtr>(design->evaluate(ctx, {}));
    ASSERT_TRUE(value);
    EXPECT_EQ(json::parse(value->params)["count"], 17);
    EXPECT_TRUE(isFeatherDesign(value->params));
    EXPECT_TRUE(portTypesMatch(PortType::FeatherDesign, PortType::FeatherDesign));
    EXPECT_FALSE(portTypesMatch(PortType::FeatherDesign, PortType::Strands));
    EXPECT_FALSE(portTypesMatch(PortType::Strands, PortType::FeatherDesign));
}

TEST(PickDesign, SharesByIdMapOrChannel) {
    Shafts f(40);  // 1600 shafts
    auto op = OperatorRegistry::instance().create(op::kPickDesign);
    op->params().set("designs", std::string("1:3 2:1"));
    const StrandsPtr picked = f.run(*op);
    const std::vector<float>* designs = picked->strandChannel(kFeatherDesignChannel);
    ASSERT_NE(designs, nullptr);
    std::map<float, int> counts;
    for (const float d : *designs) ++counts[d];
    ASSERT_EQ(counts.size(), 2u);
    EXPECT_NEAR(counts[1.0f] / 1600.0, 0.75, 0.04);
    EXPECT_EQ(counts[1.0f] + counts[2.0f], 1600);
    // The same again (by ID, not by place).
    EXPECT_EQ(*f.run(*op)->strandChannel(kFeatherDesignChannel), *designs);

    op->params().set("pickBy", std::string("map"));
    op->params().set("select", 0.9);  // past 3/4: design 2
    const StrandsPtr past = f.run(*op);  // (kept: a range-for drops a temporary before its loop)
    for (const float d : *past->strandChannel(kFeatherDesignChannel)) EXPECT_EQ(d, 2.0f);
    op->params().set("select", 0.5);
    const StrandsPtr before = f.run(*op);
    for (const float d : *before->strandChannel(kFeatherDesignChannel)) EXPECT_EQ(d, 1.0f);

    // A channel's own IDs, rounded.
    auto tagged = std::make_shared<StrandSet>(*f.shafts);
    std::vector<float>& tract = tagged->addStrandChannel("tract", 0.0f);
    for (std::size_t s = 0; s < tract.size(); ++s) tract[s] = s % 2 ? 2.8f : 4.1f;
    op->params().set("pickBy", std::string("channel"));
    op->params().set("channel", std::string("tract"));
    const StrandsPtr byChannel = f.run(*op, StrandsPtr(tagged));
    for (std::size_t s = 0; s < tract.size(); ++s) EXPECT_EQ((*byChannel->strandChannel(kFeatherDesignChannel))[s], s % 2 ? 3.0f : 4.0f);
}

TEST(PickDesign, BlendMixesAndMorphsAcrossABorder) {
    // Two designs, half each: a border at 0.5 of select; blend 0.4 makes it a transition from 0.3
    // to 0.7. Within it the shafts mix the two (design 2 the more, the farther across) and each
    // morphs toward the other as far as it is across.
    Shafts f(40);
    auto op = OperatorRegistry::instance().create(op::kPickDesign);
    op->params().set("designs", std::string("1:1 2:1"));
    op->params().set("pickBy", std::string("map"));
    op->params().set("select", 0.2);
    // (No blend: no transitions, nor their channels.)
    EXPECT_EQ(f.run(*op)->strandChannel(kFeatherMorphShapeChannel), nullptr);
    op->params().set("blend", 0.4);
    auto picks = [&](double select) {
        op->params().set("select", select);
        return f.run(*op);
    };
    StrandsPtr out = picks(0.2);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        EXPECT_EQ((*out->strandChannel(kFeatherDesignChannel))[s], 1.0f);
        EXPECT_EQ((*out->strandChannel(kFeatherMorphToChannel))[s], 0.0f);
        EXPECT_EQ((*out->strandChannel(kFeatherMorphShapeChannel))[s], 0.0f);
    }
    for (const double select : {0.5, 0.6}) {
        out = picks(select);
        const double across = (select - 0.3) / 0.4;
        int second = 0;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const float d = (*out->strandChannel(kFeatherDesignChannel))[s];
            second += d == 2.0f ? 1 : 0;
            EXPECT_EQ((*out->strandChannel(kFeatherMorphToChannel))[s], d == 1.0f ? 2.0f : 1.0f);
            EXPECT_NEAR((*out->strandChannel(kFeatherMorphShapeChannel))[s], d == 1.0f ? across : 1.0 - across, 1e-5);
        }
        EXPECT_NEAR(second / 1600.0, across, 0.04) << "at " << select;
    }
    // A painted ID between two: 1.5 halfway across (blend 1: the whole way from 1 to 2).
    auto tagged = std::make_shared<StrandSet>(*f.shafts);
    tagged->addStrandChannel("tract", 1.5f);
    op->params().set("pickBy", std::string("channel"));
    op->params().set("channel", std::string("tract"));
    op->params().set("blend", 1.0);
    out = f.run(*op, StrandsPtr(tagged));
    int second = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        second += (*out->strandChannel(kFeatherDesignChannel))[s] == 2.0f ? 1 : 0;
        EXPECT_NEAR((*out->strandChannel(kFeatherMorphShapeChannel))[s], 0.5f, 1e-5);
    }
    EXPECT_NEAR(second / 1600.0, 0.5, 0.04);
}

TEST(PickDesign, EachPartMorphsByItsOwnAmount) {
    // A transition's shape, plumage and shading morph each by its own amount (0: that part not).
    Shafts f(10);
    auto op = OperatorRegistry::instance().create(op::kPickDesign);
    op->params().set("designs", std::string("1:1 2:1"));
    op->params().set("pickBy", std::string("map"));
    op->params().set("select", 0.5);
    op->params().set("blend", 1.0);
    op->params().set("shapeBlend", 0.5);
    op->params().set("plumageBlend", 0.0);
    const StrandsPtr out = f.run(*op);
    EXPECT_EQ(out->strandChannel(kFeatherMorphPlumageChannel), nullptr);
    ASSERT_NE(out->strandChannel(kFeatherMorphShadingChannel), nullptr);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const float shading = (*out->strandChannel(kFeatherMorphShadingChannel))[s];
        EXPECT_NEAR(shading, 0.5f, 1e-5f);
        EXPECT_NEAR((*out->strandChannel(kFeatherMorphShapeChannel))[s], 0.5f * shading, 1e-6f);
    }
}

TEST(PickDesign, MapsPickWhereEachDesignsMapIs) {
    // Three designs, layers in their order: design 1 the base (unpainted: everywhere), design 2
    // painted nowhere, design 3 on top, painted toward the right. Each shaft grows the design that
    // covers the most there; with a blend, where design 3 thins out over the base the shafts mix
    // the two and morph toward each other (1 to 3: no 2 between).
    Shafts f(40);  // shaft s at x = (s / 40) / 39 across
    auto tagged = std::make_shared<StrandSet>(*f.shafts);
    std::vector<float>& left = tagged->addStrandChannel("left", 0.0f);
    std::vector<float>& right = tagged->addStrandChannel("right", 0.0f);
    tagged->addStrandChannel("none", 0.0f);
    auto across = [](std::size_t s) { return static_cast<double>(s / 40) / 39.0; };
    for (std::size_t s = 0; s < left.size(); ++s) {
        left[s] = static_cast<float>(1.0 - across(s));
        right[s] = static_cast<float>(across(s));
    }
    const StrandsPtr shafts(tagged);
    auto op = OperatorRegistry::instance().create(op::kPickDesign);
    op->params().set("designs", std::string("1:1 2:1 3:1"));
    op->params().set("pickBy", std::string("maps"));
    std::vector<std::string> extra;
    for (const ParamSpec& spec : op->extraParamSpecs()) extra.push_back(spec.name);
    EXPECT_EQ(extra, (std::vector<std::string>{"map1", "map2", "map3"}));
    EXPECT_TRUE(paramMappable(op->extraParamSpecs()[0]));
    EXPECT_EQ(std::get<double>(op->extraParamSpecs()[0].defaultValue), 1.0) << "the base everywhere";
    EXPECT_EQ(std::get<double>(op->extraParamSpecs()[2].defaultValue), 0.0) << "the others nowhere";
    auto map = [](const char* channel) { return MapRef{MapRef::Source::Attribute, channel}; };
    op->params().set("map3", map("right"));

    StrandsPtr out = f.run(*op, shafts);
    EXPECT_EQ(out->strandChannel(kFeatherMorphShapeChannel), nullptr) << "no blend: no transitions";
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        EXPECT_EQ((*out->strandChannel(kFeatherDesignChannel))[s], across(s) < 0.5 ? 1.0f : 3.0f) << s;
    }
    // Blend 1: the whole overlap a transition. A shaft a quarter across: left 0.75, right 0.25,
    // a quarter of the way from 1 to 3; halfway, half and half.
    op->params().set("blend", 1.0);
    out = f.run(*op, shafts);
    std::map<int, std::pair<int, int>> threes;  // column -> (design 3s, shafts)
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const float d = (*out->strandChannel(kFeatherDesignChannel))[s];
        const float to = (*out->strandChannel(kFeatherMorphToChannel))[s];
        const float by = (*out->strandChannel(kFeatherMorphShapeChannel))[s];
        ASSERT_TRUE(d == 1.0f || d == 3.0f);
        const double x = across(s), toward = std::min(x, 1.0 - x) / 1.0;  // how far across from the stronger
        if (toward > 0.0) EXPECT_EQ(to, d == 1.0f ? 3.0f : 1.0f);
        // The design grown and how far it morphs: together where the shaft is (x of the way from 1 to 3).
        EXPECT_NEAR(d == 1.0f ? by : 1.0f - by, x, 1e-5) << s;
        auto& [n3, n] = threes[static_cast<int>(s / 40)];
        n3 += d == 3.0f ? 1 : 0;
        ++n;
    }
    int quarter = 0, quarters = 0;
    for (int column = 8; column <= 11; ++column) {  // about a quarter across
        quarter += threes[column].first;
        quarters += threes[column].second;
    }
    EXPECT_NEAR(static_cast<double>(quarter) / quarters, (8.0 + 11.0) / 2.0 / 39.0, 0.08);
    // Design 2 painted everywhere: it covers the base, design 3 still on top of it.
    op->params().set("blend", 0.0);
    op->params().set("map2", 1.0);
    out = f.run(*op, shafts);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        EXPECT_EQ((*out->strandChannel(kFeatherDesignChannel))[s], across(s) < 0.5 ? 2.0f : 3.0f) << s;
    }
    // Only design 3, fading out to the left (the base and design 2 painted black): with a blend
    // its feathers thin out where it fades, as many as it covers, none morphing.
    op->params().set("map1", 0.0);
    op->params().set("map2", 0.0);
    op->params().set("blend", 1.0);
    out = f.run(*op, shafts);
    std::map<int, std::pair<int, int>> grown;  // column -> (design 3s, shafts)
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const float d = (*out->strandChannel(kFeatherDesignChannel))[s];
        ASSERT_TRUE(d == 0.0f || d == 3.0f);
        if (d == 3.0f) EXPECT_EQ((*out->strandChannel(kFeatherMorphShapeChannel))[s], 0.0f);
        auto& [n3, n] = grown[static_cast<int>(s / 40)];
        n3 += d == 3.0f ? 1 : 0;
        ++n;
    }
    for (const int column : {10, 20, 30}) {
        EXPECT_NEAR(static_cast<double>(grown[column].first) / grown[column].second, column / 39.0, 0.2) << column;
    }
    // No layer anywhere (the base painted black): no design.
    op->params().set("map1", map("none"));
    op->params().set("map2", map("none"));
    op->params().set("map3", map("none"));
    const StrandsPtr none = f.run(*op, shafts);  // (kept: a range-for drops a temporary before its loop)
    for (const float d : *none->strandChannel(kFeatherDesignChannel)) EXPECT_EQ(d, 0.0f);
}

TEST(FeatherDesigns, EachDesignsInputShareAndMap) {
    // A Grow Feathers node has a design input, a share and a map for each of its designs: the
    // shares with pickBy random and map, the maps (a Map node wired in) with pickBy maps.
    const std::unique_ptr<Operator> node = OperatorRegistry::instance().create(op::kGrowFeathers);
    node->params().set("designs", std::int64_t{3});
    const std::vector<PortSpec> inputs = node->inputs();
    ASSERT_EQ(inputs.size(), 4u);
    EXPECT_EQ(inputs[0].name, "shafts");
    EXPECT_EQ(inputs[3].name, "design3");
    EXPECT_EQ(inputs[3].type, PortType::FeatherDesign);
    EXPECT_TRUE(inputs[3].optional);
    std::map<std::string, ParamSpec> specs;
    for (const ParamSpec& spec : nodeParamSpecs(*node)) specs.emplace(spec.name, spec);
    ASSERT_EQ(specs.count("map3"), 1u);
    ASSERT_EQ(specs.count("share3"), 1u);
    EXPECT_EQ(specs.count("map4"), 0u);
    EXPECT_TRUE(paramMappable(specs.at("map3")));
    EXPECT_EQ(specs.at("map3").showWhen.in, std::vector<std::string>{"maps"});
    EXPECT_EQ(specs.at("share3").showWhen.in, (std::vector<std::string>{"random", "map"}));
    EXPECT_EQ(specs.at("select").showWhen.in, std::vector<std::string>{"map"});
    EXPECT_EQ(std::get<double>(specs.at("map1").defaultValue), 1.0) << "the base everywhere";
    EXPECT_EQ(std::get<double>(specs.at("map2").defaultValue), 0.0);
    // No design wired in: no feathers.
    Shafts f(4);
    EXPECT_EQ(Grow(f.shafts, {}).run(f)->strandCount(), 0u);
}

TEST(FeatherDesigns, ShadingBlendsOnATransition) {
    // A red design and one with no color nodes (the default look), painted 1 to 2 across: on the
    // transition the plain design's feathers redden the farther across toward red they morph;
    // shadingBlend 0 leaves them plain.
    Shafts f(40);
    std::vector<FeatherDesignSlot> designs(2);
    designs[0] = {"red", 1, 1.0, coloredDesignParams(4, {1.0, 0.0, 0.0})};
    designs[1] = {"plain", 2, 1.0, designParams(4)};
    FeatherDesignsSettings settings;
    settings.pickBy = "channel";
    settings.channel = "tract";
    settings.blend = 1.0;
    auto tagged = std::make_shared<StrandSet>(*f.shafts);
    std::vector<float>& tract = tagged->addStrandChannel("tract", 1.0f);
    for (std::size_t s = 0; s < tract.size(); ++s) tract[s] = 1.0f + static_cast<float>(s / 40) / 39.0f;
    auto redness = [&](const StrandSet& out, double* morphing, double* plain) {
        double sums[2] = {0, 0};
        int counts[2] = {0, 0};
        for (std::size_t s = 0; s < out.strandCount(); ++s) {
            if ((*out.strandChannel(kFeatherDesignChannel))[s] != 2.0f) continue;
            const float by = (*out.strandChannel(kFeatherMorphShadingChannel))[s];
            const int k = by > 0.4f ? 0 : by == 0.0f ? 1 : -1;
            if (k < 0) continue;
            sums[k] += (*out.strandChannel("colorR"))[s] - (*out.strandChannel("colorG"))[s];
            ++counts[k];
        }
        ASSERT_GT(counts[0], 20);
        ASSERT_GT(counts[1], 20);
        *morphing = sums[0] / counts[0];
        *plain = sums[1] / counts[1];
    };
    {
        const StrandsPtr out = Grow(tagged, designs, settings).run(f);
        double morphing = 0.0, plain = 0.0;
        redness(*out, &morphing, &plain);
        EXPECT_GT(morphing, plain + 0.15) << "the plain feathers near red redden";
    }
    {
        settings.shadingBlend = 0.0;
        const StrandsPtr out = Grow(tagged, designs, settings).run(f);
        EXPECT_EQ(out->strandChannel(kFeatherMorphShadingChannel), nullptr);
    }
}

TEST(KeepDesign, KeepsOneDesignsShafts) {
    Shafts f(10);
    auto pick = OperatorRegistry::instance().create(op::kPickDesign);
    pick->params().set("designs", std::string("1 2 3"));
    const StrandsPtr picked = f.run(*pick);
    auto keep = OperatorRegistry::instance().create(op::kKeepDesign);
    std::size_t total = 0;
    for (const std::int64_t id : {1, 2, 3}) {
        keep->params().set("id", id);
        const StrandsPtr kept = f.run(*keep, picked);
        total += kept->strandCount();
        EXPECT_GT(kept->strandCount(), 10u);
        for (const float d : *kept->strandChannel(kFeatherDesignChannel)) EXPECT_EQ(d, static_cast<float>(id));
    }
    EXPECT_EQ(total, picked->strandCount());
    // Without the channel: nothing.
    EXPECT_EQ(f.run(*keep)->strandCount(), 0u);
}

TEST(FeatherDesigns, EachShaftGrowsItsDesign) {
    // Two designs, 4 and 7 barbs a side, shared 1:1 by shaft ID: every feather is one design's,
    // its barbs carrying the design's ID, and no two feathers share a featherId.
    Shafts f(8);
    std::vector<FeatherDesignSlot> designs(2);
    designs[0].name = "contour";
    designs[0].id = 1;
    designs[0].params = designParams(4);
    designs[1].name = "flight";
    designs[1].id = 5;
    designs[1].params = designParams(7);
    const StrandsPtr out = Grow(f.shafts, designs).run(f);
    std::string error;
    ASSERT_TRUE(out->validate(&error)) << error;
    const std::vector<float>* design = out->strandChannel(kFeatherDesignChannel);
    const std::vector<float>* feather = out->strandChannel("featherId");
    ASSERT_NE(design, nullptr);
    ASSERT_NE(feather, nullptr);
    std::map<float, std::set<float>> designsOf;  // featherId -> the designs of its barbs
    std::map<float, int> barbsOf;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        designsOf[(*feather)[s]].insert((*design)[s]);
        ++barbsOf[(*feather)[s]];
    }
    EXPECT_EQ(designsOf.size(), 64u) << "a feather a shaft";
    int contour = 0, flight = 0;
    for (const auto& [id, of] : designsOf) {
        ASSERT_EQ(of.size(), 1u);
        const float d = *of.begin();
        if (d == 1.0f) {
            ++contour;
            EXPECT_EQ(barbsOf[id], 8);
        } else {
            ASSERT_EQ(d, 5.0f);
            ++flight;
            EXPECT_EQ(barbsOf[id], 14);
        }
    }
    EXPECT_GT(contour, 15);
    EXPECT_GT(flight, 15);

    // One design alone: no Merge, every shaft.
    EXPECT_EQ(Grow(f.shafts, {designs[1]}).run(f)->strandCount(), 64u * 14u);
}

TEST(FeatherDesigns, PaintingADesignShowsItThroughTheOnesOver) {
    // Three designs, layers in their order (base, mid, top). A design's map starts as it shows
    // (the base white, the others black); a stroke on a design's map lowers the maps of the designs
    // over it as it raises its own, so it shows through them; Ctrl lowers its own alone.
    std::vector<FeatherDesignSlot> designs(3);
    designs[0] = {"base", 1, 1.0, designParams(4)};
    designs[1] = {"mid", 2, 1.0, designParams(5)};
    designs[2] = {"top", 3, 1.0, designParams(6)};
    json nodes = json::array({{{"name", "plumage"}, {"type", "GrowFeathers"}, {"params", {{"designs", 3}, {"map1", 1.0}, {"map2", 0.0}, {"map3", 0.0}}}}});
    json links = json::array();
    for (const FeatherDesignSlot& d : designs) {
        nodes.push_back({{"name", d.name}, {"type", "Compound"}, {"params", json::parse(marked(d.params))}});
        links.push_back({{"from", d.name}, {"to", "plumage"}, {"input", designInput(d.id)}});
    }
    GroomData data;
    data.scalp = test::makeSphere(24, 48);
    data.graphJson = json{{"nodes", nodes}, {"connections", links}, {"output", "plumage"}}.dump();
    GroomSession session(data);
    SessionStrokeHost host(session);
    EXPECT_EQ(paramNumberOf(data.graphJson, "plumage", "map1"), 1.0) << "the base everywhere";
    EXPECT_EQ(paramNumberOf(data.graphJson, "plumage", "map3"), 0.0) << "the others nowhere";

    auto values = [&](const std::string& map) { return session.scalpMaps().maps.at(map).values; };
    auto peak = [](const std::vector<float>& v) { return *std::max_element(v.begin(), v.end()); };
    const ToolView view = ToolView::fromMatrix(test::lookAtProjection({0, 1.2f, 4}, {0, 0.6f, 0}, 40.0, 1.0), 800, 800);
    std::vector<std::array<float, 2>> across;
    for (int k = 0; k < 12; ++k) across.push_back({300.0f + 20.0f * k, 430.0f});
    BrushTool tool;
    tool.settings.screenRadius = 80.0f;
    tool.settings.brush.strength = 1.0f;

    // The top painted across the front: from black.
    const ParamMapBinding top = paintParamMap(host, tool.settings, "plumage", "map3");
    EXPECT_EQ(peak(values(top.map)), 0.0f) << "starts black: nowhere yet";
    EXPECT_EQ(featherDesignCovers(session.data().graphJson, top.map), std::vector<std::string>{}) << "nothing over the top";
    ASSERT_TRUE(tool.stroke(host, view, across, 1.0f, 0));
    const std::vector<float> topPainted = values(top.map);
    EXPECT_GT(peak(topPainted), 0.9f);

    // The mid painted over the same spot: it rises, the top over it falls there.
    const ParamMapBinding mid = paintParamMap(host, tool.settings, "plumage", "map2");
    EXPECT_EQ(peak(values(mid.map)), 0.0f);
    EXPECT_EQ(featherDesignCovers(session.data().graphJson, mid.map), std::vector<std::string>{top.map});
    ASSERT_TRUE(tool.stroke(host, view, across, 1.0f, 0));
    EXPECT_GT(peak(values(mid.map)), 0.9f);
    {
        // Each dab moves both by its weight: the top keeps what the mid left uncovered.
        const std::vector<float> nowTop = values(top.map), nowMid = values(mid.map);
        for (std::size_t v = 0; v < nowTop.size(); ++v) EXPECT_NEAR(nowTop[v], topPainted[v] * (1.0f - nowMid[v]), 2e-3f) << v;
    }
    // One undo step: both maps back.
    ASSERT_TRUE(host.undo());
    EXPECT_EQ(values(top.map), topPainted);
    EXPECT_EQ(peak(values(mid.map)), 0.0f);
    ASSERT_TRUE(host.redo());

    // Ctrl lowers the mid alone: the top stays as it is.
    const std::vector<float> topBefore = values(top.map);
    const float midBefore = peak(values(mid.map));
    ASSERT_TRUE(tool.stroke(host, view, across, 1.0f, kStrokeCtrl));
    EXPECT_LT(peak(values(mid.map)), 0.5f * midBefore);
    EXPECT_EQ(values(top.map), topBefore);

    // The base: white to start, the two over it covered.
    const ParamMapBinding base = paintParamMap(host, tool.settings, "plumage", "map1");
    const std::vector<float> white = values(base.map);
    EXPECT_EQ(*std::min_element(white.begin(), white.end()), 1.0f);
    EXPECT_EQ(featherDesignCovers(session.data().graphJson, base.map), (std::vector<std::string>{mid.map, top.map}));
    EXPECT_EQ(featherDesignCovers(session.data().graphJson, "elsewhere"), std::vector<std::string>{});
}

// ---- The parts of a feather: every design one standard Compound, its controls part by part.

std::string presetText(const std::string& name) {
    std::ifstream in(std::filesystem::u8path(presetPath("feathers_" + name, {GROOMLAB_SHIPPED_PRESETS})));
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

// The design a feather preset holds (its Compound's params).
std::string presetDesign(const std::string& name) {
    const json preset = json::parse(presetText(name));
    for (const json& n : preset["nodes"]) {
        if (n.value("type", std::string()) == "Compound") return n["params"].dump();
    }
    return "";
}

const json* controlNamed(const std::vector<FeatherDesignControl>& controls, const std::string& name, json* value) {
    for (const FeatherDesignControl& c : controls) {
        if (c.name == name) {
            *value = json::parse(c.value);
            return value;
        }
    }
    return nullptr;
}

TEST(FeatherParts, EveryDesignHasTheSameControlsPartByPart) {
    const std::string plain = standardFeatherDesignParams();
    ASSERT_TRUE(isStandardFeatherDesign(plain));
    EXPECT_FALSE(isStandardFeatherDesign(designParams(4)));  // a graph of its own
    EXPECT_THROW(featherDesignControls(designParams(4)), GraphError);
    const std::vector<FeatherDesignControl> controls = featherDesignControls(plain);
    ASSERT_GT(controls.size(), 40u);
    // The parts in the designer's order, each control once, every one with a value of its kind.
    std::vector<std::string> groups;
    std::set<std::string> names;
    for (const FeatherDesignControl& c : controls) {
        if (groups.empty() || groups.back() != c.group) groups.push_back(c.group);
        EXPECT_TRUE(names.insert(c.name).second) << c.name;
        EXPECT_FALSE(c.label.empty()) << c.name;
        const json v = json::parse(c.value);
        if (c.kind == "float" || c.kind == "int") EXPECT_TRUE(v.is_number()) << c.name;
        else if (c.kind == "bool") EXPECT_TRUE(v.is_boolean()) << c.name;
        else if (c.kind == "color") EXPECT_TRUE(v.is_array() && v.size() == 3) << c.name;
        else if (c.kind == "ramp") EXPECT_NO_THROW(rampFromJson(c.value)) << c.name;
        else if (c.kind == "choice") EXPECT_NE(std::find(c.choices.begin(), c.choices.end(), v.get<std::string>()), c.choices.end()) << c.name;
        else ADD_FAILURE() << c.name << " is a " << c.kind;
    }
    EXPECT_EQ(groups, (std::vector<std::string>{"Shaft", "Vane", "Down", "Afterfeather", "Color", "Underside", "Pattern", "Iridescence"}));
    // A plain feather: no down, no afterfeather, no pattern.
    json v;
    ASSERT_TRUE(controlNamed(controls, "down", &v));
    EXPECT_EQ(v.get<double>(), 0.0);
    ASSERT_TRUE(controlNamed(controls, "fluffCount", &v));
    EXPECT_EQ(v.get<int>(), 0);
    ASSERT_TRUE(controlNamed(controls, "pattern", &v));
    EXPECT_EQ(v.get<std::string>(), "none");

    // Set: each kind takes its own values, rounded or held in range; anything else is refused.
    std::string made = withFeatherDesignValue(plain, "count", "12.6");
    made = withFeatherDesignValue(made, "pattern", "\"bars\"");
    made = withFeatherDesignValue(made, "keepShaft", "false");
    made = withFeatherDesignValue(made, "dye", "[0.2, 1.5, -1]");
    made = withFeatherDesignValue(made, "angle", "-500");
    const std::vector<FeatherDesignControl> after = featherDesignControls(made);
    ASSERT_TRUE(controlNamed(after, "count", &v));
    EXPECT_EQ(v, json(13));
    ASSERT_TRUE(controlNamed(after, "pattern", &v));
    EXPECT_EQ(v, json("bars"));
    ASSERT_TRUE(controlNamed(after, "keepShaft", &v));
    EXPECT_EQ(v, json(false));
    ASSERT_TRUE(controlNamed(after, "dye", &v));
    EXPECT_EQ(v, json::array({0.2, 1.0, 0.0}));
    EXPECT_THROW(withFeatherDesignValue(plain, "count", "\"many\""), GraphError);
    EXPECT_THROW(withFeatherDesignValue(plain, "pattern", "\"stripes\""), GraphError);
    EXPECT_THROW(withFeatherDesignValue(plain, "dye", "[1, 2]"), GraphError);
    EXPECT_THROW(withFeatherDesignValue(plain, "nope", "1"), GraphError);
    EXPECT_TRUE(isStandardFeatherDesign(made));

    // The curves along the shaft are controls too: the vane's own, set as a ramp's keys.
    for (const char* curve : {"angleProfile", "curlProfile", "lengthProfile", "shaftWidthProfile"}) {
        const auto it = std::find_if(controls.begin(), controls.end(), [&](const FeatherDesignControl& c) { return c.name == curve; });
        ASSERT_NE(it, controls.end()) << curve;
        EXPECT_EQ(it->kind, "ramp") << curve;
    }
    ASSERT_TRUE(controlNamed(controls, "angleProfile", &v));
    EXPECT_NEAR(rampFromJson(v.dump())(0.0f), 1.2f, 1e-5f);  // (the vane's: barbs stand out at the base)
    made = withFeatherDesignValue(made, "angleProfile", "[[0, 0.5], [1, 0.5]]");
    ASSERT_TRUE(controlNamed(featherDesignControls(made), "angleProfile", &v));
    EXPECT_NEAR(rampFromJson(v.dump())(0.3f), 0.5f, 1e-5f);
    EXPECT_TRUE(isStandardFeatherDesign(made));
    EXPECT_THROW(withFeatherDesignValue(plain, "angleProfile", "3"), GraphError);

    // A part turned on grows: the afterfeather adds fluff, down adds down barbs; off parts leave the
    // feather as it was.
    auto lines = [](const std::string& params) { return featherDesignPreview(params, std::nullopt, 1.0f).lines.size(); };
    const std::size_t base = lines(plain);
    ASSERT_GT(base, 0u);
    EXPECT_GT(lines(withFeatherDesignValue(plain, "fluffCount", "12")), base);
    EXPECT_GT(lines(withFeatherDesignValue(plain, "down", "0.3")), base);
}

TEST(FeatherParts, TheAfterfeatherIsASecondFeatherFromOnePoint) {
    // The afterfeather grows as a real one does: a small second feather from one point under the
    // vane's base, its downy barbs along its own short shaft (the hyporachis), Reach that shaft's
    // length; not fluff all along the feather's own shaft.
    const std::string plain = standardFeatherDesignParams();
    auto rootsAlong = [](const std::string& params) {
        const FeatherPreview p = featherDesignPreview(params, std::nullopt, 1.0f);
        std::vector<float> out;
        for (std::size_t i = 0; i < p.lines.size(); ++i) {
            if (!p.vane[i] && !p.lines[i].empty()) out.push_back(p.lines[i].front()[0]);  // (barbules none: its barbs kept as shafts)
        }
        return out;
    };
    const std::string fluffy = withFeatherDesignValue(plain, "fluffCount", "12");
    for (const float reach : {0.3f, 0.15f}) {
        const std::vector<float> roots = rootsAlong(withFeatherDesignValue(fluffy, "fluffReach", std::to_string(reach)));
        ASSERT_GT(roots.size(), 20u) << reach;
        const auto [low, high] = std::minmax_element(roots.begin(), roots.end());
        EXPECT_GT(*low, 0.08f) << "from its point at the vane's base, not the root";
        EXPECT_LT(*high, 0.1f + 1.15f * reach) << "no further up than its own shaft reaches";
        EXPECT_GT(*high, 0.1f + 0.6f * reach) << "along its own shaft";
    }
}

TEST(FeatherParts, EveryFeatherPresetIsADesignsStartingValues) {
    // The shipped feather designs are standard designs, only their values differ; plain is the
    // standard one as it is.
    for (const char* name : {"plain", "contour", "barred", "down", "flight", "afterfeather", "iridescent", "spotted", "eye_spot"}) {
        const std::string design = presetDesign(name);
        ASSERT_FALSE(design.empty()) << name;
        EXPECT_TRUE(isStandardFeatherDesign(design)) << name;
        EXPECT_NO_THROW(featherDesignControls(design)) << name;
        EXPECT_GT(featherDesignPreview(design, std::nullopt, 1.0f).lines.size(), 0u) << name;
    }
    // (Drawn: the shape Trace makes of its barbs, so the designer opens on its outline, flow lines
    // and down line; the down feather, barbs all round its shaft, has none.)
    json plain = json::parse(presetDesign("plain"));
    for (json& n : plain["definition"]["graph"]["nodes"]) {
        if (n["name"] == "vane") n["params"].erase("shape");
    }
    EXPECT_EQ(plain, json::parse(standardFeatherDesignParams()));
    for (const char* name : {"plain", "contour", "barred", "flight", "afterfeather", "iridescent", "spotted", "eye_spot"}) {
        EXPECT_FALSE(featherShapeFromJson(featherShapeOf(presetDesign(name))).empty()) << name << " opens drawn";
    }
    EXPECT_EQ(featherShapeOf(presetDesign("down")), "");
    // The parts the presets turn on.
    json v;
    ASSERT_TRUE(controlNamed(featherDesignControls(presetDesign("afterfeather")), "fluffCount", &v));
    EXPECT_GT(v.get<int>(), 0);
    ASSERT_TRUE(controlNamed(featherDesignControls(presetDesign("barred")), "pattern", &v));
    EXPECT_EQ(v.get<std::string>(), "bars");
    ASSERT_TRUE(controlNamed(featherDesignControls(presetDesign("down")), "sides", &v));
    EXPECT_EQ(v.get<std::string>(), "around");
}

TEST(FeatherParts, ADesignStartsFromAPresetKeepingItsDrawingAndGroups) {
    // A Grow Feathers node with one plain design: drawn, then started from the barred preset.
    GraphEdit edit(defaultGraphJson());
    const FeatherNodes made = insertFeathers(edit, {FeatherDesign{"plain", presetGraphJson(presetText("plain"), std::nullopt)}});
    ASSERT_EQ(made.designs.size(), 1u);
    const std::string node = made.designs[0];
    const std::string added = addFeatherDesign(edit, node, FeatherDesign{"", ""});  // a new design: the standard one
    EXPECT_EQ(added, "feather");
    const std::string design = featherDesignsIn(edit, node)[0].name;
    const std::string shape = featherShapeToJson(starterFeatherShape());
    setFeatherDesignShape(edit, node, design, shape);
    setFeatherDesignValue(edit, node, design, "curl", "33");
    const std::map<std::string, int> groupsBefore = featherGroups(edit);
    startFeatherDesignFrom(edit, node, design, FeatherDesign{"barred", presetGraphJson(presetText("barred"), std::nullopt)});
    const FeatherDesignSlot slot = featherDesignsIn(edit, node)[0];
    EXPECT_EQ(slot.name, design);
    EXPECT_EQ(featherShapeOf(slot.params), shape);  // its drawing kept
    EXPECT_EQ(featherGroups(edit), groupsBefore);   // its groom groups kept
    json v;
    ASSERT_TRUE(controlNamed(featherDesignControls(slot.params), "pattern", &v));
    EXPECT_EQ(v.get<std::string>(), "bars");  // the preset's values
    ASSERT_TRUE(controlNamed(featherDesignControls(slot.params), "curl", &v));
    EXPECT_EQ(v.get<double>(), 18.0);  // (its own curl gone)
    // Only from a standard design.
    EXPECT_THROW(featherDesignStartedFrom(slot.params, designParams(3)), GraphError);
    EXPECT_THROW(setFeatherDesignValue(edit, node, design, "count", "\"x\""), GraphError);
}


TEST(FeatherDesigns, TheDesignsAreNodesWiredIntoGrowFeathers) {
    // Add > Feathers: a Grow Feathers node fed the shafts and a Feather Design node for each design
    // (design1, design2...), feeding the output. The designer's edits make, rename and remove those
    // nodes and wire them again in order; a design's Map node moves along with it.
    GraphEdit edit(defaultGraphJson());
    const FeatherNodes made = insertFeathers(edit, {FeatherDesign{"contour", presetGraphJson(presetText("contour"), std::nullopt)},
                                                    FeatherDesign{"flight", presetGraphJson(presetText("flight"), std::nullopt)}});
    ASSERT_EQ(made.designs.size(), 1u);
    const std::string grow = made.designs[0];
    EXPECT_EQ(edit.nodeType(grow), "GrowFeathers");
    EXPECT_EQ(featherDesignsNodes(edit), std::vector<std::string>{grow});
    std::vector<FeatherDesignSlot> designs = featherDesignsIn(edit, grow);
    ASSERT_EQ(designs.size(), 2u);
    EXPECT_EQ(designs[0].name, "contour");
    EXPECT_EQ(designs[1].name, "flight");
    EXPECT_EQ(designs[1].id, 2);
    EXPECT_EQ(edit.nodeType("contour"), "Compound");
    EXPECT_TRUE(isFeatherDesign(designs[0].params));
    EXPECT_EQ(edit.outputType("contour"), "FeatherDesign");
    EXPECT_TRUE(edit.problems().empty()) << edit.problems().front();

    // A third design, a Map node wired into the second's map (as painting with a Map node does).
    const std::string third = addFeatherDesign(edit, grow, FeatherDesign{"", ""});
    EXPECT_EQ(third, "feather");
    edit.addNode("Map", "flightMap", R"({"name": "flightMask"})");
    {
        json g = json::parse(edit.toJson());
        for (json& n : g["nodes"]) {
            if (n["name"] == grow) n["paramInputs"] = json::array({"map2"});
        }
        edit = GraphEdit(g.dump());
    }
    edit.connect("flightMap", grow, "map2");
    setFeatherDesignWeight(edit, grow, "feather", 3.0);
    EXPECT_EQ(featherDesignsIn(edit, grow)[2].weight, 3.0);

    // Renamed: the node, its links with it.
    EXPECT_EQ(renameFeatherDesign(edit, grow, "contour", "scales"), "scales");
    EXPECT_FALSE(edit.hasNode("contour"));
    EXPECT_EQ(featherDesignsIn(edit, grow)[0].name, "scales");
    EXPECT_EQ(renameFeatherDesign(edit, grow, "scales", "output"), "output2") << "another node's name";

    // The first removed: its node gone, the others up an input each, the Map node with its design.
    removeFeatherDesign(edit, grow, "output2");
    EXPECT_FALSE(edit.hasNode("output2"));
    designs = featherDesignsIn(edit, grow);
    ASSERT_EQ(designs.size(), 2u);
    EXPECT_EQ(designs[0].name, "flight");
    EXPECT_EQ(designs[0].id, 1);
    EXPECT_EQ(designs[1].name, "feather");
    EXPECT_EQ(designs[1].weight, 3.0) << "its share moved with it";
    const json g = json::parse(edit.toJson());
    std::string mapInto;
    for (const json& c : g["connections"]) {
        if (c["from"] == "flightMap") mapInto = c["input"].get<std::string>();
    }
    EXPECT_EQ(mapInto, "map1");
    EXPECT_EQ(paramNumberOf(edit.toJson(), grow, "designs"), 2.0);
    EXPECT_THROW(removeFeatherDesign(edit, grow, "nothing"), GraphError);
    removeFeatherDesign(edit, grow, "feather");
    EXPECT_THROW(removeFeatherDesign(edit, grow, "flight"), GraphError) << "one design at least";
    EXPECT_THROW(featherDesignsIn(edit, "flight"), GraphError) << "not a Grow Feathers node";
    // Each design's map is the node's param map<id>; painted, it picks by maps.
    EXPECT_EQ(featherGuideGroups(edit), std::vector<std::string>{});
}
TEST(FeatherParts, ADesignsUndersideIsTheGroomsLook) {
    // The Underside part sets the design's FeatherColor underside; the groom's look (what the hosts
    // build their shading from) sees it through the design node wired into Grow Feathers.
    json value;
    ASSERT_TRUE(controlNamed(featherDesignControls(standardFeatherDesignParams()), "underAmount", &value));
    EXPECT_EQ(value.get<double>(), 0.0);
    const std::string pale =
        withFeatherDesignValue(withFeatherDesignValue(standardFeatherDesignParams(), "underAmount", "0.6"), "underColor", "[0.9, 0.9, 0.85]");
    ASSERT_TRUE(controlNamed(featherDesignControls(pale), "underAmount", &value));
    EXPECT_DOUBLE_EQ(value.get<double>(), 0.6);

    // A design made before the part was added (its controls without the underside's) is still a
    // standard one, and setting its underside adds the control.
    json older = json::parse(standardFeatherDesignParams());
    older["definition"]["expose"].erase("underAmount");
    older["definition"]["expose"].erase("underColor");
    EXPECT_TRUE(isStandardFeatherDesign(older.dump()));
    const json set = json::parse(withFeatherDesignValue(older.dump(), "underAmount", "0.4"));
    EXPECT_EQ(set["definition"]["expose"]["underAmount"], "pattern.underStrength");

    for (const auto& [design, underside] : {std::pair{standardFeatherDesignParams(), false}, std::pair{pale, true}}) {
        json nodes = json::array({{{"name", "plumage"}, {"type", "GrowFeathers"}, {"params", {{"designs", 1}}}},
                                  {{"name", "contour"}, {"type", "Compound"}, {"params", json::parse(marked(design))}}});
        json links = json::array({{{"from", "contour"}, {"to", "plumage"}, {"input", designInput(1)}}});
        GroomData data;
        data.scalp = test::makeSphere(8, 16);
        data.graphJson = json{{"nodes", nodes}, {"connections", links}, {"output", "plumage"}}.dump();
        GroomSession session(data);
        const HairLook look = session.hairLook();
        EXPECT_EQ(look.underside, underside);
        EXPECT_TRUE(look.colorsByRgb) << "a feather color: per point RGB";
    }
}

}  // namespace
}  // namespace groomlab
