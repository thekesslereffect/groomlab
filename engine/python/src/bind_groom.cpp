// SPDX-License-Identifier: Apache-2.0
// Whole grooms and their files, parts, flow fields, render-time LOD, game
// cards and the USD writer.

#include "bind_common.h"

#include <set>
#include <sstream>

#include "groomlab/editor/graph_edits.h"
#include "groomlab/asset_files.h"
#include "groomlab/color_patterns.h"
#include "groomlab/hair_color.h"
#include "groomlab/display.h"
#include "groomlab/card_coverage.h"
#include "groomlab/card_files.h"
#include "groomlab/engine_cards.h"
#include "groomlab/card_maps.h"
#include "groomlab/card_presets.h"
#include "groomlab/cards.h"
#include "groomlab/flow.h"
#include "groomlab/frame_time.h"
#include "groomlab/groom.h"
#include "groomlab/groom_file.h"
#include "groomlab/groom_library.h"
#include "groomlab/groom_link.h"
#include "groomlab/groom_package.h"
#include "groomlab/instances.h"
#include "groomlab/lod.h"
#include "groomlab/parts.h"
#include "groomlab/groom_placing.h"
#include "groomlab/patch_placement.h"
#include "groomlab/paths.h"
#include "groomlab/png.h"
#include "groomlab/ptex.h"
#include "groomlab/scalp_maps.h"
#include "groomlab/usd_writer.h"
#include "groomlab/vrscene_writer.h"

