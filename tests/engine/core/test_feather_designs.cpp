// SPDX-License-Identifier: Apache-2.0
// Feather designs (issue 178): PickDesign, KeepDesign and the Feather Designs compound that holds a
// groom's designs, each shaft growing the design whose ID it carries.

#include <gtest/gtest.h>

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

TEST(FeatherDesigns, ParamsRoundTrip) {
    std::vector<FeatherDesignSlot> designs;
    for (int i = 0; i < 6; ++i) {  // more than a Merge's four sides: merges chained
        FeatherDesignSlot d;
        d.name = "design" + std::to_string(i);
        d.id = 2 * i + 1;
        d.weight = 1.0 + i;
        d.params = designParams(3 + i);
        designs.push_back(d);
    }
    FeatherDesignsSettings settings;
    settings.pickBy = "channel";
    settings.channel = "tract";
    settings.seed = 5;
    const std::string params = featherDesignsParams(designs, settings);
    EXPECT_TRUE(isFeatherDesigns(params));
    EXPECT_FALSE(isFeatherDesigns(designs[0].params));
    FeatherDesignsSettings back;
    const std::vector<FeatherDesignSlot> read = featherDesignsOf(params, &back);
    ASSERT_EQ(read.size(), designs.size());
    for (std::size_t i = 0; i < designs.size(); ++i) {
        EXPECT_EQ(read[i].name, designs[i].name);
        EXPECT_EQ(read[i].id, designs[i].id);
        EXPECT_EQ(read[i].weight, designs[i].weight);
        EXPECT_EQ(json::parse(read[i].params), json::parse(designs[i].params));
    }
    EXPECT_EQ(back.pickBy, "channel");
    EXPECT_EQ(back.channel, "tract");
    EXPECT_EQ(back.seed, 5);
    // Read again and written: the same.
    EXPECT_EQ(featherDesignsParams(read, back), params);
    EXPECT_EQ(nextFeatherDesignId(read), 12);
    EXPECT_EQ(featherDesignName(read, "design0"), "design02");
    EXPECT_EQ(featherDesignName(read, "flight left"), "flight_left");
    EXPECT_EQ(featherDesignName(read, "2tail"), "_2tail");
    EXPECT_EQ(featherDesignName(read, "pick"), "design_pick");

    // What is not a design list.
    EXPECT_THROW(featherDesignsParams({}), GraphError);
    std::vector<FeatherDesignSlot> twice = {designs[0], designs[0]};
    twice[1].id = 9;
    EXPECT_THROW(featherDesignsParams(twice), GraphError);  // one name twice
    twice[1].name = "other";
    twice[1].id = designs[0].id;
    EXPECT_THROW(featherDesignsParams(twice), GraphError);  // one ID twice
    std::vector<FeatherDesignSlot> bad = {designs[0]};
    bad[0].name = "merge";
    EXPECT_THROW(featherDesignsParams(bad), GraphError);
    bad[0].name = "fine";
    bad[0].params = "{}";
    EXPECT_THROW(featherDesignsParams(bad), GraphError);
    EXPECT_THROW(featherDesignsOf(designs[0].params), GraphError);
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
    for (const float d : *f.run(*op)->strandChannel(kFeatherDesignChannel)) EXPECT_EQ(d, 2.0f);
    op->params().set("select", 0.5);
    for (const float d : *f.run(*op)->strandChannel(kFeatherDesignChannel)) EXPECT_EQ(d, 1.0f);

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
    for (const float d : *f.run(*op, shafts)->strandChannel(kFeatherDesignChannel)) EXPECT_EQ(d, 0.0f);
}

TEST(FeatherDesigns, EachDesignsMapOnTheNode) {
    // The node shows each design's map under its name (contourMap), only with pickBy maps, and
    // reads it back.
    std::vector<FeatherDesignSlot> designs(2);
    designs[0] = {"contour", 1, 1.0, designParams(4)};
    designs[1] = {"flight", 3, 1.0, designParams(7), R"({"attribute": "wings"})"};
    FeatherDesignsSettings settings;
    settings.pickBy = "maps";
    const std::string params = featherDesignsParams(designs, settings);
    const std::unique_ptr<Operator> node = operatorFromJson(op::kCompound, params);
    std::map<std::string, ParamSpec> specs;
    for (const ParamSpec& spec : nodeParamSpecs(*node)) specs.emplace(spec.name, spec);
    ASSERT_EQ(specs.count("contourMap"), 1u);
    ASSERT_EQ(specs.count("flightMap"), 1u);
    EXPECT_TRUE(paramMappable(specs.at("flightMap")));
    EXPECT_EQ(specs.at("flightMap").showWhen.param, "pickBy") << "only with pickBy maps";
    EXPECT_EQ(specs.at("flightMap").showWhen.in, std::vector<std::string>{"maps"});
    EXPECT_EQ(specs.at("select").showWhen.in, std::vector<std::string>{"map"});
    const std::vector<FeatherDesignSlot> back = featherDesignsOf(params);
    EXPECT_EQ(back[0].map, "");
    EXPECT_EQ(json::parse(back[1].map).value("attribute", std::string()), "wings");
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
    const std::string params = featherDesignsParams(designs, settings);
    EXPECT_EQ(featherDesignsOf(params).size(), 2u) << "the shading's nodes are no designs";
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
        const std::unique_ptr<Operator> node = operatorFromJson(op::kCompound, params);
        const StrandsPtr out = f.run(*node, StrandsPtr(tagged));
        double morphing = 0.0, plain = 0.0;
        redness(*out, &morphing, &plain);
        EXPECT_GT(morphing, plain + 0.15) << "the plain feathers near red redden";
    }
    {
        json off = json::parse(params);
        off["shadingBlend"] = 0.0;
        const std::unique_ptr<Operator> node = operatorFromJson(op::kCompound, off.dump());
        const StrandsPtr out = f.run(*node, StrandsPtr(tagged));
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
    const std::unique_ptr<Operator> node = operatorFromJson(op::kCompound, featherDesignsParams(designs));
    ASSERT_EQ(node->inputs().size(), 1u);
    EXPECT_EQ(node->inputs()[0].name, "shafts");
    const StrandsPtr out = f.run(*node);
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
    const std::unique_ptr<Operator> one = operatorFromJson(op::kCompound, featherDesignsParams({designs[1]}));
    EXPECT_EQ(f.run(*one)->strandCount(), 64u * 14u);
}

