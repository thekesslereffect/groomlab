// SPDX-License-Identifier: Apache-2.0
// Parting: part lines on the scalp, part-aware Interpolate and Clump, and the Part operator.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

#include "groomlab/brush.h"
#include "groomlab/display.h"
#include "groomlab/graph_edit.h"
#include "groomlab/graph_io.h"
#include "groomlab/groom.h"
#include "groomlab/groom_file.h"
#include "groomlab/groom_session.h"
#include "groomlab/operator_state.h"
#include "groomlab/operators.h"
#include "groomlab/param_conditions.h"
#include "groomlab/parts.h"
#include "test_helpers.h"

#include <nlohmann/json.hpp>

namespace groomlab {
namespace {

// A part down the middle of the unit plane (x = 0.5), running z = 0 .. 1.
PartSet middlePart(const ScalpMesh& plane) {
    PartSet set;
    set.parts.push_back(PartSet::fromPoints("middle", {{0.5f, 0.0f, 0.0f}, {0.5f, 0.0f, 0.5f}, {0.5f, 0.0f, 1.0f}}, plane));
    return set;
}

TEST(Parts, BindRoundTripAndSides) {
    const auto plane = test::makePlane(8);
    const PartSet set = middlePart(*plane);
    const PartSet back = PartSet::fromJson(set.toJson());
    ASSERT_EQ(back.parts.size(), 1u);
    EXPECT_EQ(back.contentHash(), set.contentHash());
    EXPECT_EQ(back.find("middle")->points.size(), 3u);
    EXPECT_THROW(PartSet::fromPoints("x", {{0, 0, 0}}, *plane), std::invalid_argument);
    EXPECT_TRUE(PartSet::fromJson("").empty());

    const PartLines lines(set, *plane);
    const auto left = lines.sideOf({0.3f, 0.0f, 0.5f});
    const auto right = lines.sideOf({0.7f, 0.0f, 0.5f});
    EXPECT_NE(left.side, 0);
    EXPECT_EQ(left.side, -right.side);
    EXPECT_NEAR(left.distance, 0.2f, 1e-5f);
    EXPECT_TRUE(PartLines::separated(left, right));
    EXPECT_FALSE(PartLines::separated(left, lines.sideOf({0.1f, 0.0f, 0.3f})));
    EXPECT_EQ(lines.sideOf({0.5f, 0.0f, 1.3f}).side, 0);  // past the end: no side
    EXPECT_EQ(lines.sideOf({0.3f, 0.0f, 0.5f}, "other").part, -1);
    // Away from the part: -x on the left, +x on the right (tangent to the plane).
    EXPECT_LT(lines.awayFrom(left, {0, 1, 0}).x, -0.99f);
    EXPECT_GT(lines.awayFrom(right, {0, 1, 0}).x, 0.99f);
}

TEST(Parts, SideOfFindsTheSegmentAScanWould) {
    // Long wavy parts on a sphere, one of them twice (every point near it ties between the two),
    // queried all over: the box trees pick the segment a scan of every segment in order picks.
    const auto sphere = test::makeSphere(40, 80, 1.0f);
    PartSet set;
    for (int k = 0; k < 3; ++k) {
        std::vector<Vec3f> line;
        for (int i = 0; i < 200; ++i) {
            const float x = -0.9f + 1.8f * static_cast<float>(i) / 199.0f;
            line.push_back(Vec3f(x, 1.0f, -0.4f + 0.4f * static_cast<float>(k) + 0.1f * std::sin(9.0f * x)).normalized());
        }
        set.parts.push_back(PartSet::fromPoints("p" + std::to_string(k), line, *sphere));
    }
    set.parts.push_back(set.parts[1]);
    set.parts.back().name = "copy";
    const PartLines lines(set, *sphere);  // no rest pose: the lines are the rest lines
    ASSERT_EQ(lines.lines().size(), 4u);
    auto scan = [&](const Vec3f& q, const std::string& only) {
        PartLines::Side best;
        float bestDistance = std::numeric_limits<float>::max();
        for (std::size_t p = 0; p < lines.lines().size(); ++p) {
            if (!only.empty() && lines.names()[p] != only) continue;
            const auto& line = lines.lines()[p];
            for (std::size_t i = 0; i + 1 < line.size(); ++i) {
                const Vec3f a = line[i], ab = line[i + 1] - a;
                const float len2 = ab.dot(ab);
                const float t = len2 > 0.0f ? std::clamp((q - a).dot(ab) / len2, 0.0f, 1.0f) : 0.0f;
                const float d = (q - (a + ab * t)).length();
                if (d < bestDistance) {
                    bestDistance = d;
                    best.part = static_cast<int>(p);
                    best.segment = i;
                    best.distance = d;
                }
            }
        }
        return best;
    };
    std::vector<Vec3f> queries = sphere->points();
    for (const auto& line : lines.lines()) queries.insert(queries.end(), line.begin(), line.end());  // on the lines
    std::size_t tied = 0;
    for (const Vec3f& q : queries) {
        for (const std::string& only : {std::string(), std::string("copy"), std::string("p2")}) {
            const PartLines::Side got = lines.sideOf(q, only), want = scan(q, only);
            ASSERT_EQ(got.part, want.part) << q.x << " " << q.y << " " << q.z << " " << only;
            ASSERT_EQ(got.segment, want.segment);
            ASSERT_EQ(got.distance, want.distance);
            tied += only.empty() && want.part == 1 ? 1 : 0;  // the copy ties with it, and loses
        }
    }
    EXPECT_GT(tied, 100u);
}

// Strands on the plane; guides at x = 0.3 lean -x, guides at x = 0.7 lean +x.
struct Scene {
    std::shared_ptr<const ScalpMesh> plane = test::makePlane(8);
    GuidesPtr guides;
    Scene() {
        auto g = std::make_shared<GuideSet>();
        GuideId id = 1;
        for (float z = 0.1f; z < 1.0f; z += 0.2f) {
            g->add(id++, test::straightCurve({0.3f, 0, z}, {-0.5f, 0.5f, 0}, 6));
            g->add(id++, test::straightCurve({0.7f, 0, z}, {0.5f, 0.5f, 0}, 6));
        }
        g->rootOnMesh(*plane);
        guides = g;
    }
};

// Mean tip x offset of strands rooted just left of the part.
float leftOfPartLean(const StrandSet& s) {
    float sum = 0.0f;
    int n = 0;
    for (std::size_t i = 0; i < s.strandCount(); ++i) {
        const Vec3f* p = s.strandPoints(i);
        if (p[0].x > 0.42f && p[0].x < 0.49f && p[0].z > 0.15f && p[0].z < 0.85f) {
            sum += p[s.strandPointCount(i) - 1].x - p[0].x;
            ++n;
        }
    }
    EXPECT_GT(n, 10);
    return sum / static_cast<float>(n);
}

TEST(Parts, InterpolateDoesNotBlendAcrossAPart) {
    Scene scene;
    auto run = [&](bool parts, bool respect) {
        GroomData d;
        d.scalp = scene.plane;
        d.guides = scene.guides;
        if (parts) d.partsJson = middlePart(*scene.plane).toJson();
        std::string graph = defaultGraphJson();
        const std::string interp = "\"type\": \"Interpolate\"";
        graph.replace(graph.find(interp), interp.size(),
                      interp + (respect ? ", \"params\": {\"neighbors\": 6}" : ", \"params\": {\"neighbors\": 6, \"respectParts\": false}"));
        const std::string scatter = "\"type\": \"Scatter\"";
        graph.replace(graph.find(scatter), scatter.size(), scatter + ", \"params\": {\"density\": 3000.0}");
        d.graphJson = graph;
        return Groom(d).evaluate(1.0f, 0.0);
    };
    const float mixed = leftOfPartLean(*run(false, true));
    const float parted = leftOfPartLean(*run(true, true));
    const float ignored = leftOfPartLean(*run(true, false));
    EXPECT_LT(parted, -0.35f);         // all from the left guides (their -0.5, less the reach the
                                       // default graph's Clump and Noise take keeping each hair's length)
    EXPECT_GT(mixed, parted + 0.1f);   // without the part, right guides pull back
    EXPECT_FLOAT_EQ(ignored, mixed);   // respectParts off: as if there were no part
}

TEST(Parts, ASoftPartBlendsAndOpensPartway) {
    // A part of strength 0.5: the strands beside it lean between no part's blend and the hard
    // part's; 0 as no part; its strength kept through JSON, a hard part's not written. The Part
    // node opens it half as far.
    Scene scene;
    auto leanAt = [&](float strength, bool parts) {
        GroomData d;
        d.scalp = scene.plane;
        d.guides = scene.guides;
        if (parts) {
            PartSet set = middlePart(*scene.plane);
            EXPECT_TRUE(set.setStrength(set.parts[0].name, strength));
            d.partsJson = set.toJson();
        }
        std::string graph = defaultGraphJson();
        const std::string interp = "\"type\": \"Interpolate\"";
        graph.replace(graph.find(interp), interp.size(), interp + ", \"params\": {\"neighbors\": 6}");
        const std::string scatter = "\"type\": \"Scatter\"";
        graph.replace(graph.find(scatter), scatter.size(), scatter + ", \"params\": {\"density\": 3000.0}");
        d.graphJson = graph;
        return leftOfPartLean(*Groom(d).evaluate(1.0f, 0.0));
    };
    const float mixed = leanAt(1.0f, false), hard = leanAt(1.0f, true), soft = leanAt(0.5f, true), none = leanAt(0.0f, true);
    EXPECT_LT(soft, mixed - 0.02f);
    EXPECT_GT(soft, hard + 0.02f);
    EXPECT_NEAR(none, mixed, 1e-5f);
    PartSet set = middlePart(*scene.plane);
    EXPECT_EQ(set.toJson().find("strength"), std::string::npos) << "a hard part as before";
    set.setStrength(set.parts[0].name, 0.25f);
    EXPECT_FLOAT_EQ(PartSet::fromJson(set.toJson()).parts[0].strength, 0.25f);
    EXPECT_NE(set.contentHash(), middlePart(*scene.plane).contentHash());
    EXPECT_FALSE(set.setStrength("nothing", 0.5f));

    // The Part node: a strand beside a half-strength part leans half as far.
    const auto plane = test::makePlane(8);
    auto strands = std::make_shared<StrandSet>();
    const SurfacePoint sp = plane->closestPoint({0.45f, 0, 0.5f});
    strands->addStrand(1, test::straightCurve(sp.position, {0, 1, 0}, 6), {}, sp.root);
    auto opened = [&](float strength) {
        PartSet parted = middlePart(*plane);
        parted.setStrength(parted.parts[0].name, strength);
        ExternalInputs ext;
        ext.set("scalp", MeshPtr(plane), plane->contentHash());
        const auto lines = std::make_shared<const PartLines>(parted, *plane);
        ext.set("parts", PartsPtr(lines), lines->contentHash());
        EvalContext ctx;
        ctx.externals = &ext;
        auto part = OperatorRegistry::instance().create(op::kPart);
        part->params().set("width", 0.2);
        const StrandsPtr out = valueAs<StrandsPtr>(part->evaluate(ctx, {StrandsPtr(strands)}));
        return std::atan2(-(out->strandPoints(0)[6].x - out->strandPoints(0)[0].x), out->strandPoints(0)[6].y - out->strandPoints(0)[0].y);
    };
    const float full = opened(1.0f), half = opened(0.5f);
    EXPECT_GT(full, 0.1f);
    EXPECT_GT(half, 0.2f * full);
    EXPECT_LT(half, 0.8f * full);
    EXPECT_NEAR(opened(0.0f), 0.0f, 1e-6f);
}

TEST(Parts, APartNodesStrengthSoftensThePartForTheNodesBeforeIt) {
    // A drawn (hard) part and a Part node of strength s after the Interpolate (its width too small to
    // open anything): the Interpolate blends across the part as much as s leaves, 1 the hard part, 0
    // as none; a Part node saved at version 1 or bypassed, or not on the way to the output, leaves
    // the part hard; a map, field, Value or key sets it; a compound's Part nodes count as its own.
    Scene scene;
    struct Case {
        std::string node, extra, links, neighbors = "6";
        bool drawn = true, linked = true;
        float firm = -1.0f;  // the control "firm" (negative: none)
    };
    auto graphOf = [&](const Case& c) {
        std::string graph = defaultGraphJson();
        auto replace = [&](const std::string& from, const std::string& to) { graph.replace(graph.find(from), from.size(), to); };
        replace("\"type\": \"Interpolate\"", "\"type\": \"Interpolate\", \"params\": {\"neighbors\": " + c.neighbors + "}");
        replace("\"type\": \"Scatter\"", "\"type\": \"Scatter\", \"params\": {\"density\": 3000.0}");
        if (c.node.empty()) return graph;
        replace("\"nodes\": [", "\"nodes\": [" + c.node + ", " + c.extra);
        if (c.linked) {
            replace("{\"from\": \"interpolate\", \"to\": \"length\"",
                    "{\"from\": \"interpolate\", \"to\": \"opener\", \"input\": \"strands\"}, {\"from\": \"opener\", \"to\": \"length\"");
        }
        replace("\"connections\": [", "\"connections\": [" + c.links);
        return graph;
    };
    auto lean = [&](const Case& c) {
        GroomData d;
        d.scalp = scene.plane;
        d.guides = scene.guides;
        if (c.drawn) d.partsJson = middlePart(*scene.plane).toJson();
        if (c.firm >= 0.0f) d.controls["firm"] = c.firm;
        d.graphJson = graphOf(c);
        return leftOfPartLean(*Groom(d).evaluate(1.0f, 0.0));
    };
    auto part = [](const std::string& strength, const std::string& extra = "") {
        return "{\"name\": \"opener\", \"type\": \"Part\"" + extra + ", \"params\": {\"width\": 1e-6, \"strength\": " + strength + "}}";
    };
    auto leanWith = [&](const std::string& node) {
        Case c;
        c.node = node;
        return lean(c);
    };
    Case none;
    none.drawn = false;
    const float mixed = lean(none), hard = leanWith("");
    EXPECT_GT(mixed, hard + 0.05f);
    EXPECT_NEAR(leanWith(part("1.0")), hard, 1e-5f);
    EXPECT_NEAR(leanWith(part("0.0")), mixed, 1e-5f) << "strength 0: as no part";
    const float soft = leanWith(part("0.5"));
    EXPECT_LT(soft, mixed - 0.02f);
    EXPECT_GT(soft, hard + 0.02f);
    EXPECT_NEAR(leanWith(part("0.0", ", \"version\": 1")), hard, 1e-5f) << "version 1: the part as drawn";
    EXPECT_NEAR(leanWith(part("0.0", ", \"bypass\": true")), hard, 1e-5f) << "bypassed";
    // A map: hard at the part's near end (z 0), fading to none at its far end (z 1).
    const float mapped = leanWith(part("{\"expression\": \"1 - z\"}"));
    EXPECT_LT(mapped, mixed - 0.01f);
    EXPECT_GT(mapped, hard + 0.01f);

    Case apart;
    apart.node = part("0.0");
    apart.linked = false;
    EXPECT_NEAR(lean(apart), hard, 1e-5f) << "linked to nothing";

    // A field plugged into the strength, a Value node's number there, and a key.
    Case field;
    field.node = part("1.0", ", \"paramInputs\": [\"strength\"]");
    field.extra = "{\"name\": \"firmness\", \"type\": \"Expression\", \"params\": {\"expression\": \"1 - z\"}}, ";
    field.links = "{\"from\": \"firmness\", \"to\": \"opener\", \"input\": \"strength\"}, ";
    EXPECT_NEAR(lean(field), mapped, 1e-4f);
    field.extra = "{\"name\": \"firmness\", \"type\": \"Value\", \"params\": {\"kind\": \"number\", \"number\": 0.5}}, ";
    EXPECT_NEAR(lean(field), soft, 1e-4f);
    Case keyed;
    keyed.node = part("1.0", ", \"paramControls\": {\"strength\": \"firm\"}");
    keyed.firm = 0.0f;
    EXPECT_NEAR(lean(keyed), mixed, 1e-5f);
    {
        // The same groom as the key changes: each evaluation by its own value.
        GroomData d;
        d.scalp = scene.plane;
        d.guides = scene.guides;
        d.partsJson = middlePart(*scene.plane).toJson();
        d.controls["firm"] = 0.0f;
        d.graphJson = graphOf(keyed);
        GroomSession session(d);
        ViewRequest request;
        EXPECT_NEAR(leftOfPartLean(*session.evaluate(request).strands), mixed, 1e-5f);
        session.setControls({{"firm", 1.0f}});
        EXPECT_NEAR(leftOfPartLean(*session.evaluate(request).strands), hard, 1e-5f) << "its first evaluation at 1";
        session.setControls({{"firm", 0.5f}});
        EXPECT_NEAR(leftOfPartLean(*session.evaluate(request).strands), soft, 1e-5f);
    }

    // Inside a compound after the Interpolate, its strength the compound's own param.
    Case compound;
    compound.node = R"({"name": "opener", "type": "Compound", "params": {"firmness": 0.5, "definition": {"graph": {"version": 1, "output": "p",
        "nodes": [{"name": "hair", "type": "Input", "params": {"name": "strands", "type": "Strands"}},
                  {"name": "p", "type": "Part", "params": {"width": 1e-6}}],
        "connections": [{"from": "hair", "to": "p", "input": "strands"}]}, "expose": {"firmness": "p.strength"}}}})";
    EXPECT_NEAR(lean(compound), soft, 1e-4f);

    // One neighbor: the guide on the strand's own side sooner the firmer the part (a hard part's at 1).
    auto nearest = [&](const std::string& strength) {
        Case c;
        c.node = part(strength);
        c.neighbors = "1";
        return lean(c);
    };
    EXPECT_NEAR(nearest("0.99"), nearest("1.0"), 1e-5f) << "no jump just under a hard part";
}

