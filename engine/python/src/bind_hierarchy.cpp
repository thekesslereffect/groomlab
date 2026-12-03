// SPDX-License-Identifier: Apache-2.0
// GuideHierarchy and what edits it: brushes, guide placement, selection,
// correctives and scalp transfer.

#include "bind_common.h"

#include <optional>
#include <sstream>

#include "groomlab/brush.h"
#include "groomlab/correctives.h"
#include "groomlab/drive_guides.h"
#include "groomlab/groom_transfer.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/guide_selection.h"
#include "groomlab/root_subdivision.h"
#include "groomlab/root_tubes.h"
#include "groomlab/transfer.h"
#include "groomlab/transfer_markers_edit.h"
#include "groomlab/tube_braids.h"

namespace groomlab::py_bind {

namespace {

// BrushSettings with the mask stored alongside (the core keeps a pointer).
struct PyBrushSettings : BrushSettings {
    std::map<GuideId, float> maskStorage;
    bool hasMask = false;

    PyBrushSettings() = default;
    PyBrushSettings(const PyBrushSettings& o) : BrushSettings(o), maskStorage(o.maskStorage), hasMask(o.hasMask) {
        mask = hasMask ? &maskStorage : nullptr;
    }
    PyBrushSettings& operator=(const PyBrushSettings& o) {
        BrushSettings::operator=(o);
        maskStorage = o.maskStorage;
        hasMask = o.hasMask;
        mask = hasMask ? &maskStorage : nullptr;
        return *this;
    }
    void setMask(py::handle m) {
        if (m.is_none()) {
            hasMask = false;
            maskStorage.clear();
            mask = nullptr;
            return;
        }
        maskStorage = m.cast<std::map<GuideId, float>>();
        hasMask = true;
        mask = &maskStorage;
    }
    py::object getMask() const { return hasMask ? py::cast(maskStorage) : py::none(); }
};

BrushWeightFn weightFn(py::handle weight) {
    if (weight.is_none()) return {};
    py::function f = py::reinterpret_borrow<py::function>(weight);
    return [f](const Vec3f& p) { return f(p).cast<float>(); };
}

std::vector<Vec3f> guidePoints(const GuideHierarchy& h, GuideId id) {
    const HierarchyGuide* g = h.guide(id);
    if (!g) throw py::key_error("unknown guide " + std::to_string(id));
    return g->points;
}

std::vector<SectionPoint> sectionPoints(const std::vector<std::pair<float, float>>& points) {
    std::vector<SectionPoint> out;
    out.reserve(points.size());
    for (const auto& [u, v] : points) out.push_back({u, v});
    return out;
}

std::vector<std::pair<float, float>> pairsOf(const std::vector<SectionPoint>& points) {
    std::vector<std::pair<float, float>> out;
    out.reserve(points.size());
    for (const SectionPoint& p : points) out.emplace_back(p.u, p.v);
    return out;
}

// A library shape as a dict: name, points (fitted), smooth, outline (sampled) and corners.
py::dict customShapeDict(const CustomTubeShape& s) {
    py::dict d;
    d["name"] = s.name;
    d["points"] = pairsOf(s.points);
    d["smooth"] = s.smooth;
    d["outline"] = pairsOf(s.outline.points);
    d["corners"] = s.outline.corners;
    return d;
}

}  // namespace

void bindHierarchy(py::module_& m) {
    py::class_<TubeProfile>(m, "TubeProfile",
                            "A guide's tube (groomlab/tube.h): one shape (round, ribbon, teardrop, blade) and "
                            "sections along it: width (half-width, scene units), aspect (height over width) and twist "
                            "(radians), each a list evenly spaced root to tip, linear between.")
        .def(py::init<>())
        .def(py::init([](std::vector<float> width, std::vector<float> aspect, std::vector<float> twist, const std::string& shape) {
                 TubeProfile t;
                 if (!width.empty()) t.width = std::move(width);
                 if (!aspect.empty()) t.aspect = std::move(aspect);
                 if (!twist.empty()) t.twist = std::move(twist);
                 if (!parseTubeShape(shape, &t.shape)) throw py::value_error("unknown tube shape '" + shape + "'");
                 return t;
             }),
             py::arg("width") = std::vector<float>{}, py::arg("aspect") = std::vector<float>{},
             py::arg("twist") = std::vector<float>{}, py::arg("shape") = std::string("round"))
        .def_readwrite("width", &TubeProfile::width)
        .def_readwrite("aspect", &TubeProfile::aspect)
        .def_readwrite("twist", &TubeProfile::twist)
        .def_readwrite("roll_on_scalp", &TubeProfile::rollOnScalp,
                       "Whether the sections roll to lie as the scalp does (off: swept from the root, no twist)")
        .def_property(
            "shape", [](const TubeProfile& t) { return t.shapeName(); },
            [](TubeProfile& t, const std::string& name) {
                if (!parseTubeShape(name, &t.shape)) throw py::value_error("unknown tube shape '" + name + "'");
                t.custom = nullptr;
            },
            "The shape's name: a built-in's (set one here), or a library shape's (set those with "
            "GuideHierarchy.set_tube_shape_of)")
        .def_property(
            "mid_shape",
            [](const TubeProfile& t) -> py::object { return t.midShape ? py::cast(t.midShape->name()) : py::none(); },
            [](TubeProfile& t, const py::object& name) {
                if (name.is_none() || name.cast<std::string>().empty()) {
                    t.midShape.reset();
                    return;
                }
                TubeShapeRef ref;
                if (!tubeShapeByName(name.cast<std::string>(), nullptr, &ref)) {
                    throw py::value_error("unknown tube shape '" + name.cast<std::string>() + "'");
                }
                t.midShape = ref;
            },
            "The mid's profile (t 0.5): a shape's name, or None (halfway between the root's and the tip's). "
            "Set a built-in here; library shapes with GuideHierarchy.set_tube_shape_of(profile='mid')")
        .def_property(
            "tip_shape",
            [](const TubeProfile& t) -> py::object { return t.tipShape ? py::cast(t.tipShape->name()) : py::none(); },
            [](TubeProfile& t, const py::object& name) {
                if (name.is_none() || name.cast<std::string>().empty()) {
                    t.tipShape.reset();
                    return;
                }
                TubeShapeRef ref;
                if (!tubeShapeByName(name.cast<std::string>(), nullptr, &ref)) {
                    throw py::value_error("unknown tube shape '" + name.cast<std::string>() + "'");
                }
                t.tipShape = ref;
            },
            "The tip's profile: a shape's name, or None (the root's). Set a built-in here; library shapes with "
            "GuideHierarchy.set_tube_shape_of(profile='tip')")
        .def_property(
            "root_hold", [](const TubeProfile& t) { return t.rootHold; },
            [](TubeProfile& t, float v) {
                if (!(v >= 0.0f && v <= 1.0f)) throw py::value_error("root_hold: 0 to 1");
                t.rootHold = v;
            },
            "The share of the tube from the root that keeps the root's profile exactly (0 to 1)")
        .def_property(
            "mid_hold", [](const TubeProfile& t) { return t.midHold; },
            [](TubeProfile& t, float v) {
                if (!(v >= 0.0f && v <= 1.0f)) throw py::value_error("mid_hold: 0 to 1");
                t.midHold = v;
            },
            "The share of the tube, centered on mid_at, that keeps the mid's profile exactly (0 to 1)")
        .def_property(
            "tip_hold", [](const TubeProfile& t) { return t.tipHold; },
            [](TubeProfile& t, float v) {
                if (!(v >= 0.0f && v <= 1.0f)) throw py::value_error("tip_hold: 0 to 1");
                t.tipHold = v;
            },
            "The share of the tube up to the tip that keeps the tip's profile exactly (0 to 1)")
        .def_property(
            "mid_at", [](const TubeProfile& t) { return t.midAt; },
            [](TubeProfile& t, float v) {
                if (!(v >= 0.0f && v <= 1.0f)) throw py::value_error("mid_at: 0 to 1");
                t.midAt = v;
            },
            "Where along the tube the mid's profile is (0 root, 1 tip; 0.5 by default)")
        .def_property_readonly("blended", &TubeProfile::blended, "Whether its profiles change along it (a mid or tip unlike the root)")
        .def_readonly("roll", &TubeProfile::roll, "Radians per guide point: the sections turned to lie as the scalp does")
        .def("width_at", &TubeProfile::widthAt, py::arg("t"), "Width at t in [0, 1] along the guide.")
        .def("aspect_at", &TubeProfile::aspectAt, py::arg("t"), "Aspect at t in [0, 1] along the guide.")
        .def("twist_at", &TubeProfile::twistAt, py::arg("t"), "Twist (radians) at t in [0, 1] along the guide.")
        .def("__eq__", [](const TubeProfile& a, const TubeProfile& b) { return a == b; })
        .def("__repr__", [](const TubeProfile& t) {
            std::ostringstream s;
            auto list = [&](const char* name, const std::vector<float>& v) {
                s << name << "=[";
                for (std::size_t i = 0; i < v.size(); ++i) s << (i ? ", " : "") << v[i];
                s << "]";
            };
            s << "TubeProfile(shape='" << t.shapeName() << "', ";
            if (t.midShape) s << "mid_shape='" << t.midShape->name() << "', ";
            if (t.tipShape) s << "tip_shape='" << t.tipShape->name() << "', ";
            list("width", t.width);
            s << ", ";
            list("aspect", t.aspect);
            s << ", ";
            list("twist", t.twist);
            s << ")";
            return s.str();
        });
    m.def("guide_group_name", &guideGroupName, py::arg("text"),
          "A guide group's name as it is kept: one word, spaces, commas and colons as '_' (the ends trimmed).");
    m.def("tube_shapes", &tubeShapeNames, "The tube shapes' names.");
    m.def(
        "tube_outline",
        [](const std::string& shape) {
            TubeShape s = TubeShape::Round;
            if (!parseTubeShape(shape, &s)) throw py::value_error("unknown tube shape '" + shape + "'");
            std::vector<std::pair<float, float>> out;
            for (const SectionPoint& p : tubeOutline(s)) out.emplace_back(p.u, p.v);
            return out;
        },
        py::arg("shape"), "A tube shape's outline: (u, v) points counter-clockwise, in the -1..1 domain.");
    m.def(
        "tube_shape_curve",
        [](const std::vector<std::pair<float, float>>& points, bool smooth) {
            return pairsOf(sampleTubeShapeCurve(sectionPoints(points), smooth));
        },
        py::arg("points"), py::arg("smooth") = true,
        "The closed curve through a custom shape's control points, as sampled (not checked or fitted): what an "
        "editor draws while points move.");
    m.def(
        "mirrored_section_points",
        [](const std::vector<std::pair<float, float>>& points) { return pairsOf(mirroredSectionPoints(sectionPoints(points))); },
        py::arg("points"), "The points made symmetric about the v axis from their right side (tube.h: every host's Mirror).");
    m.def(
        "mirror_partners",
        [](const std::vector<std::pair<float, float>>& points) {
            py::list out;
            for (const int m : mirrorPartners(sectionPoints(points))) out.append(m < 0 ? py::object(py::none()) : py::object(py::int_(m)));
            return out;
        },
        py::arg("points"), "Each point's mirror image's index (its own on the axis; None when it has none), tube.h.");
    m.attr("MIRROR_AXIS") = kMirrorAxis;
    m.def(
        "driver_bind_attach",
        [](const std::string& text, const std::vector<std::uint64_t>& guides, std::uint64_t driver) {
            DriverBind bind = DriverBind::fromJson(text);
            bind.attachGuides(guides, driver);
            return bind.toJson();
        },
        py::arg("bind_json"), py::arg("guides"), py::arg("driver"),
        "The bind (its JSON) with `guides` attached to driver `driver` too (drive_guides.h: every host's).");
    m.def(
        "driver_bind_detach",
        [](const std::string& text, const std::vector<std::uint64_t>& guides, std::optional<std::uint64_t> driver) {
            DriverBind bind = DriverBind::fromJson(text);
            const std::size_t count = bind.detachGuides(guides, driver);
            return py::make_tuple(bind.toJson(), count);
        },
        py::arg("bind_json"), py::arg("guides"), py::arg("driver") = py::none(),
        "(bind_json, count): `guides` detached from `driver` (None: every driver), drive_guides.h.");
    m.def("subdivision_density_map_in", &subdivisionDensityMapIn, py::arg("maps"),
          "The Tube tool's density map among the groom's maps: the one map, else an older numbered one, "
          "else '' (root_subdivision.h, every host's).");
    m.attr("SUBDIVISION_DENSITY_MAP") = kSubdivisionDensityMap;
    m.attr("DEFAULT_SUBDIVISION_DENSITY") = kDefaultSubdivisionDensity;
    m.attr("MAX_TUBE_LEVELS") = kMaxTubeLevels;
    m.def("root_tube_color", [](std::size_t k) { const auto c = rootTubeColor(k); return py::make_tuple(c[0], c[1], c[2]); },
          py::arg("k"), "Root tube k's color, as every host draws it (guide_hierarchy.h rootTubeColor).");
    m.def(
        "tube_card_values",
        [](const std::vector<float>& width, const std::vector<float>& aspect, const std::vector<float>& twist) {
            const TubeCardValues v = tubeCardValues(width, aspect, twist);
            py::dict out;
            out["width"] = v.width;
            out["flatness"] = v.flatness;
            out["twist"] = v.twist;
            return out;
        },
        py::arg("width"), py::arg("aspect"), py::arg("twist"),
        "The Tube card's {width, flatness, twist} for a tube's lists (tube.h tubeCardValues, every host's).");
    m.def("tube_aspect_of_flatness", &tubeAspectOfFlatness, py::arg("flatness"),
          "The aspect the Tube card's Flatness sets (tube.h).");
    m.def("tube_smooth_edit", &tubeSmoothEdit, py::arg("channel"), py::arg("passes") = 3,
          "The Tube card's Smooth as a tube edit's JSON (tube.h tubeSmoothEdit); ValueError for no such channel.");
    m.def("tube_fill_edit", &tubeFillEdit, py::arg("channel"), py::arg("value"),
          "The Tube tool's Fill as a tube edit's JSON (tube.h tubeFillEdit); ValueError for no such channel.");
    m.def("free_tube_shape_name", &freeTubeShapeName, py::arg("base"), py::arg("library"),
          "A new library shape's name: \"<base> 1\", \"<base> 2\"... no built-in or `library` shape has (tube.h).");
    m.def(
        "make_tube_shape",
        [](const std::string& name, const std::vector<std::pair<float, float>>& points, bool smooth) {
            try {
                return customShapeDict(*makeCustomTubeShape(name, sectionPoints(points), smooth));
            } catch (const std::invalid_argument& e) {
                throw py::value_error(e.what());
            }
        },
        py::arg("name"), py::arg("points"), py::arg("smooth") = true,
        "A custom tube shape checked and fitted (tube.h: makeCustomTubeShape) as a dict: name, points (fitted into "
        "the -1..1 square, counter-clockwise), smooth, outline and corners. ValueError, saying what to fix, for a "
        "bad name or outline (too few points, crossing itself, not round its center).");
    m.def(
        "builtin_tube_shape_points",
        [](const std::string& shape) {
            TubeShape s = TubeShape::Round;
            if (!parseTubeShape(shape, &s)) throw py::value_error("unknown tube shape '" + shape + "'");
            bool smooth = true;
            const std::vector<SectionPoint> pts = builtinTubeShapePoints(s, &smooth);
            return py::make_tuple(pairsOf(pts), smooth);
        },
        py::arg("shape"), "Control points drawing a built-in shape closely, and whether they are smooth: (points, smooth).");

    py::class_<GuideGroup>(m, "GuideGroup", "A named set of guides; groups form a tree.")
        .def(py::init<>())
        .def_readwrite("id", &GuideGroup::id)
        .def_readwrite("name", &GuideGroup::name)
        .def_readwrite("parent", &GuideGroup::parent)
        .def_readwrite("segments", &GuideGroup::segments, "Segments the group's new guides get (0: the tool's own)")
        .def("__repr__", [](const GuideGroup& g) {
            return "<GuideGroup id=" + std::to_string(g.id) + " name='" + g.name + "' parent=" + std::to_string(g.parent) + ">";
        });

    py::class_<HierarchyGuide>(m, "HierarchyGuide",
                               "A guide in a GuideHierarchy (a copy: edit through the hierarchy's methods).")
        .def(py::init<>())
        .def_readwrite("id", &HierarchyGuide::id)
        .def_readwrite("group", &HierarchyGuide::group)
        .def_readwrite("own_segments", &HierarchyGuide::ownSegments)
        .def_readwrite("braid", &HierarchyGuide::braid)
        .def_readonly("root_pinned", &HierarchyGuide::rootPinned, "Its tube's root pinned to the scalp (issue 116; set_root_pinned).")
        .def_readonly("root_turn", &HierarchyGuide::rootTurn, "A pinned root's turn (radians) from the scalp's across.")
        .def_readwrite("parent", &HierarchyGuide::parent)
        .def_readwrite("locked", &HierarchyGuide::locked)
        .def_readwrite("root", &HierarchyGuide::root)
        .def_readwrite("tube", &HierarchyGuide::tube)
        .def_readwrite("frame_up", &HierarchyGuide::frameUp)
        .def_readwrite("attributes", &HierarchyGuide::attributes)
        .def_readwrite("point_attributes", &HierarchyGuide::pointAttributes,
                       "Per-point layers: {name: one value per point}, painted along the guide.")
        .def_property("points", [](const HierarchyGuide& g) { return g.points; }, [](HierarchyGuide& g, py::handle p) { g.points = toPoints(p); },
                      "World-space shape.")
        .def_property_readonly("root_local", [](const HierarchyGuide& g) { return g.rootLocal; }, "Shape in the root frame, once bound.")
        .def_property_readonly("frame_up_local", [](const HierarchyGuide& g) { return g.frameUpLocal; })
        .def_property_readonly("offsets", [](const HierarchyGuide& g) { return g.offsets; }, "Following children: shape relative to the parent.")
        .def_property_readonly("is_child", &HierarchyGuide::isChild)
        .def_property_readonly("follows_parent", &HierarchyGuide::followsParent)
        .def("__repr__", [](const HierarchyGuide& g) {
            return "<HierarchyGuide id=" + std::to_string(g.id) + " group=" + std::to_string(g.group) + " parent=" +
                   std::to_string(g.parent) + " points=" + std::to_string(g.points.size()) + ">";
        });

    py::class_<ChildGenerationParams>(m, "ChildGenerationParams", "Settings for GuideHierarchy.generate_children.")
        .def(py::init<>())
        .def(py::init([](std::size_t count, float rootSpread, float tipSpread, float twist, float jitter,
                         float childTubeScale, std::uint64_t seed) {
                 ChildGenerationParams p;
                 p.count = count;
                 p.rootSpread = rootSpread;
                 p.tipSpread = tipSpread;
                 p.twist = twist;
                 p.jitter = jitter;
                 p.childTubeScale = childTubeScale;
                 p.seed = seed;
                 return p;
             }),
             py::arg("count") = 5, py::arg("root_spread") = 0.8f, py::arg("tip_spread") = 1.0f, py::arg("twist") = 0.0f,
             py::arg("jitter") = 0.1f, py::arg("child_tube_scale") = 0.35f, py::arg("seed") = 0)
        .def_readwrite("count", &ChildGenerationParams::count)
        .def_readwrite("root_spread", &ChildGenerationParams::rootSpread)
        .def_readwrite("tip_spread", &ChildGenerationParams::tipSpread)
        .def_readwrite("twist", &ChildGenerationParams::twist)
        .def_readwrite("jitter", &ChildGenerationParams::jitter)
        .def_readwrite("child_tube_scale", &ChildGenerationParams::childTubeScale)
        .def_readwrite("seed", &ChildGenerationParams::seed);

    py::class_<ScalpFit>(m, "ScalpFit",
                         "Where a point of the old scalp lands before the closest-point search when transferring "
                         "a groom to another scalp: identity, or a bounding-box fit.")
        .def(py::init<>())
        .def_readwrite("from_center", &ScalpFit::fromCenter)
        .def_readwrite("to_center", &ScalpFit::toCenter)
        .def_readwrite("scale", &ScalpFit::scale)
        .def("apply", &ScalpFit::apply, py::arg("point"))
        .def_static("identity", &ScalpFit::identity)
        .def_static("bounding_boxes", &ScalpFit::boundingBoxes, py::arg("from_mesh"), py::arg("to_mesh"),
                    "Moves the old scalp's box center onto the new one's and scales by the diagonal ratio.");

    py::class_<TransferMarker>(m, "TransferMarker",
                               "A marker pair for a transfer: a point of the old scalp (old_root, old_point) and the "
                               "matching point of the new one. A side whose root is off its mesh is read at its point.")
        .def(py::init([](const Vec3f& oldPoint, const Vec3f& newPoint, const StrandRoot& oldRoot, const StrandRoot& newRoot) {
                 return TransferMarker{oldRoot, oldPoint, newRoot, newPoint};
             }),
             py::arg("old_point") = Vec3f{}, py::arg("new_point") = Vec3f{}, py::arg("old_root") = StrandRoot{},
             py::arg("new_root") = StrandRoot{})
        .def_readwrite("old_root", &TransferMarker::oldRoot)
        .def_readwrite("old_point", &TransferMarker::oldPoint)
        .def_readwrite("new_root", &TransferMarker::newRoot)
        .def_readwrite("new_point", &TransferMarker::newPoint);
    m.def("transfer_markers_to_json", &transferMarkersToJson, py::arg("markers"));
    m.def("transfer_markers_from_json", &transferMarkersFromJson, py::arg("text"));
    m.def("snap_transfer_markers", &snapTransferMarkers, py::arg("markers"), py::arg("from_mesh"), py::arg("to_mesh"),
          "The markers with both sides on the meshes: roots from points where missing, points from roots.");
    m.def("transfer_methods", [] {
        return std::vector<std::string>{"closest", "bounds", "markersAlign", "markersWarp", "uv"};
    });
    m.def(
        "transferred_scale",
        [](bool scaling, double groomScale, double oldArea, double newArea, bool fitSize) -> py::object {
            const auto s = transferredScale(scaling, groomScale, oldArea, newArea, fitSize);
            if (!s) return py::none();
            return py::make_tuple(s->scale, s->reference);
        },
        py::arg("scaling"), py::arg("groom_scale"), py::arg("old_area"), py::arg("new_area"), py::arg("fit_size"),
        "(scale, reference) of a groom after a transfer (groom_transfer.h transferredScale), or None: the reference stays.");

    py::class_<Similarity>(m, "Similarity", "p -> scale * rotation * p + translation")
        .def_property_readonly("rotation", [](const Similarity& s) {
            return std::vector<Vec3f>{s.rotation.rows[0], s.rotation.rows[1], s.rotation.rows[2]};
        })
        .def_readonly("scale", &Similarity::scale)
        .def_readonly("translation", &Similarity::translation)
        .def("apply", &Similarity::apply, py::arg("point"))
        .def("inverse", &Similarity::inverse);
    m.def("fit_similarity", [](py::handle a, py::handle b) { return fitSimilarity(toPoints(a), toPoints(b)); },
          py::arg("from_points"), py::arg("to_points"), "The least-squares similarity taking one point list onto the other.");

    py::class_<MappedPoint>(m, "MappedPoint")
        .def_readonly("target", &MappedPoint::target)
        .def_readonly("mapped", &MappedPoint::mapped)
        .def_property_readonly("rotation", [](const MappedPoint& p) {
            return std::vector<Vec3f>{p.rotation.rows[0], p.rotation.rows[1], p.rotation.rows[2]};
        })
        .def_readonly("scale", &MappedPoint::scale);

    py::class_<ScalpMapping>(m, "ScalpMapping",
                             "Where points of one scalp land on another, by a transfer method: closest, bounds, "
                             "markersAlign, markersWarp or uv (transfer.h). Keeps both meshes alive.")
        .def(py::init([](std::shared_ptr<ScalpMesh> from, std::shared_ptr<ScalpMesh> to, const std::string& method,
                         const std::vector<TransferMarker>& markers, bool keepLengths) {
                 TransferOptions options;
                 options.method = transferMethodFromName(method);
                 options.markers = markers;
                 options.keepLengths = keepLengths;
                 return std::make_unique<ScalpMapping>(*from, *to, options);
             }),
             py::arg("from_mesh"), py::arg("to_mesh"), py::arg("method") = "closest",
             py::arg("markers") = std::vector<TransferMarker>{}, py::arg("keep_lengths") = false, py::keep_alive<1, 2>(),
             py::keep_alive<1, 3>())
        .def_property_readonly("method", [](const ScalpMapping& s) { return std::string(transferMethodName(s.method())); },
                               "The method used (markersAlign when a warp fell back).")
        .def("map", &ScalpMapping::map, py::arg("old_root"))
        .def("map_point", &ScalpMapping::mapPoint, py::arg("old_position"))
        .def("back", &ScalpMapping::back, py::arg("new_position"), py::arg("new_root") = StrandRoot{})
        .def("apply", &ScalpMapping::apply, py::arg("point"))
        .def("unapply", &ScalpMapping::unapply, py::arg("point"))
        .def_property_readonly("uv_misses", &ScalpMapping::uvMisses);
    m.def("scalp_mapping_warnings",
          [](std::shared_ptr<ScalpMesh> from, std::shared_ptr<ScalpMesh> to, const std::string& method,
             const std::vector<TransferMarker>& markers) {
              TransferOptions options;
              options.method = transferMethodFromName(method);
              options.markers = markers;
              std::vector<std::string> warnings;
              ScalpMapping mapping(*from, *to, options, &warnings);
              return warnings;
          },
          py::arg("from_mesh"), py::arg("to_mesh"), py::arg("method"), py::arg("markers"),
          "The warnings building that mapping gives (a warp falling back to align).");

    // The Transfer Groom windows' marker editor (transfer_markers_edit.h). A side is "old" or
    // "left" (the groom's scalp), "new" or "right" (the new scalp), or a MarkerSide.
    py::enum_<MarkerSide>(m, "MarkerSide").value("OLD", MarkerSide::Old).value("NEW", MarkerSide::New);
    auto sideOf = [](py::handle side) {
        if (py::isinstance<py::str>(side)) {
            const std::string s = side.cast<std::string>();
            if (s == "old" || s == "left") return MarkerSide::Old;
            if (s == "new" || s == "right") return MarkerSide::New;
            throw py::value_error("marker side '" + s + "': old/left or new/right");
        }
        return side.cast<MarkerSide>();
    };
    py::class_<MarkerPoint>(m, "MarkerPoint",
                            "A clicked marker point: its root on the mesh (face -1: position only), its world "
                            "position, and its symmetry group (nonzero: added with its mirror).")
        .def(py::init([](const Vec3f& point, const StrandRoot& root, std::uint32_t group) {
                 return MarkerPoint{root, point, group};
             }),
             py::arg("point") = Vec3f{}, py::arg("root") = StrandRoot{}, py::arg("group") = 0u)
        .def_readwrite("root", &MarkerPoint::root)
        .def_readwrite("point", &MarkerPoint::point)
        .def_readwrite("group", &MarkerPoint::group);
    auto toPoint = [](py::handle p) {
        if (py::isinstance<MarkerPoint>(p)) return p.cast<MarkerPoint>();
        return MarkerPoint{StrandRoot{}, p.cast<Vec3f>(), 0};
    };
    py::class_<TransferMarkerEditor>(m, "TransferMarkerEditor",
                                     "Two ordered marker point lists (old/left and new/right), paired by index, with "
                                     "deletes that take the partner along, symmetry groups and an undo stack.")
        .def(py::init<>())
        .def(py::init<const std::vector<TransferMarker>&>(), py::arg("pairs"))
        .def("reset", &TransferMarkerEditor::reset, py::arg("pairs"), "Both lists from pairs; no history.")
        .def("set_pairs", &TransferMarkerEditor::setPairs, py::arg("pairs"), "Both lists from pairs: one undo step.")
        .def("points", [sideOf](const TransferMarkerEditor& e, py::handle side) { return e.points(sideOf(side)); },
             py::arg("side"))
        .def("count", [sideOf](const TransferMarkerEditor& e, py::handle side) { return e.count(sideOf(side)); },
             py::arg("side"))
        .def("point", [sideOf](const TransferMarkerEditor& e, py::handle side, std::size_t i) {
                 return e.point(sideOf(side), i);
             },
             py::arg("side"), py::arg("index"))
        .def("add", [sideOf, toPoint](TransferMarkerEditor& e, py::handle side, py::handle p) {
                 return e.add(sideOf(side), toPoint(p));
             },
             py::arg("side"), py::arg("point"), "A point (MarkerPoint or x, y, z) at the end; returns its index.")
        .def("add_mirrored",
             [sideOf, toPoint](TransferMarkerEditor& e, py::handle side, py::handle p, py::handle mirror, float merge) {
                 return e.addMirrored(sideOf(side), toPoint(p), toPoint(mirror), merge);
             },
             py::arg("side"), py::arg("point"), py::arg("mirror"), py::arg("merge_distance") = 0.0f,
             "A point and its mirror, one symmetry group (the mirror skipped within merge_distance).")
        .def("removal_set", [sideOf](const TransferMarkerEditor& e, py::handle side, std::size_t i) {
                 return e.removalSet(sideOf(side), i);
             },
             py::arg("side"), py::arg("index"))
        .def("remove", [sideOf](TransferMarkerEditor& e, py::handle side, std::size_t i) {
                 return e.remove(sideOf(side), i);
             },
             py::arg("side"), py::arg("index"), "Deletes a point, its mirror and their partners; returns the indices.")
        .def("move", [sideOf, toPoint](TransferMarkerEditor& e, py::handle side, std::size_t i, py::handle p, bool step) {
                 e.move(sideOf(side), i, toPoint(p), step);
             },
             py::arg("side"), py::arg("index"), py::arg("point"), py::arg("new_step") = true)
        .def("matched", [sideOf](const TransferMarkerEditor& e, py::handle side, std::size_t i) {
                 return e.matched(sideOf(side), i);
             },
             py::arg("side"), py::arg("index"))
        .def("clear", &TransferMarkerEditor::clear)
        .def("undo", &TransferMarkerEditor::undo)
        .def("redo", &TransferMarkerEditor::redo)
        .def_property_readonly("can_undo", &TransferMarkerEditor::canUndo)
        .def_property_readonly("can_redo", &TransferMarkerEditor::canRedo)
        .def_property_readonly("pair_count", &TransferMarkerEditor::pairCount)
        .def_property_readonly("pending_count", &TransferMarkerEditor::pendingCount)
        .def_property_readonly("revision", &TransferMarkerEditor::revision)
        .def("pairs", &TransferMarkerEditor::pairs, "The complete pairs (TransferMarker), in order.")
        .def("summary", &TransferMarkerEditor::summary, "\"6 pairs, 1 unmatched\"");
    m.def("marker_requirement",
          [](const std::string& method, std::size_t pairs) { return markerRequirement(transferMethodFromName(method), pairs); },
          py::arg("method"), py::arg("pairs"), "Why the method cannot run with that many pairs, or \"\".");
    m.def("mirror_x", &mirrorX, py::arg("point"), py::arg("plane_x") = 0.0f);
    m.def("pick_marker_point",
          [](const ScalpMesh& mesh, const Vec3f& origin, const Vec3f& direction) -> py::object {
              MarkerPoint hit;
              if (!pickMarkerPoint(mesh, origin, direction, &hit)) return py::none();
              return py::cast(hit);
          },
          py::arg("mesh"), py::arg("origin"), py::arg("direction"), "The ray's hit as a MarkerPoint, or None.");

    m.attr("NO_GUIDE") = kNoGuide;
    m.attr("NO_GROUP") = kNoGroup;

    py::class_<GuideHierarchy, std::shared_ptr<GuideHierarchy>>(
        m, "GuideHierarchy",
        "Primary guides, children generated inside their parents' tubes, and so on. Children store offsets in "
        "the parent's frame, so editing a parent carries every descendant. Call evaluate(scalp) after edits.")
        .def(py::init<>())
        .def(py::init<const GuideHierarchy&>(), py::arg("other"))
        .def("copy", [](const GuideHierarchy& h) { return GuideHierarchy(h); })
        .def("__copy__", [](const GuideHierarchy& h) { return GuideHierarchy(h); })
        .def("__deepcopy__", [](const GuideHierarchy& h, py::dict) { return GuideHierarchy(h); }, py::arg("memo"))
        // Groups.
        .def("add_group", &GuideHierarchy::addGroup, py::arg("name"), py::arg("parent") = kNoGroup, "Adds a group; returns its ID.")
        .def_property_readonly("groups", [](const GuideHierarchy& h) { return h.groups(); })
        .def("group",
             [](const GuideHierarchy& h, GroupId id) -> py::object {
                 const GuideGroup* g = h.group(id);
                 return g ? py::cast(*g) : py::none();
             },
             py::arg("id"), "The group, or None.")
        .def("find_group", &GuideHierarchy::findGroup, py::arg("name"),
             "Group ID by name (NO_GROUP if absent); a name as typed finds the group it made (guide_group_name).")
        .def("group_depth", &GuideHierarchy::groupDepth, py::arg("id"))
        .def("max_depth", &GuideHierarchy::maxDepth)
        .def("remove_group", &GuideHierarchy::removeGroup, py::arg("id"), "Removes a group, its sub-groups and their guides.")
        .def("rename_group", &GuideHierarchy::renameGroup, py::arg("id"), py::arg("name"))
        .def("set_group_segments", &GuideHierarchy::setGroupSegments, py::arg("id"), py::arg("segments"),
             "Segments the group's new guides get (0 to 256; 0: the tool's own).")
        // Guides.
        .def("add_guide",
             [](GuideHierarchy& h, GroupId group, py::handle points, const TubeProfile& tube, GuideId id) {
                 return h.addGuide(group, toPoints(points), tube, id);
             },
             py::arg("group"), py::arg("points"), py::arg("tube") = TubeProfile{}, py::arg("id") = kNoGuide,
             "Adds a primary guide to a root group; returns its ID.")
        .def("add_guides", &GuideHierarchy::addGuides, py::arg("group"), py::arg("guides"), py::arg("tube") = TubeProfile{},
             "Adds every guide of a GuideSet as primaries of a root group; returns the IDs. Evaluate after.")
        .def_property_readonly("guides", [](const GuideHierarchy& h) { return h.guides(); }, "Every guide, as copies.")
        .def("guide",
             [](const GuideHierarchy& h, GuideId id) -> py::object {
                 const HierarchyGuide* g = h.guide(id);
                 return g ? py::cast(*g) : py::none();
             },
             py::arg("id"), "A copy of the guide, or None.")
        .def("guide_points", &guidePoints, py::arg("id"), "A guide's world points (KeyError for an unknown ID).")
        .def("guide_ids", [](const GuideHierarchy& h) {
                std::vector<GuideId> ids;
                for (const auto& g : h.guides()) ids.push_back(g.id);
                return ids;
            })
        .def("guides_in_group", &GuideHierarchy::guidesInGroup, py::arg("group"))
        .def("children_of", &GuideHierarchy::childrenOf, py::arg("parent"))
        .def("generate_children",
             [](GuideHierarchy& h, GroupId parentGroup, const std::string& childGroupName,
                const ChildGenerationParams& params, py::object parents) {
                 std::vector<GuideId> ids;
                 const std::vector<GuideId>* p = nullptr;
                 if (!parents.is_none()) {
                     ids = parents.cast<std::vector<GuideId>>();
                     p = &ids;
                 }
                 py::gil_scoped_release release;
                 return h.generateChildren(parentGroup, childGroupName, params, p);
             },
             py::arg("parent_group"), py::arg("child_group_name"), py::arg("params") = ChildGenerationParams{},
             py::arg("parents") = py::none(),
             "Generates children for each parent (default: every guide of the group) into a child group; returns it.")
        .def("add_child_guide",
             [](GuideHierarchy& h, GroupId group, GuideId parent, py::handle points, std::optional<TubeProfile> tube) {
                 return h.addChildGuide(group, parent, toPoints(points), std::move(tube));
             },
             py::arg("group"), py::arg("parent"), py::arg("points"), py::arg("tube") = py::none(),
             "Adds a hand-placed child of `parent` with a world shape; returns its ID. Without a tube it takes "
             "the parent's, scaled by 0.35.")
        // Evaluation.
        .def("evaluate", &GuideHierarchy::evaluate, py::arg("scalp") = nullptr, py::call_guard<py::gil_scoped_release>(),
             "Binds guides to the scalp and recomputes every following child. scalp may be None.")
        .def("bound_topology", &GuideHierarchy::boundTopology)
        .def("evaluate_subtrees", &GuideHierarchy::evaluateSubtrees, py::arg("scalp"), py::arg("changed"),
             py::call_guard<py::gil_scoped_release>(), "Re-evaluates the given guides and their descendants.")
        .def("pose", [](GuideHierarchy& h, GuideId id, py::handle points) { h.pose(id, toPoints(points)); }, py::arg("id"), py::arg("points"),
             "Sets a guide's world points for this evaluation only (a simulated pose).")
        .def("evaluate_descendants", &GuideHierarchy::evaluateDescendants, py::arg("scalp"), py::arg("guides"),
             py::call_guard<py::gil_scoped_release>())
        // Hierarchy tools.
        .def("reparent", &GuideHierarchy::reparent, py::arg("guides"), py::arg("new_parent"))
        .def("promote_group", &GuideHierarchy::promoteGroup, py::arg("group"))
        .def("demote_group", &GuideHierarchy::demoteGroup, py::arg("group"), py::arg("new_parent"))
        .def("mirror_group", &GuideHierarchy::mirrorGroup, py::arg("group"), py::arg("axis"), py::arg("center"),
             py::arg("from_positive"), "Mirrors a root group across a plane; returns the new IDs.")
        .def("mirror_all", &GuideHierarchy::mirrorAll, py::arg("axis"), py::arg("center"), py::arg("from_positive"),
             "Makes the whole groom symmetric; returns the new IDs.")
        .def("transfer", py::overload_cast<const ScalpMesh&, const ScalpMesh&, const ScalpFit&>(&GuideHierarchy::transfer),
             py::arg("from_mesh"), py::arg("to_mesh"), py::arg("fit") = ScalpFit{},
             py::call_guard<py::gil_scoped_release>(), "Moves every guide onto another scalp.")
        .def("transfer", py::overload_cast<const ScalpMapping&>(&GuideHierarchy::transfer), py::arg("mapping"),
             py::call_guard<py::gil_scoped_release>(), "Moves every guide onto another scalp by a ScalpMapping.")
        .def("remove_guides", &GuideHierarchy::removeGuides, py::arg("guides"), py::arg("drop_emptied_groups") = false,
             "Removes guides and their descendants (drop_emptied_groups: and the child groups they leave empty).")
        .def("lock", &GuideHierarchy::lock, py::arg("id"))
        .def("unlock", &GuideHierarchy::unlock, py::arg("id"))
        .def("set_points", [](GuideHierarchy& h, GuideId id, py::handle points) { h.setPoints(id, toPoints(points)); }, py::arg("id"), py::arg("points"),
             "Replaces a guide's world shape (a brush edit).")
        .def("resample", &GuideHierarchy::resample, py::arg("ids"), py::arg("segments"), py::arg("group_wide") = false,
             "Rebuilds guides with `segments` segments along their smooth curve, keeping their shape; "
             "frozen guides are left as they are. Picked guides get segments of their own (unless their "
             "group's count); group_wide leaves guides with their own as they are. Returns how many were rebuilt.")
        .def("reset_group_segments", &GuideHierarchy::resetGroupSegments, py::arg("id"),
             "Every guide of the group (frozen ones kept) back to the group's segments, those with their own "
             "too. Returns the segments.")
        .def("set_tube", &GuideHierarchy::setTube, py::arg("id"), py::arg("tube"))
        .def("set_braid", &GuideHierarchy::setBraid, py::arg("ids"), py::arg("braid") = true,
             "Mark (or unmark) these guides' tubes as braids (tube_braids.h). Returns how many changed.")
        .def("set_root_pinned", &GuideHierarchy::setRootPinned, py::arg("ids"), py::arg("pinned") = true,
             "Pin (or unpin) these guides' tube roots to the scalp (issue 116), each keeping the way its root "
             "lies. Returns how many changed.")
        .def("braid_tube_of", [](const GuideHierarchy& h, GuideId id) { return braidTubeOf(h, id); }, py::arg("id"),
             "The marked tube whose braid guide `id` lies in (tube_braids.h braidTubeOf), 0 none.")
        .def(
            "tube_shapes",
            [](const GuideHierarchy& h) {
                py::list out;
                for (const auto& entry : h.tubeShapes()) {
                    py::dict d = customShapeDict(*entry.second);
                    d["users"] = h.tubeShapeUsers(entry.first);
                    d["owned"] = isOwnedTubeShape(entry.first);  // (a root tube's drawn root: no picker lists it)
                    out.append(d);
                }
                return out;
            },
            "The library's custom tube shapes, by name: dicts of name, points, smooth, outline, corners, users, owned "
            "(a root tube's drawn root, which only the root tools change).")
        .def(
            "set_tube_shape",
            [](GuideHierarchy& h, const std::string& name, const std::vector<std::pair<float, float>>& points, bool smooth) {
                try {
                    h.setTubeShape(name, sectionPoints(points), smooth);
                } catch (const std::invalid_argument& e) {
                    throw py::value_error(e.what());
                }
            },
            py::arg("name"), py::arg("points"), py::arg("smooth") = true,
            "Adds a library shape or gives it new points (every guide taking it follows; evaluate after).")
        .def(
            "rename_tube_shape",
            [](GuideHierarchy& h, const std::string& from, const std::string& to) {
                try {
                    h.renameTubeShape(from, to);
                } catch (const std::invalid_argument& e) {
                    throw py::value_error(e.what());
                }
            },
            py::arg("old"), py::arg("new"))
        .def(
            "remove_tube_shape",
            [](GuideHierarchy& h, const std::string& name) {
                try {
                    return h.removeTubeShape(name);
                } catch (const std::invalid_argument& e) {
                    throw py::value_error(e.what());
                }
            },
            py::arg("name"), "Removes a library shape; its guides become round. Returns how many did.")
        .def(
            "set_tube_shape_of",
            [](GuideHierarchy& h, GuideId id, const std::string& name, const std::string& profile) {
                const HierarchyGuide* g = h.guide(id);
                if (!g) throw py::value_error("no guide " + std::to_string(id));
                if (profile != "root" && profile != "mid" && profile != "tip") {
                    throw py::value_error("profile: root, mid or tip");
                }
                TubeProfile tube = g->tube;
                std::optional<TubeShapeRef>& other = profile == "mid" ? tube.midShape : tube.tipShape;
                if (profile != "root" && name.empty()) {
                    other.reset();
                    h.setTube(id, std::move(tube));
                    return;
                }
                TubeShapeRef ref;
                if (!tubeShapeByName(name, &h.tubeShapes(), &ref)) throw py::value_error("no tube shape named '" + name + "'");
                if (profile == "root") {
                    tube.setRootShape(ref);
                } else {
                    other = ref;
                }
                h.setTube(id, std::move(tube));
            },
            py::arg("id"), py::arg("shape"), py::arg("profile") = std::string("root"),
            "Gives a guide a built-in or library shape by name, as its root's, mid's or tip's profile (`profile`; "
            "an empty name unsets the mid's or the tip's).")
        .def_property_readonly("load_warnings", &GuideHierarchy::loadWarnings,
                               "What from_json could not read as saved (guides whose library shape was missing load round).")
        .def("set_attribute", &GuideHierarchy::setAttribute, py::arg("id"), py::arg("name"), py::arg("value"))
        .def("set_point_attribute", &GuideHierarchy::setPointAttribute, py::arg("id"), py::arg("name"), py::arg("values"),
             "Sets a per-point layer (resampled to the guide's points; empty removes it).")
        // Output.
        .def("flatten", &GuideHierarchy::flatten, py::arg("level") = -1, "Guides of every group at a level (-1: deepest) as a GuideSet.")
        .def("flatten_group", &GuideHierarchy::flattenGroup, py::arg("group"))
        .def("effective_attributes", &GuideHierarchy::effectiveAttributes, py::arg("guide"))
        .def("effective_attribute",
             [](const GuideHierarchy& h, GuideId id, const std::string& name) -> py::object {
                 const HierarchyGuide* g = h.guide(id);
                 if (!g) throw py::key_error("unknown guide " + std::to_string(id));
                 float v = 0.0f;
                 if (!h.effectiveAttribute(*g, name, &v)) return py::none();
                 return py::float_(v);
             },
             py::arg("id"), py::arg("name"), "An attribute as inherited down the chain, or None.")
        .def("has_attributes", &GuideHierarchy::hasAttributes)
        .def("effective_point_attributes", &GuideHierarchy::effectivePointAttributes, py::arg("guide"),
             "Per-point layers, own over inherited, each resampled to the guide's points.")
        .def("has_point_attributes", &GuideHierarchy::hasPointAttributes)
        .def("point_attribute_names", &GuideHierarchy::pointAttributeNames)
        .def("attribute_names", &GuideHierarchy::attributeNames)
        .def("remove_attribute", &GuideHierarchy::removeAttribute, py::arg("name"))
        .def("rename_attribute", &GuideHierarchy::renameAttribute, py::arg("old"), py::arg("new"))
        .def("content_hash", &GuideHierarchy::contentHash)
        .def("to_json", &GuideHierarchy::toJson)
        .def_static("from_json", &GuideHierarchy::fromJson, py::arg("text"))
        .def("__len__", [](const GuideHierarchy& h) { return h.guides().size(); })
        .def("__repr__", [](const GuideHierarchy& h) {
            return "<GuideHierarchy groups=" + std::to_string(h.groups().size()) + " guides=" + std::to_string(h.guides().size()) + ">";
        });

    // ---- Brushes -----------------------------------------------------------
    py::enum_<BrushMode>(m, "BrushMode", "Grooming brush modes.")
        .value("Comb", BrushMode::Comb)
        .value("Smooth", BrushMode::Smooth)
        .value("Lift", BrushMode::Lift)
        .value("Length", BrushMode::Length)
        .value("ShapeTube", BrushMode::ShapeTube)
        .value("Attribute", BrushMode::Attribute)
        .value("Twist", BrushMode::Twist)
        .value("Straighten", BrushMode::Straighten)
        .value("Attract", BrushMode::Attract)
        .value("Erase", BrushMode::Erase)
        .value("Cut", BrushMode::Cut)
        .value("Slide", BrushMode::Slide);
    m.def("brush_mode_from_string", &brushModeFromString, py::arg("name"), "Parses a mode name (comb, smooth, lift, ...).");
    m.def("brush_mode_name", &brushModeName, py::arg("mode"));
    py::enum_<TubeChannel>(m, "TubeChannel", "What the Tube brush paints on tube sections.")
        .value("Width", TubeChannel::Width)
        .value("Flatness", TubeChannel::Flatness)
        .value("Twist", TubeChannel::Twist);

    py::class_<PyBrushSettings>(m, "BrushSettings",
                                "A brush: a world-space sphere with smooth falloff. mode, radius, strength, the level "
                                "or group edited, symmetry, collision and an optional soft-selection mask.")
        .def(py::init<>())
        .def(py::init([](BrushMode mode, float radius, float strength) {
                 PyBrushSettings s;
                 s.mode = mode;
                 s.radius = radius;
                 s.strength = strength;
                 return s;
             }),
             py::arg("mode"), py::arg("radius") = 0.25f, py::arg("strength") = 1.0f)
        .def_readwrite("mode", &PyBrushSettings::mode)
        .def_readwrite("radius", &PyBrushSettings::radius)
        .def_readwrite("strength", &PyBrushSettings::strength)
        .def_readwrite("level", &PyBrushSettings::level)
        .def_readwrite("group", &PyBrushSettings::group)
        .def_readwrite("propagate", &PyBrushSettings::propagate)
        .def_readwrite("attribute", &PyBrushSettings::attribute)
        .def_readwrite("value", &PyBrushSettings::value)
        .def_readwrite("pointwise", &PyBrushSettings::pointwise,
                       "Attribute mode: paint a per-point layer along the guides instead of one value per guide.")
        .def_readwrite("whole_guides", &PyBrushSettings::wholeGuides,
                       "Attribute mode: every guide the brush reaches painted all the way, root to tip, by the strength "
                       "alone (no falloff): the Paint brush's Whole Faces on a guide map.")
        .def_property("mask", &PyBrushSettings::getMask, &PyBrushSettings::setMask,
                      "Only these guides ({id: weight}), or None for every target guide.")
        .def_readwrite("mirror_axis", &PyBrushSettings::mirrorAxis)
        .def_readwrite("mirror_center", &PyBrushSettings::mirrorCenter)
        .def_readwrite("collide", &PyBrushSettings::collide)
        .def_readwrite("collide_offset", &PyBrushSettings::collideOffset)
        .def_readwrite("stretch", &PyBrushSettings::stretch)
        .def_readwrite("stretch_adds_points", &PyBrushSettings::stretchAddsPoints)
        .def_readwrite("straighten", &PyBrushSettings::straighten, "Smooth: relax toward the straight line along the root direction.")
        .def_readwrite("tube_channel", &PyBrushSettings::tubeChannel, "Tube brush: width, flatness or twist.")
        .def_readwrite("freeze", &PyBrushSettings::freeze)
        .def_readwrite("hidden_groups", &PyBrushSettings::hiddenGroups);

    m.def("keep_off_scalp", [](py::handle pts, const ScalpMesh& scalp, float offset) { return keepOffScalp(toPoints(pts), scalp, offset); },
          py::arg("points"), py::arg("scalp"), py::arg("offset") = 0.0f, "Pushes a guide's points out of the scalp, lengths kept.");
    m.def("mirror_point", &mirrorPoint, py::arg("point"), py::arg("axis"), py::arg("center"));
    m.def("mirror_vector", &mirrorVector, py::arg("vector"), py::arg("axis"));

    m.def("apply_brush_stamp",
          [](GuideHierarchy& h, const ScalpMesh* scalp, const PyBrushSettings& settings, const Vec3f& center,
             const Vec3f& drag, py::handle weight) {
              if (weight.is_none()) {
                  py::gil_scoped_release release;
                  return applyBrushStamp(h, scalp, settings, center, drag);
              }
              return applyBrushStamp(h, scalp, settings, center, drag, weightFn(weight));
          },
          py::arg("hierarchy"), py::arg("scalp"), py::arg("settings"), py::arg("center"), py::arg("drag") = Vec3f{},
          py::arg("weight") = py::none(),
          "One brush stamp at `center` with the drag since the last stamp; returns the guides changed. "
          "`weight` may be a callable(Vec3) -> float replacing the sphere falloff.");
    m.def("apply_brush_stroke",
          [](GuideHierarchy& h, const ScalpMesh* scalp, const PyBrushSettings& settings, py::handle path) {
              const std::vector<Vec3f> pts = toPoints(path);
              py::gil_scoped_release release;
              return applyBrushStroke(h, scalp, settings, pts);
          },
          py::arg("hierarchy"), py::arg("scalp"), py::arg("settings"), py::arg("path"),
          "A stroke along `path` (stamps at most radius/4 apart); returns the number of distinct guides changed.");

    // The same brushes on flow arrows and part lines (see brush.h for what each mode does to them).
    m.def("apply_brush_stamp_to_flow",
          [](FlowSet& flow, const ScalpMesh& scalp, const PyBrushSettings& settings, const Vec3f& center, const Vec3f& drag,
             py::handle weight) {
              if (weight.is_none()) {
                  py::gil_scoped_release release;
                  return applyBrushStampToFlow(flow, scalp, settings, center, drag);
              }
              return applyBrushStampToFlow(flow, scalp, settings, center, drag, weightFn(weight));
          },
          py::arg("flow"), py::arg("scalp"), py::arg("settings"), py::arg("center"), py::arg("drag") = Vec3f{},
          py::arg("weight") = py::none(),
          "One brush stamp on a FlowSet's pins and sinks (comb, smooth, twist, length, attract, straighten, erase); "
          "returns how many changed.");
    m.def("apply_brush_stroke_to_flow",
          [](FlowSet& flow, const ScalpMesh& scalp, const PyBrushSettings& settings, py::handle path) {
              const std::vector<Vec3f> pts = toPoints(path);
              py::gil_scoped_release release;
              return applyBrushStrokeToFlow(flow, scalp, settings, pts);
          },
          py::arg("flow"), py::arg("scalp"), py::arg("settings"), py::arg("path"),
          "A brush stroke along `path` on a FlowSet; returns the distinct pins and sinks changed.");
    m.def("apply_brush_stamp_to_parts",
          [](PartSet& parts, const ScalpMesh& scalp, const PyBrushSettings& settings, const Vec3f& center, const Vec3f& drag,
             py::handle weight) {
              if (weight.is_none()) {
                  py::gil_scoped_release release;
                  return applyBrushStampToParts(parts, scalp, settings, center, drag);
              }
              return applyBrushStampToParts(parts, scalp, settings, center, drag, weightFn(weight));
          },
          py::arg("parts"), py::arg("scalp"), py::arg("settings"), py::arg("center"), py::arg("drag") = Vec3f{},
          py::arg("weight") = py::none(),
          "One brush stamp on a PartSet's lines (comb, smooth, straighten, attract, cut, erase); returns the parts changed.");
    m.def("apply_brush_stroke_to_parts",
          [](PartSet& parts, const ScalpMesh& scalp, const PyBrushSettings& settings, py::handle path) {
              const std::vector<Vec3f> pts = toPoints(path);
              py::gil_scoped_release release;
              return applyBrushStrokeToParts(parts, scalp, settings, pts);
          },
          py::arg("parts"), py::arg("scalp"), py::arg("settings"), py::arg("path"),
          "A brush stroke along `path` on a PartSet; returns the distinct parts changed.");

    py::class_<PlaceSettings>(m, "PlaceSettings", "How new guides are shaped by place_guide, place_guides and draw_guide.")
        .def(py::init<>())
        .def_readwrite("group", &PlaceSettings::group)
        .def_readwrite("length", &PlaceSettings::length)
        .def_readwrite("segments", &PlaceSettings::segments)
        .def_readwrite("tube", &PlaceSettings::tube)
        .def_readwrite("match_neighbors", &PlaceSettings::matchNeighbors)
        .def_readwrite("spacing", &PlaceSettings::spacing);
    m.def("place_guide",
          [](GuideHierarchy& h, const ScalpMesh& scalp, const PlaceSettings& s, const SurfacePoint& at) {
              return placeGuide(h, scalp, s, at);
          },
          py::arg("hierarchy"), py::arg("scalp"), py::arg("settings"), py::arg("at"),
          "Adds a primary guide at a scalp point; returns its ID.");
    m.def("place_guides",
          [](GuideHierarchy& h, const ScalpMesh& scalp, const PlaceSettings& s, py::handle path) {
              return placeGuides(h, scalp, s, toPoints(path));
          },
          py::arg("hierarchy"), py::arg("scalp"), py::arg("settings"), py::arg("path"),
          "A guide at each path point at least `spacing` from every root of the group; returns the new IDs.");
    m.def("draw_guide",
          [](GuideHierarchy& h, const ScalpMesh& scalp, const PlaceSettings& s, py::handle path) {
              return drawGuide(h, scalp, s, toPoints(path));
          },
          py::arg("hierarchy"), py::arg("scalp"), py::arg("settings"), py::arg("path"),
          "A primary guide shaped like `path`, rooted near path[0]; returns its ID.");
    m.def("place_straight_guide",
          [](GuideHierarchy& h, const ScalpMesh& scalp, const std::string& group, const SurfacePoint& at, float length,
             int segments, const TubeProfile& tube) {
              PlaceSettings s;
              s.group = group;
              s.length = length;
              s.segments = segments;
              s.tube = tube;
              s.matchNeighbors = false;
              return placeGuide(h, scalp, s, at);
          },
          py::arg("hierarchy"), py::arg("scalp"), py::arg("group"), py::arg("at"), py::arg("length"), py::arg("segments"),
          py::arg("tube") = TubeProfile{}, "A straight standing guide (no neighbor matching); returns its ID.");

    // ---- Selection ---------------------------------------------------------
    m.def(
        "guides_at",
        [](const GuideHierarchy& h, int level, const std::string& group, const std::set<std::string>& hidden) {
            return guidesAt(h, level, group, hidden);
        },
        py::arg("hierarchy"), py::arg("level"), py::arg("group") = std::string{}, py::arg("hidden_groups") = std::set<std::string>{},
        "Guides of a level (-1: every level) or of a group, less those of hidden groups.");
    m.def("guides_in_lasso",
          [](const GuideHierarchy& h, const std::vector<GuideId>& candidates, py::function project,
             const std::vector<std::array<float, 2>>& polygon, bool rootsOnly) {
              ViewProjector proj = [project](const Vec3f& world, std::array<float, 2>* view) {
                  py::object r = project(world);
                  if (r.is_none()) return false;
                  *view = r.cast<std::array<float, 2>>();
                  return true;
              };
              return guidesInLasso(h, candidates, proj, polygon, rootsOnly);
          },
          py::arg("hierarchy"), py::arg("candidates"), py::arg("project"), py::arg("polygon"), py::arg("roots_only") = true,
          "Candidates inside a view-space polygon; project(Vec3) returns (x, y) or None when behind the camera.");
    m.def("soft_selection", &softSelection, py::arg("hierarchy"), py::arg("selected"), py::arg("radius"),
          "{id: weight}: selected guides 1, others falling off with root distance to 0 at radius.");
    m.def("mirror_selection", &mirrorSelection, py::arg("hierarchy"), py::arg("selected"), py::arg("axis"),
          py::arg("center"), py::arg("tolerance"), "The guides mirroring the selected ones across a plane.");

    // ---- Correctives ---------------------------------------------------------
    py::class_<CorrectiveLayer>(m, "CorrectiveLayer",
                                "A shot-sculpt layer: per-guide frame-local offsets at a time, with fades or a weight curve.")
        .def(py::init<>())
        .def_readwrite("name", &CorrectiveLayer::name)
        .def_readwrite("time", &CorrectiveLayer::time)
        .def_readwrite("fade_in", &CorrectiveLayer::fadeIn)
        .def_readwrite("fade_out", &CorrectiveLayer::fadeOut)
        .def_readwrite("hold_before", &CorrectiveLayer::holdBefore)
        .def_readwrite("hold_after", &CorrectiveLayer::holdAfter)
        .def_readwrite("weight", &CorrectiveLayer::weight)
        .def_readwrite("enabled", &CorrectiveLayer::enabled)
        .def_readwrite("slot", &CorrectiveLayer::slot)
        .def_readwrite("weight_curve", &CorrectiveLayer::weightCurve)
        .def_readwrite("offsets", &CorrectiveLayer::offsets, "{guide id: [Vec3 per point]} (a copy; assign back to change).")
        .def("weight_at", &CorrectiveLayer::weightAt, py::arg("seconds"))
        .def("__repr__", [](const CorrectiveLayer& l) {
            return "<CorrectiveLayer '" + l.name + "' time=" + std::to_string(l.time) + " guides=" + std::to_string(l.offsets.size()) + ">";
        });

    py::class_<Correctives>(m, "Correctives", "Corrective layers on top of an animated groom.")
        .def(py::init<>())
        .def_readwrite("layers", &Correctives::layers, "The layers (a copy; use layer(name) to edit one in place).")
        .def_property_readonly("empty", &Correctives::empty)
        .def("layer",
             [](Correctives& c, const std::string& name) -> CorrectiveLayer* { return c.layer(name); },
             py::arg("name"), py::return_value_policy::reference_internal, "The layer by name (editable in place), or None.")
        .def("add_layer", [](Correctives& c, const CorrectiveLayer& l) { c.layers.push_back(l); }, py::arg("layer"))
        .def("remove_layer",
             [](Correctives& c, const std::string& name) {
                 if (!c.layer(name)) return false;
                 c.removeLayer(name);
                 return true;
             },
             py::arg("name"), "Remove the layer (correctives.h removeLayer): False when there is none of that name.")
        // The stack's edits, every host's (correctives.h): a layer not there raises ValueError.
        .def("new_layer", &Correctives::addLayer, py::arg("all_frames"), py::arg("seconds"), py::arg("frame"),
             py::arg("fade_in") = 0.0, py::arg("fade_out") = 0.0, py::arg("wanted") = std::string(),
             "A new empty layer on top: on every frame (full weight, held), or a fix at `seconds` fading over the fades "
             "(seconds); named `wanted` or new_layer_name, made free. Its name.")
        .def("new_layer_name", &Correctives::newLayerName, py::arg("all_frames"), py::arg("frame"),
             "sculpt<N> (every frame) or shot<F> (a fix at frame F), before free_layer_name.")
        .def("move_layer", &Correctives::moveLayer, py::arg("name"), py::arg("step"),
             "Moved `step` places up (+) or down the stack, kept within it; its index after.")
        .def("solo_layer", &Correctives::soloLayer, py::arg("name"),
             "Only this layer on; when it is the only one on already, every one comes back. Whether it is soloed now.")
        .def("rename_layer", &Correctives::renameLayer, py::arg("name"), py::arg("wanted"),
             py::arg("taken") = std::vector<std::string>{},
             "Renamed to `wanted` when free and valid (`taken`: names the host holds otherwise); ValueError suggesting one if not.")
        .def("free_layer_name", &Correctives::freeLayerName, py::arg("wanted"), py::arg("current") = std::string(),
             py::arg("taken") = std::vector<std::string>{},
             "A layer's name as every host makes it from `wanted` (letters, digits, _; free among the layers and `taken`).")
        .def("to_json", &Correctives::toJson)
        .def_static("from_json", &Correctives::fromJson, py::arg("text"))
        .def("apply",
             [](const Correctives& c, GuideHierarchy& h, double seconds, const ScalpMesh* scalp, py::object skipOwn) {
                 std::set<GuideId> skip;
                 const std::set<GuideId>* p = nullptr;
                 if (!skipOwn.is_none()) {
                     skip = skipOwn.cast<std::set<GuideId>>();
                     p = &skip;
                 }
                 py::gil_scoped_release release;
                 c.apply(h, seconds, scalp, p);
             },
             py::arg("hierarchy"), py::arg("seconds"), py::arg("scalp") = nullptr, py::arg("skip_own") = py::none(),
             "Applies every enabled layer at `seconds` to an evaluated hierarchy.")
        .def("record", &Correctives::record, py::arg("name"), py::arg("posed"), py::arg("sculpted"), py::arg("seconds"),
             py::arg("scalp") = nullptr,
             "Adds a sculpt (sculpted vs posed) to layer `name`, created at `seconds` if missing; returns the guides that got offsets.");

    // ---- Root-first tubes and the tube hierarchy (root_tubes.h) ----------------------------------
    m.def("outline_centroid", &outlineCentroid, py::arg("outline"), "A closed outline's area centroid (in its Newell plane).");
    m.def("resample_polyline", &resamplePolyline, py::arg("points"), py::arg("count"), "`count` points evenly along a polyline.");
    m.def("polyline_turning", &polylineTurning, py::arg("points"), "How far (radians) a polyline turns, all told.");
    m.def("lean_off", &leanOff, py::arg("direction"), py::arg("normal"), "How far (radians) a direction leans off a normal.");
    m.def("root_path_spans", &rootPathSpans, py::arg("points"), py::arg("size"), py::arg("density") = 1.0f,
          "How many spans a drawn root tube guide gets.");
    m.def("root_tube_guide_path", &rootTubeGuidePath, py::arg("root"), py::arg("normal"), py::arg("path"), py::arg("length"),
          py::arg("segments"), py::arg("size"), py::arg("density") = 1.0f, py::arg("scalp") = nullptr,
          "A root tube's guide points: along a drawn path (smoothed, evenly spaced, clear of the scalp when given) or "
          "straight off the scalp.");
    m.def(
        "scalp_point_normal",
        [](const ScalpMesh& scalp, const Vec3f& p) {
            const ScalpPointNormal q = scalpPointNormal(scalp, p);
            return py::make_tuple(q.point, q.normal);
        },
        py::arg("scalp"), py::arg("point"), "The scalp's nearest point and its smooth normal there: (point, normal).");
    m.def(
        "make_root_tube",
        [](GuideHierarchy& h, const ScalpMesh& scalp, const std::vector<Vec3f>& outline, const std::vector<Vec3f>& path, float length,
           int segments, float taper, float density, const std::string& group) {
            RootTubeOptions o;
            o.length = length;
            o.segments = segments;
            o.taper = taper;
            o.density = density;
            o.group = group;
            return makeRootTube(h, scalp, outline, path, o);
        },
        py::arg("hierarchy"), py::arg("scalp"), py::arg("outline"), py::arg("path") = std::vector<Vec3f>{}, py::arg("length") = 1.0f,
        py::arg("segments") = 12, py::arg("taper") = 0.5f, py::arg("density") = 1.0f, py::arg("group") = std::string(),
        "A root tube grown from its root's outline (and a drawn path); returns its guide's ID.");
    m.def("edit_root_tube", &editRootTube, py::arg("hierarchy"), py::arg("scalp"), py::arg("guide"), py::arg("outline"),
          "A root tube given a new root outline.");
    m.def("root_tubes_of", &rootTubesOf, py::arg("hierarchy"), py::arg("guides") = std::vector<GuideId>{},
          "The root tubes' guide IDs (of `guides`: those among them or their root tubes).");
    m.def("root_tube_outline", &rootTubeOutline, py::arg("hierarchy"), py::arg("scalp"), py::arg("guide"),
          "A root tube's CVs on the scalp, as drawn or last edited.");
    m.def("root_tube_section_outline", &rootTubeSectionOutline, py::arg("hierarchy"), py::arg("scalp"), py::arg("guide"),
          py::arg("on_scalp") = true, "A root tube's root footprint: its shape placed in its root section.");
    m.def("carry_outline", &carryOutline, py::arg("scalp"), py::arg("outline"), py::arg("start"), py::arg("to"),
          py::arg("held") = std::set<int>{}, "An outline carried over the scalp from `start` to `to`, `held` CVs kept.");
    m.def("sealed_cvs", &sealedCvs, py::arg("outline"), py::arg("others"), py::arg("tolerance") = -1.0f,
          "The indices of an outline's CVs lying on one of `others`.");
    m.def(
        "snap_root_cv",
        [](const Vec3f& p, const std::vector<std::vector<Vec3f>>& outlines, const py::function& toScreen, float pixels) {
            Vec3f at = p;
            const RootSnap kind = snapRootCv(
                at, outlines,
                [&](const Vec3f& q) {
                    const py::tuple xy = toScreen(py::make_tuple(q.x, q.y, q.z));
                    return std::array<float, 2>{xy[0].cast<float>(), xy[1].cast<float>()};
                },
                pixels);
            py::object how = py::none();
            if (kind == RootSnap::Cv) how = py::str("cv");
            if (kind == RootSnap::Edge) how = py::str("edge");
            return py::make_tuple(at, how);
        },
        py::arg("point"), py::arg("outlines"), py::arg("to_screen"), py::arg("pixels") = kRootSnapPixels,
        "A point snapped onto the nearest outline's CV, else edge, within `pixels` on screen: (point, 'cv' / 'edge' / None).");
    m.def(
        "duplicate_root_tube",
        [](GuideHierarchy& h, const ScalpMesh& scalp, GuideId guide, const Vec3f& to, std::optional<Vec3f> start) {
            return duplicateRootTube(h, scalp, guide, to, start ? &*start : nullptr);
        },
        py::arg("hierarchy"), py::arg("scalp"), py::arg("guide"), py::arg("to"), py::arg("start") = py::none(),
        "A copy of a root tube and its tube hierarchy set down at `to`; returns its guide's ID.");
    m.def("delete_root_tubes", &deleteRootTubes, py::arg("hierarchy"), py::arg("scalp"), py::arg("guides"),
          "Root tubes removed with their tube hierarchy; returns how many guides went.");
    m.def("root_footprint_error", &rootFootprintError, py::arg("hierarchy"), py::arg("scalp"), py::arg("guide"),
          "How far a root tube's footprint lies off its kept outline (a share of its size).");
    m.def("tube_level_group", &tubeLevelGroup, py::arg("base"), py::arg("level"), "Level `level`'s group in `base`'s hierarchy.");
    m.def(
        "tube_levels",
        [](const GuideHierarchy& h, const std::vector<GuideId>& guides, const std::string& picked) {
            const TubeLevels t = tubeLevels(h, guides, picked);
            py::dict d;
            d["base"] = t.base.empty() ? py::object(py::none()) : py::object(py::str(t.base));
            d["levels"] = t.levels;
            return d;
        },
        py::arg("hierarchy"), py::arg("guides") = std::vector<GuideId>{}, py::arg("picked") = std::string(),
        "The tube hierarchy's base group and each level's group: {'base', 'levels'}.");
    m.def("add_tube_level", &addTubeLevel, py::arg("hierarchy"), py::arg("scalp"), py::arg("guides") = std::vector<GuideId>{},
          py::arg("picked") = std::string(), "Splits the leaf tubes in two (Add); returns how many were split.");
    m.def("remove_tube_level", &removeTubeLevel, py::arg("hierarchy"), py::arg("scalp"), py::arg("base"),
          py::arg("guides") = std::vector<GuideId>{}, "Undoes a split (Remove); returns how many guides went (0: a whole level).");
    m.def("tube_level_visibility", &tubeLevelVisibility, py::arg("hierarchy"), py::arg("base"), py::arg("level"),
          py::arg("locked") = 0, "Each level's group and whether it shows with level `level` shown (`locked`: that level alone, Lock view).");
}

}  // namespace groomlab::py_bind
