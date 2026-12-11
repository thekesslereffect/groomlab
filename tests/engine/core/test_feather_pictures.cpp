// SPDX-License-Identifier: Apache-2.0
// Pictures of drawn feathers and feather designs (issue 178), for looking at, not checking: with
// GROOMLAB_FEATHER_PICTURES set to a folder, writes SVGs of the evaluated barbs there (top view):
//   feather_shape.svg   a vane grown from lengthProfile (its tips miss the outline one would draw)
//                       beside drawn shapes (tips on the outline; flow lines, a notch, a down zone)
//   feather_designs.svg a Grow Feathers node: shafts sharing two drawn designs by ID
//   feather_transition.svg a row of shafts painted from design 1 to design 2: a sharp border,
//                       then blend 1 (the shafts mixing and their shapes morphing across)
//   feather_flow.svg    one drawn vane with no flow lines, one, three, and three that curl more
//                       toward the tip: how the barbs turn root to tip
// Skipped without it.

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <nlohmann/json.hpp>
#include <sstream>

#include "groomlab/curve.h"
#include "groomlab/feather_designs.h"
#include "groomlab/feather_shape.h"
#include "groomlab/graph_io.h"
#include "groomlab/operators.h"
#include "groomlab/ramp.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

using nlohmann::json;
using Flat = std::array<float, 2>;  // a point of the picture, scene units

// An SVG of lines in scene units, `scale` pixels a unit, y down.
class Svg {
public:
    Svg(float width, float height, float scale) : width_(width), height_(height), scale_(scale) {}
    void line(const std::vector<Flat>& pts, const std::string& color, float width, const std::string& dash = {}, float opacity = 1.0f) {
        if (pts.size() < 2) return;
        body_ << "<polyline fill=\"none\" stroke=\"" << color << "\" stroke-width=\"" << width << "\" stroke-opacity=\"" << opacity
              << "\" stroke-linecap=\"round\" stroke-linejoin=\"round\"";
        if (!dash.empty()) body_ << " stroke-dasharray=\"" << dash << "\"";
        body_ << " points=\"";
        for (const Flat& p : pts) body_ << p[0] * scale_ << ',' << p[1] * scale_ << ' ';
        body_ << "\"/>\n";
    }
    void dot(const Flat& p, float r, const std::string& color) {
        body_ << "<circle cx=\"" << p[0] * scale_ << "\" cy=\"" << p[1] * scale_ << "\" r=\"" << r << "\" fill=\"" << color << "\"/>\n";
    }
    void text(const Flat& p, const std::string& words, float size = 15.0f, const std::string& color = "#333") {
        body_ << "<text x=\"" << p[0] * scale_ << "\" y=\"" << p[1] * scale_ << "\" font-family=\"Segoe UI, Arial\" font-size=\"" << size
              << "\" fill=\"" << color << "\">" << words << "</text>\n";
    }
    void write(const std::filesystem::path& path) const {
        std::ofstream out(path);
        out << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << width_ * scale_ << "\" height=\"" << height_ * scale_
            << "\" viewBox=\"0 0 " << width_ * scale_ << ' ' << height_ * scale_ << "\">\n<rect width=\"100%\" height=\"100%\" fill=\"#fbfaf7\"/>\n"
            << body_.str() << "</svg>\n";
    }

private:
    float width_, height_, scale_;
    std::ostringstream body_;
};

std::filesystem::path pictureFolder() {
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)  // std::getenv, read-only
#endif
    const char* dir = std::getenv("GROOMLAB_FEATHER_PICTURES");
#ifdef _MSC_VER
#pragma warning(pop)
#endif
    return dir && *dir ? std::filesystem::path(dir) : std::filesystem::path();
}

float channelAt(const StrandSet& s, const char* name, std::size_t i, float fallback = 0.0f) {
    const std::vector<float>* c = s.strandChannel(name);
    return c ? (*c)[i] : fallback;
}

// One shaft on a plane scalp (normal +Y) along +X from `root`, `length` long: drawn standing up,
// its root at the bottom, the right vane (+Z) on the right.
struct Feather {
    MeshPtr scalp = test::makePlane(8, 8.0f);
    ExternalInputs ext;
    Vec3f root;
    float length;
    Feather(Vec3f r, float l) : root(r), length(l) { ext.set("scalp", scalp, 1); }