TEST(Parts, InterpolateFindsThePartingInItsGuides) {
    // No part drawn: the guides lean apart either side of the middle (a parting combed into them).
    // partsFrom auto finds it there and keeps the hair apart as the drawn part does; painted, the
    // two sides blend.
    Scene scene;
    auto lean = [&](const char* from, bool drawn) {
        GroomData d;
        d.scalp = scene.plane;
        d.guides = scene.guides;
        if (drawn) d.partsJson = middlePart(*scene.plane).toJson();
        std::string graph = defaultGraphJson();
        const std::string interp = "\"type\": \"Interpolate\"";
        graph.replace(graph.find(interp), interp.size(),
                      interp + ", \"params\": {\"neighbors\": 6, \"partsFrom\": \"" + std::string(from) + "\"}");
        const std::string scatter = "\"type\": \"Scatter\"";
        graph.replace(graph.find(scatter), scatter.size(), scatter + ", \"params\": {\"density\": 3000.0}");
        d.graphJson = graph;
        return leftOfPartLean(*Groom(d).evaluate(1.0f, 0.0));
    };
    const float found = lean("auto", false), blended = lean("painted", false), drawn = lean("painted", true);
    EXPECT_LT(found, blended - 0.1f) << "the parting found keeps the sides apart";
    EXPECT_NEAR(found, drawn, 0.1f);
}

