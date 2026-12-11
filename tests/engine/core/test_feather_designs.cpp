// SPDX-License-Identifier: Apache-2.0
// Feather designs (issue 178): PickDesign, KeepDesign and the Feather Designs compound that holds a
// groom's designs, each shaft growing the design whose ID it carries.

#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <nlohmann/json.hpp>
#include <set>

#include "groomlab/feather_designs.h"
#include "groomlab/graph_io.h"
#include "groomlab/operators.h"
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
    EXPECT_EQ(f.run(*op)->strandChannel(kFeatherMorphChannel), nullptr);
    op->params().set("blend", 0.4);
    auto picks = [&](double select) {
        op->params().set("select", select);
        return f.run(*op);
    };
    StrandsPtr out = picks(0.2);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        EXPECT_EQ((*out->strandChannel(kFeatherDesignChannel))[s], 1.0f);
        EXPECT_EQ((*out->strandChannel(kFeatherMorphToChannel))[s], 0.0f);
        EXPECT_EQ((*out->strandChannel(kFeatherMorphChannel))[s], 0.0f);
    }
    for (const double select : {0.5, 0.6}) {
        out = picks(select);
        const double across = (select - 0.3) / 0.4;
        int second = 0;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const float d = (*out->strandChannel(kFeatherDesignChannel))[s];
            second += d == 2.0f ? 1 : 0;
            EXPECT_EQ((*out->strandChannel(kFeatherMorphToChannel))[s], d == 1.0f ? 2.0f : 1.0f);
            EXPECT_NEAR((*out->strandChannel(kFeatherMorphChannel))[s], d == 1.0f ? across : 1.0 - across, 1e-5);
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
        EXPECT_NEAR((*out->strandChannel(kFeatherMorphChannel))[s], 0.5f, 1e-5);
    }
    EXPECT_NEAR(second / 1600.0, 0.5, 0.04);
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

}  // namespace
}  // namespace groomlab