    StrandsPtr grow(const Operator& op) const {
        auto s = std::make_shared<StrandSet>();
        std::vector<Vec3f> pts;
        for (int i = 0; i <= 10; ++i) pts.push_back(root + Vec3f{length * static_cast<float>(i) / 10.0f, 0.0f, 0.0f});
        s->addStrand(101, pts, std::vector<float>(pts.size(), 0.01f), scalp->closestPoint(pts[0]).root);
        EvalContext ctx;
        ctx.externals = &ext;
        return valueAs<StrandsPtr>(op.evaluate(ctx, {Value(StrandsPtr(s))}));
    }
    // Where (along, out) of the feather laid flat lands in the picture, centered at `at`.
    Flat place(const Flat& at, float along, float out) const { return {at[0] + out * length, at[1] - along * length}; }
    Flat place(const Flat& at, const Vec3f& p) const { return {at[0] + (p.z - root.z), at[1] - (p.x - root.x)}; }
};

void drawBarbs(Svg& svg, const Feather& f, const Flat& at, const StrandSet& barbs) {
    for (std::size_t s = 0; s < barbs.strandCount(); ++s) {
        std::vector<Flat> pts;
        for (std::size_t i = 0; i < barbs.strandPointCount(s); ++i) pts.push_back(f.place(at, barbs.strandPoints(s)[i]));
        const bool shaft = channelAt(barbs, "isShaft", s) > 0.5f;
        const bool down = channelAt(barbs, "isDown", s) > 0.5f;
        svg.line(pts, shaft ? "#2b2b2b" : down ? "#b9a68f" : "#5a4632", shaft ? 3.0f : 1.1f, {}, down ? 0.8f : 0.9f);
    }
}

void drawShape(Svg& svg, const Feather& f, const Flat& at, const FeatherShape& shape) {
    for (const int side : {-1, 1}) {
        const FeatherOutline outline(shape.outline(side));
        std::vector<Flat> pts;
        for (const FeatherPoint& p : outline.curve()) pts.push_back(f.place(at, p[0], p[1] * static_cast<float>(side)));
        svg.line(pts, "#d6453d", 2.0f, "7 5");
        const std::vector<FeatherPoint>& handles = shape.outline(side);
        for (const FeatherPoint& p : handles) svg.dot(f.place(at, p[0], p[1] * static_cast<float>(side)), 4.0f, "#d6453d");
    }
    for (const FeatherFlow& line : shape.flow) {
        std::vector<Flat> pts;
        std::vector<Vec3f> in;
        for (const FeatherPoint& p : line.points) in.push_back({p[0], p[1], 0.0f});
        for (const Vec3f& p : smoothPolyline(in.data(), in.size(), 16)) pts.push_back(f.place(at, p.x, p.y * static_cast<float>(line.side)));
        svg.line(pts, "#2f6fd6", 3.0f);
    }
    for (const FeatherNotch& n : shape.notches) {
        const FeatherPoint p = FeatherOutline(shape.outline(n.side)).pointAt(n.at);
        svg.dot(f.place(at, p[0], p[1] * static_cast<float>(n.side)), 7.0f, "#f0a020");
    }
    if (shape.down > 0.0f) {
        svg.line({f.place(at, shape.down, -0.35f), f.place(at, shape.down, 0.35f)}, "#9a9a9a", 1.5f, "3 4");
    }
}