// The scene's guides into Interpolate, then Output: `onGuides` nodes (JSON, each named, taking
// "strands") on the guides in turn before it, `onStrands` on its strands after it.
std::string partedGraph(const std::vector<std::string>& onGuides, const std::string& interpolateParams,
                        const std::vector<std::string>& onStrands = {}) {
    std::string nodes = R"({"name": "scalp", "type": "Scalp"}, {"name": "guides", "type": "Guides"},
        {"name": "scatter", "type": "Scatter", "params": {"density": 3000.0}},
        {"name": "interpolate", "type": "Interpolate", )" + interpolateParams + R"(}, {"name": "output", "type": "Output"})";
    std::string connections = R"({"from": "scalp", "to": "scatter", "input": "scalp"},
        {"from": "scatter", "to": "interpolate", "input": "strands"}, {"from": "scalp", "to": "interpolate", "input": "scalp"})";
    auto chain = [&](const std::vector<std::string>& list, std::string from) {
        for (const std::string& node : list) {
            nodes += ", " + node;
            const std::string name = nlohmann::json::parse(node).at("name").get<std::string>();
            connections += R"(, {"from": ")" + from + R"(", "to": ")" + name + R"(", "input": "strands"})";
            from = name;
        }
        return from;
    };
    connections += R"(, {"from": ")" + chain(onGuides, "guides") + R"(", "to": "interpolate", "input": "guides"})";
    connections += R"(, {"from": ")" + chain(onStrands, "interpolate") + R"(", "to": "output", "input": "strands"})";
    return R"({"version": 1, "nodes": [)" + nodes + R"(], "connections": [)" + connections + R"(], "output": "output"})";
}

// The guides as strands (as a Curves node on them takes them).
StrandSet guidesStrands(const GuideSet& guides) {
    StrandSet out;
    for (const Guide& g : guides.guides()) out.addStrand(g.id, g.points, {}, g.root);
    return out;
}

StrandsPtr evaluateGraph(const Scene& scene, const std::string& graph, const std::string& partsJson = {}) {
    GroomData d;
    d.scalp = scene.plane;
    d.guides = scene.guides;
    d.partsJson = partsJson;
    d.graphJson = graph;
    return Groom(d).evaluate(1.0f, 0.0);
}

// (Version 3: a Part 4 takes strands only, finding the parts in the guides itself.)
const char* kAutoPartOnGuides = R"({"name": "find", "type": "Part", "version": 3, "params": {"partsFrom": "auto", "strength": 0.0}})";

TEST(Parts, AnAutoPartOnTheGuidesHandsWhatItFindsToInterpolate) {
    // A Part of partsFrom auto on the guides, finding alone (strength 0), before an Interpolate
    // keeping to the parts: the same strands as a version 3 Interpolate finding them itself (the
    // same lines, the Part's defaults its fixed ones).
    Scene scene;
    const StrandsPtr own = evaluateGraph(scene, partedGraph({}, R"("version": 3, "params": {"neighbors": 6, "partsFrom": "auto"})"));
    const StrandsPtr handed = evaluateGraph(scene, partedGraph({kAutoPartOnGuides}, R"("params": {"neighbors": 6})"));
    const StrandsPtr none = evaluateGraph(scene, partedGraph({}, R"("params": {"neighbors": 6})"));
    EXPECT_EQ(handed->contentHash(), own->contentHash());
    EXPECT_LT(leftOfPartLean(*handed), leftOfPartLean(*none) - 0.1f) << "the parting found keeps the sides apart";
    // Strength 0 hands the guides on as they came; above it, it leans them apart too.
    const StrandsPtr leaned = evaluateGraph(
        scene, partedGraph({R"({"name": "find", "type": "Part", "version": 3, "params": {"partsFrom": "auto", "width": 0.5}})"}, R"("params": {"neighbors": 6})"));
    EXPECT_NE(leaned->contentHash(), handed->contentHash());
    // Respecting no parts, Interpolate reads none of them.
    const StrandsPtr ignored =
        evaluateGraph(scene, partedGraph({kAutoPartOnGuides}, R"("params": {"neighbors": 6, "respectParts": false})"));
    EXPECT_EQ(ignored->contentHash(), evaluateGraph(scene, partedGraph({}, R"("params": {"neighbors": 6, "respectParts": false})"))->contentHash());
}

TEST(Parts, TheNodesAfterAnAutoPartKeepToWhatItFound) {
    // Clump (respecting parts always) and a Part opening the parts after an auto Part on the guides
    // keep to the lines it found as to the same lines drawn.
    Scene scene;
    const PartSet found = findAutoParts(guidesStrands(*scene.guides), *scene.plane, 90.0f, 0.15f);
    ASSERT_EQ(found.parts.size(), 1u);
    const std::string drawn = found.toJson();
    const std::string blend = R"("params": {"neighbors": 6, "respectParts": false})";
    const std::string clump = R"({"name": "clump", "type": "Clump", "params": {"count": 200}})";
    const std::string open = R"({"name": "open", "type": "Part", "params": {"width": 0.3}})";
    for (const std::string& after : {clump, open}) {
        const float handed = leftOfPartLean(*evaluateGraph(scene, partedGraph({kAutoPartOnGuides}, blend, {after})));
        const float asDrawn = leftOfPartLean(*evaluateGraph(scene, partedGraph({}, blend, {after}), drawn));
        const float without = leftOfPartLean(*evaluateGraph(scene, partedGraph({}, blend, {after})));
        EXPECT_NEAR(handed, asDrawn, 1e-3f) << after;
        EXPECT_GT(std::abs(handed - without), 0.02f) << after << ": no parts there";
    }
    // Drawn parts too: both kept to (the found ones after the drawn ones).
    PartSet other;
    other.parts.push_back(PartSet::fromPoints("other", {{0.1f, 0.0f, 0.2f}, {0.1f, 0.0f, 0.8f}}, *scene.plane));
    PartSet both = other;
    both.parts.push_back(found.parts[0]);
    const float handedWithDrawn = leftOfPartLean(*evaluateGraph(scene, partedGraph({kAutoPartOnGuides}, blend, {open}), other.toJson()));
    EXPECT_NEAR(handedWithDrawn, leftOfPartLean(*evaluateGraph(scene, partedGraph({}, blend, {open}), both.toJson())), 1e-3f);
}