namespace groomlab::py_bind {

namespace {

template <class T>
std::shared_ptr<T> mutableShared(const std::shared_ptr<const T>& p) {
    return std::const_pointer_cast<T>(p);
}

// CardBakeSettings with the scalp kept alive.
struct PyCardBakeSettings : CardBakeSettings {
    std::shared_ptr<ScalpMesh> scalpRef;
    void setScalp(std::shared_ptr<ScalpMesh> s) {
        scalpRef = std::move(s);
        scalp = scalpRef.get();
    }
};

ArrayView bytesView(py::object owner, const std::vector<std::uint8_t>& v, int size, int channels) {
    if (channels == 1) return makeView(std::move(owner), v.data(), {size, size}, true);
    return makeView(std::move(owner), v.data(), {size, size, channels}, true);
}

}  // namespace

void bindGroom(py::module_& m) {
    // ---- Parts ---------------------------------------------------------------
    py::class_<Part>(m, "Part", "A parting line on the scalp: a name and roots along the line.")
        .def(py::init<>())
        .def_readwrite("name", &Part::name)
        .def_readwrite("points", &Part::points)
        .def("__repr__", [](const Part& p) { return "<Part '" + p.name + "' points=" + std::to_string(p.points.size()) + ">"; });

    py::class_<PartSet>(m, "PartSet", "Parting lines bound to the scalp; hair does not mix across them.")
        .def(py::init<>())
        .def_readwrite("parts", &PartSet::parts)
        .def_property_readonly("empty", &PartSet::empty)
        .def("__len__", [](const PartSet& s) { return s.parts.size(); })
        .def_static("from_points", [](const std::string& name, py::handle pts, const ScalpMesh& scalp) { return PartSet::fromPoints(name, toPoints(pts), scalp); },
                    py::arg("name"), py::arg("points"), py::arg("scalp"), "A part through points near the scalp.")
        .def("add", [](PartSet& s, const std::string& base, py::handle pts, const ScalpMesh& scalp, std::size_t samples) { return s.add(base, toPoints(pts), scalp, samples); },
             py::arg("name"), py::arg("points"), py::arg("scalp"), py::arg("samples") = 64,
             "Adds a part along a stroke (resampled, bound to the scalp); returns its (unique) name.")
        .def("transferred", py::overload_cast<const ScalpMesh&, const ScalpMesh&, const ScalpFit&>(&PartSet::transferred, py::const_),
             py::arg("from_mesh"), py::arg("to_mesh"), py::arg("fit") = ScalpFit{}, "The same parts bound to another scalp.")
        .def("transferred", py::overload_cast<const ScalpMapping&>(&PartSet::transferred, py::const_), py::arg("mapping"),
             "The same parts bound to another scalp by a ScalpMapping.")
        .def("find",
             [](const PartSet& s, const std::string& name) -> py::object {
                 const Part* p = s.find(name);
                 return p ? py::cast(*p) : py::none();
             },
             py::arg("name"))
        .def("remove",
             [](PartSet& s, const std::string& name) {
                 for (auto it = s.parts.begin(); it != s.parts.end(); ++it) {
                     if (it->name == name) {
                         s.parts.erase(it);
                         return true;
                     }
                 }
                 return false;
             },
             py::arg("name"))
        .def("content_hash", &PartSet::contentHash)
        .def("to_json", &PartSet::toJson)
        .def_static("from_json", &PartSet::fromJson, py::arg("text"));

    py::class_<PartLines, std::shared_ptr<PartLines>> partLines(m, "PartLines", "Parts resolved on a scalp, for side tests and drawing.");
    py::class_<PartLines::Side>(partLines, "Side", "Which side of which part a point is on (side 0: not beside one).")
        .def_readonly("side", &PartLines::Side::side)
        .def_readonly("part", &PartLines::Side::part)
        .def_readonly("segment", &PartLines::Side::segment)
        .def_readonly("distance", &PartLines::Side::distance)
        .def("__repr__", [](const PartLines::Side& s) {
            return "<Side side=" + std::to_string(s.side) + " part=" + std::to_string(s.part) + " distance=" + std::to_string(s.distance) + ">";
        });
    partLines.def(py::init<const PartSet&, const ScalpMesh&>(), py::arg("parts"), py::arg("scalp"))
        .def("side_of", &PartLines::sideOf, py::arg("rest_point"), py::arg("only") = std::string{}, "Side of a rest-pose point.")
        .def_static("separated", &PartLines::separated, py::arg("a"), py::arg("b"), "Whether two sides are across the same part.")
        .def("away_from", &PartLines::awayFrom, py::arg("side"), py::arg("current_normal"))
        .def_property_readonly("empty", &PartLines::empty)
        .def_property_readonly("lines", [](const PartLines& p) { return p.lines(); }, "Each part's points in the current pose.")
        .def_property_readonly("names", [](const PartLines& p) { return p.names(); })
        .def("content_hash", &PartLines::contentHash);
    m.def("auto_parts", &findAutoParts, py::arg("strands"), py::arg("scalp"), py::arg("split_angle"), py::arg("min_length"),
          py::arg("smoothness") = 0.25f, py::arg("at_roots") = false, py::arg("whole_length") = false, py::call_guard<py::gil_scoped_release>(),
          "The parts where the strands' flow splits on the scalp (a Part node's partsFrom auto): a PartSet "
          "named auto1, auto2... split_angle in degrees, min_length a share of the scalp's size, smoothness "
          "0-1 how smooth the lines are (the Part node's).");

    // ---- Flow ------------------------------------------------------------------
    py::class_<FlowPin>(m, "FlowPin", "A direction arrow bound to the scalp (direction in the root triangle's frame).")
        .def(py::init<>())
        .def_readwrite("root", &FlowPin::root)
        .def_readwrite("local", &FlowPin::local)
        .def_readwrite("line", &FlowPin::line)
        .def_readwrite("seq", &FlowPin::seq);
    py::class_<FlowSink>(m, "FlowSink", "A point hair turns around within a radius: a whorl, a gather or a part.")
        .def(py::init<>())
        .def_readwrite("root", &FlowSink::root)
        .def_readwrite("angle", &FlowSink::angle)
        .def_readwrite("radius", &FlowSink::radius);
    m.def(
        "follow_graph_edit",
        [](const std::string& graphAfter, const std::string& sculpts, const std::string& sculptTarget, const std::string& braidTubes,
           const std::string& viewNode, const std::vector<std::pair<std::string, std::string>>& moved,
           const std::map<std::string, std::string>& copied) {
            GraphFollowers was{sculpts, sculptTarget, braidTubes, viewNode};
            const GraphFollowers now = followGraphEdit(graphAfter, was, moved, copied);
            py::dict out;
            out["sculpts"] = now.sculpts;
            out["sculpt_target"] = now.sculptTarget;
            out["braid_tubes"] = now.braidTubes;
            out["view_node"] = now.viewNode;
            return out;
        },
        py::arg("graph_after"), py::arg("sculpts") = std::string(), py::arg("sculpt_target") = std::string(),
        py::arg("braid_tubes") = std::string(), py::arg("view_node") = std::string(),
        py::arg("moved") = std::vector<std::pair<std::string, std::string>>{}, py::arg("copied") = std::map<std::string, std::string>{},
        "What follows a graph edit, every host's (engine/editor graph_edits.h): {sculpts, sculpt_target, braid_tubes, "
        "view_node} after renames (`moved`, in order), copies ({copy: source}) and removals.");
    m.def("clear_sculpt_node", &clearSculptNode, py::arg("json"), py::arg("node"), "A sculpts text without `node`'s edits.");
    m.def("sculpted_nodes", &sculptedNodes, py::arg("json"), "The nodes holding edits in a sculpts text.");
    m.def("flow_sink_angle", &flowSinkAngle, py::arg("kind"), "The angle of a sink kind: whorl, whorlcw, converge, part.");

    py::class_<FlowSet>(m, "FlowSet", "Flow pins and sinks on the scalp; a FlowField resolves them on a pose.")
        .def(py::init<>())
        .def_readwrite("pins", &FlowSet::pins)
        .def("transferred", py::overload_cast<const ScalpMesh&, const ScalpMesh&, const ScalpFit&>(&FlowSet::transferred, py::const_),
             py::arg("from_mesh"), py::arg("to_mesh"), py::arg("fit") = ScalpFit{},
             "The pins and sinks re-rooted on another scalp, pins keeping their world direction.")
        .def("transferred", py::overload_cast<const ScalpMapping&>(&FlowSet::transferred, py::const_), py::arg("mapping"),
             "The pins and sinks re-rooted on another scalp by a ScalpMapping.")
        .def_readwrite("sinks", &FlowSet::sinks)
        .def_property_readonly("empty", &FlowSet::empty)
        .def_static("make_pin", &FlowSet::makePin, py::arg("scalp"), py::arg("at"), py::arg("direction"),
                    "A pin at a surface point pointing along a direction (projected onto the surface).")
        .def("add_pin",
             [](FlowSet& s, const ScalpMesh& scalp, const SurfacePoint& at, const Vec3f& direction, int line, int seq) {
                 FlowPin pin = FlowSet::makePin(scalp, at, direction);
                 pin.line = line;
                 pin.seq = seq;
                 s.pins.push_back(pin);
                 return s.pins.size() - 1;
             },
             py::arg("scalp"), py::arg("at"), py::arg("direction"), py::arg("line") = -1, py::arg("seq") = 0,
             "Makes and appends a pin; returns its index.")
        .def("add_sink",
             [](FlowSet& s, const StrandRoot& root, float angle, float radius) {
                 FlowSink sink;
                 sink.root = root;
                 sink.angle = angle;
                 sink.radius = radius;
                 s.sinks.push_back(sink);
                 return s.sinks.size() - 1;
             },
             py::arg("root"), py::arg("angle") = 70.0f, py::arg("radius") = 1.0f)
        .def("to_json", &FlowSet::toJson)
        .def_static("from_json", &FlowSet::fromJson, py::arg("text"))
        .def("content_hash", &FlowSet::contentHash);

    py::class_<FlowField, std::shared_ptr<FlowField>>(m, "FlowField", "A FlowSet on a scalp pose: the blended direction anywhere on it.")
        .def(py::init<const FlowSet&, const ScalpMesh&>(), py::arg("flow"), py::arg("scalp"))
        .def_property_readonly("empty", &FlowField::empty)
        .def("at", &FlowField::at, py::arg("position"), py::arg("normal"), "The unit direction hair lies in at a surface point.")
        .def_property_readonly("positions", [](const FlowField& f) { return f.positions(); })
        .def_property_readonly("directions", [](const FlowField& f) { return f.directions(); })
        .def_property_readonly("lines", [](const FlowField& f) { return f.lines(); })
        .def_property_readonly("seqs", [](const FlowField& f) { return f.seqs(); })
        .def_property_readonly("sink_positions", [](const FlowField& f) { return f.sinkPositions(); })
        .def_property_readonly("sink_normals", [](const FlowField& f) { return f.sinkNormals(); })
        .def_property_readonly("sink_angles", [](const FlowField& f) { return f.sinkAngles(); })
        .def_property_readonly("sink_radii", [](const FlowField& f) { return f.sinkRadii(); })
        .def("sink_direction",
             [](const FlowField& f, std::size_t s, const Vec3f& position, const Vec3f& normal) {
                 float w = 0.0f;
                 const Vec3f d = f.sinkDirection(s, position, normal, &w);
                 return py::make_tuple(d, w);
             },
             py::arg("sink"), py::arg("position"), py::arg("normal"), "(direction, weight) of one sink at a point.")
        .def("content_hash", &FlowField::contentHash);
    m.def("surface_frame",
          [](const ScalpMesh& scalp, const StrandRoot& root) {
              Vec3f x, y, z;
              surfaceFrame(scalp, root, x, y, z);
              return py::make_tuple(x, y, z);
          },
          py::arg("scalp"), py::arg("root"), "The world frame (x, y, z=normal) of a scalp point's triangle.");

    // ---- Groom -------------------------------------------------------------------
    py::class_<GroomData>(m, "GroomData",
                          "A groom's complete input: graph and hierarchy JSON, scalp, flat guides, guide poses, "
                          "parts/correctives/flow JSON, control values and the time.")
        .def(py::init<>())
        .def(py::init([](py::handle graph, py::handle hierarchy, std::shared_ptr<ScalpMesh> scalp, std::shared_ptr<GuideSet> guides) {
                 GroomData d;
                 d.graphJson = jsonText(graph);
                 d.hierarchyJson = hierarchy.is_none() ? std::string{} : hierarchy.cast<std::string>();
                 d.scalp = std::move(scalp);
                 d.guides = std::move(guides);
                 return d;
             }),
             py::arg("graph_json") = py::none(), py::arg("hierarchy_json") = py::none(), py::arg("scalp") = nullptr,
             py::arg("guides") = nullptr)
        .def_readwrite("graph_json", &GroomData::graphJson, "Empty or '{}': the default graph.")
        .def_readwrite("hierarchy_json", &GroomData::hierarchyJson, "GuideHierarchy.to_json(); empty: none.")
        .def_property("scalp", [](const GroomData& d) { return mutableShared(d.scalp); }, [](GroomData& d, std::shared_ptr<ScalpMesh> s) { d.scalp = std::move(s); })
        .def_property("guides", [](const GroomData& d) { return mutableShared(d.guides); }, [](GroomData& d, std::shared_ptr<GuideSet> g) { d.guides = std::move(g); },
                      "Flat guides (world space, rooted), or None.")
        .def_property("guide_poses", [](const GroomData& d) { return mutableShared(d.guidePoses); }, [](GroomData& d, std::shared_ptr<GuideSet> g) { d.guidePoses = std::move(g); },
                      "Hierarchy guides replaced by ID (e.g. simulated), or None.")
        .def_readwrite("parts_json", &GroomData::partsJson)
        .def_readwrite("correctives_json", &GroomData::correctivesJson)
        .def_readwrite("flow_json", &GroomData::flowJson)
        .def_readwrite("sculpts_json", &GroomData::sculptsJson, "The Sculpt nodes' edits (sculpt.h), by node name.")
        .def_property("drivers", [](const GroomData& d) { return mutableShared(d.drivers); }, [](GroomData& d, std::shared_ptr<GuideSet> g) { d.drivers = std::move(g); },
                      "Driver curves for DriveGuides nodes as they are now (world space), or None.")
        .def_readwrite("driver_bind_json", &GroomData::driverBindJson, "The driver curves as bound (drive_guides.h); empty: not bound.")
        .def_readwrite("controls", &GroomData::controls, "Control node values by name.")
        .def_readwrite("follow_scalp", &GroomData::followScalp,
                       "Evaluate on the scalp's rest pose and carry each strand by its root's frame (groom files store it).")
        .def_property(
            "scale_source", [](const GroomData& d) { return std::string(scaleSourceName(d.scaleSource)); },
            [](GroomData& d, const std::string& name) { d.scaleSource = scaleSourceFromName(name); },
            "What the groom's scale follows: \"area\" (the scalp's surface area, the default), \"transform\" (its "
            "transform's scale alone) or \"off\" (groom files store it when not \"area\").")
        .def_readwrite("scale_transform_reference", &GroomData::scaleTransformReference,
                       "The transform scale the groom is 1x at (scale_source \"transform\"); 0: the first one measured.")
        .def_readwrite("scale_reference", &GroomData::scaleReference,
                       "The scalp area the groom is 1x at; 0: the first area measured (groom files store it when set).")
        .def_property(
            "meshes",
            [](const GroomData& d) {
                std::map<std::string, std::shared_ptr<ScalpMesh>> out;
                for (const auto& [name, mesh] : d.meshes) out[name] = mutableShared(mesh);
                return out;
            },
            [](GroomData& d, const std::map<std::string, std::shared_ptr<ScalpMesh>>& meshes) {
                d.meshes.clear();
                for (const auto& [name, mesh] : meshes) d.meshes[name] = mesh;
            },
            "Other meshes by name, read by ColliderMesh nodes (e.g. 'collider'); groom files store them ('colliders').")
        .def_readwrite("scalp_fingerprint", &GroomData::scalpFingerprint,
                       "The topology the groom was made on (ScalpMesh.topology_fingerprint(); a groom file's scalp.topology); "
                       "0: not known. A scalp of another is said in the evaluation's errors.")
        .def_readwrite("time", &GroomData::time, "Seconds.");

    m.def("apply_guide_poses", &applyGuidePoses, py::arg("hierarchy"), py::arg("poses"), py::arg("scalp") = nullptr,
          "Replaces the points of hierarchy guides found in `poses` (by ID) and re-evaluates their children.");

    // Groom is GroomSession: bound in bind_session.cpp.

    // ---- Groom files -------------------------------------------------------------------
    py::class_<CacheRef>(m, "CacheRef", "A reference to an Alembic cache: file (relative to the groom file) and object name.")
        .def(py::init<>())
        .def(py::init([](const std::string& file, const std::string& object) { return CacheRef{file, object}; }), py::arg("file"), py::arg("object") = std::string{})
        .def_readwrite("file", &CacheRef::file)
        .def_readwrite("object", &CacheRef::object)
        .def_property_readonly("empty", &CacheRef::empty);

    py::class_<CardBakeRef>(m, "CardBakeRef",
                            "A card bake's files: <prefix>Depth|Coverage|Tangent|Attribute|Color|AO|Normal.tga, <prefix>Atlas.json, "
                            "<prefix>Preview.png (prefix relative to the groom file), and the stamp of what the cards were made from.")
        .def(py::init<>())
        .def(py::init([](const std::string& prefix, const std::string& strands) { return CardBakeRef{prefix, strands}; }),
             py::arg("prefix"), py::arg("strands") = std::string{})
        .def_readwrite("prefix", &CardBakeRef::prefix)
        .def_readwrite("strands", &CardBakeRef::strands)
        .def_property_readonly("empty", &CardBakeRef::empty);

    py::class_<GroomFile>(m, "GroomFile",
                          "A .groom file: the GroomData, scalp and guide cache references, card bake, frame rate, units, "
                          "up axis, source and search paths.")
        .def(py::init<>())
        .def(py::init([](const GroomData& data) { GroomFile f; f.data = data; return f; }), py::arg("data"))
        .def_readwrite("name", &GroomFile::name, "The groom's name (\"\" none).")
        .def_readwrite("data", &GroomFile::data)
        .def_readwrite("scalp_cache", &GroomFile::scalpCache)
        .def_readwrite("guide_cache", &GroomFile::guideCache)
        .def_readwrite("driver_cache", &GroomFile::driverCache)
        .def_readwrite("card_bake", &GroomFile::cardBake)
        .def_readwrite("transfer_markers", &GroomFile::transferMarkers)
        .def_readwrite("units", &GroomFile::units)
        .def_readwrite("up_axis", &GroomFile::upAxis, "\"Y\" or \"Z\": the world's up axis the points are in.")
        .def_readwrite("frames_per_second", &GroomFile::framesPerSecond)
        .def_readwrite("source", &GroomFile::source)
        .def_readwrite("search_paths", &GroomFile::searchPaths)
        .def_readwrite("directory", &GroomFile::directory, "The folder the file was read from (not stored).")
        .def("to_json", &groomFileToJson)
        .def_static("from_json", &groomFileFromJson, py::arg("text"), py::arg("base_dir") = std::string{}, "Raises GroomFileError.")
        .def("write", [](const GroomFile& f, const std::string& path) { writeGroomFile(path, f); }, py::arg("path"), "Raises GroomFileError.")
        .def_static("read", &readGroomFile, py::arg("path"), "Raises GroomFileError.");
    m.def("groom_file_to_json", &groomFileToJson, py::arg("file"));
    m.def("groom_file_from_json", &groomFileFromJson, py::arg("text"), py::arg("base_dir") = std::string{});
    m.def("read_groom_file", &readGroomFile, py::arg("path"), "The file's first groom. Raises GroomFileError.");
    m.def("read_groom_files", &readGroomFiles, py::arg("path"),
          "Every groom of a file (one, or several: the first, then those in \"grooms\"). Raises GroomFileError.");
    m.def("write_groom_files", &writeGroomFiles, py::arg("path"), py::arg("grooms"),
          "A file of several grooms (the first at the top, the others in \"grooms\"). Raises GroomFileError.");
    m.def("groom_files_to_json", &groomFilesToJson, py::arg("grooms"));
    m.def(
        "write_grooms_to_file",
        [](const std::string& path, std::vector<GroomFile> grooms, bool merge, bool copyFiles) {
            GroomWriteOptions options;
            options.merge = merge;
            options.copyFiles = copyFiles;
            const GroomWriteReport r = writeGroomsToFile(path, std::move(grooms), options);
            return py::dict(py::arg("copied") = r.copied, py::arg("warnings") = r.warnings);
        },
        py::arg("path"), py::arg("grooms"), py::arg("merge") = false, py::arg("copy_files") = true,
        "Grooms written as one groom file, every host's way (groom_package.h): each groom's files copied into "
        "groomlab/<file>/<masks|cards|caches>/<groom>, paths relative to the file; `merge` keeps the file's other grooms. "
        "Returns {copied, warnings}. Raises GroomFileError.");
    m.def("groom_file_folder", &groomFileFolder, py::arg("groom_file"), py::arg("groom"), py::arg("kind"),
          "Where a groom file keeps a groom's files of a kind: <folder>/groomlab/<file>/<kind>/<groom>.");
    m.def("groom_index", &groomIndex, py::arg("grooms"), py::arg("name"),
          "A groom's index among a file's grooms by name (\"\" or a file of one: 0; none: -1).");
    // The groom library (groom_library.h).
    py::class_<GroomAsset>(m, "GroomAsset", "An asset of the groom library: a groom file, its name, tags and picture.")
        .def_readonly("path", &GroomAsset::path)
        .def_readonly("name", &GroomAsset::name)
        .def_readonly("kind", &GroomAsset::kind, "\"groom\" or \"scalp\".")
        .def_readonly("tags", &GroomAsset::tags)
        .def_readonly("grooms", &GroomAsset::grooms)
        .def_readonly("picture", &GroomAsset::picture)
        .def_readonly("folder", &GroomAsset::folder)
        .def_readonly("own_folder", &GroomAsset::ownFolder, "Whether it can be saved over.")
        .def_readonly("previous", &GroomAsset::previous, "Whether the version before the last save is kept.")
        .def_readonly("favorite", &GroomAsset::favorite)
        .def_readonly("modified", &GroomAsset::modified)
        .def_readonly("version", &GroomAsset::version, "Another one after every save.");
    m.def("library_user_dir", &groomLibraryUserDir, "The user's library folder (GROOMLAB_USER_GROOMS, else Documents/GroomLab/grooms).");
    m.def("library_folders", &groomLibraryFolders, "The folders the user added to the library.");
    m.def("set_library_folders", &setGroomLibraryFolders, py::arg("folders"));
    m.def("library_dirs", &groomLibraryDirs, "Every library folder: the user's, the ones added, GROOMLAB_LIBRARY_PATH's.");
    m.def("library_assets", [] { return listGroomAssets(groomLibraryDirs()); }, "Every asset of the library, by name.");
    m.def("library_asset", &readGroomAsset, py::arg("path"));
    m.def(
        "filter_library_assets",
        [](const std::vector<GroomAsset>& assets, const std::string& text, const std::string& kind, const std::string& tag, bool favorites,
           bool newest) { return filterGroomAssets(assets, {text, kind, tag, favorites, newest}); },
        py::arg("assets"), py::arg("text") = std::string(), py::arg("kind") = std::string(), py::arg("tag") = std::string(),
        py::arg("favorites") = false, py::arg("newest") = false);
    m.def("library_tags", &groomAssetTags, py::arg("assets"), "The assets' tags, the most used first.");
    m.def("parse_library_tags", &parseGroomAssetTags, py::arg("text"));
    m.def("begin_library_save", &beginGroomAssetSave, py::arg("name"), py::arg("dir") = std::string(), py::arg("over") = std::string(),
          "The path to write an asset's groom file to; finish_library_save moves it into the library.");
    m.def(
        "finish_library_save",
        [](const std::string& staged, const std::string& name, const std::string& kind, const std::vector<std::string>& tags,
           const std::string& over) {
            std::vector<std::string> warnings;
            GroomAsset asset = finishGroomAssetSave(staged, {name, kind, tags}, over, &warnings);
            return py::make_tuple(std::move(asset), warnings);
        },
        py::arg("staged"), py::arg("name"), py::arg("kind") = std::string("groom"), py::arg("tags") = std::vector<std::string>(),
        py::arg("over") = std::string(), "Returns (asset, warnings).");
    m.def("cancel_library_save", &cancelGroomAssetSave, py::arg("staged"));
    m.def("library_picture_path", &groomAssetPicturePath, py::arg("groom_file"));
    m.def("edit_library_asset", &editGroomAsset, py::arg("path"), py::arg("name"), py::arg("tags"));
    m.def("set_library_favorite", &setGroomAssetFavorite, py::arg("path"), py::arg("favorite"));
    m.def("restore_previous_library_asset", &restorePreviousGroomAsset, py::arg("path"));
    m.def("remove_library_asset", &removeGroomAsset, py::arg("path"), "Moves it to .removed beside it; returns where it is now.");
    m.def("shared_groom_scalps", [](const std::string& path) { return sharedGroomScalps(readGroomFiles(path)); }, py::arg("path"),
          "For each groom of the file, the first one on the same scalp.");
    m.def("library_placement", &groomAssetPlacement, py::arg("same_faces"), py::arg("from_lo"), py::arg("from_hi"), py::arg("to_lo"),
          py::arg("to_hi"), "\"same\", \"bounds\" or \"markers\": how a groom goes on another mesh.");
    m.def(
        "library_view",
        [](const Vec3f& hairLo, const Vec3f& hairHi, const Vec3f& scalpLo, const Vec3f& scalpHi, const std::string& upAxis, float fov) {
            const GroomAssetView v = groomAssetView(hairLo, hairHi, scalpLo, scalpHi, upAxis, fov);
            return py::make_tuple(v.eye, v.target, v.up);
        },
        py::arg("hair_lo"), py::arg("hair_hi"), py::arg("scalp_lo"), py::arg("scalp_hi"), py::arg("up_axis") = std::string("Y"),
        py::arg("fov") = 35.0f, "The camera of an asset's picture: (eye, target, up).");
    py::class_<PatchAnchor>(m, "PatchAnchor", "Where a groom is held while it is placed by hand (groomlab/patch_placement.h).")
        .def(py::init([](const Vec3f& point, const Vec3f& normal, float radius, bool patch) { return PatchAnchor{point, normal, radius, patch}; }),
             py::arg("point"), py::arg("normal"), py::arg("radius"), py::arg("patch") = true)
        .def_readonly("point", &PatchAnchor::point)
        .def_readonly("normal", &PatchAnchor::normal)
        .def_readonly("radius", &PatchAnchor::radius)
        .def_readonly("patch", &PatchAnchor::patch);
    py::class_<PatchPlacer>(m, "PatchPlacer", "The placing of a groom by hand, gesture by gesture (groomlab/patch_placement.h).")
        .def(py::init<const PatchAnchor&>(), py::arg("anchor"))
        .def("hover", &PatchPlacer::hover, py::arg("point"), py::arg("normal"))
        .def("press",
             [](PatchPlacer& p, const std::string& how, float x, float y) {
                 if (how != "move" && how != "turn" && how != "size") throw py::value_error("press: move, turn or size");
                 p.press(how == "turn" ? PatchPlacer::Drag::Turn : how == "size" ? PatchPlacer::Drag::Size : PatchPlacer::Drag::Move, x, y);
             },
             py::arg("how"), py::arg("x"), py::arg("y"))
        .def("drag",
             [](PatchPlacer& p, float x, float y, const std::optional<Vec3f>& point, const std::optional<Vec3f>& normal) {
                 return p.drag(x, y, point ? &*point : nullptr, normal ? &*normal : nullptr);
             },
             py::arg("x"), py::arg("y"), py::arg("point") = py::none(), py::arg("normal") = py::none())
        .def("release", &PatchPlacer::release)
        .def_property_readonly("on_mesh", &PatchPlacer::onMesh)
        .def_property("down", &PatchPlacer::down, &PatchPlacer::setDown)
        .def_property("turn", &PatchPlacer::turn, &PatchPlacer::setTurn)
        .def_property("size", &PatchPlacer::size, &PatchPlacer::setSize)
        .def_property_readonly("anchor", &PatchPlacer::anchor)
        .def("pose", &PatchPlacer::pose);
    m.def("library_anchor", [](const std::string& path, const std::string& upAxis) { return groomAssetAnchor(readGroomFiles(path), upAxis); },
          py::arg("path"), py::arg("up_axis") = std::string("Y"), "Where the grooms of a file are held while they are placed by hand.");
    // A library groom brought onto a mesh (groom_placing.h).
    py::class_<GroomAssetPart>(m, "GroomAssetPart", "One groom of a library asset, as it is added.")
        .def_readonly("index", &GroomAssetPart::index)
        .def_readonly("name", &GroomAssetPart::name)
        .def_readonly("scalp", &GroomAssetPart::scalp, "The first of the file's grooms on the same scalp.")
        .def_readonly("way", &GroomAssetPart::way, "\"own\", \"same\", \"bounds\" or \"markers\".");
    py::class_<GroomAssetPlan>(m, "GroomAssetPlan", "How a library asset goes on a mesh (groomlab/groom_placing.h).")
        .def_readonly("grooms", &GroomAssetPlan::grooms)
        .def_readonly("way", &GroomAssetPlan::way, "\"own\", \"same\", \"hand\", \"bounds\" or \"markers\".")
        .def_readonly("anchor", &GroomAssetPlan::anchor);
    m.def(
        "plan_library_asset",
        [](const std::string& path, std::shared_ptr<ScalpMesh> target, const std::string& upAxis, const std::string& fallback, bool byHand) {
            return planGroomAsset(readGroomFiles(path), target.get(), upAxis, fallback, byHand);
        },
        py::arg("path"), py::arg("target") = nullptr, py::arg("up_axis") = std::string("Y"), py::arg("fallback") = std::string("groom"),
        py::arg("by_hand") = true, "Which groom of an asset goes on which mesh, and how it goes on `target` (None: its own scalps).");
    m.def("library_groom_names", &groomAssetNames, py::arg("names"), py::arg("fallback") = std::string("groom"),
          "Names safe in a scene and an asset, no two alike.");
    m.attr("LIBRARY_PICTURE_SIZE") = kGroomAssetPictureSize;
    m.attr("LIBRARY_PICTURE_FOV") = kGroomAssetPictureFov;
    m.def("library_lights", [] {
        py::list out;
        for (const GroomAssetLight& l : groomAssetLights()) out.append(py::make_tuple(l.turnX, l.turnY, l.intensity));
        return out;
    }, "The lights of an asset's picture: [(turn about the camera's x, about its y, intensity)].");
    py::class_<GroomPlacing> placing(m, "GroomPlacing", "Setting a groom down by hand on a mesh (groomlab/groom_placing.h).");
    py::class_<GroomPlacing::Spot>(placing, "Spot")
        .def_readonly("pose", &GroomPlacing::Spot::pose)
        .def_readonly("point", &GroomPlacing::Spot::point)
        .def_readonly("normal", &GroomPlacing::Spot::normal)
        .def_readonly("radius", &GroomPlacing::Spot::radius)
        .def_readonly("facing", &GroomPlacing::Spot::facing, "transfer_groom's facing: the normal of a patch, zero for a head of hair.");
    placing
        .def(py::init([](const std::string& path, std::shared_ptr<ScalpMesh> target, const std::string& upAxis) {
                 return std::make_unique<GroomPlacing>(readGroomFiles(path), target, upAxis);
             }),
             py::arg("path"), py::arg("target"), py::arg("up_axis") = std::string("Y"))
        .def("fit", &GroomPlacing::fit)
        .def("way", &GroomPlacing::way, "\"same\" or \"bounds\" while it lies where fit() put it (added as the plan says), \"hand\" once it was moved.")
        .def("put", &GroomPlacing::put, py::arg("point"), py::arg("normal") = py::none())
        .def("hover", &GroomPlacing::hover, py::arg("origin"), py::arg("direction"))
        .def("press",
             [](GroomPlacing& p, const std::string& how, float x, float y, const Vec3f& origin, const Vec3f& direction) {
                 return p.press(placingDragFromName(how), x, y, origin, direction);
             },
             py::arg("how"), py::arg("x"), py::arg("y"), py::arg("origin"), py::arg("direction"))
        .def("drag", &GroomPlacing::drag, py::arg("x"), py::arg("y"), py::arg("origin"), py::arg("direction"))
        .def("release", &GroomPlacing::release)
        .def_property("mirror", &GroomPlacing::mirror, &GroomPlacing::setMirror)
        .def_property_readonly("placer", [](GroomPlacing& p) -> PatchPlacer& { return p.placer(); }, py::return_value_policy::reference_internal)
        .def("spots", &GroomPlacing::spots);
    // Linked grooms (groom_link.h): the link is its text, kept with the groom.
    m.def(
        "library_link",
        [](const std::string& path, int index, const std::string& way, bool editing, const ScalpMesh* target, const std::string& upAxis) {
            GroomLink link = groomLinkTo(readGroomAsset(path), readGroomFiles(path), index, way, target, upAxis);
            link.editing = editing;
            return groomLinkToJson(link);
        },
        py::arg("path"), py::arg("index") = 0, py::arg("way") = std::string("own"), py::arg("editing") = false,
        py::arg("target") = nullptr, py::arg("up_axis") = std::string("Y"),
        "The link of a groom brought in from groom `index` of an asset as `way` (plan_library_asset's); `editing`: brought in to change "
        "the asset; `target`: the mesh a \"bounds\" one was fitted to, as it lay.");
    m.def(
        "library_link_by_hand",
        [](const std::string& path, int index, const GroomPlacing::Spot& spot, const ScalpMesh& target, bool mirrored, const std::string& upAxis) {
            return groomLinkToJson(groomLinkTo(readGroomAsset(path), readGroomFiles(path), index, spot, target, mirrored, upAxis));
        },
        py::arg("path"), py::arg("index"), py::arg("spot"), py::arg("target"), py::arg("mirrored") = false,
        py::arg("up_axis") = std::string("Y"),
        "The link of a groom set down by hand at `spot` of mesh `target`.");
    m.def(
        "library_link_info",
        [](const std::string& text) {
            const GroomLink link = groomLinkFromJson(text);
            const std::optional<GroomAsset> asset = findLinkedAsset(link, groomLibraryDirs());
            py::dict out;
            out["state"] = std::string(groomLinkStateName(groomLinkState(link, asset)));
            out["name"] = asset ? asset->name : link.name;
            out["asset"] = asset ? asset->path : std::string();
            out["groom"] = link.groom;
            out["refusal"] = link.linked() ? linkedGroomRefusal(link) : std::string();
            return out;
        },
        py::arg("link"),
        "{\"state\": \"\" (none), \"current\", \"update\", \"missing\" or \"editing\", \"name\" (the asset's), \"asset\" (its groom file), "
        "\"groom\", \"refusal\" (what to say when its hair is edited)}.");
    m.def(
        "update_linked_groom",
        [](const std::string& groomFile, const std::string& out, const std::string& mapsDir, const std::string& filesDir, const std::string& base) {
            const std::vector<GroomFile> now = readGroomFiles(groomFile);
            const GroomLink link = groomLinkFromJson(now.at(0).link);
            const std::optional<GroomAsset> asset = findLinkedAsset(link, groomLibraryDirs());
            if (!asset) throw std::runtime_error(link.name + " is not in the library");
            std::vector<std::string> warnings;
            const GroomFile updated = updatedLinkedGroom(now.at(0), *asset, mapsDir, filesDir, base, &warnings);
            writeGroomFiles(out, {updated});
            return py::make_tuple(updated.link, warnings);
        },
        py::arg("groom_file"), py::arg("out"), py::arg("maps_dir"), py::arg("files_dir"), py::arg("base") = std::string(),
        "The linked groom saved at `groom_file` as its asset has it now, on the same mesh, written to `out` to load into it. Its images go into "
        "`maps_dir`, other files into `files_dir`. Returns (its link, warnings).");
    m.def(
        "moved_library_link",
        [](const std::string& groomFile, const std::string& method, const std::string& markers, bool keepLengths, bool fitSize, const ScalpMesh* to) {
            const std::vector<GroomFile> now = readGroomFiles(groomFile);
            const GroomLink link = groomLinkFromJson(now.at(0).link);
            const std::optional<GroomAsset> asset = findLinkedAsset(link, groomLibraryDirs());
            if (!asset) throw std::runtime_error(link.name + " is not in the library");
            TransferOptions options;
            options.method = transferMethodFromName(method);
            if (!markers.empty()) options.markers = transferMarkersFromJson(markers);
            options.keepLengths = keepLengths;
            options.fitSize = fitSize;
            return groomLinkToJson(movedGroomLink(link, options, *now.at(0).data.scalp, readGroomFiles(asset->path), now.at(0).upAxis, to));
        },
        py::arg("groom_file"), py::arg("method"), py::arg("markers") = std::string(), py::arg("keep_lengths") = false, py::arg("fit_size") = false, py::arg("to") = nullptr,
        "The link of the linked groom saved at `groom_file` once it is moved to mesh `to` (transfer_groom).");
    m.def("facing_over_patch", &facingOverPatch, py::arg("mesh"), py::arg("at"), py::arg("radius"),
          "The way out of the mesh over a patch of `radius` round a SurfacePoint: what PatchPlacer.hover and drag take.");
    m.def("mirrored_pose", &mirroredPose, py::arg("pose"), py::arg("anchor"), py::arg("mesh"),
          "The pose of a groom's mirrored copy on the other side of the mesh.");
    m.def("similarity_matrix", [](const Similarity& s) {
        const std::array<double, 16> a = similarityMatrix(s);
        return std::vector<double>(a.begin(), a.end());
    }, py::arg("similarity"), "A 4x4 matrix for row vectors, row by row (Maya's).");
    m.def("write_mirrored_groom_file", &writeMirroredGroomFile, py::arg("path"), py::arg("mirrored"),
          "Every groom of the file mirrored across x = 0 into another file. Returns the warnings.");
    m.def("mirrored_side_name", &mirroredSideName, py::arg("name"), "brow_L -> brow_R, brow -> brow_mirrored.");
    m.def("merge_groom_files_json", &mergeGroomFilesJson, py::arg("existing"), py::arg("written"));
    m.def("groom_files_from_json", &groomFilesFromJson, py::arg("text"), py::arg("base_dir") = std::string{});
    m.def("convert_up_axis", &convertUpAxis, py::arg("file"), py::arg("up_axis"),
          "Turns the file's points (scalp, rest pose, flat guides, the hierarchy's world shapes, colliders) and the graph's "
          "world-direction params into another up axis (\"Y\" or \"Z\"), a quarter turn about X. Raises GroomFileError "
          "on another axis.");
    m.def("frame_to_seconds", &frameToSeconds, py::arg("frame"), py::arg("fps"),
          "Frame `frame` at `fps` in seconds, by the rule every host keeps: frame / fps, an NTSC rate (23.976, 29.97) exact.");
    m.def("seconds_to_frame", &secondsToFrame, py::arg("seconds"), py::arg("fps"), "frame_to_seconds' inverse.");

    // Paths.
    m.def("expand_environment", &expandEnvironment, py::arg("path"), "$VAR, ${VAR} and %VAR% replaced from the environment.");
    m.def("is_absolute_path", &isAbsolutePath, py::arg("path"));
    m.def("resolve_path", &resolvePath, py::arg("path"), "Variables expanded; a relative path through the current resolver.");
    m.def("portable_path", &portablePath, py::arg("path"), py::arg("folders"), py::arg("beside") = false,
          "A path as every host stores it: relative to the first folder holding it, else (beside) to the first with "
          "\"..\" on the same drive, else absolute; variables and relative paths kept. Forward slashes.");
    m.def("path_from_groom_folder", &pathFromGroomFolder, py::arg("path"), py::arg("folder"),
          "A path stored relative to a groom file's folder: \"..\" beside it allowed.");

    // ---- LOD -------------------------------------------------------------------------------
    py::class_<LodCamera>(m, "LodCamera", "The camera in groom space: a row-vector 4x4 matrix (rows x, y, z axes, position) and half-FOV tangents.")
        .def(py::init<>())
        .def_property(
            "matrix",
            [](const LodCamera& c) {
                std::vector<std::vector<float>> rows(4, std::vector<float>(4));
                for (int r = 0; r < 4; ++r)
                    for (int k = 0; k < 4; ++k) rows[r][k] = c.matrix[r][k];
                return rows;
            },
            [](LodCamera& c, py::handle m) {
                const std::vector<float> flat = [&] {
                    std::vector<float> f;
                    if (py::isinstance<py::sequence>(m) && py::len(m) == 4 && py::isinstance<py::sequence>(py::reinterpret_borrow<py::sequence>(m)[0])) {
                        for (py::handle row : py::reinterpret_borrow<py::sequence>(m))
                            for (py::handle x : py::reinterpret_borrow<py::sequence>(row)) f.push_back(x.cast<float>());
                    } else {
                        f = toFloats(m);
                    }
                    return f;
                }();
                if (flat.size() != 16) throw py::value_error("matrix needs 16 values");
                for (int r = 0; r < 4; ++r)
                    for (int k = 0; k < 4; ++k) c.matrix[r][k] = flat[static_cast<std::size_t>(r * 4 + k)];
            },
            "4 rows of 4 (or 16 flat values).")
        .def_readwrite("tan_half_fov_x", &LodCamera::tanHalfFovX)
        .def_readwrite("tan_half_fov_y", &LodCamera::tanHalfFovY);
    py::class_<LodSettings>(m, "LodSettings", "Distance thinning and frustum culling settings.")
        .def(py::init<>())
        .def_readwrite("distance", &LodSettings::distance)
        .def_readwrite("near_distance", &LodSettings::nearDistance)
        .def_readwrite("far_distance", &LodSettings::farDistance)
        .def_readwrite("min_density", &LodSettings::minDensity)
        .def_readwrite("width_compensation", &LodSettings::widthCompensation)
        .def_readwrite("frustum", &LodSettings::frustum)
        .def_readwrite("margin", &LodSettings::margin)
        .def_readwrite("backface", &LodSettings::backface)
        .def_readwrite("backface_angle", &LodSettings::backfaceAngle);
    py::class_<LodPlan>(m, "LodPlan", "Which strands a LOD pass keeps and how their widths scale.")
        .def(py::init<>())
        .def_readwrite("kept", &LodPlan::kept)
        .def_readwrite("width_scale", &LodPlan::widthScale)
        .def_readwrite("culled", &LodPlan::culled)
        .def_readwrite("thinned", &LodPlan::thinned)
        .def_readwrite("backfacing", &LodPlan::backfacing);
    m.def(
        "plan_lod",
        [](const StrandSet& strands, const LodCamera& camera, const LodSettings& settings, const ScalpMesh* scalp) {
            return planLod(strands, camera, settings, scalp);
        },
        py::arg("strands"), py::arg("camera"), py::arg("settings"), py::arg("scalp") = static_cast<const ScalpMesh*>(nullptr),
        py::call_guard<py::gil_scoped_release>(),
        "Decides which strands to keep for a camera (backface culling reads the root normals off `scalp`).");
    m.def("apply_lod", &applyLod, py::arg("strands"), py::arg("plan"), py::call_guard<py::gil_scoped_release>(),
          "The kept strands, widths scaled (the plan may come from another motion key of the same strands).");

    // ---- Cards -----------------------------------------------------------------------------
    py::enum_<CardSettings::CrossStyle>(m, "CrossStyle", "Cards per clump: Auto, a Single ribbon, or Cross(ed) ribbons.")
        .value("Auto", CardSettings::CrossStyle::Auto)
        .value("Single", CardSettings::CrossStyle::Single)
        .value("Cross", CardSettings::CrossStyle::Cross);
    py::enum_<CardSettings::BraidCards>(m, "BraidCards", "What a braid becomes: a tube along each of its Sections, a Tube around it, or Cross(ed) cards.")
        .value("Sections", CardSettings::BraidCards::Sections)
        .value("Tube", CardSettings::BraidCards::Tube)
        .value("Cross", CardSettings::BraidCards::Cross);
    py::enum_<CardSettings::FeatherMode>(m, "FeatherMode", "How feathers are carded: Auto, PerFeather, PerVane (as hair) or Off.")
        .value("Auto", CardSettings::FeatherMode::Auto)
        .value("PerFeather", CardSettings::FeatherMode::PerFeather)
        .value("PerVane", CardSettings::FeatherMode::PerVane)
        .value("Off", CardSettings::FeatherMode::Off);
    py::class_<CardSettings>(m, "CardSettings", "How strands are grouped into cards and how the cards are shaped and share textures.")
        .def(py::init<>())
        .def_readwrite("channel", &CardSettings::channel)
        .def_readwrite("max_cards", &CardSettings::maxCards)
        .def_readwrite("cards_per_clump", &CardSettings::cardsPerClump)
        .def_readwrite("layers", &CardSettings::layers)
        .def_readwrite("margin", &CardSettings::margin)
        .def_readwrite("fit_twist", &CardSettings::fitTwist)
        .def_readwrite("ruffle", &CardSettings::ruffle)
        .def_readwrite("flyaway_cards", &CardSettings::flyawayCards)
        .def_readwrite("segments", &CardSettings::segments)
        .def_readwrite("width_scale", &CardSettings::widthScale)
        .def_readwrite("width_profile", &CardSettings::widthProfile)
        .def_readwrite("twist", &CardSettings::twist)
        .def_readwrite("curvature", &CardSettings::curvature)
        .def_readwrite("width_segments", &CardSettings::widthSegments)
        .def_readwrite("min_width", &CardSettings::minWidth)
        .def_readwrite("min_strands", &CardSettings::minStrands)
        .def_readwrite("cross_style", &CardSettings::crossStyle)
        .def_readwrite("cross_count", &CardSettings::crossCount)
        .def_readwrite("braids", &CardSettings::braids)
        .def_readwrite("braid_cards", &CardSettings::braidCards)
        .def_readwrite("braid_sides", &CardSettings::braidSides)
        .def_readwrite("segments_by_length", &CardSettings::segmentsByLength)
        .def_readwrite("min_segments", &CardSettings::minSegments)
        .def_readwrite("volume_normals", &CardSettings::volumeNormals)
        .def_readwrite("variations", &CardSettings::variations)
        .def_readwrite("mirror", &CardSettings::mirror)
        .def_readwrite("bake_smoothing", &CardSettings::bakeSmoothing)
        .def_readwrite("padding", &CardSettings::padding)
        .def_readwrite("feather_mode", &CardSettings::featherMode)
        .def_readwrite("feather_segments", &CardSettings::featherSegments)
        .def_readwrite("feather_min_length", &CardSettings::featherMinLength)
        .def_readwrite("feather_spine", &CardSettings::featherSpine);

    py::class_<CardMesh, std::shared_ptr<CardMesh>> cardMesh(m, "CardMesh", "Hair cards: vertices, normals, atlas UVs, quads and per-card data.");
    py::class_<CardMesh::Card>(cardMesh, "Card", "One card: its vertices, atlas cell, stations and member strands.")
        .def_readonly("first_vertex", &CardMesh::Card::firstVertex)
        .def_readonly("stations", &CardMesh::Card::stations)
        .def_property_readonly("cell", [](const CardMesh::Card& c) { return py::make_tuple(c.cell[0], c.cell[1], c.cell[2], c.cell[3]); }, "Atlas cell (u0, v0, u1, v1).")
        .def_property_readonly("center", [](const CardMesh::Card& c) { return c.center; })
        .def_property_readonly("side", [](const CardMesh::Card& c) { return c.side; })
        .def_property_readonly("normal", [](const CardMesh::Card& c) { return c.normal; })
        .def_readonly("width", &CardMesh::Card::width)
        .def_readonly("strands", &CardMesh::Card::strands, "Member strand indices.")
        .def_readonly("clump", &CardMesh::Card::clump, "The clump the card was made from (-1: a flyaway or braid card).")
        .def_readonly("layer", &CardMesh::Card::layer, "Its depth layer in the clump (0 innermost).")
        .def_readonly("flyaway", &CardMesh::Card::flyaway)
        .def_readonly("braid", &CardMesh::Card::braid, "The braid the card stands for (a Braid node's braidId; -1: none).")
        .def_readonly("braid_section", &CardMesh::Card::braidSection, "A braid section's tube: its section (-1: none).")
        .def_readonly("braid_feed", &CardMesh::Card::braidFeed, "A braid's feed card: its strands' way in, from the scalp into the braid.")
        .def_readonly("tube_aspect", &CardMesh::Card::tubeAspect, "A tube's cross-section: its width along the side over its width along the normal.")
        .def_readonly("tube_arc", &CardMesh::Card::tubeArc,
                      "A braid's tube: the angle (radians) its rows wrap around its center line (2 pi closed; 0: a flat card).")
        .def_readonly("feather", &CardMesh::Card::feather, "The feather the card stands for (its index among the node's feathers; -1: hair).")
        .def_readonly("across", &CardMesh::Card::across)
        .def_readonly("spine", &CardMesh::Card::spine, "A feather card with a column on its shaft (across 2: left edge, spine, right edge).")
        .def_readonly("spine_offset", &CardMesh::Card::spineOffset, "Where the spine sits across from the card's center (scene units along side).")
        .def_readonly("curvature", &CardMesh::Card::curvature)
        .def_readonly("variation_of", &CardMesh::Card::variationOf)
        .def_readonly("mirrored", &CardMesh::Card::mirrored)
        .def_readonly("thin_by", &CardMesh::Card::thinBy, "The bake draws one of this many of its strands (thinStrands; 1: all).");
    cardMesh.def(py::init<>())
        .def_property_readonly("positions", [](const CardMesh& c) { return c.positions; })
        .def_property_readonly("normals", [](const CardMesh& c) { return c.normals; })
        .def_readonly("u", &CardMesh::u)
        .def_readonly("v", &CardMesh::v)
        .def_readonly("quads", &CardMesh::quads, "4 vertex indices per quad, flat.")
        .def_readonly("cards", &CardMesh::cards)
        .def_readonly("padding", &CardMesh::padding)
        .def_readonly("atlas_size", &CardMesh::atlasSize)
        .def_readonly("thinnest_strand", &CardMesh::thinnestStrand)
        .def("positions_view", [](py::object self) { return pointsView(self, self.cast<const CardMesh&>().positions, true); })
        .def("normals_view", [](py::object self) { return pointsView(self, self.cast<const CardMesh&>().normals, true); })
        .def("u_view", [](py::object self) { return flatView(self, self.cast<const CardMesh&>().u, true); })
        .def("v_view", [](py::object self) { return flatView(self, self.cast<const CardMesh&>().v, true); })
        .def("quads_view", [](py::object self) {
                const auto& q = self.cast<const CardMesh&>().quads;
                return makeView(self, q.data(), {static_cast<py::ssize_t>(q.size() / 4), 4}, true);
            })
        .def_property_readonly("vertex_count", &CardMesh::vertexCount)
        .def_property_readonly("triangle_count", &CardMesh::triangleCount)
        .def_property_readonly("card_count", [](const CardMesh& c) { return c.cards.size(); })
        .def("texture_count", &CardMesh::textureCount)
        .def("__repr__", [](const CardMesh& c) { return "<CardMesh cards=" + std::to_string(c.cards.size()) + " vertices=" + std::to_string(c.vertexCount()) + ">"; });
    m.def("build_cards", [](const StrandSet& s, const ScalpMesh* scalp, const CardSettings& settings) { return buildCards(s, scalp, settings); },
          py::arg("strands"), py::arg("scalp"), py::arg("settings") = CardSettings{}, py::call_guard<py::gil_scoped_release>(),
          "Groups strands into cards and lays out the atlas.");
    // The cards' coverage error (card_coverage.h): each card's strands against its quads in 13 views.
    py::class_<CardCoverageSettings>(m, "CardCoverageSettings", "How the coverage error is measured (card_coverage.h).")
        .def(py::init<>())
        .def_readwrite("resolution", &CardCoverageSettings::resolution, "Pixels a side of each view.")
        .def_readwrite("strand_radius", &CardCoverageSettings::strandRadius, "A strand's line, pixels round its middle.")
        .def_readwrite("close_pixels", &CardCoverageSettings::closePixels, "The strands' picture closed by this many pixels (the lock's outline).")
        .def_readwrite("opacity", &CardCoverageSettings::opacity, "The quads only where their texture shows hair.")
        .def_readwrite("max_strands_per_card", &CardCoverageSettings::maxStrandsPerCard, "At most this many of a card's strands drawn (0: all).");
    py::class_<CardCoverageScore>(m, "CardCoverageScore", "One card's (or the groom's) coverage: pixels summed over the views.")
        .def_readonly("strand_pixels", &CardCoverageScore::strandPixels)
        .def_readonly("card_pixels", &CardCoverageScore::cardPixels)
        .def_readonly("both", &CardCoverageScore::both)
        .def_readonly("iou", &CardCoverageScore::iou)
        .def_readonly("excess", &CardCoverageScore::excess, "Card pixels its strands are not in, over the card's.")
        .def_readonly("see_through", &CardCoverageScore::seeThrough, "Strand pixels no card is in, over the strands'.")
        .def_property_readonly("error", &CardCoverageScore::error, "1 - IoU.");
    py::class_<CardCoverage, std::shared_ptr<CardCoverage>>(m, "CardCoverage", "The cards' coverage error, card by card and the groom's.")
        .def_readonly("cards", &CardCoverage::cards)
        .def_readonly("total", &CardCoverage::total)
        .def_readonly("worst", &CardCoverage::worst, "Card indices, the highest error first.")
        .def_readonly("views", &CardCoverage::views)
        .def_readonly("resolution", &CardCoverage::resolution)
        .def_readonly("milliseconds", &CardCoverage::milliseconds);
    m.def("measure_card_coverage",
          [](const CardMesh& cards, const StrandSet* strands, const CardCoverageSettings& settings) {
              return std::make_shared<CardCoverage>(measureCardCoverage(cards, strands, settings));
          },
          py::arg("cards"), py::arg("strands") = nullptr, py::arg("settings") = CardCoverageSettings{}, py::call_guard<py::gil_scoped_release>(),
          "Each card's strands against its quads in 13 orthographic views: IoU, excess, see-through per card and the groom's.");
    m.def("card_coverage_views", &cardCoverageViews, "The 13 view directions the coverage error is measured from.");
    m.def("card_coverage_color", &cardCoverageColor, py::arg("error"), "The display's color (linear RGB) for an error (1 - IoU).");
    m.def("card_coverage_matches", &cardCoverageMatches, py::arg("coverage"), py::arg("cards"), "Whether the coverage is of these cards.");
    m.def("card_coverage_json", &cardCoverageJson, py::arg("cards"), py::arg("coverage"), py::arg("worst") = 5,
          "The numbers every host shows, as JSON.");
    m.def("card_coverage_text", &cardCoverageText, py::arg("cards"), py::arg("coverage"), py::arg("worst") = 3,
          "The totals and the worst cards, two lines.");
    m.def("card_fit_distances", &cardFitDistances, py::arg("strands"), py::arg("cards"), py::arg("samples") = 12,
          py::arg("all_strands") = false, py::call_guard<py::gil_scoped_release>(),
          "How far the strands lie from the cards (sorted ascending, scene units).");
    m.def("combine_card_layers",
          [](const std::vector<std::shared_ptr<CardMesh>>& layers) {
              std::vector<std::shared_ptr<const CardMesh>> in(layers.begin(), layers.end());
              return combineCardLayers(in);
          },
          py::arg("layers"), "Several layers' cards in one mesh.");
    m.def("layout_cards", &layoutCards, py::arg("mesh"), py::arg("padding") = 0.004f, "Packs the atlas and rebuilds the vertices.");

    // The levels of detail every host offers (card_presets.h), as {lod: {param: value}}.
    m.def("card_lod_presets", [] {
        py::dict out;
        for (const CardLodPreset& p : cardLodPresets()) {
            py::dict d;
            d["widthScale"] = p.widthScale;
            d["triangles"] = p.triangles;
            d["cardsPerClump"] = p.cardsPerClump;
            d["layers"] = p.layers;
            d["flyawayCards"] = p.flyawayCards;
            d["ruffle"] = p.ruffle;
            d["segments"] = p.segments;
            d["widthSegments"] = p.widthSegments;
            d["curvature"] = p.curvature;
            d["variations"] = p.variations;
            d["atlasSize"] = p.atlasSize;
            out[py::str(p.lod)] = d;
        }
        return out;
    }, "The hair cards' levels of detail: {\"hero\" | \"mid\" | \"low\": {triangles, cardsPerClump, layers, ...}}.");
    m.def("feather_card_lod_presets", [] {
        py::dict out;
        for (const FeatherCardLodPreset& p : featherCardLodPresets()) {
            py::dict d;
            d["triangles"] = p.triangles;
            d["featherSegments"] = p.featherSegments;
            d["featherSpine"] = p.featherSpine;
            d["featherMinLength"] = p.featherMinLength;
            d["variations"] = p.variations;
            d["atlasSize"] = p.atlasSize;
            out[py::str(p.lod)] = d;
        }
        return out;
    }, "The feather cards' levels of detail, as card_lod_presets.");
    m.def("feather_card_triangles", &featherCardTriangles, py::arg("segments"), py::arg("spine") = true,
          "Triangles one vaned feather's card costs: 2 a segment, 4 with the spine.");
    m.def("card_preset_params",
          [](const std::string& lod, const std::string& kind, std::optional<int> triangles) {
              py::dict out;
              for (const auto& [name, value] : cardPresetParams(lod, kind, triangles)) out[py::str(name)] = castParamValue(value);
              return out;
          },
          py::arg("lod"), py::arg("kind") = "hair", py::arg("triangles") = py::none(),
          "The params a level of detail sets on a Cards node of `kind` (hair, feathers, both), maxCards from the budget.");
    m.def(
        "with_card_preset",
        [](const std::string& graphJson, const std::string& lod, std::vector<std::string> nodes, std::optional<int> triangles) {
            std::vector<std::pair<std::string, ParamValue>> set;
            std::string graph = withCardPreset(graphJson, lod, std::move(nodes), triangles, &set);
            py::dict params;
            for (const auto& [name, value] : set) params[py::str(name)] = castParamValue(value);
            return py::make_tuple(graph, params);
        },
        py::arg("graph_json"), py::arg("lod"), py::arg("nodes") = std::vector<std::string>{}, py::arg("triangles") = py::none(),
        "(graph_json, params): the graph with Cards nodes `nodes` (empty: every one) set for a level of detail, each by "
        "what it cards (every host's Cards preset, card_presets.h); params: what the last one was set to. ValueError for "
        "an unknown lod or a node the graph lacks.");
    // Map names, every host's rule, and a rename's readers and file (scalp_maps.h).
    m.def("valid_map_name", &validMapName, py::arg("name"), "Letters, digits and _, not starting with a digit.");
    m.def("map_name_error", &mapNameError, py::arg("name"), "Why a name cannot name a map (\"\" when it can).");
    m.def("sanitize_map_name", &sanitizeMapName, py::arg("name"), "A valid map name made from any text.");
    m.def("iridescent_tint", &iridescentTint, py::arg("color"), py::arg("shift"), py::arg("grazing"),
          "The structural color at `grazing` (0 facing .. 1 edge-on): color_patterns.h, every host's.");
    m.attr("UNDERSIDE_BAND") = kUndersideBand;
    m.def("underside_weight", &undersideWeight, py::arg("facing"),
          "How much of FeatherColor's under color shows, 0 (the vane's top seen) .. 1 (its underside), by the cosine "
          "between the way to the viewer and the root normal: hair_color.h, every host's.");
    m.def("graph_map_names", &graphMapNames, py::arg("graph_json"),
          "[(name, how)]: the painted maps a graph reads (Map nodes, image-less map params, guide layers, color sets), every host's list.");
    m.def("map_name_from_file",
          [](const std::string& path, const std::vector<std::string>& taken) {
              const std::set<std::string> used(taken.begin(), taken.end());
              return mapNameFromFile(path, [&](const std::string& n) { return used.count(n) > 0; });
          },
          py::arg("path"), py::arg("taken") = std::vector<std::string>{},
          "A map's name made from an image file's (every host's Import Map), free among `taken`.");
    // An Instance node's Object(s) (instances.h) and Color by Channel's source (display.h), every host's.
    m.def("instance_prototype_text", &instancePrototypeText, py::arg("names"),
          "An Instance node's Object(s) text for `names`: each once, in order, separated by \", \".");
    m.def("node_color_source", &nodeColorSource, py::arg("channel"), py::arg("node"),
          "The color source reading `channel` as node `node` leaves it (Color by Channel).");
    m.def("channel_colored_at", &channelColoredAt, py::arg("source"), py::arg("node"),
          "The channel a color source reads of node `node` (\"\" when none of its).");
    m.def(
        "refit_vertex_maps",
        [](const std::string& mapsJson, const ScalpCounts& before, const ScalpCounts& after) {
            ScalpMaps maps = ScalpMaps::fromJson(mapsJson);
            const bool changed = refitVertexMaps(maps, before, after);
            return py::make_tuple(changed ? maps.toJson() : mapsJson, changed);
        },
        py::arg("maps_json"), py::arg("before"), py::arg("after"),
        "(maps_json, changed): the painted vertex maps refitted when scalps join or leave (scalp_maps.h); "
        "`before`/`after`: [(scalp name, vertex count)] in join order, the groom's own (\"scalp\") first.");
    m.def(
        "vertex_map_color_sets",
        [](const std::string& mapsJson, const ScalpCounts& scalps, const std::vector<std::string>& only) {
            py::list out;
            for (const MeshColorSet& s : vertexMapColorSets(ScalpMaps::fromJson(mapsJson), scalps, only)) {
                out.append(py::make_tuple(s.scalp, s.name, s.rgba));
            }
            return out;
        },
        py::arg("maps_json"), py::arg("scalps"), py::arg("only") = std::vector<std::string>{},
        "[(scalp name, map name, [r, g, b, a per vertex])]: the painted vertex maps as color sets of the scalp "
        "meshes (scalp_maps.h vertexMapColorSets); `scalps`: [(scalp name, vertex count)], the groom's own first.");
    m.def("retarget_map_readers",
          [](const std::string& graphJson, const std::string& from, const std::string& to) {
              bool changed = false;
              std::string text = retargetMapReaders(graphJson, from, to, &changed);
              return py::make_tuple(text, changed);
          },
          py::arg("graph_json"), py::arg("old"), py::arg("new"),
          "(graph_json, changed): every reader of map `old` (Map nodes, map params, inside compounds) reading `new`.");
    m.def("map_readers",
          [](const std::string& graphJson, const std::string& name) {
              const MapReaders readers = mapReaders(graphJson, name);
              py::dict out;
              out["nodes"] = readers.nodes;
              out["users"] = readers.users;
              return out;
          },
          py::arg("graph_json"), py::arg("name"),
          "What reads map `name` in the graph (scalp_maps.h mapReaders): {\"nodes\": its Map nodes, \"users\": [(node, param)] "
          "it feeds through them and the params naming it}.");
    m.def("unlink_map_readers",
          [](const std::string& graphJson, const std::string& name) {
              bool changed = false;
              std::vector<std::pair<std::string, std::string>> unlinked;
              std::string text = unlinkMapReaders(graphJson, name, &changed, &unlinked);
              return py::make_tuple(text, changed, unlinked);
          },
          py::arg("graph_json"), py::arg("name"),
          "(graph_json, changed, [(node, param)]): every reader of map `name` letting go of it, as when the map is removed "
          "(scalp_maps.h unlinkMapReaders).");
    m.def("groom_asset_kinds", &groomAssetKinds, "The kinds of folder a groom has one of its own in (masks, cards...).");
    m.def("renamed_groom_file_name", &renamedGroomFileName, py::arg("name"), py::arg("old"), py::arg("new"),
          "A file name made for a groom renamed `old` -> `new` (<old>_Color.tga -> <new>_Color.tga), else as it is.");
    m.def(
        "move_groom_folders",
        [](const std::string& root, const std::string& oldAsset, const std::string& newAsset) {
            std::vector<std::string> warnings;
            const std::vector<std::string> moved = moveGroomFolders(root, oldAsset, newAsset, &warnings);
            return py::make_tuple(moved, warnings);
        },
        py::arg("root"), py::arg("old"), py::arg("new"),
        "(moved kinds, warnings): a renamed groom's own folders under `root` (<kind>/<old>) moved to <kind>/<new>, the "
        "files named after it renamed with it (asset_files.h moveGroomFolders, every host's).");
    m.def("renamed_groom_path", &renamedGroomPath, py::arg("path"), py::arg("old"), py::arg("new"),
          "A stored path into a groom's own folder (.../<kind>/<old>/...) with the groom renamed (folder and a file "
          "named after it), the slashes as stored; \"\" when not one (asset_files.h).");
    m.def("renamed_map_texture", &renamedMapTexture, py::arg("stored"), py::arg("old"), py::arg("new"),
          "A texture map's file renamed with its map (\"\" when the file is not named after it).");
    // Ptex files (ptex.h): XGen's paint maps read into maps at a scalp's UVs or vertices.
    py::register_exception<PtexError>(m, "PtexError", PyExc_RuntimeError);
    m.def("ptex_info",
          [](const std::string& path) {
              const PtexImage image = readPtex(path);
              py::dict out;
              out["faces"] = image.faces.size();
              out["channels"] = image.channels;
              out["alpha_channel"] = image.alphaChannel;
              static const char* kTypes[] = {"uint8", "uint16", "half", "float"};
              out["data_type"] = kTypes[static_cast<int>(image.dataType)];
              int maxU = 0, maxV = 0, constant = 0;
              for (const auto& f : image.faces) {
                  maxU = std::max(maxU, f.ures);
                  maxV = std::max(maxV, f.vres);
                  constant += f.constant ? 1 : 0;
              }
              out["max_resolution"] = py::make_tuple(maxU, maxV);
              out["constant_faces"] = constant;
              // How many different texels (to 1/4096, up to 65536): the clumps of an XGen clump map.
              std::set<std::vector<int>> distinct;
              for (const auto& f : image.faces) {
                  for (std::size_t i = 0; i + image.channels <= f.pixels.size() && distinct.size() < 65536; i += image.channels) {
                      std::vector<int> key(image.channels);
                      for (int c = 0; c < image.channels; ++c) key[c] = static_cast<int>(std::lround(f.pixels[i + c] * 4096.0f));
                      distinct.insert(std::move(key));
                  }
              }
              out["distinct_values"] = distinct.size();
              return out;
          },
          py::arg("path"),
          "A .ptx file's faces, channels, data type, largest face resolution, constant faces and distinct texel "
          "values. Raises PtexError.");
    m.def("ptex_sample",
          [](const std::string& path, int face, float u, float v) {
              const PtexImage image = readPtex(path);
              std::vector<float> out(image.channels);
              image.sample(face, u, v, out.data());
              return out;
          },
          py::arg("path"), py::arg("face"), py::arg("u"), py::arg("v"),
          "Face `face` of a .ptx file at (u, v) in 0-1, bilinear: its channels.");
    m.def("ptex_to_png",
          [](const std::string& path, const std::vector<int>& faceCounts, const std::vector<int>& uvIds,
             const std::vector<float>& us, const std::vector<float>& vs, const std::string& out, int width, int height,
             int channels, int padding) {
              double covered = 0.0;
              PtexImage image;
              {
                  py::gil_scoped_release release;
                  image = readPtex(path);
                  PtexMesh mesh;
                  mesh.faceCounts = faceCounts;
                  mesh.uvIds = uvIds;
                  mesh.us = us;
                  mesh.vs = vs;
                  const std::vector<float> pixels = ptexToImage(image, mesh, width, height, channels, padding, &covered);
                  std::vector<std::uint8_t> bytes(pixels.size());
                  for (std::size_t i = 0; i < pixels.size(); ++i) {
                      bytes[i] = static_cast<std::uint8_t>(std::lround(std::clamp(pixels[i], 0.0f, 1.0f) * 255.0f));
                  }
                  writeCompressedPng(out, width, height, channels, bytes);
              }
              py::dict result;
              result["covered"] = covered;
              result["faces"] = image.faces.size();
              result["file_channels"] = image.channels;
              return result;
          },
          py::arg("path"), py::arg("face_counts"), py::arg("uv_ids"), py::arg("us"), py::arg("vs"), py::arg("out"),
          py::arg("width") = 1024, py::arg("height") = 1024, py::arg("channels") = 1, py::arg("padding") = 4,
          "A .ptx file painted at a mesh's UVs (polygon i is Ptex face i) into an 8-bit PNG at `out` (channels "
          "1 gray or 4 RGBA): {covered (share of pixels on a polygon), faces, file_channels}. Raises PtexError.");
    m.def("ptex_vertex_values",
          [](const std::string& path, const std::vector<int>& faceCounts, const std::vector<int>& vertexIds, int vertexCount,
             int channels) {
              py::gil_scoped_release release;
              PtexMesh mesh;
              mesh.faceCounts = faceCounts;
              mesh.vertexIds = vertexIds;
              mesh.vertexCount = vertexCount;
              return ptexToVertexValues(readPtex(path), mesh, channels);
          },
          py::arg("path"), py::arg("face_counts"), py::arg("vertex_ids"), py::arg("vertex_count"), py::arg("channels") = 1,
          "A .ptx file as values per mesh vertex (`channels` each): the mean of the vertex's corner texels.");
    // A card bake's files and its record (card_files.h).
    m.def("card_map_names", &cardMapNames, "Depth, Coverage, Tangent, Attribute, Color, AO, Normal: the maps a card bake writes.");
    m.def("card_bake_suffixes", &cardBakeSuffixes,
          "The file suffixes of a card bake after its prefix: the seven maps' .tga then Atlas.json.");
    m.def("card_bake_files", [](const std::string& prefix) { return CardBakePaths(prefix).files(); }, py::arg("prefix"),
          "A bake's files at a prefix (<folder>/<name>_): the seven maps then the atlas.");
    m.def("groom_file_card_bake_prefix", &groomFileCardBakePrefix, py::arg("stem"),
          "\"groomlab/<stem>/cards/<stem>/<stem>_\": where a groom file's bake sits, relative to the file's folder.");
    m.def("format_card_maps", &formatCardMaps, py::arg("prefix"), py::arg("stamp") = std::string(), py::arg("bake") = 0,
          "The cardMaps text of a bake at a stored prefix, its stamp and bake number.");
    m.def("parse_card_maps", &parseCardMaps, py::arg("text"), "A cardMaps text as {key: value}.");
    m.def(
        "engine_cards_manifest_json",
        [](bool unity, const py::dict& given) {
            EngineCardsInfo info;
            auto text = [&](const char* key) { return given.contains(key) && !given[key].is_none() ? py::str(given[key]).cast<std::string>() : std::string(); };
            auto count = [&](const char* key) { return given.contains(key) ? given[key].cast<std::size_t>() : std::size_t{0}; };
            info.mesh = text("mesh");
            info.scalpCap = text("scalpCap");
            info.cards = count("cards");
            info.triangles = count("triangles");
            info.textures = count("textures");
            info.feathers = count("feathers");
            if (given.contains("maps")) info.maps = given["maps"].cast<std::map<std::string, std::string>>();
            if (given.contains("roughness")) info.roughness = given["roughness"].cast<double>();
            return engineCardsManifestJson(unity, info);
        },
        py::arg("unity"), py::arg("info"),
        "The engine cards' manifest as JSON text (engine_cards.h: every host's): Unreal's, or Unity's with `unity`. "
        "`info`: mesh, scalpCap, cards, triangles, textures, feathers, maps {map: file}, roughness.");
    m.def("unity_feathers_manifest_json",
          [](const std::string& objectsJson, const std::string& abc, const std::string& fbx, const std::string& lod, double barbDensity) {
              return unityFeathersManifestJson(objectsJson, abc, fbx, lod, barbDensity);
          },
          py::arg("objects_json"), py::arg("abc"), py::arg("fbx"), py::arg("lod"), py::arg("barb_density"),
          "Unity Feathers' manifest as JSON text (engine_cards.h: every host's).");
    m.def("card_maps_prefix", &cardMapsPrefix, py::arg("text"), "The prefix a cardMaps text names (\"\": none).");
    m.def("with_card_maps_prefix", &withCardMapsPrefix, py::arg("text"), py::arg("prefix"),
          "The cardMaps text with its bake's paths moved to another prefix.");
    m.def("card_node_kind", &cardNodeKind, py::arg("graph_json"), py::arg("node"),
          "What a graph's Cards node cards: \"hair\", \"feathers\" or \"both\" (its featherMode, else what reaches it).");
    m.def("strands_reaching",
          [](const std::string& graphJson, const std::string& node) {
              const StrandsReaching r = strandsReaching(graphJson, node);
              return py::make_tuple(r.feathers, r.hair);
          },
          py::arg("graph_json"), py::arg("node"),
          "(feathers, hair): whether the strands reaching a node hold feathers (a node on the way grows them) and hair.");

    py::class_<PyCardBakeSettings>(m, "CardBakeSettings", "Card texture bake: size, scalp (root UVs), fallback color, occlusion.")
        .def(py::init<>())
        .def_readwrite("size", &PyCardBakeSettings::size)
        .def_property("scalp", [](const PyCardBakeSettings& s) { return s.scalpRef; }, &PyCardBakeSettings::setScalp)
        .def_readwrite("color", &PyCardBakeSettings::color)
        .def_readwrite("strand_width", &PyCardBakeSettings::strandWidth)
        .def_readwrite("occlusion", &PyCardBakeSettings::occlusion)
        .def_readwrite("dilate", &PyCardBakeSettings::dilate)
        .def_readwrite("root_fade", &PyCardBakeSettings::rootFade)
        .def_readwrite("feather_root_fade", &PyCardBakeSettings::featherRootFade)
        .def_readwrite("min_strand_texels", &PyCardBakeSettings::minStrandTexels);
    py::class_<CardTextures>(m, "CardTextures", "Baked card textures (Unreal hair card layout), row 0 at the top.")
        .def_readonly("size", &CardTextures::size)
        .def_readonly("coverage", &CardTextures::coverage)
        .def_readonly("depth", &CardTextures::depth)
        .def_readonly("tangent", &CardTextures::tangent)
        .def_readonly("normal", &CardTextures::normal)
        .def_readonly("attribute", &CardTextures::attribute)
        .def_readonly("color", &CardTextures::color)
        .def_readonly("occlusion", &CardTextures::occlusion)
        .def("coverage_view", [](py::object self) { const auto& t = self.cast<const CardTextures&>(); return bytesView(self, t.coverage, t.size, 1); })
        .def("depth_view", [](py::object self) { const auto& t = self.cast<const CardTextures&>(); return bytesView(self, t.depth, t.size, 1); })
        .def("tangent_view", [](py::object self) { const auto& t = self.cast<const CardTextures&>(); return bytesView(self, t.tangent, t.size, 3); })
        .def("normal_view", [](py::object self) { const auto& t = self.cast<const CardTextures&>(); return bytesView(self, t.normal, t.size, 3); })
        .def("attribute_view", [](py::object self) { const auto& t = self.cast<const CardTextures&>(); return bytesView(self, t.attribute, t.size, 4); })
        .def("color_view", [](py::object self) { const auto& t = self.cast<const CardTextures&>(); return bytesView(self, t.color, t.size, 3); })
        .def("occlusion_view", [](py::object self) { const auto& t = self.cast<const CardTextures&>(); return bytesView(self, t.occlusion, t.size, 1); });
    m.def("bake_card_textures",
          [](const StrandSet& s, const CardMesh& cards, const PyCardBakeSettings& settings) { return bakeCardTextures(s, cards, settings); },
          py::arg("strands"), py::arg("cards"), py::arg("settings") = PyCardBakeSettings{}, py::call_guard<py::gil_scoped_release>());

    // Card map exports (card_maps.h): the presets (built in and the user's), the sources, and an
    // export of laid-out cards' maps as a preset packs them.
    auto loads = [](const std::string& text) { return py::module_::import("json").attr("loads")(text); };
    auto presetOf = [](const py::object& preset) {
        if (py::isinstance<py::str>(preset)) {
            const std::string name = preset.cast<std::string>();
            if (const auto found = findCardMapPreset(name)) return *found;
            throw py::value_error("no card map preset named '" + name + "'");
        }
        try {
            return cardMapPresetFromJson(py::module_::import("json").attr("dumps")(preset).cast<std::string>());
        } catch (const std::runtime_error& e) {
            throw py::value_error(e.what());
        }
    };
    m.def("card_map_presets", [loads] { return loads(cardMapPresetsJson()); },
          "Every card map preset: the built-in ones, then the user's (Documents/GroomLab/card_presets and "
          "GROOMLAB_CARD_PRESET_PATH), each {name, description, format, bitDepth, normal, builtin, path, files: "
          "[{map, channels: [R, G, B, A], colorSpace}]}.");
    m.def("card_map_sources", [loads] { return loads(cardMapSourcesJson()); },
          "The maps a card export packs from: {sources: [{name, label, channels, channelNames, color, description}], "
          "channels: every channel name a packing table offers, formats: [{name, bitDepths}]}.");
    m.def("save_card_map_preset", [presetOf](const py::object& preset) {
              try {
                  return saveCardMapPreset(presetOf(preset));
              } catch (const std::runtime_error& e) {
                  throw py::value_error(e.what());
              }
          },
          py::arg("preset"), "Saves a preset ({name, files, ...}) to the user's folder; returns its file.");
    m.def("delete_card_map_preset", &deleteCardMapPreset, py::arg("name"), "Deletes the user's preset of that name; whether it did.");
    m.def("check_card_map_preset", [](const py::object& preset) {
              try {
                  return checkCardMapPreset(cardMapPresetFromJson(py::module_::import("json").attr("dumps")(preset).cast<std::string>()));
              } catch (const std::runtime_error& e) {
                  return std::string(e.what());
              }
          },
          py::arg("preset"), "\"\" or what is wrong with a preset.");
    m.def("card_map_preset_user_dir", &cardMapPresetUserDir, "The user's card preset folder.");
    m.def("card_map_file_name", &cardMapFileName, py::arg("template"), py::arg("name"), py::arg("map"), py::arg("resolution"),
          "The file name (no extension) a naming template makes.");
    m.def("write_card_maps",
          [presetOf](const StrandSet& s, const CardMesh& cards, const PyCardBakeSettings& bake, const py::object& preset,
                     const std::string& directory, const std::string& name, const std::string& format, int bitDepth, int padding,
                     int supersample, const std::string& nameTemplate) {
              const CardMapPreset p = presetOf(preset);
              CardMapExport settings;
              settings.resolution = std::clamp(bake.size, 16, 8192);
              settings.format = format;
              settings.bitDepth = bitDepth;
              settings.padding = padding;
              settings.supersample = supersample;
              settings.nameTemplate = nameTemplate;
              py::gil_scoped_release release;
              CardMaps maps = bakeCardMaps(s, cards, cardMapBakeSettings(bake, settings, settings.resolution));
              if (maps.size > settings.resolution) maps = downsampleCardMaps(maps, maps.size / settings.resolution);
              return writeCardMaps(maps, p, settings, directory, name);
          },
          py::arg("strands"), py::arg("cards"), py::arg("settings"), py::arg("preset"), py::arg("directory"), py::arg("name"),
          py::arg("format") = std::string(), py::arg("bit_depth") = 0, py::arg("padding") = -1, py::arg("supersample") = 1,
          py::arg("name_template") = std::string("{name}_{map}"),
          "Bakes laid-out cards' maps at settings.size and writes them as a preset (a name or a dict) packs them; returns the paths.");

    py::class_<ScalpBakeSettings>(m, "ScalpBakeSettings", "Hair cap bake: the groom seen from outside in the scalp's UVs.")
        .def(py::init<>())
        .def_readwrite("size", &ScalpBakeSettings::size)
        .def_readwrite("reach", &ScalpBakeSettings::reach)
        .def_readwrite("color", &ScalpBakeSettings::color)
        .def_readwrite("strand_width", &ScalpBakeSettings::strandWidth)
        .def_readwrite("fill", &ScalpBakeSettings::fill);
    py::class_<ScalpTextures>(m, "ScalpTextures", "Baked scalp color and coverage.")
        .def_readonly("size", &ScalpTextures::size)
        .def_readonly("color", &ScalpTextures::color)
        .def_readonly("coverage", &ScalpTextures::coverage)
        .def("color_view", [](py::object self) { const auto& t = self.cast<const ScalpTextures&>(); return bytesView(self, t.color, t.size, 3); })
        .def("coverage_view", [](py::object self) { const auto& t = self.cast<const ScalpTextures&>(); return bytesView(self, t.coverage, t.size, 1); });
    m.def("bake_scalp_textures", &bakeScalpTextures, py::arg("strands"), py::arg("scalp"), py::arg("settings") = ScalpBakeSettings{},
          py::call_guard<py::gil_scoped_release>(), "Raises ValueError when the scalp has no UVs.");
    m.def("write_tga", [](const std::string& path, int w, int h, int channels, py::buffer pixels) {
              const py::buffer_info info = pixels.request();
              const auto* p = static_cast<const std::uint8_t*>(info.ptr);
              py::ssize_t n = info.itemsize;
              for (py::ssize_t s : info.shape) n *= s;
              writeTga(path, w, h, channels, std::vector<std::uint8_t>(p, p + n));
          },
          py::arg("path"), py::arg("width"), py::arg("height"), py::arg("channels"), py::arg("pixels"),
          "Writes an uncompressed TGA from a bytes-like object (1, 3 or 4 channels).");

    // ---- USD ---------------------------------------------------------------------------------
    py::class_<UsdCurvesWriter::Options>(m, "UsdOptions", "USD layer options: frame rate, meters per unit, up axis, comment.")
        .def(py::init<>())
        .def_readwrite("frames_per_second", &UsdCurvesWriter::Options::framesPerSecond)
        .def_readwrite("meters_per_unit", &UsdCurvesWriter::Options::metersPerUnit)
        .def_readwrite("up_axis", &UsdCurvesWriter::Options::upAxis)
        .def_readwrite("comment", &UsdCurvesWriter::Options::comment)
        .def_readwrite("refine_angle", &UsdCurvesWriter::Options::refineAngle,
                       "Points added where a strand turns more than this many degrees, so a tight coil renders round "
                       "(0: the strands' own points only).")
        .def_property(
            "scales",
            [](const UsdCurvesWriter::Options& o) {
                using S = UsdCurvesWriter::Options::Scales;
                return std::string(o.scales == S::Mesh ? "mesh" : o.scales == S::Instancer ? "instancer" : o.scales == S::Both ? "both" : "none");
            },
            [](UsdCurvesWriter::Options& o, const std::string& v) {
                using S = UsdCurvesWriter::Options::Scales;
                if (v == "mesh") o.scales = S::Mesh;
                else if (v == "instancer") o.scales = S::Instancer;
                else if (v == "both") o.scales = S::Both;
                else if (v == "none") o.scales = S::None;
                else throw py::value_error("scales must be mesh, instancer, both or none");
            },
            "How scales are written: mesh (bent, exact), instancer (a PointInstancer), both or none.");
    py::class_<UsdCurvesWriter>(m, "UsdCurvesWriter",
                                "Writes strands as a BasisCurves prim in a .usda layer, one time sample per frame. "
                                "Use as a context manager or call close().")
        .def(py::init([](const std::string& path, const std::string& name, const UsdCurvesWriter::Options& options) {
                 return std::make_unique<UsdCurvesWriter>(path, name, options);
             }),
             py::arg("path"), py::arg("name"), py::arg("options") = UsdCurvesWriter::Options{})
        .def("write_frame", &UsdCurvesWriter::writeFrame, py::arg("frame"), py::arg("strands"), py::arg("scalp") = nullptr,
             py::arg("scales") = nullptr,
             py::call_guard<py::gil_scoped_release>(), "Frames must increase; the scalp supplies root UVs.")
        .def("frame_count", &UsdCurvesWriter::frameCount)
        .def("close", &UsdCurvesWriter::close, py::call_guard<py::gil_scoped_release>())
        .def("__enter__", [](UsdCurvesWriter& w) -> UsdCurvesWriter& { return w; }, py::return_value_policy::reference)
        .def("__exit__", [](UsdCurvesWriter& w, py::handle, py::handle, py::handle) { w.close(); });
    m.def("usd_identifier", &usdIdentifier, py::arg("name"), "A valid USD prim name made from `name`.");

    // ---- V-Ray -------------------------------------------------------------------------------
    py::class_<VrsceneWriter::Options>(m, "VrsceneOptions",
                                       "V-Ray scene options: frame rate, meters per unit, up axis, comment, the look's "
                                       "highlight (set_look), min_pixel_width, compress.")
        .def(py::init<>())
        .def_readwrite("frames_per_second", &VrsceneWriter::Options::framesPerSecond)
        .def_readwrite("meters_per_unit", &VrsceneWriter::Options::metersPerUnit)
        .def_readwrite("up_axis", &VrsceneWriter::Options::upAxis)
        .def_readwrite("comment", &VrsceneWriter::Options::comment)
        .def_readwrite("min_pixel_width", &VrsceneWriter::Options::minPixelWidth)
        .def_readwrite("compress", &VrsceneWriter::Options::compress)
        .def(
            "set_look",
            [](VrsceneWriter::Options& o, float specular, float roughness, float tilt) {
                o.lobes = hairLobes(specular, roughness, tilt);
            },
            py::arg("specular") = kDefaultHairSpecular, py::arg("roughness") = kDefaultHairRoughness,
            py::arg("tilt") = kDefaultHairTilt,
            "The groom's highlight (HairColor's specular, roughness and tilt: GroomSession.hair_look()) for the "
            "hair shader.");
    py::class_<VrsceneWriter>(m, "VrsceneWriter",
                              "Writes strands and their hair shader as a V-Ray scene (.vrscene), values that change "
                              "between frames as interpolate() keys. Use as a context manager or call close().")
        .def(py::init([](const std::string& path, const std::string& name, const VrsceneWriter::Options& options) {
                 return std::make_unique<VrsceneWriter>(path, name, options);
             }),
             py::arg("path"), py::arg("name"), py::arg("options") = VrsceneWriter::Options{})
        .def(
            "write_frame",
            [](VrsceneWriter& w, double frame, const StrandSet& strands, const ScalpMesh* scalp,
               const std::optional<std::vector<double>>& matrix) {
                if (matrix && matrix->size() != 16) throw py::value_error("matrix must have 16 values");
                py::gil_scoped_release release;
                w.writeFrame(frame, strands, scalp, matrix ? matrix->data() : nullptr);
            },
            py::arg("frame"), py::arg("strands"), py::arg("scalp") = nullptr, py::arg("matrix") = py::none(),
            "Frames must increase; the scalp supplies root UVs; matrix: the object-to-world matrix (16 values, "
            "row-major, the translation last: Maya's), None for the identity.")
        .def("frame_count", &VrsceneWriter::frameCount)
        .def("close", &VrsceneWriter::close, py::call_guard<py::gil_scoped_release>())
        .def("__enter__", [](VrsceneWriter& w) -> VrsceneWriter& { return w; }, py::return_value_policy::reference)
        .def("__exit__", [](VrsceneWriter& w, py::handle, py::handle, py::handle) { w.close(); });
}

}  // namespace groomlab::py_bind