TEST(FeatherPictures, DrawnShapes) {
    const std::filesystem::path dir = pictureFolder();
    if (dir.empty()) GTEST_SKIP() << "set GROOMLAB_FEATHER_PICTURES to a folder to write the pictures";
    std::filesystem::create_directories(dir);
    const float len = 2.0f;
    Feather f({1.0f, 0.0f, 4.0f}, len);
    Svg svg(9.6f, 3.05f, 100.0f);
    auto propagate = [](int count) {
        auto op = OperatorRegistry::instance().create(op::kPropagate);
        op->params().set("count", std::int64_t{count});
        op->params().set("segments", std::int64_t{10});
        op->params().set("lengthRandom", 0.0);
        op->params().set("angleRandom", 0.0);
        op->params().set("droop", 0.0);
        return op;
    };

    // 1. Today: lengthProfile, drawn as if it were the outline; curl moves the tips off it.
    {
        const Flat at{1.2f, 2.75f};
        auto op = propagate(36);
        op->params().set("length", 0.3 * len);
        op->params().set("curl", 25.0);
        const Ramp profile = op->params().getRamp("lengthProfile");
        drawBarbs(svg, f, at, *f.grow(*op));
        for (const int side : {-1, 1}) {
            std::vector<Flat> pts;
            for (int i = 0; i <= 40; ++i) {
                const float u = 0.15f + 0.85f * static_cast<float>(i) / 40.0f;
                pts.push_back(f.place(at, u, 0.3f * profile(u) * static_cast<float>(side)));
            }
            svg.line(pts, "#d6453d", 2.0f, "7 5");
        }
        svg.text({0.15f, 0.25f}, "today: lengthProfile misses the edge", 13.0f);
    }
    // 2. A drawn shape: the same outline, every tip on it.
    FeatherShape contour;
    contour.right = {{0.12f, 0.0f}, {0.35f, 0.27f}, {0.75f, 0.25f}, {1.04f, 0.0f}};
    {
        const Flat at{3.6f, 2.75f};
        auto op = propagate(36);
        op->params().set("shape", featherShapeToJson(contour));
        op->params().set("curl", 25.0);
        drawBarbs(svg, f, at, *f.grow(*op));
        drawShape(svg, f, at, contour);
        svg.text({2.75f, 0.25f}, "shape: tips on the outline", 13.0f);
    }
    // 3. Asymmetric flight feather: flow lines set angle and curl, a notch, a down zone.
    FeatherShape flight;
    flight.left = {{0.1f, 0.0f}, {0.3f, 0.07f}, {0.8f, 0.08f}, {1.03f, 0.0f}};
    flight.right = {{0.1f, 0.0f}, {0.25f, 0.2f}, {0.6f, 0.3f}, {0.95f, 0.17f}, {1.06f, 0.0f}};
    flight.flow = {{1, {{0.25f, 0.0f}, {0.33f, 0.14f}}}, {1, {{0.8f, 0.0f}, {0.86f, 0.05f}, {0.98f, 0.11f}}}, {-1, {{0.5f, 0.0f}, {0.6f, 0.06f}}}};
    flight.notches = {{1, 0.62f, 0.05f}, {-1, 0.4f, 0.06f}};
    flight.down = 0.22f;
    {
        const Flat at{6.0f, 2.75f};
        auto op = propagate(40);
        op->params().set("shape", featherShapeToJson(flight));
        op->params().set("downCount", std::int64_t{10});
        drawBarbs(svg, f, at, *f.grow(*op));
        drawShape(svg, f, at, flight);
        svg.text({5.1f, 0.25f}, "flow lines, notches, down", 13.0f);
    }
    // 4. The same feather, a shaft half as long: the shape scales with it.
    {
        Feather small({1.0f, 0.0f, 4.0f}, len * 0.5f);
        const Flat at{8.4f, 2.75f};
        auto op = propagate(30);
        op->params().set("shape", featherShapeToJson(flight));
        op->params().set("downCount", std::int64_t{8});
        drawBarbs(svg, small, at, *small.grow(*op));
        svg.text({7.75f, 0.25f}, "same shape, half shaft", 13.0f);
    }
    svg.write(dir / "feather_shape.svg");
}