TEST(Parts, AnAutoPartAfterInterpolateActsAsThePaintedPart) {
    // Issue 168: a Part 4 of partsFrom auto where a painted Part goes, after Interpolate and Clump,
    // finds the parts where the strands it takes split (as version 3 did), and the Interpolate and
    // the Clump make them again keeping to them as to the same lines painted, as firmly as its
    // strength says; it opens them as the painted Part does. Version 3 opened the same lines in
    // strands blended across: a softer part.
    Scene scene;
    const std::string interpolate = R"("params": {"neighbors": 2})";
    const std::string clump = R"({"name": "clump", "type": "Clump", "params": {"count": 200}})";
    auto part = [](const std::string& params, int version = 0) {
        return R"({"name": "open", "type": "Part", )" + (version ? R"("version": )" + std::to_string(version) + ", " : std::string()) +
               R"("params": {"width": 0.3)" + params + "}}";
    };
    // The lean beside the part where `node` is viewed (empty: the output), and the lines found.
    auto run = [&](const std::string& graph, const PartsPtr& parts, const std::string& node = {}) {
        GraphDocument doc = loadGraphJson(graph);
        ExternalInputs ext;
        ext.set("scalp", MeshPtr(scene.plane), scene.plane->contentHash());
        ext.set("guides", GuidesPtr(scene.guides), scene.guides->contentHash());
        if (parts) ext.set("parts", parts, parts->contentHash());
        EvalContext ctx;
        ctx.externals = &ext;
        const NodeId at = node.empty() ? doc.output : doc.nodesByName.at(node);
        const float lean = leftOfPartLean(*doc.graph.evaluateStrands(at, ctx));
        return std::make_pair(lean, doc.graph.foundParts(at));
    };
    const std::string autoParams = R"(, "partsFrom": "auto")";
    const PartsPtr lines = run(partedGraph({}, interpolate, {clump, part(autoParams)}), nullptr).second;
    ASSERT_TRUE(lines && !lines->empty());
    {  // Found where the strands it takes split as made with no parts.
        GraphDocument doc = loadGraphJson(partedGraph({}, interpolate, {clump}));
        ExternalInputs ext;
        ext.set("scalp", MeshPtr(scene.plane), scene.plane->contentHash());
        ext.set("guides", GuidesPtr(scene.guides), scene.guides->contentHash());
        EvalContext ctx;
        ctx.externals = &ext;
        const PartSet plain = findAutoParts(*doc.graph.evaluateStrands(doc.output, ctx), *scene.plane, 90.0f, 0.15f, 0.25f, true, true);
        EXPECT_EQ(PartLines(plain, *scene.plane).contentHash(), lines->contentHash());
    }
    for (const std::string strength : {"1.0", "0.5"}) {
        SCOPED_TRACE(strength);
        const std::string s = R"(, "strength": )" + strength;
        const auto [automatic, found] = run(partedGraph({}, interpolate, {clump, part(autoParams + s)}), nullptr);
        ASSERT_TRUE(found);
        EXPECT_EQ(found->contentHash(), lines->contentHash()) << "found where the strands split, whatever its strength";
        EXPECT_NEAR(automatic, run(partedGraph({}, interpolate, {clump, part(s)}), lines).first, 1e-4f);
    }
    const float none = run(partedGraph({}, interpolate, {clump}), nullptr).first;
    const float hard = run(partedGraph({}, interpolate, {clump, part(autoParams)}), nullptr).first;
    EXPECT_LT(hard, none - 0.1f) << "the sides kept apart";
    // The Interpolate keeps to them whichever node is viewed (as to a painted part).
    EXPECT_NEAR(run(partedGraph({}, interpolate, {clump, part(autoParams)}), nullptr, "interpolate").first,
                run(partedGraph({}, interpolate, {clump, part("")}), lines, "interpolate").first, 1e-4f);
    // The same lines opened in strands the Interpolate blended across (as version 3 opened what it
    // found): a softer part.
    const std::string blended = R"("params": {"neighbors": 2, "respectParts": false})";
    EXPECT_GT(run(partedGraph({}, blended, {clump, part("")}), lines).first, hard + 0.02f);
    // A version 3 auto Part, gathering the hair's flow at the scalp's vertices, sees none of it on
    // a scalp this coarse for so many strands (a Part 4 gathers it at the roots), as it did.
    const auto [saved, savedLines] = run(partedGraph({}, interpolate, {clump, part(autoParams, 3)}), nullptr);
    EXPECT_FALSE(savedLines);
    EXPECT_FLOAT_EQ(saved, none);
}

TEST(Parts, AnAutoPartInACompoundHandsItsPartsOn) {
    // Inside a compound on the guides: the nodes after the compound read what it found.
    Scene scene;
    const std::string compound = R"({"name": "find", "type": "Compound", "params": {"definition": {"graph": {"version": 1, "output": "p",
        "nodes": [{"name": "in", "type": "Input", "params": {"name": "strands", "type": "Curves"}},
                  {"name": "p", "type": "Part", "version": 3, "params": {"partsFrom": "auto", "strength": 0.0}}],
        "connections": [{"from": "in", "to": "p", "input": "strands"}]}}}})";
    const StrandsPtr inCompound = evaluateGraph(scene, partedGraph({compound}, R"("params": {"neighbors": 6})"));
    const StrandsPtr alone = evaluateGraph(scene, partedGraph({kAutoPartOnGuides}, R"("params": {"neighbors": 6})"));
    EXPECT_EQ(inCompound->contentHash(), alone->contentHash());
    // Bypassed, it hands on nothing.
    const StrandsPtr none = evaluateGraph(scene, partedGraph({}, R"("params": {"neighbors": 6})"));
    const std::string bypassed = R"({"name": "find", "type": "Part", "version": 3, "bypass": true, "params": {"partsFrom": "auto", "strength": 0.0}})";
    EXPECT_EQ(evaluateGraph(scene, partedGraph({bypassed}, R"("params": {"neighbors": 6})"))->contentHash(), none->contentHash());
}

TEST(Parts, AVersion2AutoPartHandsNothingOn) {
    // Saved at version 2, an auto Part's lines stay its own: the nodes after it see the painted parts alone.
    Scene scene;
    const std::string open = R"({"name": "open", "type": "Part", "params": {"width": 0.3}})";
    const std::string old = R"({"name": "find", "type": "Part", "version": 2, "params": {"partsFrom": "auto", "width": 1e-6}})";
    const std::string blend = R"("params": {"neighbors": 6, "respectParts": false})";
    EXPECT_EQ(evaluateGraph(scene, partedGraph({}, blend, {old, open}))->contentHash(),
              evaluateGraph(scene, partedGraph({}, blend, {old}))->contentHash());
}

    // Part 4 takes strands (the parts it finds act as drawn ones in the nodes before it): on the guides it does
    // Part 4 takes strands (it finds the parts in Interpolate's guides itself): on the guides it does
    // not connect. A Part 3 there keeps its version: Upgrade leaves it, and it is not outdated (its
    // ports, Curves, as its version has them); one on the strands upgrades.
    const std::string onGuides = partedGraph({R"({"name": "find", "type": "Part", "params": {"partsFrom": "auto"}})"}, R"("params": {})");
    EXPECT_THROW(loadGraphJson(onGuides), GraphError);
    const std::string saved = partedGraph({kAutoPartOnGuides}, R"("params": {})", {R"({"name": "open", "type": "Part", "version": 3, "params": {}})"});
    EXPECT_NO_THROW(loadGraphJson(saved));
    GraphEdit edit(saved);
    EXPECT_EQ(edit.outdatedNodes(), std::vector<std::string>{"open"});
    const nlohmann::json spec = nlohmann::json::parse(edit.nodeSpecJson("find"));
    EXPECT_FALSE(spec.value("outdated", true));
    EXPECT_EQ(spec["inputs"][0].value("type", std::string()), "Curves");
    EXPECT_FALSE(edit.upgradeNode("find"));
    EXPECT_EQ(edit.upgradeNodes(), std::vector<std::string>{"open"});
    const GraphDocument upgraded = loadGraphJson(edit.toJson());
    EXPECT_EQ(upgraded.graph.node(upgraded.nodesByName.at("find")).nodeVersion(), 3);
    EXPECT_EQ(upgraded.graph.node(upgraded.nodesByName.at("open")).nodeVersion(), 4);
}

TEST(Parts, AVersion3InterpolateFindingItsOwnPartsKeepsItsResult) {
    // Interpolate 4 retires partsFrom (an auto Part before it finds them): a groom saved with a
    // version 3 Interpolate finding its own parts evaluates as it did, to the bit, and still shows it.
    Scene scene;
    const std::string saved = partedGraph({}, R"("version": 3, "params": {"neighbors": 6, "partsFrom": "auto"})");
    const StrandsPtr strands = evaluateGraph(scene, saved);
    if constexpr (test::kRecordedMath) EXPECT_EQ(strands->contentHash(), 0xe8f96d3370006fa4ull);
    const GraphDocument doc = loadGraphJson(saved);
    EXPECT_EQ(doc.graph.node(doc.nodesByName.at("interpolate")).nodeVersion(), 3);
    // Shown on the saved node, not on a new one (param_conditions.h paramInVersion).
    const nlohmann::json specs = nlohmann::json::parse(operatorSpecsJson());
    bool seen = false;
    for (const auto& op : specs) {
        if (op.value("type", std::string()) != "Interpolate") continue;
        seen = true;
        EXPECT_EQ(op["version"], 4);
        for (const auto& spec : op["params"]) {
            if (spec["name"] != "partsFrom") continue;
            EXPECT_TRUE(paramInVersion(spec, 3));
            EXPECT_FALSE(paramInVersion(spec, 4));
        }
    }
    EXPECT_TRUE(seen);
}

