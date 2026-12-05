// SPDX-License-Identifier: Apache-2.0
// The cards' coverage error (card_coverage.h): each card's strands against its quads in 13
// orthographic views, no depth test.

#include "groomlab/card_coverage.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <utility>

#include <nlohmann/json.hpp>

#include "groomlab/parallel.h"
#include "groomlab/random.h"
#include "groomlab/strand_set.h"
#include "raster_internal.h"

namespace groomlab {

namespace {

// A view: its picture plane's axes (unit), the groom's middle at the picture's.
struct View {
    Vec3f right, up;
};

std::vector<View> makeViews() {
    std::vector<View> views;
    for (const Vec3f& d : cardCoverageViews()) {
        // Up is +Y's part across the view (+Z for a view along Y).
        const Vec3f worldUp = std::abs(d.y) > 0.9f ? Vec3f(0.0f, 0.0f, 1.0f) : Vec3f(0.0f, 1.0f, 0.0f);
        const Vec3f right = worldUp.cross(d).normalized();
        views.push_back({right, d.cross(right).normalized()});
    }
    return views;
}

// Where the groom sits in every view: its bounds' middle, `scale` pixels a scene unit.
struct Frame {
    Vec3f middle;
    float scale = 1.0f;
    int size = 1;
    void project(const View& view, const Vec3f& p, float& x, float& y) const {
        const Vec3f d = p - middle;
        x = 0.5f * static_cast<float>(size) + d.dot(view.right) * scale;
        y = 0.5f * static_cast<float>(size) - d.dot(view.up) * scale;
    }
};

// The strands a card is measured with: (set, strand) pairs, an even share up to `most`.
struct CardStrands {
    const StrandSet* set = nullptr;
    std::vector<std::size_t> strands;
};

CardStrands strandsOf(const CardMesh::Card& card, const StrandSet* fallback, int most) {
    CardStrands out;
    out.set = card.source ? card.source.get() : fallback;
    if (!out.set) return out;
    const std::size_t n = card.strands.size();
    const std::size_t stride = most > 0 && n > static_cast<std::size_t>(most) ? (n + static_cast<std::size_t>(most) - 1) / static_cast<std::size_t>(most) : 1;
    for (std::size_t m = 0; m < n; m += stride) {
        const std::size_t si = card.strands[m];
        if (si < out.set->strandCount() && out.set->strandPointCount(si) >= 2) out.strands.push_back(si);
    }
    return out;
}

// What a card's quads draw with: its quads (indices into CardMesh::quads / 4) and its texture's
// coverage map (empty: opaque) with the cell its UVs lie in.
struct CardQuads {
    std::vector<std::size_t> quads;
    const std::vector<float>* map = nullptr;
    float cell[4] = {0, 0, 1, 1};
    bool flipAlong = false;
};

// 1 where the texture shows hair at the mesh's (u, v): the map's cell there.
bool opaqueAt(const CardQuads& q, float u, float v) {
    if (!q.map || q.map->empty()) return true;
    const float du = q.cell[2] - q.cell[0], dv = q.cell[3] - q.cell[1];
    float across = std::abs(du) > 1e-12f ? (u - q.cell[0]) / du : 0.5f;
    float along = std::abs(dv) > 1e-12f ? (v - q.cell[1]) / dv : 0.5f;
    if (q.flipAlong) along = 1.0f - along;
    const int x = std::clamp(static_cast<int>(std::floor(across * kCardCoverageAcross)), 0, kCardCoverageAcross - 1);
    const int y = std::clamp(static_cast<int>(std::floor(along * kCardCoverageAlong)), 0, kCardCoverageAlong - 1);
    return (*q.map)[static_cast<std::size_t>(y * kCardCoverageAcross + x)] >= 0.5f;
}

// A picture of part of a view: `w` x `h` pixels from (x0, y0), bit 1 the strands, bit 2 the cards.
struct Mask {
    int x0 = 0, y0 = 0, w = 0, h = 0;
    std::vector<std::uint8_t> bits;
    void reset(int ax, int ay, int aw, int ah) {
        x0 = ax, y0 = ay, w = aw, h = ah;
        bits.assign(static_cast<std::size_t>(aw) * static_cast<std::size_t>(ah), 0);
    }
};

void drawStrands(Mask& mask, const View& view, const Frame& frame, const CardStrands& cs, float radius) {
    if (!cs.set) return;
    for (const std::size_t si : cs.strands) {
        const Vec3f* p = cs.set->strandPoints(si);
        const std::size_t count = cs.set->strandPointCount(si);
        float px = 0.0f, py = 0.0f;
        frame.project(view, p[0], px, py);
        for (std::size_t i = 1; i < count; ++i) {
            float x = 0.0f, y = 0.0f;
            frame.project(view, p[i], x, y);
            detail::rasterThickSegment(px - static_cast<float>(mask.x0), py - static_cast<float>(mask.y0), x - static_cast<float>(mask.x0),
                                       y - static_cast<float>(mask.y0), radius, mask.w, mask.h, [&](int ax, int ay, float) {
                                           mask.bits[static_cast<std::size_t>(ay) * static_cast<std::size_t>(mask.w) + static_cast<std::size_t>(ax)] |= 1;
                                       });
            px = x, py = y;
        }
    }
}

// Closes the strands' picture (bit 1) by `r` pixels: grown then shrunk by a square of 2r + 1, so the
// gaps between a lock's neighbouring strands fill and its outline stays where its outer strands are
// (past the picture's edge counts as strands, so shrinking never eats in from there).
void closeStrands(Mask& mask, int r) {
    if (r <= 0 || mask.w <= 0 || mask.h <= 0) return;
    const int w = mask.w, h = mask.h;
    std::vector<std::uint8_t> a(mask.bits.size()), b(mask.bits.size());
    for (std::size_t i = 0; i < a.size(); ++i) a[i] = mask.bits[i] & 1;
    // One pass of a (2r + 1) window along rows then columns: `grow` any, else all.
    auto pass = [&](const std::vector<std::uint8_t>& in, std::vector<std::uint8_t>& out, bool rows, bool grow) {
        const int lines = rows ? h : w, length = rows ? w : h;
        for (int l = 0; l < lines; ++l) {
            for (int i = 0; i < length; ++i) {
                bool any = false, all = true;
                for (int k = i - r; k <= i + r; ++k) {
                    if (k < 0 || k >= length) continue;  // (outside: strands, for shrinking; nothing, for growing)
                    const std::size_t at = rows ? static_cast<std::size_t>(l) * static_cast<std::size_t>(w) + static_cast<std::size_t>(k)
                                                : static_cast<std::size_t>(k) * static_cast<std::size_t>(w) + static_cast<std::size_t>(l);
                    any = any || in[at];
                    all = all && in[at];
                }
                const std::size_t at = rows ? static_cast<std::size_t>(l) * static_cast<std::size_t>(w) + static_cast<std::size_t>(i)
                                            : static_cast<std::size_t>(i) * static_cast<std::size_t>(w) + static_cast<std::size_t>(l);
                out[at] = grow ? (any ? 1 : 0) : (all ? 1 : 0);
            }
        }
    };
    pass(a, b, true, true);
    pass(b, a, false, true);
    pass(a, b, true, false);
    pass(b, a, false, false);
    for (std::size_t i = 0; i < a.size(); ++i) mask.bits[i] = static_cast<std::uint8_t>((mask.bits[i] & ~1u) | a[i]);
}

void drawCard(Mask& mask, const View& view, const Frame& frame, const CardMesh& mesh, const CardQuads& cq) {
    const bool uvs = mesh.u.size() == mesh.positions.size() && mesh.v.size() == mesh.positions.size();
    const float ox = static_cast<float>(mask.x0), oy = static_cast<float>(mask.y0);
    auto set = [&](int x, int y) { mask.bits[static_cast<std::size_t>(y) * static_cast<std::size_t>(mask.w) + static_cast<std::size_t>(x)] |= 2; };
    for (const std::size_t q : cq.quads) {
        const std::uint32_t* idx = mesh.quads.data() + q * 4;
        float x[4], y[4], u[4] = {0, 0, 0, 0}, v[4] = {0, 0, 0, 0};
        for (int k = 0; k < 4; ++k) {
            frame.project(view, mesh.positions[idx[k]], x[k], y[k]);
            x[k] -= ox, y[k] -= oy;
            if (uvs) u[k] = mesh.u[idx[k]], v[k] = mesh.v[idx[k]];
        }
        // The quad as two triangles (0 1 2) (0 2 3), where its texture shows hair.
        const int tris[2][3] = {{0, 1, 2}, {0, 2, 3}};
        for (const auto& t : tris) {
            detail::rasterTriangle(x[t[0]], y[t[0]], x[t[1]], y[t[1]], x[t[2]], y[t[2]], mask.w, 0, mask.h,
                                   [&](int px, int py, float b0, float b1, float b2) {
                                       const float pu = b0 * u[t[0]] + b1 * u[t[1]] + b2 * u[t[2]];
                                       const float pv = b0 * v[t[0]] + b1 * v[t[1]] + b2 * v[t[2]];
                                       if (opaqueAt(cq, pu, pv)) set(px, py);
                                   });
        }
        // Its middle, root row to tip row, a line as a strand's: a card thinner than a pixel still
        // shows (pixel middles alone would miss it, while its strands draw).
        const float ax = 0.5f * (x[0] + x[1]), ay = 0.5f * (y[0] + y[1]), bx = 0.5f * (x[3] + x[2]), by = 0.5f * (y[3] + y[2]);
        const float au = 0.5f * (u[0] + u[1]), av = 0.5f * (v[0] + v[1]), bu = 0.5f * (u[3] + u[2]), bv = 0.5f * (v[3] + v[2]);
        detail::rasterThickSegment(ax, ay, bx, by, 0.5f, mask.w, mask.h, [&](int px, int py, float t) {
            if (opaqueAt(cq, au + (bu - au) * t, av + (bv - av) * t)) set(px, py);
        });
    }
}

// Adds a mask's counts to a score's.
void count(const Mask& mask, CardCoverageScore& score) {
    for (const std::uint8_t b : mask.bits) {
        score.strandPixels += (b & 1) ? 1u : 0u;
        score.cardPixels += (b & 2) ? 1u : 0u;
        score.both += (b == 3) ? 1u : 0u;
    }
}

void finish(CardCoverageScore& s) {
    const std::uint64_t any = s.strandPixels + s.cardPixels - s.both;
    s.iou = any > 0 ? static_cast<float>(static_cast<double>(s.both) / static_cast<double>(any)) : 1.0f;
    s.excess = s.cardPixels > 0 ? static_cast<float>(static_cast<double>(s.cardPixels - s.both) / static_cast<double>(s.cardPixels)) : 0.0f;
    s.seeThrough = s.strandPixels > 0 ? static_cast<float>(static_cast<double>(s.strandPixels - s.both) / static_cast<double>(s.strandPixels)) : 0.0f;
}

const char* kindOf(const CardMesh::Card& card) {
    if (card.tubeArc > 0.0f) return "tube";
    if (card.braid >= 0) return "braid";
    if (card.feather >= 0) return "feather";
    if (card.flyaway) return "flyaway";
    return "hair";
}

std::string percent(float share) {
    char buffer[16];
    std::snprintf(buffer, sizeof buffer, "%.0f%%", 100.0 * static_cast<double>(share));
    return buffer;
}

}  // namespace

const std::vector<Vec3f>& cardCoverageViews() {
    static const std::vector<Vec3f> views = [] {
        std::vector<Vec3f> d;
        // The faces' (3), the edges' (6) and the corners' (4) directions, one way each.
        d.push_back({1, 0, 0});
        d.push_back({0, 1, 0});
        d.push_back({0, 0, 1});
        d.push_back({1, 1, 0});
        d.push_back({1, -1, 0});
        d.push_back({1, 0, 1});
        d.push_back({1, 0, -1});
        d.push_back({0, 1, 1});
        d.push_back({0, 1, -1});
        d.push_back({1, 1, 1});
        d.push_back({1, 1, -1});
        d.push_back({1, -1, 1});
        d.push_back({-1, 1, 1});
        for (Vec3f& v : d) v = v.normalized();
        return d;
    }();
    return views;
}

std::uint64_t cardCoverageDigest(const CardMesh& cards) {
    std::uint64_t h = hash64(cards.cards.size());
    auto add = [&h](const void* data, std::size_t bytes) {
        const auto* p = static_cast<const unsigned char*>(data);
        h = hashCombine(h, bytes);
        std::size_t i = 0;
        for (; i + 8 <= bytes; i += 8) {
            std::uint64_t word = 0;
            std::memcpy(&word, p + i, 8);
            h = hashCombine(h, word);
        }
        std::uint64_t tail = 0;
        if (i < bytes) std::memcpy(&tail, p + i, bytes - i);
        h = hashCombine(h, tail);
    };
    add(cards.positions.data(), cards.positions.size() * sizeof(Vec3f));
    add(cards.quads.data(), cards.quads.size() * sizeof(std::uint32_t));
    return h;
}

bool cardCoverageMatches(const CardCoverage& coverage, const CardMesh& cards) {
    return coverage.cards.size() == cards.cards.size() && coverage.cardsDigest == cardCoverageDigest(cards);
}

CardCoverage measureCardCoverage(const CardMesh& mesh, const StrandSet* strands, const CardCoverageSettings& settings) {
    const auto start = std::chrono::steady_clock::now();
    CardCoverage out;
    const std::vector<View> views = makeViews();
    const int size = std::clamp(settings.resolution, 8, 4096);
    const float radius = std::max(settings.strandRadius, 0.5f);
    out.views = static_cast<int>(views.size());
    out.resolution = size;
    out.cardsDigest = cardCoverageDigest(mesh);
    const std::size_t n = mesh.cards.size();
    out.cards.resize(n);
    if (n == 0) return out;

    // Each card's strands, and its quads (by the vertices they start at: a card's run from its
    // firstVertex to the next card's).
    std::vector<CardStrands> cardStrands(n);
    parallelFor(0, n, [&](std::size_t c) { cardStrands[c] = strandsOf(mesh.cards[c], strands, settings.maxStrandsPerCard); }, 16);
    std::vector<CardQuads> cardQuads(n);
    {
        std::vector<std::pair<std::uint32_t, std::size_t>> starts(n);
        for (std::size_t c = 0; c < n; ++c) starts[c] = {mesh.cards[c].firstVertex, c};
        std::sort(starts.begin(), starts.end());
        const std::size_t quads = mesh.quads.size() / 4;
        for (std::size_t q = 0; q < quads; ++q) {
            const std::uint32_t first = mesh.quads[q * 4];
            if (first >= mesh.positions.size() || mesh.quads[q * 4 + 1] >= mesh.positions.size() ||
                mesh.quads[q * 4 + 2] >= mesh.positions.size() || mesh.quads[q * 4 + 3] >= mesh.positions.size()) {
                continue;
            }
            auto it = std::upper_bound(starts.begin(), starts.end(), std::make_pair(first, std::numeric_limits<std::size_t>::max()));
            if (it == starts.begin()) continue;
            cardQuads[std::prev(it)->second].quads.push_back(q);
        }
    }
    // The coverage maps of the textures the cards show (each texture's owner's: its own strands).
    std::vector<std::vector<float>> maps(n);
    std::vector<std::size_t> ownerOf(n);
    std::vector<std::uint8_t> owners(n, 0);
    for (std::size_t c = 0; c < n; ++c) {
        const int of = mesh.cards[c].variationOf;
        ownerOf[c] = of >= 0 && static_cast<std::size_t>(of) < n ? static_cast<std::size_t>(of) : c;
        owners[ownerOf[c]] = 1;
    }
    if (settings.opacity) {
        parallelFor(0, n, [&](std::size_t c) {
            if (!owners[c]) return;
            const CardMesh::Card& card = mesh.cards[c];
            const StrandSet* s = card.source ? card.source.get() : strands;
            if (s && !card.strands.empty() && card.stations >= 2 && !card.center.empty()) maps[c] = cardCoverageMap(card, *s);
        }, 8);
    }
    for (std::size_t c = 0; c < n; ++c) {
        const CardMesh::Card& owner = mesh.cards[ownerOf[c]];
        CardQuads& cq = cardQuads[c];
        cq.map = maps[ownerOf[c]].empty() ? nullptr : &maps[ownerOf[c]];
        std::copy(std::begin(mesh.cards[c].cell), std::end(mesh.cards[c].cell), cq.cell);
        cq.flipAlong = owner.flipAlong;
    }

    // The frame: the bounds of the strands measured (the groom: a card off them is cut at the
    // frame, and moving one card moves no other's picture), their sphere across every view.
    constexpr float kBig = std::numeric_limits<float>::max();
    Vec3f lo(kBig, kBig, kBig), hi(-kBig, -kBig, -kBig);
    auto grow = [&](const Vec3f& p) {
        lo = Vec3f(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
        hi = Vec3f(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
    };
    for (const CardStrands& cs : cardStrands) {
        for (const std::size_t si : cs.strands) {
            const Vec3f* p = cs.set->strandPoints(si);
            for (std::size_t i = 0; i < cs.set->strandPointCount(si); ++i) grow(p[i]);
        }
    }
    if (lo.x > hi.x) {  // no strands: the cards' own bounds
        for (const Vec3f& p : mesh.positions) grow(p);
    }
    if (lo.x > hi.x) return out;
    const int close = std::max(settings.closePixels, 0);
    Frame frame;
    frame.size = size;
    frame.middle = (lo + hi) * 0.5f;
    const float reach = std::max(0.5f * (hi - lo).length(), 1e-12f);
    // (A margin all round: a pixel, and the closing's.)
    frame.scale = 0.5f * static_cast<float>(std::max(size - 2 - 2 * close, 2)) / reach;

    // Per card: each view's picture over the card's own footprint there.
    parallelFor(0, n, [&](std::size_t c) {
        CardCoverageScore score;
        Mask mask;
        for (const View& view : views) {
            float x0 = std::numeric_limits<float>::max(), y0 = x0, x1 = -x0, y1 = -x0;
            auto box = [&](const Vec3f& p) {
                float x = 0.0f, y = 0.0f;
                frame.project(view, p, x, y);
                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
            };
            const CardStrands& cs = cardStrands[c];
            for (const std::size_t si : cs.strands) {
                const Vec3f* p = cs.set->strandPoints(si);
                for (std::size_t i = 0; i < cs.set->strandPointCount(si); ++i) box(p[i]);
            }
            for (const std::size_t q : cardQuads[c].quads) {
                for (int k = 0; k < 4; ++k) box(mesh.positions[mesh.quads[q * 4 + static_cast<std::size_t>(k)]]);
            }
            if (x0 > x1) continue;
            const int pad = static_cast<int>(std::ceil(radius)) + 1 + close;
            const int ax = std::max(0, static_cast<int>(std::floor(x0)) - pad), ay = std::max(0, static_cast<int>(std::floor(y0)) - pad);
            const int bx = std::min(size, static_cast<int>(std::ceil(x1)) + pad + 1), by = std::min(size, static_cast<int>(std::ceil(y1)) + pad + 1);
            if (bx <= ax || by <= ay) continue;
            mask.reset(ax, ay, bx - ax, by - ay);
            drawStrands(mask, view, frame, cs, radius);
            closeStrands(mask, close);
            drawCard(mask, view, frame, mesh, cardQuads[c]);
            count(mask, score);
        }
        finish(score);
        out.cards[c] = score;
    }, 1);

    // The groom: every card's strands against every card, each view whole.
    std::vector<CardCoverageScore> perView(views.size());
    parallelFor(0, views.size(), [&](std::size_t v) {
        Mask mask;
        mask.reset(0, 0, size, size);
        for (std::size_t c = 0; c < n; ++c) drawStrands(mask, views[v], frame, cardStrands[c], radius);
        closeStrands(mask, close);
        for (std::size_t c = 0; c < n; ++c) drawCard(mask, views[v], frame, mesh, cardQuads[c]);
        count(mask, perView[v]);
    }, 1);
    for (const CardCoverageScore& s : perView) {
        out.total.strandPixels += s.strandPixels;
        out.total.cardPixels += s.cardPixels;
        out.total.both += s.both;
    }
    finish(out.total);

    out.worst.resize(n);
    for (std::size_t c = 0; c < n; ++c) out.worst[c] = c;
    std::stable_sort(out.worst.begin(), out.worst.end(), [&](std::size_t a, std::size_t b) { return out.cards[a].iou < out.cards[b].iou; });
    out.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return out;
}

std::array<float, 3> cardCoverageColor(float error) {
    const std::array<float, 3> good{0.10f, 0.62f, 0.18f}, fair{0.95f, 0.72f, 0.05f}, bad{0.85f, 0.08f, 0.05f};
    const float mid = 0.5f * (kCardCoverageGood + kCardCoverageBad);
    auto mix = [](const std::array<float, 3>& a, const std::array<float, 3>& b, float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        return std::array<float, 3>{a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
    };
    if (!(error > kCardCoverageGood)) return good;  // (NaN: good)
    if (error < mid) return mix(good, fair, (error - kCardCoverageGood) / (mid - kCardCoverageGood));
    return mix(fair, bad, (error - mid) / (kCardCoverageBad - mid));
}

std::vector<float> cardCoverageVertexColors(const CardMesh& mesh, const CardCoverage& coverage) {
    std::vector<float> colors;
    if (!cardCoverageMatches(coverage, mesh)) return colors;
    colors.assign(mesh.positions.size() * 4, 1.0f);
    std::vector<std::pair<std::uint32_t, std::size_t>> starts(mesh.cards.size());
    for (std::size_t c = 0; c < mesh.cards.size(); ++c) starts[c] = {mesh.cards[c].firstVertex, c};
    std::sort(starts.begin(), starts.end());
    for (std::size_t k = 0; k < starts.size(); ++k) {
        const std::size_t begin = starts[k].first;
        const std::size_t end = k + 1 < starts.size() ? starts[k + 1].first : mesh.positions.size();
        const std::array<float, 3> rgb = cardCoverageColor(coverage.cards[starts[k].second].error());
        for (std::size_t v = begin; v < end && v < mesh.positions.size(); ++v) {
            colors[v * 4] = rgb[0], colors[v * 4 + 1] = rgb[1], colors[v * 4 + 2] = rgb[2];
        }
    }
    return colors;
}

std::string cardCoverageJson(const CardMesh& mesh, const CardCoverage& coverage, int worst) {
    auto score = [](const CardCoverageScore& s) {
        return nlohmann::json{{"iou", s.iou}, {"excess", s.excess}, {"seeThrough", s.seeThrough}, {"error", s.error()}};
    };
    nlohmann::json out{{"cards", coverage.cards.size()}, {"views", coverage.views}, {"resolution", coverage.resolution},
                       {"ms", coverage.milliseconds}, {"total", score(coverage.total)}, {"current", cardCoverageMatches(coverage, mesh)}};
    int good = 0, fair = 0, bad = 0;
    for (const CardCoverageScore& s : coverage.cards) {
        const float e = s.error();
        (e <= kCardCoverageGood ? good : e >= kCardCoverageBad ? bad : fair) += 1;
    }
    out["good"] = good, out["fair"] = fair, out["bad"] = bad;
    nlohmann::json list = nlohmann::json::array();
    for (std::size_t k = 0; k < coverage.worst.size() && static_cast<int>(k) < worst; ++k) {
        const std::size_t c = coverage.worst[k];
        nlohmann::json item = score(coverage.cards[c]);
        item["card"] = c;
        const bool known = c < mesh.cards.size() && out["current"].get<bool>();
        item["node"] = known ? cardNodeOf(mesh, mesh.cards[c]) : std::string();
        item["kind"] = known ? kindOf(mesh.cards[c]) : "";
        list.push_back(std::move(item));
    }
    out["worst"] = std::move(list);
    return out.dump();
}

std::string cardCoverageText(const CardMesh& mesh, const CardCoverage& coverage, int worst) {
    const CardCoverageScore& t = coverage.total;
    std::string text = "Coverage " + percent(t.iou) + " (IoU) · excess " + percent(t.excess) + " · see-through " + percent(t.seeThrough);
    int bad = 0;
    for (const CardCoverageScore& s : coverage.cards) bad += s.error() >= kCardCoverageBad ? 1 : 0;
    text += " · " + std::to_string(bad) + " of " + std::to_string(coverage.cards.size()) + " cards red";
    if (!cardCoverageMatches(coverage, mesh)) return text + "\nOut of date: the cards changed since (measure again)";
    std::string list;
    for (std::size_t k = 0; k < coverage.worst.size() && static_cast<int>(k) < worst; ++k) {
        const std::size_t c = coverage.worst[k];
        char buffer[160];
        const std::string& node = cardNodeOf(mesh, mesh.cards[c]);
        std::snprintf(buffer, sizeof buffer, "%scard %zu%s%s%s %.2f", list.empty() ? "" : ", ", c, node.empty() ? "" : " (",
                      node.c_str(), node.empty() ? "" : ")", static_cast<double>(coverage.cards[c].error()));
        list += buffer;
    }
    if (!list.empty()) text += "\nWorst (error): " + list;
    return text;
}

std::shared_ptr<const CardCoverage> CardCoverageCache::update(const std::shared_ptr<const CardMesh>& cards, const StrandSet* strands,
                                                              bool measure, const CardCoverageSettings& settings) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!measure || !cards || (cards == cards_ && coverage_)) return coverage_;
    coverage_ = std::make_shared<const CardCoverage>(measureCardCoverage(*cards, strands, settings));
    cards_ = cards;
    return coverage_;
}

std::shared_ptr<const CardCoverage> CardCoverageCache::last() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return coverage_;
}

void CardCoverageCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    cards_.reset();
    coverage_.reset();
}

}  // namespace groomlab
