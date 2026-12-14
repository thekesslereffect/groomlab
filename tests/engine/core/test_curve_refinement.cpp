// SPDX-License-Identifier: Apache-2.0
// The points every curves writer adds where a strand turns sharply (export_view.h
// planCurveRefinement): a coil of a few points a turn comes out round, straight and gently curving
// strands are written as they are, and an export keeps the first frame's split on every frame.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "groomlab/export_view.h"
#include "groomlab/usd_writer.h"

namespace groomlab {
namespace {

namespace fs = std::filesystem;

constexpr float kPi = 3.14159265358979f;

// A coil about the Y axis: `perTurn` points a turn, `turns` turns, `pitch` rise a turn.
std::vector<Vec3f> coil(int perTurn, int turns, float radius, float pitch, float phase = 0.0f) {
    std::vector<Vec3f> points;
    for (int k = 0; k <= perTurn * turns; ++k) {
        const float a = 2.0f * kPi * static_cast<float>(k) / static_cast<float>(perTurn) + phase;
        points.push_back({radius * std::cos(a), pitch * static_cast<float>(k) / static_cast<float>(perTurn), radius * std::sin(a)});
    }
    return points;
}

float turnDegrees(const Vec3f& a, const Vec3f& b, const Vec3f& c) {
    const Vec3f in = b - a, out = c - b;
    const float cosine = std::clamp(in.dot(out) / (in.length() * out.length()), -1.0f, 1.0f);
    return std::acos(cosine) * 180.0f / kPi;
}

float sharpestTurn(const StrandSet& s) {
    float most = 0.0f;
    for (std::size_t strand = 0; strand < s.strandCount(); ++strand) {
        const Vec3f* p = s.strandPoints(strand);
        for (std::size_t k = 1; k + 1 < s.strandPointCount(strand); ++k) most = std::max(most, turnDegrees(p[k - 1], p[k], p[k + 1]));
    }
    return most;
}

TEST(CurveRefinement, ACoilOfThreePointsATurnComesOutRound) {
    const int turns = 4;
    const float radius = 1.0f;
    StrandSet strands;
    const std::vector<Vec3f> points = coil(3, turns, radius, 0.3f);
    strands.addStrand(7, points);
    EXPECT_GT(sharpestTurn(strands), 110.0f) << "a triangle a turn";

    const CurveRefinement plan = planCurveRefinement(strands);
    ASSERT_FALSE(plan.empty());
    const StrandSet refined = refineCurves(strands, plan);
    ASSERT_TRUE(refined.validate());
    ASSERT_EQ(refined.strandCount(), 1u);
    const std::size_t n = refined.strandPointCount(0);
    EXPECT_EQ(n, plan.pointCount());
    EXPECT_GE(static_cast<float>(n - 1) / turns, 12.0f) << "12 points a turn or more";
    EXPECT_LE(n - points.size(), (points.size() - 1) * static_cast<std::size_t>(kMaxRefinePoints));

    // The strand's own points stay exactly where they are, in order; every new one lies on the coil
    // (its distance from the axis is the radius), and the curve turns no more than about the limit.
    const Vec3f* p = refined.strandPoints(0);
    std::size_t at = 0;
    for (std::size_t k = 0; k < points.size(); ++k) {
        EXPECT_EQ(p[at], points[k]) << "point " << k;
        at += 1 + (k + 1 < points.size() ? plan.added[k] : 0);
    }
    EXPECT_EQ(at, n);
    // It rises all along; an end segment follows the one circle there is, whose plane tilts with the
    // rise, so it dips a little (a seventh of its rise here) below its end point.
    for (std::size_t i = 0; i < n; ++i) {
        EXPECT_NEAR(std::hypot(p[i].x, p[i].z), radius, 0.02f * radius) << "point " << i << " is off the coil";
        if (i > 0) EXPECT_GE(p[i].y, p[i - 1].y - 0.02f * radius) << "the coil rises all along at " << i;
    }
    EXPECT_LT(sharpestTurn(refined), 30.0f);
}

TEST(CurveRefinement, StraightAndGentlyCurvedStrandsKeepTheirPoints) {
    StrandSet strands;
    strands.addStrand(1, {{0, 0, 0}, {0, 1, 0}, {0, 2, 0}, {0, 3, 0}});  // straight
    std::vector<Vec3f> wave;  // a gentle wave: a turn of about 13 degrees at most
    for (int k = 0; k < 20; ++k) {
        wave.push_back({0.1f * std::sin(2.0f * kPi * 1.5f * static_cast<float>(k) / 19.0f), 2.0f * static_cast<float>(k) / 19.0f, 1.0f});
    }
    strands.addStrand(2, wave);
    strands.addStrand(3, {{2, 0, 0}, {3, 1, 0}});  // one segment: it never turns
    strands.addStrand(4, {{4, 0, 0}});
    EXPECT_LT(sharpestTurn(strands), kDefaultRefineAngle);

    const CurveRefinement plan = planCurveRefinement(strands);
    EXPECT_TRUE(plan.empty());
    EXPECT_TRUE(plan.fits(strands));
    CurveRefiner refiner;
    StrandSet held;
    EXPECT_EQ(&refiner.apply(strands, held), &strands) << "written as they are, no copy";
    EXPECT_TRUE(held.empty());

    // A coil beside them: only its segments get points; the others' stay as they were.
    StrandSet mixed = strands;
    mixed.addStrand(5, coil(3, 2, 1.0f, 0.3f));
    const CurveRefinement some = planCurveRefinement(mixed);
    ASSERT_FALSE(some.empty());
    const StrandSet refined = refineCurves(mixed, some);
    for (std::size_t s = 0; s + 1 < mixed.strandCount(); ++s) {
        ASSERT_EQ(refined.strandPointCount(s), mixed.strandPointCount(s));
        for (std::size_t k = 0; k < mixed.strandPointCount(s); ++k) EXPECT_EQ(refined.strandPoints(s)[k], mixed.strandPoints(s)[k]);
    }
    EXPECT_GT(refined.strandPointCount(4), mixed.strandPointCount(4));
}

TEST(CurveRefinement, OffAndLimitsAndUnfinitePoints) {
    StrandSet strands;
    strands.addStrand(1, coil(3, 2, 1.0f, 0.3f));
    EXPECT_TRUE(planCurveRefinement(strands, 0.0f).empty()) << "0: off";
    EXPECT_TRUE(planCurveRefinement(strands, -5.0f).empty());
    EXPECT_TRUE(planCurveRefinement(strands, 180.0f).empty());
    CurveRefiner off(0.0f);
    StrandSet held;
    EXPECT_EQ(&off.apply(strands, held), &strands);

    // A larger limit adds fewer points; a hairpin zigzag gets kMaxRefinePoints a segment at most.
    const std::size_t at25 = planCurveRefinement(strands, 25.0f).pointCount();
    const std::size_t at60 = planCurveRefinement(strands, 60.0f).pointCount();
    EXPECT_GT(at25, at60);
    EXPECT_GT(at60, strands.pointCount());
    StrandSet zigzag;
    zigzag.addStrand(1, {{0, 0, 0}, {1, 0.05f, 0}, {0, 0.1f, 0}, {1, 0.15f, 0}, {0, 0.2f, 0}});
    const CurveRefinement sharp = planCurveRefinement(zigzag, 5.0f);
    ASSERT_FALSE(sharp.empty());
    for (const std::uint8_t a : sharp.added) EXPECT_LE(a, kMaxRefinePoints);
    EXPECT_EQ(sharp.pointCount(), zigzag.pointCount() + 4u * static_cast<std::size_t>(kMaxRefinePoints));

    // A strand with a point that is not a number gets none (it writes as it was).
    StrandSet broken;
    std::vector<Vec3f> points = coil(3, 2, 1.0f, 0.3f);
    points[3].x = std::numeric_limits<float>::quiet_NaN();
    broken.addStrand(1, points);
    EXPECT_TRUE(planCurveRefinement(broken).empty());
}

TEST(CurveRefinement, ChannelsFollowLinearlyAndStrandDataStays) {
    StrandSet strands;
    const std::vector<Vec3f> points = coil(3, 2, 1.0f, 0.3f);
    std::vector<float> widths;
    for (std::size_t k = 0; k < points.size(); ++k) widths.push_back(0.1f + 0.01f * static_cast<float>(k));
    StrandRoot root;
    root.face = 3;
    root.u = 0.25f;
    root.v = 0.5f;
    strands.addStrand(42, points, widths, root);
    std::vector<float>& wet = strands.addPointChannel("wetness", 0.0f);
    for (std::size_t k = 0; k < wet.size(); ++k) wet[k] = static_cast<float>(k);
    strands.addStrandChannel("clumpId", -1.0f)[0] = 5.0f;
    strands.addPointChannel("short", 2.0f).resize(3);  // the wrong size: its default all along

    const CurveRefinement plan = planCurveRefinement(strands);
    ASSERT_FALSE(plan.empty());
    const StrandSet refined = refineCurves(strands, plan);
    ASSERT_TRUE(refined.validate());
    EXPECT_EQ(refined.ids(), strands.ids());
    EXPECT_EQ(refined.roots()[0].face, 3);
    EXPECT_FLOAT_EQ(refined.roots()[0].u, 0.25f);
    ASSERT_NE(refined.strandChannel("clumpId"), nullptr);
    EXPECT_EQ(*refined.strandChannel("clumpId"), std::vector<float>{5.0f});
    const std::vector<float>& outWet = *refined.pointChannel("wetness");
    const std::vector<float>& outWidths = refined.widths();
    ASSERT_EQ(outWet.size(), refined.pointCount());
    ASSERT_EQ(outWidths.size(), refined.pointCount());
    EXPECT_EQ(*refined.pointChannel("short"), std::vector<float>(refined.pointCount(), 2.0f));
    std::size_t at = 0;
    for (std::size_t k = 0; k < points.size(); ++k) {
        EXPECT_FLOAT_EQ(outWet[at], static_cast<float>(k));
        EXPECT_FLOAT_EQ(outWidths[at], widths[k]);
        const int extra = k + 1 < points.size() ? plan.added[k] : 0;
        for (int j = 1; j <= extra; ++j) {
            const float t = static_cast<float>(j) / static_cast<float>(extra + 1);
            EXPECT_NEAR(outWet[at + j], static_cast<float>(k) + t, 1e-5f);
            EXPECT_NEAR(outWidths[at + j], widths[k] + (widths[k + 1] - widths[k]) * t, 1e-6f);
        }
        at += 1 + extra;
    }

    // Velocities (or any per-point vector) the same way.
    std::vector<Vec3f> velocities(points.size());
    for (std::size_t k = 0; k < points.size(); ++k) velocities[k] = {static_cast<float>(k), 0.0f, 1.0f};
    const std::vector<Vec3f> outVelocities = refinePointValues(velocities, plan);
    ASSERT_EQ(outVelocities.size(), refined.pointCount());
    for (std::size_t i = 0; i < outWet.size(); ++i) {
        EXPECT_NEAR(outVelocities[i].x, outWet[i], 1e-5f);
        EXPECT_FLOAT_EQ(outVelocities[i].z, 1.0f);
    }
}

TEST(CurveRefinement, AnExportKeepsTheFirstFramesSplitOnEveryFrame) {
    StrandSet curled;
    curled.addStrand(1, coil(3, 3, 1.0f, 0.3f));
    curled.addStrand(2, {{5, 0, 0}, {5, 1, 0}, {5, 2, 0}});
    StrandSet straight;  // the same strands, the coil pulled straight (a simulation's next frame)
    std::vector<Vec3f> line;
    for (std::size_t k = 0; k < curled.strandPointCount(0); ++k) line.push_back({0.0f, static_cast<float>(k), 0.0f});
    straight.addStrand(1, line);
    straight.addStrand(2, {{5, 0, 0}, {5, 1, 0}, {5, 2, 0}});

    CurveRefiner refiner;
    StrandSet first, second;
    const StrandSet& a = refiner.apply(curled, first);
    ASSERT_EQ(&a, &first);
    const std::vector<std::size_t> counts = {a.strandPointCount(0), a.strandPointCount(1)};
    EXPECT_GT(counts[0], curled.strandPointCount(0));
    EXPECT_EQ(counts[1], 3u);
    const StrandSet& b = refiner.apply(straight, second);
    ASSERT_EQ(&b, &second) << "the first frame's split, though this frame does not turn";
    EXPECT_EQ(b.strandPointCount(0), counts[0]);
    EXPECT_EQ(b.strandPointCount(1), counts[1]);
    // On a straight strand the new points lie on the line between its own.
    for (std::size_t i = 0; i < b.strandPointCount(0); ++i) {
        EXPECT_FLOAT_EQ(b.strandPoints(0)[i].x, 0.0f);
        EXPECT_FLOAT_EQ(b.strandPoints(0)[i].z, 0.0f);
    }
    // Strands laid out otherwise (a strand more): planned anew on them.
    StrandSet more = straight;
    more.addStrand(3, {{9, 0, 0}, {9, 1, 0}});
    StrandSet third;
    EXPECT_EQ(&refiner.apply(more, third), &more) << "nothing turns in it";
}

std::string readText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

// The counts of a time sample of curveVertexCounts in a .usda layer.
std::vector<int> usdCounts(const std::string& text, int frame) {
    const std::size_t block = text.find("int[] curveVertexCounts.timeSamples = {");
    if (block == std::string::npos) return {};
    const std::string key = "        " + std::to_string(frame) + ": [";
    const std::size_t at = text.find(key, block);
    if (at == std::string::npos) return {};
    const std::size_t end = text.find(']', at);
    std::vector<int> counts;
    std::stringstream list(text.substr(at + key.size(), end - at - key.size()));
    for (std::string item; std::getline(list, item, ',');) counts.push_back(std::stoi(item));
    return counts;
}

TEST(CurveRefinement, UsdKeepsEachStrandsCountOverItsTimeSamples) {
    StrandSet first;
    first.addStrand(1, coil(3, 3, 1.0f, 0.3f));
    first.addStrand(2, {{5, 0, 0}, {5, 1, 0}, {5, 2, 0}});
    StrandSet second;  // the coil turned a little: still sharp, the same split
    second.addStrand(1, coil(3, 3, 1.0f, 0.3f, 0.2f));
    second.addStrand(2, {{5, 0, 0}, {5, 1, 0}, {5, 2, 0}});
    const fs::path path = fs::temp_directory_path() / "groomlab_refine_test.usda";
    for (const float angle : {kDefaultRefineAngle, 0.0f}) {
        {
            UsdCurvesWriter::Options options;
            options.refineAngle = angle;
            UsdCurvesWriter w(path.u8string(), "groom", options);
            w.writeFrame(1.0, first);
            w.writeFrame(2.0, second);
        }
        const std::string text = readText(path);
        const std::vector<int> one = usdCounts(text, 1), two = usdCounts(text, 2);
        ASSERT_EQ(one.size(), 2u) << text.substr(0, 2000);
        EXPECT_EQ(one, two);
        if (angle > 0.0f) {
            EXPECT_GE(one[0], 12 * 3 + 1);
        } else {
            EXPECT_EQ(one[0], 10) << "off: the strands' own points";
        }
        EXPECT_EQ(one[1], 3);
        EXPECT_NE(text.find("uniform token type = \"linear\""), std::string::npos);
    }
    fs::remove(path);
}

}  // namespace
}  // namespace groomlab