TEST(FeatherPictures, FlowLines) {
    const std::filesystem::path dir = pictureFolder();
    if (dir.empty()) GTEST_SKIP() << "set GROOMLAB_FEATHER_PICTURES to a folder to write the pictures";
    std::filesystem::create_directories(dir);
    const float len = 2.0f;
    Feather f({1.0f, 0.0f, 4.0f}, len);
    Svg svg(10.0f, 3.05f, 100.0f);
    // The contour preset's params: 55 degrees, turning from 1.2x at the root to 0.4x at the tip,
    // 18 degrees of curl.
    FeatherShape vane;
    vane.right = {{0.1f, 0.0f}, {0.35f, 0.3f}, {0.75f, 0.27f}, {1.04f, 0.0f}};
    auto grow = [&](const FeatherShape& shape, const Flat& at, const char* title) {
        auto op = OperatorRegistry::instance().create(op::kPropagate);
        op->params().set("count", std::int64_t{40});
        op->params().set("segments", std::int64_t{12});
        op->params().set("lengthRandom", 0.0);
        op->params().set("angleRandom", 0.0);
        op->params().set("droop", 0.0);
        op->params().set("angle", 55.0);
        op->params().set("angleProfile", Ramp{{0.0f, 1.2f}, {0.7f, 0.9f}, {1.0f, 0.4f}});
        op->params().set("curl", 18.0);
        op->params().set("shape", featherShapeToJson(shape));
        drawBarbs(svg, f, at, *f.grow(*op));
        drawShape(svg, f, at, shape);
        svg.text({at[0] - 0.95f, 0.25f}, title, 13.0f);
    };
    auto line = [](int side, float along, std::initializer_list<FeatherPoint> rest) {
        FeatherFlow flow{side, {{along, 0.0f}}};
        for (const FeatherPoint& p : rest) flow.points.push_back(p);
        return flow;
    };
    grow(vane, {1.2f, 2.75f}, "no flow lines: the params");
    FeatherShape one = vane;
    one.flow = {line(1, 0.45f, {{0.6f, 0.12f}, {0.72f, 0.2f}})};
    grow(one, {3.6f, 2.75f}, "one line: all bent by it");
    FeatherShape three = vane;
    three.flow = {line(1, 0.2f, {{0.24f, 0.12f}, {0.32f, 0.24f}}), line(1, 0.5f, {{0.6f, 0.12f}, {0.72f, 0.2f}}),
                  line(1, 0.8f, {{0.9f, 0.06f}, {0.99f, 0.09f}})};
    grow(three, {6.0f, 2.75f}, "three lines: root to tip");
    FeatherShape sweep = vane;
    sweep.flow = {line(1, 0.2f, {{0.2f, 0.14f}, {0.24f, 0.27f}}), line(1, 0.5f, {{0.56f, 0.14f}, {0.75f, 0.2f}}),
                  line(1, 0.8f, {{0.92f, 0.05f}, {1.0f, 0.05f}})};
    sweep.flow.push_back(line(-1, 0.3f, {{0.3f, 0.12f}, {0.42f, 0.24f}}));
    sweep.flow.push_back(line(-1, 0.7f, {{0.8f, 0.1f}, {0.92f, 0.13f}}));
    grow(sweep, {8.4f, 2.75f}, "curl sweeps; left drawn apart");
    svg.write(dir / "feather_flow.svg");
}

// A Grow Feathers node growing `designs`, each wired into its input design<id>.
struct GrowNode {
    std::unique_ptr<Operator> node;
    std::vector<Value> designs;

    explicit GrowNode(const std::vector<FeatherDesignSlot>& slots, const FeatherDesignsSettings& settings = {}) {
        node = OperatorRegistry::instance().create(op::kGrowFeathers);
        int most = 1;
        for (const FeatherDesignSlot& d : slots) most = std::max(most, d.id);
        node->params().set("designs", static_cast<std::int64_t>(most));
        node->params().set("pickBy", settings.pickBy);
        node->params().set("channel", settings.channel);
        node->params().set("blend", settings.blend);
        designs.assign(static_cast<std::size_t>(most), Value{});
        for (const FeatherDesignSlot& d : slots) {
            node->params().set(designShareParam(d.id), d.weight);
            designs[static_cast<std::size_t>(d.id - 1)] = FeatherDesignPtr(std::make_shared<const FeatherDesignValue>(FeatherDesignValue{d.params}));
        }
    }
    StrandsPtr run(const EvalContext& ctx, const StrandsPtr& shafts) const {
        std::vector<Value> inputs = {Value(shafts)};
        inputs.insert(inputs.end(), designs.begin(), designs.end());
        return valueAs<StrandsPtr>(node->evaluate(ctx, inputs));
    }
};