TEST(Parts, TheSessionShowsTheLinesAnAutoPartFound) {
    // Every host draws ViewResult::foundParts with the painted parts (DisplayItemId::Parts).
    Scene scene;
    GroomData d;
    d.scalp = scene.plane;
    d.guides = scene.guides;
    d.graphJson = partedGraph({kAutoPartOnGuides}, R"("params": {"neighbors": 6})");
    GroomSession session(d);
    ViewRequest request;
    const ViewResult& view = session.evaluate(request);
    EXPECT_FALSE(view.parts);
    ASSERT_TRUE(view.foundParts);
    ASSERT_EQ(view.foundParts->lines().size(), 1u);
    for (const Vec3f& p : view.foundParts->lines()[0]) EXPECT_NEAR(p.x, 0.5f, 0.05f);
    DisplayInputs in = DisplayInputs::fromView(view);
    DisplaySettings settings;
    DisplayBuilder builder;
    const DisplayFrame& frame = builder.update(in, settings);
    EXPECT_TRUE(frame.item(DisplayItemId::Parts).shown);
    ASSERT_TRUE(frame.item(DisplayItemId::Parts).geometry);
    EXPECT_FALSE(frame.item(DisplayItemId::Parts).geometry->positions.empty());
    // Viewed before the Part: nothing found shows.
    request.viewNode = "scatter";
    EXPECT_FALSE(session.evaluate(request).foundParts);
}

TEST(Parts, PartOperatorOpensTheGap) {
    const auto plane = test::makePlane(8);
    auto strands = std::make_shared<StrandSet>();
    StrandId id = 1;
    for (float x = 0.05f; x < 1.0f; x += 0.1f) {
        const SurfacePoint sp = plane->closestPoint({x, 0, 0.5f});
        strands->addStrand(id++, test::straightCurve(sp.position, {0, 1, 0}, 6), {}, sp.root);
    }
    ExternalInputs ext;
    ext.set("scalp", MeshPtr(plane), plane->contentHash());
    const auto lines = std::make_shared<const PartLines>(middlePart(*plane), *plane);
    ext.set("parts", PartsPtr(lines), lines->contentHash());
    EvalContext ctx;
    ctx.externals = &ext;
    auto part = OperatorRegistry::instance().create(op::kPart);
    part->params().set("width", 0.2);
    const StrandsPtr out = valueAs<StrandsPtr>(part->evaluate(ctx, {StrandsPtr(strands)}));
    for (std::size_t i = 0; i < out->strandCount(); ++i) {
        const float x = out->strandPoints(i)[0].x;
        const float lean = out->strandPoints(i)[6].x - x;
        // Strongly beside the part, fading toward the edge of its width.
        if (x > 0.4f && x < 0.5f) EXPECT_LT(lean, -0.15f) << x;
        if (x > 0.5f && x < 0.6f) EXPECT_GT(lean, 0.15f) << x;
        if (x > 0.3f && x < 0.4f) EXPECT_LT(lean, 0.0f) << x;
        if (x > 0.6f && x < 0.7f) EXPECT_GT(lean, 0.0f) << x;
        if (x < 0.3f || x > 0.7f) EXPECT_FLOAT_EQ(lean, 0.0f) << x;  // beyond the width
        const float len = (out->strandPoints(i)[6] - out->strandPoints(i)[0]).length();
        EXPECT_GT(len, 0.5f);  // lengths kept: a bent strand's chord is shorter, not longer
    }
    // No parts: unchanged.
    ExternalInputs none;
    none.set("scalp", MeshPtr(plane), plane->contentHash());
    ctx.externals = &none;
    EXPECT_EQ(valueAs<StrandsPtr>(part->evaluate(ctx, {StrandsPtr(strands)}))->positions(), strands->positions());
}

TEST(Parts, TravelInGroomFiles) {
    GroomFile file;
    const auto plane = test::makePlane(8);
    file.data.scalp = plane;
    file.data.partsJson = middlePart(*plane).toJson();
    const GroomFile back = groomFileFromJson(groomFileToJson(file));
    EXPECT_EQ(PartSet::fromJson(back.data.partsJson).contentHash(), middlePart(*plane).contentHash());
}

TEST(Parts, AddAStrokeWithUniqueNames) {
    const auto head = test::makeSphere(24, 48, 1.0f);
    PartSet set;
    std::vector<Vec3f> stroke;
    for (int i = 0; i <= 300; ++i) {
        const float a = -0.6f + 1.2f * i / 300.0f;
        stroke.push_back(Vec3f{0.0f, std::cos(a), std::sin(a)} * 1.02f);  // just off the surface
    }
    EXPECT_EQ(set.add("crown", stroke, *head), "crown");
    EXPECT_EQ(set.add("crown", stroke, *head), "crown1");
    EXPECT_EQ(set.parts[0].points.size(), 64u);  // resampled evenly
    for (const StrandRoot& r : set.parts[0].points) EXPECT_NEAR(head->position(r).length(), 1.0f, 0.01f);
    EXPECT_THROW(set.add("x", {stroke[0]}, *head), std::invalid_argument);
}

// ---------------------------------------------------------------------------
// The shaping brushes on part lines (applyBrushStampToParts / StrokeToParts)

BrushSettings partBrush(BrushMode mode, float radius, float strength = 1.0f) {
    BrushSettings b;
    b.mode = mode;
    b.radius = radius;
    b.strength = strength;
    return b;
}

// A part along x = `x` with five points, z = 0 .. 1; the middle point pushed to x + `kink`.
PartSet linePart(const ScalpMesh& plane, float x, float kink = 0.0f, const std::string& name = "middle") {
    PartSet set;
    set.parts.push_back(PartSet::fromPoints(
        name, {{x, 0, 0}, {x, 0, 0.25f}, {x + kink, 0, 0.5f}, {x, 0, 0.75f}, {x, 0, 1.0f}}, plane));
    return set;
}

Vec3f partPoint(const PartSet& set, const ScalpMesh& scalp, std::size_t part, std::size_t i) {
    return scalp.position(set.parts[part].points[i]);
}

TEST(PartBrush, CombSlidesTheTouchedPointsAlongTheScalp) {
    const auto plane = test::makePlane(8);
    PartSet set = linePart(*plane, 0.5f);
    EXPECT_EQ(applyBrushStrokeToParts(set, *plane, partBrush(BrushMode::Comb, 0.2f), {{0.5f, 0, 0.5f}, {0.6f, 0, 0.5f}}), 1u);
    ASSERT_EQ(set.parts.size(), 1u);
    EXPECT_EQ(set.parts[0].name, "middle");
    EXPECT_EQ(set.parts[0].points.size(), 5u);
    EXPECT_NEAR(partPoint(set, *plane, 0, 2).x, 0.6f, 1e-3f);  // rode along with the stroke
    EXPECT_NEAR(partPoint(set, *plane, 0, 2).y, 0.0f, 1e-6f);  // still on the scalp
    EXPECT_NEAR(partPoint(set, *plane, 0, 0).x, 0.5f, 1e-5f);  // out of reach: unchanged
    EXPECT_NEAR(partPoint(set, *plane, 0, 4).x, 0.5f, 1e-5f);
    EXPECT_EQ(applyBrushStampToParts(set, *plane, partBrush(BrushMode::Comb, 0.2f), {0.6f, 0, 0.5f}, {}), 0u);  // no drag
}

TEST(PartBrush, SmoothAndStraightenRelaxAKink) {
    const auto plane = test::makePlane(8);
    PartSet smoothed = linePart(*plane, 0.5f, 0.1f);
    EXPECT_EQ(applyBrushStampToParts(smoothed, *plane, partBrush(BrushMode::Smooth, 0.05f), {0.6f, 0, 0.5f}, {}), 1u);
    EXPECT_NEAR(partPoint(smoothed, *plane, 0, 2).x, 0.55f, 1e-3f);  // half way to its neighbours' midpoint
    EXPECT_NEAR(partPoint(smoothed, *plane, 0, 2).z, 0.5f, 1e-3f);
    PartSet straightened = linePart(*plane, 0.5f, 0.1f);
    EXPECT_EQ(applyBrushStampToParts(straightened, *plane, partBrush(BrushMode::Straighten, 0.05f), {0.6f, 0, 0.5f}, {}), 1u);
    EXPECT_NEAR(partPoint(straightened, *plane, 0, 2).x, 0.55f, 1e-3f);  // half way to the chord
    // The ends never move.
    for (const PartSet* s : {&smoothed, &straightened}) {
        EXPECT_NEAR(partPoint(*s, *plane, 0, 0).z, 0.0f, 1e-5f);
        EXPECT_NEAR(partPoint(*s, *plane, 0, 4).z, 1.0f, 1e-5f);
    }
}

