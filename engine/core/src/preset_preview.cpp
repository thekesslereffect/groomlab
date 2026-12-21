// SPDX-License-Identifier: Apache-2.0
#include "groomlab/preset_preview.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "groomlab/display.h"
#include "groomlab/graph_io.h"
#include "groomlab/groom.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/png.h"
#include "groomlab/presets.h"
#include "groomlab/scalp_mesh.h"

namespace groomlab {
namespace {

StrandsPtr sampleLock(const std::string& text) {
    // Evaluate only ordinary strand nodes. In particular, never execute a script or load a
    // user-defined subgraph just to show a thumbnail.
    static const std::set<std::string> allowed = {
        "Scalp", "Guides", "Scatter", "Interpolate", "Clump", "Curl", "Noise", "Length", "Resample",
        "Width", "HairColor", "Wet", "Bend", "Gravity", "Flyaway", "Transform", "Cull", "Output",
        "Collide", "Flow", "Bands", "Part"};
    constexpr auto unavailable = "Sample hair supports self-contained strand looks. This preset needs a groom.";
    if (!presetRequiredMaps(text).empty() || !presetRequiredGroups(text).empty()) throw std::runtime_error(unavailable);
    auto graph = nlohmann::json::parse(presetGraphJson(text, kDefaultsScalpSize));
    for (auto& node : graph.at("nodes")) {
        const auto type = node.at("type").get<std::string>();
        if (!allowed.count(type)) throw std::runtime_error(unavailable);
        // The lock compares styling at a common density, independent of a full groom's root count.
        if (type == "Scatter") node["params"]["density"] = 1200.0 / (0.04 * kDefaultsScalpSize * kDefaultsScalpSize);
    }
    constexpr float unit = static_cast<float>(kDefaultsScalpSize);
    constexpr float x = 0.2f * unit, z = 0.05f * unit;
    auto scalp = std::make_shared<ScalpMesh>(std::vector<Vec3f>{{-x, 0, -z}, {-x, 0, z}, {x, 0, -z}, {x, 0, z}},
                                             std::vector<ScalpMesh::Triangle>{{0, 1, 2}, {1, 3, 2}});
    auto guides = std::make_shared<GuideHierarchy>();
    const auto group = guides->addGroup("Sample");
    for (int row : {-1, 1}) {
        for (int col = -3; col <= 3; ++col) {
            std::vector<Vec3f> points;
            for (int i = 0; i <= 32; ++i) {
                const float t = i / 32.0f;
                points.push_back({x * (0.3f * col * (1 - t * 0.2f) + t * (1 - t) * 1.4f),
                                  unit * t * (0.7f - 0.006f * col * col), z * row * (0.6f + t * t)});
            }
            guides->addGuide(group, std::move(points));
        }
    }
    guides->evaluate(scalp.get());
    ExternalInputs ext;
    setGroomExternals(ext, scalp, nullptr, guides);
    EvalContext ctx;
    ctx.externals = &ext;
    ctx.maxPoints = 150000;
    auto doc = loadGraphJson(graph.dump());
    auto hair = doc.graph.evaluateStrands(doc.output, ctx);
    if (!hair || hair->empty() || !hair->pointCount()) throw std::runtime_error(unavailable);
    return hair;
}

}  // namespace

std::vector<std::uint8_t> presetPreviewPng(const std::string& presetJson) {
    const auto hair = sampleLock(presetJson);
    const auto colors = strandLookColors(hair, true);
    const auto& points = hair->positions();
    Vec3f lo = points.front(), hi = lo;
    for (const auto& p : points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) throw std::runtime_error("Invalid sample hair");
        lo.x = std::min(lo.x, p.x);
        lo.y = std::min(lo.y, p.y);
        hi.x = std::max(hi.x, p.x);
        hi.y = std::max(hi.y, p.y);
    }
    constexpr int size = 320;
    const float scale = (size - 32) / std::max(hi.x - lo.x, hi.y - lo.y);
    if (!std::isfinite(scale) || scale <= 0) throw std::runtime_error("Empty sample hair");
    std::vector<std::uint8_t> pixels(size * size * 3, 166);
    // Project root to tip downwards. Bilinear coverage keeps wisps visible at thumbnail size.
    for (std::size_t s = 0; s < hair->strandCount(); ++s) {
        const auto first = hair->strandBegin(s);
        for (std::size_t j = 1; j < hair->strandPointCount(s); ++j) {
            const auto& a = points[first + j - 1];
            const auto& b = points[first + j];
            const float dx = scale * (b.x - a.x), dy = scale * (b.y - a.y);
            const float length = std::max(std::abs(dx), std::abs(dy));
            const int count = static_cast<int>(std::ceil(length));
            auto rgb = colors ? colors->at(s, first + j) : std::array<float, 3>{0.14f, 0.08f, 0.05f};
            // A soft band of light follows the curve of the lock. Keep neighboring fibers
            // distinct even when their pigment is uniform.
            const float along = (a.y - lo.y) * scale / size;
            const float light = (along - 0.32f + 0.04f * a.z * scale / size) * 12;
            const float sheen = 28.0f / (1 + light * light);
            for (float& v : rgb) {
                if (!std::isfinite(v)) v = 0;
                v = std::min(255.0f, sheen + 255 * std::sqrt(std::clamp(v, 0.0f, 1.0f)));
            }
            for (int k = 0; k < count; ++k) {
                const float t = (k + 0.5f) / count;
                const float x = size / 2 + ((a.x - lo.x) - (hi.x - lo.x) / 2) * scale + dx * t;
                const float y = size / 2 + ((a.y - lo.y) - (hi.y - lo.y) / 2) * scale + dy * t;
                for (int i = 0; i < 4; ++i) {
                    const int u = static_cast<int>(x) + i % 2, v = static_cast<int>(y) + i / 2;
                    if (u < 0 || v < 0 || u >= size || v >= size) continue;
                    const float alpha = 0.46f * length / count * (1 - std::abs(x - u)) * (1 - std::abs(y - v));
                    auto* pixel = &pixels[3 * (v * size + u)];
                    for (int c = 0; c < 3; ++c) pixel[c] = static_cast<std::uint8_t>(pixel[c] + alpha * (rgb[c] - pixel[c]) + 0.5f);
                }
            }
        }
    }
    return encodePng(size, size, 3, pixels);
}

}  // namespace groomlab