TEST(FeatherPictures, Designs) {
    const std::filesystem::path dir = pictureFolder();
    if (dir.empty()) GTEST_SKIP() << "set GROOMLAB_FEATHER_PICTURES to a folder to write the pictures";
    std::filesystem::create_directories(dir);
    // Two drawn designs on a grid of shafts, shared 2:1 by shaft ID.
    auto design = [](const FeatherShape& shape, int count) {
        const json definition = {
            {"graph",
             {{"version", 1},
              {"nodes",
               json::array({{{"name", "shafts"}, {"type", "Input"}, {"params", {{"name", "shafts"}, {"type", "Curves"}}}},
                            {{"name", "propagate"},
                             {"type", "Propagate"},
                             {"params", {{"count", count}, {"segments", 6}, {"droop", 0.0}, {"shape", featherShapeToJson(shape)}}}}})},
              {"connections", json::array({{{"from", "shafts"}, {"to", "propagate"}, {"input", "shafts"}}})},
              {"output", "propagate"}}},
            {"inputs", json::array({{{"name", "shafts"}, {"type", "Curves"}}})}};
        return json{{"definition", definition}}.dump();
    };
    FeatherShape round;
    round.right = {{0.1f, 0.0f}, {0.4f, 0.32f}, {0.85f, 0.2f}, {1.02f, 0.0f}};
    FeatherShape slim;
    slim.left = {{0.15f, 0.0f}, {0.5f, 0.08f}, {1.02f, 0.0f}};
    slim.right = {{0.15f, 0.0f}, {0.45f, 0.17f}, {0.85f, 0.13f}, {1.05f, 0.0f}};
    std::vector<FeatherDesignSlot> designs(2);
    designs[0] = {"covert", 1, 2.0, design(round, 14)};
    designs[1] = {"flight", 2, 1.0, design(slim, 18)};
    const GrowNode node(designs);

    MeshPtr scalp = test::makePlane(8, 6.0f);
    auto shafts = std::make_shared<StrandSet>();
    StrandId id = 1;
    for (int i = 0; i < 6; ++i) {
        for (int j = 0; j < 7; ++j) {
            const Vec3f root{0.4f + 0.95f * static_cast<float>(i), 0.0f, 0.45f + 0.8f * static_cast<float>(j)};
            std::vector<Vec3f> pts;
            for (int k = 0; k <= 6; ++k) pts.push_back(root + Vec3f{0.12f * static_cast<float>(k), 0.0f, 0.02f * static_cast<float>(k)});
            shafts->addStrand(id++ * 7919u, pts, std::vector<float>(pts.size(), 0.01f), scalp->closestPoint(root).root);
        }
    }
    ExternalInputs ext;
    ext.set("scalp", scalp, 1);
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr out = node.run(ctx, shafts);
    Svg svg(6.4f, 6.4f, 110.0f);
    const char* colors[] = {"#888", "#2a8a7a", "#d0702a"};
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        std::vector<Flat> pts;
        for (std::size_t i = 0; i < out->strandPointCount(s); ++i) {
            const Vec3f& p = out->strandPoints(s)[i];
            pts.push_back({p.z + 0.2f, 6.2f - p.x});
        }
        const int d = static_cast<int>(channelAt(*out, kFeatherDesignChannel, s));
        const bool shaft = channelAt(*out, "isShaft", s) > 0.5f;
        svg.line(pts, colors[d >= 0 && d <= 2 ? d : 0], shaft ? 2.0f : 0.9f, {}, 0.9f);
    }
    svg.text({0.15f, 0.3f}, "Grow Feathers: covert (1, teal) 2 : flight (2, orange) 1, by shaft ID");
    svg.write(dir / "feather_designs.svg");
}