TEST(PartBrush, AttractPullsPointsToTheCenter) {
    const auto plane = test::makePlane(8);
    PartSet set = linePart(*plane, 0.5f);
    EXPECT_EQ(applyBrushStampToParts(set, *plane, partBrush(BrushMode::Attract, 0.3f), {0.7f, 0, 0.5f}, {}), 1u);
    const float w = (1.0f - 4.0f / 9.0f) * (1.0f - 4.0f / 9.0f);  // falloff at 2/3 of the radius
    EXPECT_NEAR(partPoint(set, *plane, 0, 2).x, 0.5f + 0.2f * 0.1f * w, 1e-4f);
    PartSet pushed = linePart(*plane, 0.5f);
    applyBrushStampToParts(pushed, *plane, partBrush(BrushMode::Attract, 0.3f, -1.0f), {0.7f, 0, 0.5f}, {});
    EXPECT_LT(partPoint(pushed, *plane, 0, 2).x, 0.5f - 0.005f);
}

TEST(PartBrush, CutSplitsAPartWhereTheBrushTouchesIt) {
    const auto plane = test::makePlane(8);
    PartSet set = linePart(*plane, 0.5f);
    set.parts.push_back(PartSet::fromPoints("middle1", {{0.9f, 0, 0}, {0.9f, 0, 1}}, *plane));  // the next name is taken
    EXPECT_EQ(applyBrushStampToParts(set, *plane, partBrush(BrushMode::Cut, 0.1f), {0.5f, 0, 0.5f}, {}), 1u);
    ASSERT_EQ(set.parts.size(), 3u);
    EXPECT_EQ(set.parts[0].name, "middle");
    EXPECT_EQ(set.parts[0].points.size(), 2u);
    EXPECT_NEAR(partPoint(set, *plane, 0, 1).z, 0.25f, 1e-5f);
    EXPECT_EQ(set.parts[1].name, "middle2");
    EXPECT_EQ(set.parts[1].points.size(), 2u);
    EXPECT_NEAR(partPoint(set, *plane, 1, 0).z, 0.75f, 1e-5f);
    EXPECT_EQ(set.parts[2].name, "middle1");
    // Cutting an end just shortens; cutting all but one point removes the part.
    PartSet end = linePart(*plane, 0.5f);
    EXPECT_EQ(applyBrushStampToParts(end, *plane, partBrush(BrushMode::Cut, 0.1f), {0.5f, 0, 1.0f}, {}), 1u);
    ASSERT_EQ(end.parts.size(), 1u);
    EXPECT_EQ(end.parts[0].points.size(), 4u);
    PartSet gone = linePart(*plane, 0.5f);
    EXPECT_GE(applyBrushStrokeToParts(gone, *plane, partBrush(BrushMode::Cut, 0.2f), {{0.5f, 0, 0.0f}, {0.5f, 0, 0.8f}}), 1u);
    EXPECT_TRUE(gone.parts.empty());
}

TEST(PartBrush, EraseRemovesPartsUnderTheBrush) {
    const auto plane = test::makePlane(8);
    PartSet set = linePart(*plane, 0.3f, 0.0f, "left");
    set.parts.push_back(linePart(*plane, 0.7f, 0.0f, "right").parts[0]);
    EXPECT_EQ(applyBrushStrokeToParts(set, *plane, partBrush(BrushMode::Erase, 0.15f), {{0.3f, 0, 0.4f}, {0.3f, 0, 0.6f}}), 1u);
    ASSERT_EQ(set.parts.size(), 1u);
    EXPECT_EQ(set.parts[0].name, "right");
    // Too far, or too weak a brush: nothing goes.
    EXPECT_EQ(applyBrushStampToParts(set, *plane, partBrush(BrushMode::Erase, 0.1f), {0.5f, 0, 0.5f}, {}), 0u);
    EXPECT_EQ(applyBrushStampToParts(set, *plane, partBrush(BrushMode::Erase, 0.1f, 0.2f), {0.7f, 0, 0.5f}, {}), 0u);
    EXPECT_EQ(set.parts.size(), 1u);
}

TEST(PartBrush, SymmetryMirrorsTheStamp) {
    const auto plane = test::makePlane(8);
    PartSet set = linePart(*plane, 0.3f, 0.0f, "left");
    set.parts.push_back(linePart(*plane, 0.7f, 0.0f, "right").parts[0]);
    BrushSettings b = partBrush(BrushMode::Comb, 0.15f);
    b.mirrorAxis = 0;
    b.mirrorCenter = 0.5f;
    EXPECT_EQ(applyBrushStrokeToParts(set, *plane, b, {{0.3f, 0, 0.5f}, {0.4f, 0, 0.5f}}), 2u);
    EXPECT_NEAR(partPoint(set, *plane, 0, 2).x, 0.4f, 1e-3f);
    EXPECT_NEAR(partPoint(set, *plane, 1, 2).x, 0.6f, 1e-3f);  // its mirror image, the other way
    // A part on the seam changes once: pulled toward the center from either side, the same.
    PartSet seam = linePart(*plane, 0.5f);
    b.mode = BrushMode::Attract;
    b.radius = 0.3f;
    EXPECT_EQ(applyBrushStampToParts(seam, *plane, b, {0.5f, 0, 0.7f}, {}), 1u);
    PartSet plain = linePart(*plane, 0.5f);
    applyBrushStampToParts(plain, *plane, partBrush(BrushMode::Attract, 0.3f), {0.5f, 0, 0.7f}, {});
    EXPECT_EQ(seam.contentHash(), plain.contentHash());
}

TEST(PartBrush, OtherBrushesLeavePartsAlone) {
    const auto plane = test::makePlane(8);
    PartSet set = linePart(*plane, 0.5f);
    const std::uint64_t before = set.contentHash();
    for (const BrushMode mode : {BrushMode::Twist, BrushMode::Length, BrushMode::Lift,
                                 BrushMode::ShapeTube, BrushMode::Attribute, BrushMode::Slide}) {
        EXPECT_EQ(applyBrushStrokeToParts(set, *plane, partBrush(mode, 0.3f), {{0.4f, 0, 0.5f}, {0.6f, 0, 0.5f}}), 0u)
            << brushModeName(mode);
    }
    EXPECT_EQ(set.contentHash(), before);
}

// ---------------------------------------------------------------------------
// Auto parts, found where the hair splits (findAutoParts, Part's partsFrom auto)

// A sphere of `radius` welded at its seam and poles, the poles on the x axis: with an even
// `rings`, a ring of vertices lies on x = 0 (a symmetric head's center loop).
std::shared_ptr<const ScalpMesh> weldedSphere(int rings, int segments, float radius) {
    std::vector<Vec3f> points{{-radius, 0, 0}};
    for (int r = 1; r < rings; ++r) {
        const float theta = 3.14159265f * static_cast<float>(r) / rings;
        for (int s = 0; s < segments; ++s) {
            const float phi = 6.2831853f * static_cast<float>(s) / segments;
            points.emplace_back(-radius * std::cos(theta), radius * std::sin(theta) * std::cos(phi),
                                radius * std::sin(theta) * std::sin(phi));
        }
    }
    points.emplace_back(radius, 0.0f, 0.0f);
    const int last = static_cast<int>(points.size()) - 1;
    auto at = [segments](int r, int s) { return 1 + (r - 1) * segments + (s % segments); };
    std::vector<ScalpMesh::Triangle> tris;
    for (int s = 0; s < segments; ++s) {
        tris.push_back({0, at(1, s + 1), at(1, s)});
        tris.push_back({last, at(rings - 1, s), at(rings - 1, s + 1)});
        for (int r = 1; r + 1 < rings; ++r) {
            tris.push_back({at(r, s), at(r, s + 1), at(r + 1, s)});
            tris.push_back({at(r, s + 1), at(r + 1, s + 1), at(r + 1, s)});
        }
    }
    return std::make_shared<const ScalpMesh>(std::move(points), std::move(tris));
}

