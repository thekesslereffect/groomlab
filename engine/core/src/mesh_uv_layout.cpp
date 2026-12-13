// SPDX-License-Identifier: Apache-2.0
// A To Mesh's UV layouts (strand_geometry.h MeshUvLayout): every piece of the mesh (a scale, a
// strand's tube, an instance) an island of its own, sized by its surface's area so all share one
// texel density, packed in rows (never turned) into the 0-1 tile or across a range of UDIMs, in
// the order of the attributes picked; and the attributes a UDIM layout can be ordered by.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "groomlab/graph.h"
#include "groomlab/node_catalog.h"
#include "groomlab/random.h"
#include "groomlab/strand_geometry.h"

namespace groomlab {

using json = nlohmann::json;

namespace {

constexpr int kFirstUdim = 1001;
constexpr int kMostUdim = 1999;  // ten to a row, a hundred rows

std::uint64_t hashText(const std::string& text) {
    std::uint64_t h = hash64(0x7E47u);
    for (const char c : text) h = hashCombine(h, static_cast<unsigned char>(c));
    return h;
}

// A piece's island: where its UVs lie (its bounding box) and how many scene units one of their
// units is (its surface's area over its UVs' area, square-rooted).
struct Island {
    std::size_t piece = 0;
    float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
    float scale = 1.0f;   // scene units per UV unit across (u)
    float scaleV = 1.0f;  // and along (v)
    float w = 0.0f, h = 0.0f;  // its size in scene units
    // Its kind among the strict attributes (MeshUvLayout::strict: which raise it; -1 none read):
    // a kind its own tiles.
    std::int64_t group = 0;
    // Where it went: its tile (from 0) and its corner in it.
    int tile = 0;
    float x = 0.0f, y = 0.0f;
};

// The islands packed in rows into `tiles` tiles at `s` UV units per scene unit, `pad` UV units
// apart and from the tiles' edges, in their order; false when they do not all fit.
bool pack(std::vector<Island>& islands, float s, float pad, int tiles) {
    int tile = 0;
    float x = pad, y = pad, row = 0.0f;
    bool any = false;  // anything in this tile yet
    std::int64_t group = islands.empty() ? 0 : islands.front().group;
    for (Island& is : islands) {
        const float w = is.w * s, h = is.h * s;
        if (w + 2.0f * pad > 1.0f || h + 2.0f * pad > 1.0f) return false;
        if (is.group != group) {  // another kind: a tile of its own
            group = is.group;
            if (any) {
                if (++tile >= tiles) return false;
                x = pad;
                y = pad;
                row = 0.0f;
                any = false;
            }
        }
        if (x + w + pad > 1.0f) {  // the next row
            x = pad;
            y += row + pad;
            row = 0.0f;
        }
        if (y + h + pad > 1.0f) {  // the next tile
            if (++tile >= tiles) return false;
            x = pad;
            y = pad;
            row = 0.0f;
        }
        is.tile = tile;
        is.x = x;
        is.y = y;
        any = true;
        x += w + pad;
        row = std::max(row, h);
    }
    return true;
}

float polygonArea2d(const std::vector<float>& u, const std::vector<float>& v) {
    float a = 0.0f;
    for (std::size_t k = 0; k < u.size(); ++k) {
        const std::size_t j = (k + 1) % u.size();
        a += u[k] * v[j] - u[j] * v[k];
    }
    return 0.5f * std::abs(a);
}

}  // namespace

std::uint64_t MeshUvLayout::hash() const {
    if (mode == Mode::Keep) return 0;
    std::uint64_t h = hashCombine(hash64(0x0D1Au), static_cast<std::uint64_t>(mode));
    h = hashCombine(h, static_cast<std::uint64_t>(from));
    h = hashCombine(h, static_cast<std::uint64_t>(to));
    h = hashCombine(h, static_cast<std::uint64_t>(resolution));
    h = hashCombine(h, static_cast<std::uint64_t>(padding));
    for (std::size_t i = 0; i < by.size(); ++i) h = hashCombine(hashCombine(h, hashText(by[i])), strictAt(i) ? 1u : 2u);
    // The values themselves: a map painted anew lays the pieces out anew.
    if (keys) {
        std::uint64_t values = 0;
        for (const auto& [id, list] : *keys) {
            std::uint64_t one = hash64(id);
            for (const float f : list) {
                std::uint32_t bits = 0;
                std::memcpy(&bits, &f, sizeof bits);
                one = hashCombine(one, bits);
            }
            values += one;  // (order free: the map's order is not the strands')
        }
        h = hashCombine(h, values);
    }
    return h;
}

MeshUvLayout meshUvLayoutFromJson(const std::string& applied) {
    MeshUvLayout layout;
    if (applied.find_first_not_of(" \t\r\n") == std::string::npos) return layout;
    const json j = json::parse(applied, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return layout;
    const std::string mode = j.value("mode", std::string("keep"));
    layout.mode = mode == "tile" ? MeshUvLayout::Mode::Tile : mode == "udim" ? MeshUvLayout::Mode::Udim : MeshUvLayout::Mode::Keep;
    const auto number = [&](const char* key, int fallback) {
        const auto it = j.find(key);
        return it != j.end() && it->is_number() ? static_cast<int>(it->get<double>()) : fallback;
    };
    layout.from = std::clamp(number("from", kFirstUdim), kFirstUdim, kMostUdim);
    layout.to = std::clamp(number("to", layout.from), layout.from, kMostUdim);
    layout.resolution = std::clamp(number("resolution", 4096), 16, 65536);
    layout.padding = std::clamp(number("padding", 16), 0, 4096);
    if (layout.mode == MeshUvLayout::Mode::Tile) layout.from = layout.to = kFirstUdim;
    if (layout.mode == MeshUvLayout::Mode::Udim) {
        const auto by = j.find("by");
        if (by != j.end() && by->is_array()) {
            for (const json& b : *by) {
                if (b.is_string() && !b.get<std::string>().empty()) layout.by.push_back(b.get<std::string>());
            }
        }
        const auto strict = j.find("strict");
        if (strict != j.end() && strict->is_array()) {
            for (const json& b : *strict) layout.strict.push_back(b.is_boolean() ? (b.get<bool>() ? 1 : 0) : 1);
        }
    }
    return layout;
}

MeshUvReport layoutMeshUvs(StrandMesh& out, const MeshUvLayout& layout) {
    MeshUvReport report;
    if (layout.mode == MeshUvLayout::Mode::Keep) return report;
    RachisMesh& m = out.mesh;
    const std::size_t faces = m.faceCounts.size();
    if (faces == 0 || m.faceFeather.size() != faces) return report;

    // Each piece's corners their own UVs (a UV two pieces shared, one each), and its island.
    std::size_t pieces = 0;
    for (const int f : m.faceFeather) pieces = std::max(pieces, static_cast<std::size_t>(std::max(f, 0)) + 1);
    std::vector<float> u, v;
    std::vector<int> faceUVs(m.faceUVs.size());
    std::map<std::pair<int, int>, int> made;  // (piece, old uv) -> new uv
    std::vector<double> uvArea(pieces, 0.0), area(pieces, 0.0);
    // Per piece, the scene length its edges running along u (and along v) span per UV unit:
    // sums of length * |du| and du^2 (least squares), so an island takes its surface's proportions.
    std::vector<double> lu(pieces, 0.0), uu(pieces, 0.0), lv(pieces, 0.0), vv(pieces, 0.0);
    std::vector<char> has(pieces, 0);
    std::vector<Island> islands(pieces);
    for (std::size_t p = 0; p < pieces; ++p) {
        islands[p].piece = p;
        islands[p].u0 = islands[p].v0 = std::numeric_limits<float>::max();
        islands[p].u1 = islands[p].v1 = -std::numeric_limits<float>::max();
    }
    std::vector<float> fu, fv;
    std::size_t corner = 0;
    for (std::size_t f = 0; f < faces; ++f) {
        const int count = m.faceCounts[f];
        const int piece = std::max(m.faceFeather[f], 0);
        Island& is = islands[static_cast<std::size_t>(piece)];
        has[static_cast<std::size_t>(piece)] = 1;
        fu.clear();
        fv.clear();
        Vec3f cross{0.0f, 0.0f, 0.0f};
        const Vec3f& first = m.points[static_cast<std::size_t>(m.faceVertices[corner])];
        for (int c = 0; c < count; ++c) {
            const std::size_t k = corner + static_cast<std::size_t>(c);
            const int old = m.faceUVs[k];
            auto it = made.find({piece, old});
            if (it == made.end()) {
                it = made.emplace(std::make_pair(piece, old), static_cast<int>(u.size())).first;
                u.push_back(m.u[static_cast<std::size_t>(old)]);
                v.push_back(m.v[static_cast<std::size_t>(old)]);
            }
            faceUVs[k] = it->second;
            const float a = m.u[static_cast<std::size_t>(old)], b = m.v[static_cast<std::size_t>(old)];
            fu.push_back(a);
            fv.push_back(b);
            is.u0 = std::min(is.u0, a);
            is.v0 = std::min(is.v0, b);
            is.u1 = std::max(is.u1, a);
            is.v1 = std::max(is.v1, b);
            {
                const std::size_t next = corner + static_cast<std::size_t>((c + 1) % count);
                const int nextUv = m.faceUVs[next];
                const float du = std::abs(m.u[static_cast<std::size_t>(nextUv)] - a), dv = std::abs(m.v[static_cast<std::size_t>(nextUv)] - b);
                const float len = (m.points[static_cast<std::size_t>(m.faceVertices[next])] - m.points[static_cast<std::size_t>(m.faceVertices[k])]).length();
                const auto q = static_cast<std::size_t>(piece);
                if (du > 3.0f * dv) {
                    lu[q] += static_cast<double>(len) * du;
                    uu[q] += static_cast<double>(du) * du;
                } else if (dv > 3.0f * du) {
                    lv[q] += static_cast<double>(len) * dv;
                    vv[q] += static_cast<double>(dv) * dv;
                }
            }
            if (c >= 2) {
                const Vec3f& p1 = m.points[static_cast<std::size_t>(m.faceVertices[k - 1])];
                const Vec3f& p2 = m.points[static_cast<std::size_t>(m.faceVertices[k])];
                cross += (p1 - first).cross(p2 - first);
            }
        }
        uvArea[static_cast<std::size_t>(piece)] += polygonArea2d(fu, fv);
        area[static_cast<std::size_t>(piece)] += 0.5 * static_cast<double>(cross.length());
        corner += static_cast<std::size_t>(std::max(count, 0));
    }

    // The islands' sizes in scene units: their UVs' box times the scene units one UV unit spans.
    std::vector<Island> placed;
    placed.reserve(pieces);
    double total = 0.0;  // their boxes' area, square scene units
    float largest = 0.0f;
    for (std::size_t p = 0; p < pieces; ++p) {
        if (!has[p]) continue;
        Island is = islands[p];
        const float bw = std::max(is.u1 - is.u0, 1e-6f), bh = std::max(is.v1 - is.v0, 1e-6f);
        const double uvs = uvArea[p] > 1e-12 ? uvArea[p] : static_cast<double>(bw) * bh;
        const double even = area[p] > 0.0 ? std::sqrt(area[p] / uvs) : 0.0;
        double su = even, sv = even;
        if (uu[p] > 1e-12 && vv[p] > 1e-12 && even > 0.0) {
            // Its own proportions (a long strand's tube taller than a short one's), its area kept.
            const double ratio = (lu[p] / uu[p]) / (lv[p] / vv[p]);
            if (ratio > 0.0 && std::isfinite(ratio)) {
                su = even * std::sqrt(ratio);
                sv = even / std::sqrt(ratio);
            }
        }
        is.scale = static_cast<float>(su);
        is.scaleV = static_cast<float>(sv);
        if (!(is.scale > 0.0f) || !std::isfinite(is.scale)) is.scale = 1e-6f;
        if (!(is.scaleV > 0.0f) || !std::isfinite(is.scaleV)) is.scaleV = is.scale;
        is.w = bw * is.scale;
        is.h = bh * is.scaleV;
        total += static_cast<double>(is.w) * is.h;
        largest = std::max({largest, is.w, is.h});
        placed.push_back(is);
    }
    if (placed.empty()) return report;

    // Their order: UDIM by the attributes, the highest values first (what the first attribute
    // raises, a bulge painted, in the first UDIMs; the next where it ties; a piece of no values
    // last), else tallest first (rows packed tighter). Ties by piece.
    const int tiles = layout.mode == MeshUvLayout::Mode::Udim ? std::max(1, layout.to - layout.from + 1) : 1;
    std::string strictNote;
    if (layout.mode == MeshUvLayout::Mode::Udim && layout.keys && !layout.by.empty()) {
        const auto& keys = *layout.keys;
        const auto valuesOf = [&](const Island& is) -> const std::vector<float>* {
            if (is.piece >= out.pieceStrands.size() || out.pieceStrands[is.piece] == StrandMesh::kNoStrand) return nullptr;
            const auto it = keys.find(out.pieceStrands[is.piece]);
            return it == keys.end() ? nullptr : &it->second;
        };
        // Grouped attributes (the Grouped switches; `strict` in the settings): each piece's kind, which of them raise it above their lowest value
        // (a hundredth of their range over it: what the map leaves unpainted).
        const std::size_t count = layout.by.size();
        std::vector<float> lowest(count, std::numeric_limits<float>::max()), highest(count, -std::numeric_limits<float>::max());
        for (const Island& is : placed) {
            if (const std::vector<float>* k = valuesOf(is)) {
                for (std::size_t i = 0; i < count && i < k->size(); ++i) {
                    lowest[i] = std::min(lowest[i], (*k)[i]);
                    highest[i] = std::max(highest[i], (*k)[i]);
                }
            }
        }
        std::set<std::int64_t> groups;
        for (Island& is : placed) {
            const std::vector<float>* k = valuesOf(is);
            is.group = k ? 0 : -1;
            for (std::size_t i = 0; k && i < count && i < k->size() && i < 62; ++i) {
                if (!layout.strictAt(i) || !(highest[i] > lowest[i])) continue;
                if ((*k)[i] > lowest[i] + 0.01f * (highest[i] - lowest[i])) is.group |= std::int64_t{1} << i;
            }
            groups.insert(is.group);
        }
        if (static_cast<int>(groups.size()) > tiles) {  // more kinds than UDIMs: they share
            for (Island& is : placed) is.group = 0;
            char note[160];
            std::snprintf(note, sizeof note, " (grouped attributes ignored: %zu kinds of scale need as many UDIMs, %d given)",
                          groups.size(), tiles);
            strictNote = note;
        }
        std::stable_sort(placed.begin(), placed.end(), [&](const Island& a, const Island& b) {
            // Kinds by the grouped attributes that raise them, the first attribute's first (raised
            // by it before not; then by the next), the unraised after, none read last.
            if (a.group != b.group) {
                if (a.group < 0 || b.group < 0) return b.group < 0;
                const std::int64_t differ = a.group ^ b.group;
                const std::int64_t first = differ & -differ;  // the first attribute they differ by
                return (a.group & first) != 0;
            }
            const std::vector<float>*ka = valuesOf(a), *kb = valuesOf(b);
            if (!ka || !kb) return ka && !kb;
            for (std::size_t i = 0; i < ka->size() && i < kb->size(); ++i) {
                if ((*ka)[i] != (*kb)[i]) return (*ka)[i] > (*kb)[i];
            }
            return a.piece < b.piece;
        });
    } else {
        std::stable_sort(placed.begin(), placed.end(), [](const Island& a, const Island& b) {
            return a.h != b.h ? a.h > b.h : a.piece < b.piece;
        });
    }

    // As large as they all fit: the most UV units per scene unit (bisected), the padding in pixels.
    float pad = static_cast<float>(layout.padding) / static_cast<float>(std::max(layout.resolution, 1));
    float hi = std::min(1.0f / std::max(largest, 1e-12f), static_cast<float>(std::sqrt(static_cast<double>(tiles) / std::max(total, 1e-24))));
    float lo = 0.0f;
    if (!pack(placed, hi * 1e-4f, pad, tiles)) pad = 0.0f;  // so many the padding alone fills the tiles
    for (int it = 0; it < 40; ++it) {
        const float mid = 0.5f * (lo + hi);
        if (pack(placed, mid, pad, tiles)) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    const float s = lo;
    pack(placed, s, pad, tiles);

    // Each piece's UVs into its island.
    std::vector<int> tileOf(pieces, -1);
    std::vector<const Island*> islandOf(pieces, nullptr);
    int used = 0;
    for (const Island& is : placed) {
        islandOf[is.piece] = &is;
        used = std::max(used, is.tile + 1);
    }
    std::vector<float> nu(u.size()), nv(v.size());
    for (const auto& [key, uv] : made) {
        const Island* is = islandOf[static_cast<std::size_t>(key.first)];
        if (!is) continue;
        const int udim = layout.from + is->tile - kFirstUdim;
        const float tu = static_cast<float>(udim % 10), tv = static_cast<float>(udim / 10);
        nu[static_cast<std::size_t>(uv)] = tu + is->x + (u[static_cast<std::size_t>(uv)] - is->u0) * is->scale * s;
        nv[static_cast<std::size_t>(uv)] = tv + is->y + (v[static_cast<std::size_t>(uv)] - is->v0) * is->scaleV * s;
    }
    m.u = std::move(nu);
    m.v = std::move(nv);
    m.faceUVs = std::move(faceUVs);
    // (A second UV set kept per old UV: it follows the new ones' order.)
    if (!out.u2.empty() && out.u2.size() == out.v2.size()) {
        std::vector<float> u2(m.u.size(), 0.0f), v2(m.v.size(), 0.0f);
        for (const auto& [key, uv] : made) {
            if (static_cast<std::size_t>(key.second) < out.u2.size()) {
                u2[static_cast<std::size_t>(uv)] = out.u2[static_cast<std::size_t>(key.second)];
                v2[static_cast<std::size_t>(uv)] = out.v2[static_cast<std::size_t>(key.second)];
            }
        }
        out.u2 = std::move(u2);
        out.v2 = std::move(v2);
    }

    report.islands = placed.size();
    report.tiles = used;
    report.pixelsPerUnit = s * static_cast<float>(layout.resolution);
    report.perTile = used > 0 ? static_cast<float>(placed.size()) / static_cast<float>(used) : 0.0f;
    char text[256];
    const std::string size = layout.resolution % 1024 == 0 ? std::to_string(layout.resolution / 1024) + "k" : std::to_string(layout.resolution);
    if (layout.mode == MeshUvLayout::Mode::Tile) {
        std::snprintf(text, sizeof text, "%zu islands in one tile: %.3g px per scene unit at %s", report.islands,
                      static_cast<double>(report.pixelsPerUnit), size.c_str());
    } else {
        std::snprintf(text, sizeof text, "%zu islands in %d UDIMs (%d-%d): about %.0f per tile, %.3g px per scene unit at %s",
                      report.islands, used, layout.from, layout.from + used - 1, static_cast<double>(report.perTile),
                      static_cast<double>(report.pixelsPerUnit), size.c_str());
    }
    report.text = std::string(text) + strictNote;
    return report;
}

std::string meshUvAttributesJson(const std::string& graphJson, const std::string& toMesh) {
    json out = json::array();
    const json graph = json::parse(graphJson.empty() ? std::string("{}") : graphJson, nullptr, false);
    if (graph.is_discarded() || !graph.is_object()) return out.dump();
    std::map<std::string, const json*> nodes;
    if (graph.contains("nodes") && graph["nodes"].is_array()) {
        for (const json& n : graph["nodes"]) {
            if (n.is_object() && n.contains("name") && n["name"].is_string()) nodes[n["name"].get<std::string>()] = &n;
        }
    }
    if (!nodes.count(toMesh)) return out.dump();
    std::multimap<std::string, std::string> feeds;  // node -> the nodes feeding it
    if (graph.contains("connections") && graph["connections"].is_array()) {
        for (const json& c : graph["connections"]) {
            if (c.is_object() && c.value("to", std::string()).size() && c.value("from", std::string()).size()) {
                feeds.emplace(c["to"].get<std::string>(), c["from"].get<std::string>());
            }
        }
    }
    // Upstream, nearest first (breadth first), each node once.
    std::vector<std::string> order;
    std::set<std::string> seen{toMesh};
    std::vector<std::string> front{toMesh};
    while (!front.empty()) {
        std::vector<std::string> next;
        for (const std::string& name : front) {
            const auto range = feeds.equal_range(name);
            for (auto it = range.first; it != range.second; ++it) {
                if (seen.insert(it->second).second) {
                    order.push_back(it->second);
                    next.push_back(it->second);
                }
            }
        }
        front = std::move(next);
    }
    const OperatorRegistry& registry = OperatorRegistry::instance();
    for (const std::string& name : order) {
        const auto found = nodes.find(name);
        if (found == nodes.end()) continue;
        const std::string type = found->second->value("type", std::string());
        if (type.empty() || !registry.contains(type)) continue;
        const std::unique_ptr<Operator> op = registry.create(type);
        const std::string node = paramLabel(name);
        for (const ParamSpec& spec : op->paramSpecs()) {
            if (spec.stored || !paramMappable(spec)) continue;
            out.push_back({{"key", name + "." + spec.name},
                           {"label", node + ": " + (spec.label.empty() ? paramLabel(spec.name) : spec.label)}});
        }
    }
    return out.dump();
}

std::string meshUvSettingsJson(const std::string& graphJson, const std::string& toMesh) {
    const json graph = json::parse(graphJson.empty() ? std::string("{}") : graphJson, nullptr, false);
    if (graph.is_discarded() || !graph.is_object() || !graph.contains("nodes") || !graph["nodes"].is_array()) return {};
    for (const json& n : graph["nodes"]) {
        if (!n.is_object() || n.value("name", std::string()) != toMesh) continue;
        const json params = n.value("params", json::object());
        const auto text = [&](const char* key, const char* fallback) {
            const auto it = params.find(key);
            return it != params.end() && it->is_string() ? it->get<std::string>() : std::string(fallback);
        };
        const auto number = [&](const char* key, double fallback) {
            const auto it = params.find(key);
            return it != params.end() && it->is_number() ? it->get<double>() : fallback;
        };
        const std::string mode = text("uvMode", "keep");
        json out = {{"mode", mode}};
        if (mode == "keep") return out.dump();
        out["resolution"] = 4096;  // (the padding is in a 4K map's pixels)
        out["padding"] = std::max(0, static_cast<int>(number("padding", 16)));
        if (mode == "udim") {
            const int from = std::clamp(static_cast<int>(number("udimFrom", kFirstUdim)), kFirstUdim, kMostUdim);
            out["from"] = from;
            out["to"] = std::clamp(static_cast<int>(number("udimTo", 1010)), from, kMostUdim);
            json by = json::array(), strict = json::array();
            const int shown = std::clamp(static_cast<int>(number("udimAttributes", 2)), 1, 8);
            for (int i = 1; i <= shown; ++i) {
                const std::string key = text(("udimBy" + std::to_string(i)).c_str(), "");
                if (key.empty()) continue;
                by.push_back(key);
                const auto it = params.find("udimStrict" + std::to_string(i));
                strict.push_back(it == params.end() || !it->is_boolean() || it->get<bool>());
            }
            out["by"] = by;
            out["strict"] = strict;
        }
        return out.dump();
    }
    return {};
}

}  // namespace groomlab