TEST(FeatherPictures, Transition) {
    const std::filesystem::path dir = pictureFolder();
    if (dir.empty()) GTEST_SKIP() << "set GROOMLAB_FEATHER_PICTURES to a folder to write the pictures";
    std::filesystem::create_directories(dir);
    auto design = [](const FeatherShape& shape, int count) {
        const json definition = {
            {"graph",
             {{"version", 1},
              {"nodes",
               json::array({{{"name", "shafts"}, {"type", "Input"}, {"params", {{"name", "shafts"}, {"type", "Curves"}}}},
                            {{"name", "propagate"},
                             {"type", "Propagate"},
                             {"params",
                              {{"count", count},
                               {"segments", 8},
                               {"droop", 0.0},
                               {"lengthRandom", 0.0},
                               {"angleRandom", 0.0},
                               {"shape", featherShapeToJson(shape)}}}}})},
              {"connections", json::array({{{"from", "shafts"}, {"to", "propagate"}, {"input", "shafts"}}})},
              {"output", "propagate"}}},
            {"inputs", json::array({{{"name", "shafts"}, {"type", "Curves"}}})}};
        return json{{"definition", definition}}.dump();
    };
    // A round covert, and a long slim flight feather with a notch and curling flow.
    FeatherShape round;
    round.right = {{0.1f, 0.0f}, {0.35f, 0.33f}, {0.8f, 0.24f}, {1.02f, 0.0f}};
    round.down = 0.22f;
    FeatherShape slim;
    slim.left = {{0.1f, 0.0f}, {0.5f, 0.06f}, {1.02f, 0.0f}};
    slim.right = {{0.1f, 0.0f}, {0.4f, 0.16f}, {0.85f, 0.14f}, {1.05f, 0.0f}};
    slim.flow = {{1, {{0.3f, 0.0f}, {0.4f, 0.1f}, {0.5f, 0.15f}}}, {1, {{0.8f, 0.0f}, {0.92f, 0.07f}, {1.0f, 0.1f}}}};
    slim.notches = {{1, 0.6f, 0.06f}};
    std::vector<FeatherDesignSlot> designs(2);
    designs[0] = {"covert", 1, 1.0, design(round, 24)};
    designs[1] = {"flight", 2, 1.0, design(slim, 30)};

    MeshPtr scalp = test::makePlane(8, 12.0f);
    constexpr int kShafts = 14;
    Svg svg(13.0f, 4.6f, 90.0f);
    const char* colors[] = {"#888", "#2a8a7a", "#d0702a"};
    for (const double blend : {0.0, 1.0}) {
        FeatherDesignsSettings settings;
        settings.pickBy = "channel";
        settings.channel = "tract";
        settings.blend = blend;
        const GrowNode node(designs, settings);
        // The row, painted 1 at the left to 2 at the right.
        auto shafts = std::make_shared<StrandSet>();
        std::vector<float> tract;
        for (int i = 0; i < kShafts; ++i) {
            const Vec3f root{0.0f, 0.0f, 0.5f + 0.9f * static_cast<float>(i)};
            std::vector<Vec3f> pts;
            for (int k = 0; k <= 6; ++k) pts.push_back(root + Vec3f{0.32f * static_cast<float>(k), 0.0f, 0.0f});
            shafts->addStrand(static_cast<StrandId>(i + 1) * 7919u, pts, std::vector<float>(pts.size(), 0.01f), scalp->closestPoint(root).root);
            tract.push_back(1.0f + static_cast<float>(i) / static_cast<float>(kShafts - 1));
        }
        shafts->addStrandChannel("tract", 0.0f) = tract;
        ExternalInputs ext;
        ext.set("scalp", scalp, 1);
        EvalContext ctx;
        ctx.externals = &ext;
        const StrandsPtr out = node.run(ctx, shafts);
        const float y0 = blend > 0.0 ? 4.4f : 2.2f;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            std::vector<Flat> pts;
            for (std::size_t i = 0; i < out->strandPointCount(s); ++i) {
                const Vec3f& p = out->strandPoints(s)[i];
                pts.push_back({p.z, y0 - p.x});
            }
            const int d = static_cast<int>(channelAt(*out, kFeatherDesignChannel, s));
            svg.line(pts, colors[d >= 0 && d <= 2 ? d : 0], channelAt(*out, "isShaft", s) > 0.5f ? 1.6f : 0.7f, {}, 0.9f);
        }
        svg.text({0.1f, y0 - 1.95f}, blend > 0.0 ? "blend 1: mixed and morphed from covert (teal) to flight (orange)"
                                                  : "blend 0: a sharp border", 13.0f);
    }
    svg.write(dir / "feather_transition.svg");
}

}  // namespace
}  // namespace groomlab