// Strands on the cap of a sphere of `scale` (y above 0.3 of it: a head's scalp), roots spread
// evenly (a Fibonacci spiral), each straight along comb(point on the unit sphere) laid on the
// surface and lifted a little, 0.3 of the radius long.
template <typename Comb>
std::shared_ptr<StrandSet> combedStrands(const ScalpMesh& sphere, float scale, const Comb& comb, int count = 6000) {
    auto s = std::make_shared<StrandSet>();
    StrandId id = 1;
    for (int i = 0; i < count; ++i) {
        const float y = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
        if (y < 0.3f) continue;
        const float r = std::sqrt(1.0f - y * y), a = 2.39996323f * static_cast<float>(i);
        const SurfacePoint sp = sphere.closestPoint(Vec3f(r * std::cos(a), y, r * std::sin(a)) * scale);
        const Vec3f n = sp.position.normalized();
        Vec3f d = comb(n);
        d = (d - n * n.dot(d)).normalized();
        s->addStrand(id++, test::straightCurve(sp.position, (d + n * 0.3f).normalized() * (0.3f * scale), 6), {}, sp.root);
    }
    return s;
}

// Combed apart at x = `x0`, sideways and a little back.
auto partedAt(float x0) {
    return [x0](const Vec3f& p) { return Vec3f(p.x < x0 ? -1.0f : 1.0f, 0.0f, 0.3f); };
}

std::vector<Vec3f> partPoints(const PartSet& set, const ScalpMesh& scalp, std::size_t part) {
    std::vector<Vec3f> out;
    for (const StrandRoot& r : set.parts[part].points) out.push_back(scalp.position(r));
    return out;
}

TEST(FlowParts, FindsTheLineTheHairIsCombedAwayFrom) {
    const auto head = weldedSphere(40, 80, 1.0f);
    const PartSet found = findAutoParts(*combedStrands(*head, 1.0f, partedAt(0.0f)), *head, 90.0f, 0.15f);
    ASSERT_EQ(found.parts.size(), 1u);
    EXPECT_EQ(found.parts[0].name, "auto1");
    const std::vector<Vec3f> line = partPoints(found, *head, 0);
    for (const Vec3f& p : line) {
        EXPECT_LT(std::abs(p.x), 0.04f) << p.x << " " << p.y << " " << p.z;  // on the center line
        EXPECT_GT(p.y, 0.15f);  // on the cap (rim at 0.3), or within R / 2 of its hair
    }
    // Front to back over the top (the cap's rim is at z = +-0.95).
    const auto [lo, hi] = std::minmax_element(line.begin(), line.end(), [](const Vec3f& a, const Vec3f& b) { return a.z < b.z; });
    EXPECT_LT(lo->z, -0.7f);
    EXPECT_GT(hi->z, 0.7f);
}

TEST(FlowParts, APartFoundInFewGuidesRunsBetweenThem) {
    // A few hundred guides (Interpolate's partsFrom auto finds parts in them): the field's zero,
    // smoothed over a few of their spacings, leans toward the side with more guides near it. The
    // part runs between the two sides' roots, every root near it on its own comb's side (but those
    // a fraction of a spacing from the parting, 0.07 to 0.14 here: either side will do), so no
    // strand blends a guide from across the parting.
    const auto head = weldedSphere(40, 80, 1.0f);
    for (const int count : {600, 1200, 2400}) {
        const auto guides = combedStrands(*head, 1.0f, partedAt(0.0f), count);
        const PartSet found = findAutoParts(*guides, *head, 90.0f, 0.15f);
        ASSERT_EQ(found.parts.size(), 1u) << count;
        const PartLines lines(found, *head);
        std::vector<PartLines::Side> left, right;
        for (std::size_t s = 0; s < guides->strandCount(); ++s) {
            const Vec3f p = guides->strandPoints(s)[0];
            if (std::abs(p.x) > 0.02f && std::abs(p.x) < 0.2f && p.y > 0.4f) (p.x < 0.0f ? left : right).push_back(lines.sideOf(p));
        }
        ASSERT_GT(left.size(), 5u);
        ASSERT_GT(right.size(), 5u);
        int wrong = 0;
        for (const auto& l : left) wrong += PartLines::separated(l, left[0]) ? 1 : 0;
        for (const auto& r : right) wrong += PartLines::separated(r, left[0]) ? 0 : 1;
        EXPECT_EQ(wrong, 0) << count << " guides: " << left.size() + right.size() << " near the part";
    }
}

TEST(FlowParts, SmoothnessEvensOutTheLines) {
    // A parting combed with a wiggle (in x, the part running along z over the top): the smoother,
    // the less the line found wiggles across; the default (0.25) the four passes it always made, and
    // the Part node's own param.
    const auto head = weldedSphere(40, 80, 1.0f);
    const auto strands = combedStrands(*head, 1.0f, [](const Vec3f& p) {
        return Vec3f(p.x < 0.08f * std::sin(9.0f * p.z) ? -1.0f : 1.0f, 0.0f, 0.3f);
    }, 1200);
    auto turning = [&](float smoothness) {
        const PartSet found = findAutoParts(*strands, *head, 90.0f, 0.15f, smoothness);
        EXPECT_EQ(found.parts.size(), 1u) << smoothness;
        if (found.parts.empty()) return 0.0f;
        const PartLines lines(found, *head);
        const auto& line = lines.lines()[0];
        float wiggle = 0.0f;  // (second differences across)
        for (std::size_t i = 1; i + 1 < line.size(); ++i) wiggle += std::abs(line[i - 1].x - 2.0f * line[i].x + line[i + 1].x);
        return wiggle;
    };
    const float rough = turning(0.0f), usual = turning(0.25f), smooth = turning(1.0f);
    EXPECT_GT(rough, usual);
    EXPECT_GT(usual, smooth);
    EXPECT_EQ(findAutoParts(*strands, *head, 90.0f, 0.15f).contentHash(), findAutoParts(*strands, *head, 90.0f, 0.15f, 0.25f).contentHash());
    EXPECT_NE(findAutoParts(*strands, *head, 90.0f, 0.15f, 0.3f).contentHash(), findAutoParts(*strands, *head, 90.0f, 0.15f).contentHash())
        << "a share of a pass counts";
    auto part = OperatorRegistry::instance().create(op::kPart);
    EXPECT_DOUBLE_EQ(part->params().getDouble("smoothness"), 0.25);
}

TEST(FlowParts, HairCombedOneWayOrGatheredHasNoPart) {
    const auto head = weldedSphere(40, 80, 1.0f);
    auto none = [&](const auto& comb) { return findAutoParts(*combedStrands(*head, 1.0f, comb), *head, 90.0f, 0.15f).parts.size(); };
    EXPECT_EQ(none([](const Vec3f&) { return Vec3f(1.0f, 0.0f, 0.3f); }), 0u);  // all one way
    EXPECT_EQ(none([](const Vec3f& p) { return Vec3f(p.x < 0.0f ? 1.0f : -1.0f, 0.0f, 0.3f); }), 0u);  // meeting at a line
    // A soft split (62 degrees between the sides, back over the head and a little apart, all along
    // the line) is a part only below that splitAngle.
    auto soft = [](const Vec3f& n) {
        const Vec3f across = (Vec3f(1, 0, 0) - n * n.x).normalized(), back = (Vec3f(0, 0, 1) - n * n.z).normalized();
        return across * (n.x < 0.0f ? -0.6f : 0.6f) + back;
    };
    EXPECT_EQ(none(soft), 0u);
    EXPECT_EQ(findAutoParts(*combedStrands(*head, 1.0f, soft), *head, 45.0f, 0.15f).parts.size(), 1u);
}

TEST(FlowParts, AWhorlIsNoPartAndACrownEndsOne) {
    const auto head = weldedSphere(40, 80, 1.0f);
    const Vec3f crown(0.0f, 0.8f, 0.6f);  // up and back
    auto whorl = [crown](const Vec3f& p) {
        const Vec3f out = p - crown, around = crown.cross(out);
        return out.normalized() * std::cos(1.22f) + around.normalized() * std::sin(1.22f);  // spiralling out at 70 degrees
    };
    EXPECT_TRUE(findAutoParts(*combedStrands(*head, 1.0f, whorl), *head, 90.0f, 0.15f).empty());
    // A center part in front running into the whorl: one part, from the front to near the crown.
    auto crowned = [&](const Vec3f& p) {
        const float w = std::clamp(((p - crown).length() - 0.25f) / 0.3f, 0.0f, 1.0f);  // the whorl's within 0.25
        const Vec3f parted = p.z < crown.z ? Vec3f(p.x < 0.0f ? -1.0f : 1.0f, 0.0f, 0.3f) : Vec3f(0.0f, 0.0f, 1.0f);
        return whorl(p).normalized() * (1.0f - w) + parted.normalized() * w;
    };
    const PartSet found = findAutoParts(*combedStrands(*head, 1.0f, crowned), *head, 90.0f, 0.15f);
    ASSERT_EQ(found.parts.size(), 1u);
    for (const Vec3f& p : partPoints(found, *head, 0)) {
        EXPECT_LT(p.z, crown.z);  // in front of the crown
        if ((p - crown).length() > 0.55f) EXPECT_LT(std::abs(p.x), 0.06f);  // on the center line, curling into the whorl
    }
}