TEST(FeatherDesigns, PaintingADesignShowsItThroughTheOnesOver) {
    // Three designs, layers in their order (base, mid, top). A design's map starts as it shows
    // (the base white, the others black); a stroke on a design's map lowers the maps of the designs
    // over it as it raises its own, so it shows through them; Ctrl lowers its own alone.
    std::vector<FeatherDesignSlot> designs(3);
    designs[0] = {"base", 1, 1.0, designParams(4)};
    designs[1] = {"mid", 2, 1.0, designParams(5)};
    designs[2] = {"top", 3, 1.0, designParams(6)};
    const json node = {{"name", "plumage"}, {"type", "Compound"}, {"params", json::parse(featherDesignsParams(designs))}};
    GroomData data;
    data.scalp = test::makeSphere(24, 48);
    data.graphJson = json{{"nodes", json::array({node})}, {"connections", json::array()}, {"output", "plumage"}}.dump();
    GroomSession session(data);
    SessionStrokeHost host(session);
    EXPECT_EQ(paramNumberOf(data.graphJson, "plumage", "baseMap"), 1.0) << "the base everywhere";
    EXPECT_EQ(paramNumberOf(data.graphJson, "plumage", "topMap"), 0.0) << "the others nowhere";

    auto values = [&](const std::string& map) { return session.scalpMaps().maps.at(map).values; };
    auto peak = [](const std::vector<float>& v) { return *std::max_element(v.begin(), v.end()); };
    const ToolView view = ToolView::fromMatrix(test::lookAtProjection({0, 1.2f, 4}, {0, 0.6f, 0}, 40.0, 1.0), 800, 800);
    std::vector<std::array<float, 2>> across;
    for (int k = 0; k < 12; ++k) across.push_back({300.0f + 20.0f * k, 430.0f});
    BrushTool tool;
    tool.settings.screenRadius = 80.0f;
    tool.settings.brush.strength = 1.0f;

    // The top painted across the front: from black.
    const ParamMapBinding top = paintParamMap(host, tool.settings, "plumage", "topMap");
    EXPECT_EQ(peak(values(top.map)), 0.0f) << "starts black: nowhere yet";
    EXPECT_EQ(featherDesignCovers(session.data().graphJson, top.map), std::vector<std::string>{}) << "nothing over the top";
    ASSERT_TRUE(tool.stroke(host, view, across, 1.0f, 0));
    const std::vector<float> topPainted = values(top.map);
    EXPECT_GT(peak(topPainted), 0.9f);

    // The mid painted over the same spot: it rises, the top over it falls there.
    const ParamMapBinding mid = paintParamMap(host, tool.settings, "plumage", "midMap");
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
    const ParamMapBinding base = paintParamMap(host, tool.settings, "plumage", "baseMap");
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
        else if (c.kind == "choice") EXPECT_NE(std::find(c.choices.begin(), c.choices.end(), v.get<std::string>()), c.choices.end()) << c.name;
        else ADD_FAILURE() << c.name << " is a " << c.kind;
    }
    EXPECT_EQ(groups, (std::vector<std::string>{"Shaft", "Vane", "Down", "Afterfeather", "Color", "Pattern", "Iridescence"}));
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

    // A part turned on grows: the afterfeather adds fluff, down adds down barbs; off parts leave the
    // feather as it was.
    auto lines = [](const std::string& params) { return featherDesignPreview(params, std::nullopt, 1.0f).lines.size(); };
    const std::size_t base = lines(plain);
    ASSERT_GT(base, 0u);
    EXPECT_GT(lines(withFeatherDesignValue(plain, "fluffCount", "12")), base);
    EXPECT_GT(lines(withFeatherDesignValue(plain, "down", "0.3")), base);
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
    EXPECT_EQ(json::parse(presetDesign("plain")), json::parse(standardFeatherDesignParams()));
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
    // A Feather Designs node with one plain design: drawn, then started from the barred preset.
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

}  // namespace
}  // namespace groomlab