TEST(FlowParts, ScaleInvariantAndDeterministic) {
    const auto head = weldedSphere(40, 80, 1.0f);
    const auto big = weldedSphere(40, 80, 100.0f);
    auto side = partedAt(-0.35f);  // a side part
    const PartSet found = findAutoParts(*combedStrands(*head, 1.0f, side), *head, 90.0f, 0.15f);
    const PartSet again = findAutoParts(*combedStrands(*head, 1.0f, side), *head, 90.0f, 0.15f);
    const PartSet scaled = findAutoParts(*combedStrands(*big, 100.0f, side), *big, 90.0f, 0.15f);
    ASSERT_EQ(found.parts.size(), 1u);
    EXPECT_EQ(again.contentHash(), found.contentHash());
    ASSERT_EQ(scaled.parts.size(), 1u);
    const auto a = partPoints(found, *head, 0), b = partPoints(scaled, *big, 0);
    ASSERT_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i) EXPECT_LT((a[i] * 100.0f - b[i]).length(), 0.1f) << i;
    for (const Vec3f& p : a) EXPECT_NEAR(p.x, -0.35f, 0.05f);
}

// The farthest a point of `b` is from the polyline `a`.
float farthestFrom(const std::vector<Vec3f>& a, const std::vector<Vec3f>& b) {
    float worst = 0.0f;
    for (const Vec3f& q : b) {
        float best = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i + 1 < a.size(); ++i) {
            const Vec3f ab = a[i + 1] - a[i];
            const float t = std::clamp((q - a[i]).dot(ab) / std::max(ab.dot(ab), 1e-12f), 0.0f, 1.0f);
            best = std::min(best, (q - (a[i] + ab * t)).length());
        }
        worst = std::max(worst, best);
    }
    return worst;
}

TEST(FlowParts, ASmallNudgeMovesThePartALittle) {
    const auto head = weldedSphere(40, 80, 1.0f);
    const auto strands = combedStrands(*head, 1.0f, partedAt(0.0f));
    const PartSet before = findAutoParts(*strands, *head, 90.0f, 0.15f);
    ASSERT_EQ(before.parts.size(), 1u);
    const auto line = partPoints(before, *head, 0);
    // The split combed 0.02 to the side: the part follows, about as far, all along.
    const PartSet moved = findAutoParts(*combedStrands(*head, 1.0f, partedAt(0.02f)), *head, 90.0f, 0.15f);
    ASSERT_EQ(moved.parts.size(), 1u);
    const auto shifted = partPoints(moved, *head, 0);
    float meanX = 0.0f;
    for (const Vec3f& p : shifted) meanX += p.x / static_cast<float>(shifted.size());
    float meanBefore = 0.0f;
    for (const Vec3f& p : line) meanBefore += p.x / static_cast<float>(line.size());
    EXPECT_NEAR(meanX - meanBefore, 0.02f, 0.012f);
    // A few strands at the part turned the other way: the part barely moves (no pop).
    auto nudged = std::make_shared<StrandSet>(*strands);
    int turned = 0;
    for (std::size_t s = 0; s < nudged->strandCount() && turned < 3; ++s) {
        Vec3f* p = nudged->strandPoints(s);
        if (p[0].x > 0.0f && p[0].x < 0.03f && std::abs(p[0].z) < 0.3f) {
            for (std::size_t i = 1; i < nudged->strandPointCount(s); ++i) p[i].x = p[0].x - (p[i].x - p[0].x);
            ++turned;
        }
    }
    ASSERT_EQ(turned, 3);
    const PartSet after = findAutoParts(*nudged, *head, 90.0f, 0.15f);
    ASSERT_EQ(after.parts.size(), 1u);
    EXPECT_LT(farthestFrom(line, partPoints(after, *head, 0)), 0.02f);
}

TEST(FlowParts, HairCombedApartAlongItsLengthSplitsWithTheWholeLength) {
    // Strands leaving a plane together (each first segment the same, straight up and a little to
    // +z) and combed apart further along (left of x 0.5 to -x, right to +x): their first segments
    // show no split, their whole lengths one along x 0.5. Gathered at the vertices or the roots.
    const auto plane = test::makePlane(8);
    StrandSet strands;
    std::uint64_t id = 1;
    for (float x = 0.02f; x < 1.0f; x += 0.04f) {
        for (float z = 0.02f; z < 1.0f; z += 0.04f) {
            const float away = x < 0.5f ? -1.0f : 1.0f;
            std::vector<Vec3f> points{{x, 0.0f, z}, {x, 0.1f, z + 0.02f}};
            for (int k = 1; k <= 6; ++k) points.push_back({x + away * 0.08f * static_cast<float>(k), 0.1f + 0.02f * static_cast<float>(k), z + 0.02f});
            strands.addStrand(id++, points, {}, plane->closestPoint(points[0]).root);
        }
    }
    for (const bool atRoots : {false, true}) {
        SCOPED_TRACE(atRoots);
        EXPECT_TRUE(findAutoParts(strands, *plane, 90.0f, 0.15f, 0.25f, atRoots, false).empty());
        const PartSet whole = findAutoParts(strands, *plane, 90.0f, 0.15f, 0.25f, atRoots, true);
        ASSERT_EQ(whole.parts.size(), 1u);
        const PartLines lines(whole, *plane);
        for (const Vec3f& q : lines.lines()[0]) EXPECT_NEAR(q.x, 0.5f, 0.05f);
    }
}

TEST(FlowParts, PartNodeOpensFlowPartsAsPaintedOnes) {
    const auto head = weldedSphere(40, 80, 1.0f);
    const auto strands = combedStrands(*head, 1.0f, partedAt(0.0f));
    ExternalInputs ext;
    ext.set("scalp", MeshPtr(head), head->contentHash());
    EvalContext ctx;
    ctx.externals = &ext;
    auto part = OperatorRegistry::instance().create(op::kPart);
    part->params().set("width", 0.2);
    EXPECT_EQ(part->params().getString("partsFrom"), "painted");
    EXPECT_EQ(part->externalInputs(), (std::vector<std::string>{"scalp", "parts"}));
    // Painted, with nothing drawn: the strands pass through.
    EXPECT_EQ(valueAs<StrandsPtr>(part->evaluate(ctx, {StrandsPtr(strands)}))->positions(), strands->positions());
    part->params().set("partsFrom", std::string("auto"));
    // (Part 4 also takes the lines the graph found first; with none, it finds them here.)
    EXPECT_EQ(part->externalInputs(), (std::vector<std::string>{"scalp", "foundParts"}));
    const StrandsPtr out = valueAs<StrandsPtr>(part->evaluate(ctx, {StrandsPtr(strands)}));
    // The same as the found parts painted: one push, one implementation (a Part 4 gathers the flow
    // at the roots, along each strand's whole length).
    const PartSet found = findAutoParts(*strands, *head, 90.0f, 0.15f, 0.25f, true, true);
    ASSERT_EQ(found.parts.size(), 1u);
    const auto lines = std::make_shared<const PartLines>(found, *head);
    ext.set("parts", PartsPtr(lines), lines->contentHash());
    auto painted = OperatorRegistry::instance().create(op::kPart);
    painted->params().set("width", 0.2);
    EXPECT_EQ(valueAs<StrandsPtr>(painted->evaluate(ctx, {StrandsPtr(strands)}))->positions(), out->positions());
    EXPECT_EQ(valueAs<StrandsPtr>(part->evaluate(ctx, {StrandsPtr(strands)}))->positions(), out->positions());  // painted ignored
    // Strands by the part were turned, ones far from it not.
    std::size_t turned = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const Vec3f root = out->strandPoints(s)[0];
        const bool moved = out->strandPoints(s)[6] != strands->strandPoints(s)[6];
        if (std::abs(root.x) > 0.25f) EXPECT_FALSE(moved) << root.x;
        turned += std::abs(root.x) < 0.1f && moved ? 1 : 0;
    }
    EXPECT_GT(turned, 50u);
    // What a host draws for the node: the same lines.
    const PartsPtr drawn = partLinesFor(part->params(), *strands, *head, nullptr, part->nodeVersion());
    ASSERT_TRUE(drawn);
    EXPECT_EQ(drawn->contentHash(), lines->contentHash());
}

}  // namespace
}  // namespace groomlab
