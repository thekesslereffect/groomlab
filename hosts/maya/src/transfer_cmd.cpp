// SPDX-License-Identifier: Apache-2.0
#include "transfer_cmd.h"

#include <filesystem>
#include <memory>

#include <maya/MArgDatabase.h>
#include <maya/MArgList.h>
#include <maya/MDagPath.h>
#include <maya/MColorArray.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnMesh.h>
#include <maya/MIntArray.h>
#include <maya/MGlobal.h>
#include <maya/MPlug.h>
#include <maya/MSelectionList.h>
#include <maya/MStringArray.h>

#include "asset_files.h"
#include "command_args.h"
#include "guarded.h"
#include "groom_shape.h"
#include "groomlab/flow.h"
#include "groomlab/groom_file.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/parts.h"
#include "groomlab/patch_placement.h"
#include "groomlab/scalp_paint.h"
#include "groomlab/asset_files.h"
#include "groomlab/texture.h"
#include "maya_inputs.h"
#include "groomlab/scalp_maps.h"
#include "groomlab/groom_transfer.h"

namespace groomlab::maya {

namespace {

const char* kScalp[] = {"-sc", "-scalp"};
const char* kFit[] = {"-fb", "-fitBounds"};
const char* kMaps[] = {"-mps", "-maps"};
const char* kMapsFrom[] = {"-mfr", "-mapsFrom"};
const char* kMap[] = {"-mn", "-mapName"};  // "-mp"/"-map" are refused by MSyntax
const char* kMethod[] = {"-mth", "-method"};
const char* kMarkers[] = {"-mk", "-markers"};
const char* kKeepLengths[] = {"-kl", "-keepLengths"};
const char* kPatch[] = {"-pch", "-patch"};  // the hair kept to the old scalp's place: its radius (patch_placement.h)
const char* kFacing[] = {"-fc", "-facing"};  // with -patch: the patch's way out where it lies
const char* kSnapMarkers[] = {"-snm", "-snapMarkers"};

// The mesh shape `name` names (a transform or the shape).
bool meshPath(const MString& name, MDagPath* path) {
    MSelectionList sel;
    if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, *path) != MS::kSuccess) return false;
    return path->hasFn(MFn::kMesh) || (path->extendToShape() == MS::kSuccess && path->hasFn(MFn::kMesh));
}

}  // namespace

const char* TransferCmd::kName = "groomLabTransfer";

void* TransferCmd::creator() { return new TransferCmd(); }

MSyntax TransferCmd::newSyntax() {
    MSyntax s;
    s.addFlag(kScalp[0], kScalp[1], MSyntax::kString);
    s.addFlag(kFit[0], kFit[1]);
    s.addFlag(kMaps[0], kMaps[1]);
    s.addFlag(kMapsFrom[0], kMapsFrom[1], MSyntax::kString);
    s.addFlag(kMap[0], kMap[1], MSyntax::kString);
    s.makeFlagMultiUse(kMap[0]);
    s.addFlag(kMethod[0], kMethod[1], MSyntax::kString);
    s.addFlag(kMarkers[0], kMarkers[1], MSyntax::kString);
    s.addFlag(kKeepLengths[0], kKeepLengths[1]);
    s.addFlag(kSnapMarkers[0], kSnapMarkers[1]);
    s.addFlag(kPatch[0], kPatch[1], MSyntax::kDouble);
    s.addFlag(kFacing[0], kFacing[1], MSyntax::kDouble, MSyntax::kDouble, MSyntax::kDouble);
    s.setObjectType(MSyntax::kSelectionList, 1, 1);
    s.useSelectionAsDefault(true);
    s.enableQuery(false);
    s.enableEdit(false);
    return s;
}

std::vector<std::string> TransferCmd::projectMaps(ScalpMaps& maps, const std::set<std::string>& only, const ScalpMapping& mapping,
                                                  const MObject& sourceNode, const MDagPath& groom) {
    const MapProjectionFiles files = projectionFiles(sourceNode, groom);
    std::vector<std::string> warnings;
    const std::vector<std::string> projected = projectScalpMaps(maps, only, mapping, files, &warnings);
    for (const std::string& warning : warnings) MGlobal::displayWarning(MString(kName) + ": " + warning.c_str());
    return projected;
}

MapProjectionFiles TransferCmd::projectionFiles(const MObject& sourceNode, const MDagPath& groom) {
    // The projection is the core's (projectScalpMaps, the app's too); this host says where a
    // texture's file is and writes a projected image beside the scene, kept for undo.
    MapProjectionFiles files;
    files.resolve = [sourceNode](const std::string& stored) { return resolveNodePath(sourceNode, stored); };
    files.write = [this, groom](const std::string& name, const TexturePaint& paint) {
        const std::string folder = assetFolder("masks") + "/" + assetName(groom);
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::u8path(folder), ec);
        const std::string target = freeFilePath(folder + "/" + name + ".png");
        paint.save(target);  // (a tile set: each tile, udim.h)
        for (const std::string& file : mapImageFiles(target, paint.udim() ? paint.udimLayout()->tiles : std::vector<int>{})) {
            written_.push_back({file, fileBytes(file)});
        }
        return portableMayaPath(target);
    };
    return files;
}

MStatus TransferCmd::mapsFromOtherGroom(const MDagPath& groom, const std::string& source, const std::set<std::string>& only,
                                        TransferMethod method) {
    if (usesMarkers(method)) return fail(kName, "maps from another groom are projected by closest, bounds or uv");
    MSelectionList sel;
    MDagPath sourcePath;
    if (sel.add(source.c_str()) != MS::kSuccess || sel.getDagPath(0, sourcePath) != MS::kSuccess) {
        return fail(kName, (source + " does not exist").c_str());
    }
    MFnDagNode sourceFn(sourcePath);
    if (!dynamic_cast<GroomShape*>(sourceFn.userNode()) && sourcePath.extendToShape() == MS::kSuccess) sourceFn.setObject(sourcePath);
    if (!dynamic_cast<GroomShape*>(sourceFn.userNode())) return fail(kName, (source + " is not a groom").c_str());
    MFnDagNode fn(groom);
    const MeshPtr from = toScalpMesh(sourceFn.findPlug("inMesh", true).asMObject());
    const MeshPtr to = toScalpMesh(fn.findPlug("inMesh", true).asMObject());
    if (!from || from->triangleCount() == 0) return fail(kName, (source + " has no scalp to project maps from").c_str());
    if (!to || to->triangleCount() == 0) return fail(kName, "the groom has no scalp to project maps onto");
    ScalpMaps theirs, mine;
    MPlug mapsPlug = fn.findPlug("scalpMaps", true);
    try {
        theirs = ScalpMaps::fromJson(sourceFn.findPlug("scalpMaps", true).asString().asChar());
        mine = ScalpMaps::fromJson(mapsPlug.asString().asChar());
    } catch (const std::exception& e) {
        return fail(kName, e.what());
    }
    for (const std::string& name : only) {
        if (!theirs.maps.count(name)) MGlobal::displayWarning(MString(kName) + ": " + source.c_str() + " has no scalp map named " + name.c_str());
    }
    std::vector<std::string> projected;
    try {
        TransferOptions options;
        options.method = method;
        projected = projectMaps(theirs, only, ScalpMapping(*from, *to, options), sourcePath.node(), groom);
    } catch (const std::exception& e) {
        return fail(kName, e.what());
    }
    MStringArray result;
    for (const std::string& name : projected) {
        mine.maps[name] = theirs.maps[name];
        result.append(name.c_str());
    }
    if (!projected.empty()) modifier_.newPlugValueString(mapsPlug, mine.toJson().c_str());
    undoable_ = true;
    setResult(result);
    return redoIt();
}

MStatus TransferCmd::doIt(const MArgList& args) {
    return groomlab::maya::guarded("TransferCmd::doIt", [&]() -> MStatus {
        noteFileWritten();  // texture files may change: what kept their bytes reads them again
        MStatus status;
        MArgDatabase db(syntax(), args, &status);
        if (!status) return status;
        MDagPath groom;
        if (!groomArgument(kName, db, &groom)) return MS::kFailure;
        MFnDagNode fn(groom);
        refreshMayaPaths();  // texture maps' files resolve against the scene's folder and project as they are now

        if (db.isFlagSet(kMapsFrom[0])) {
            std::set<std::string> only;
            for (const MString& map : multiStrings(db, kMap[0])) only.insert(map.asChar());
            TransferMethod method = db.isFlagSet(kFit[0]) ? TransferMethod::Bounds : TransferMethod::Closest;
            try {
                if (db.isFlagSet(kMethod[0])) method = transferMethodFromName(flagString(db, kMethod[0]).asChar());
            } catch (const std::exception& e) {
                return fail(kName, e.what());
            }
            return mapsFromOtherGroom(groom, flagString(db, kMapsFrom[0]).asChar(), only, method);
        }
        if (!db.isFlagSet(kScalp[0])) return fail(kName, "give the new scalp with -scalp");

        MString scalpName;
        db.getFlagArgument(kScalp[0], 0, scalpName);
        MDagPath scalpPath;
        {
            MSelectionList scalpSel;
            if (scalpSel.add(scalpName) != MS::kSuccess) return fail(kName, scalpName + " does not exist");
        }
        if (!meshPath(scalpName, &scalpPath)) return fail(kName, scalpName + " is not a mesh");
        MFnDagNode scalpFn(scalpPath);
        MPlug worldMesh = scalpFn.findPlug("worldMesh", true).elementByLogicalIndex(scalpPath.instanceNumber());

        MPlug inMesh = fn.findPlug("inMesh", true);
        const MPlug oldSource = inMesh.source();
        if (!oldSource.isNull() && oldSource == worldMesh) return fail(kName, "the groom is already on " + scalpName);
        const MeshPtr from = toScalpMesh(inMesh.asMObject());
        const MeshPtr to = toScalpMesh(worldMesh.asMObject());
        if (!from || from->triangleCount() == 0) return fail(kName, "the groom has no scalp to move from");
        if (!to || to->triangleCount() == 0) return fail(kName, scalpName + " has no faces");

        // The method and its markers: given (snapped onto the meshes, stored on the groom), else
        // the groom's stored ones.
        TransferOptions options;
        options.method = db.isFlagSet(kFit[0]) ? TransferMethod::Bounds : TransferMethod::Closest;
        options.keepLengths = db.isFlagSet(kKeepLengths[0]);
        double patch = 0.0;
        if (db.isFlagSet(kPatch[0])) db.getFlagArgument(kPatch[0], 0, patch);
        if (patch > 0.0) {
            double facing[3] = {0.0, 0.0, 0.0};
            for (unsigned i = 0; i < 3 && db.isFlagSet(kFacing[0]); ++i) db.getFlagArgument(kFacing[0], i, facing[i]);
            options = patchTransferOptions(static_cast<float>(patch), {float(facing[0]), float(facing[1]), float(facing[2])});
        }
        MPlug markersPlug = fn.findPlug("transferMarkers", true);
        std::string markersJson;
        try {
            if (db.isFlagSet(kMethod[0])) options.method = transferMethodFromName(flagString(db, kMethod[0]).asChar());
            if (db.isFlagSet(kMarkers[0])) {
                options.markers = snapTransferMarkers(transferMarkersFromJson(flagString(db, kMarkers[0]).asChar()), *from, *to);
                markersJson = transferMarkersToJson(options.markers);
            } else if (usesMarkers(options.method)) {
                options.markers = transferMarkersFromJson(markersPlug.asString().asChar());
            }
            if (db.isFlagSet(kSnapMarkers[0])) {
                setResult(MString(markersJson.c_str()));
                return MS::kSuccess;  // nothing changed: not undoable
            }
            // (Every host's: groom_transfer.h; the markers snapped, the method's markers checked.
            // Fitting the size is groomlab.transfer_groom's -keepLengths.)
            options = preparedTransferOptions(options, false, false, *from, *to);
        } catch (const std::exception& e) {
            return fail(kName, e.what());
        }
        std::vector<std::string> mappingWarnings;
        std::unique_ptr<ScalpMapping> mapping;
        try {
            mapping = std::make_unique<ScalpMapping>(*from, *to, options, &mappingWarnings);
        } catch (const std::exception& e) {
            return fail(kName, e.what());
        }
        for (const std::string& warning : mappingWarnings) MGlobal::displayWarning(MString(kName) + ": " + warning.c_str());
        MPlug guidePlug = fn.findPlug("guideData", true);
        MPlug partPlug = fn.findPlug("partData", true);
        MPlug flowPlug = fn.findPlug("flowData", true);
        MPlug mapsPlug = fn.findPlug("scalpMaps", true);
        MPlug graphPlug = fn.findPlug("graph", true);
        std::string guideJson, partJson, flowJson, mapsJson, graphJson;
        bool setMaps = false;
        std::size_t moved = 0;
        try {
            // The guides (moved as shown: the groom keeps its scale, transfer_groom), parts and flow
            // (every host's: groom_transfer.h).
            const std::string partText = PartSet::fromJson(partPlug.asString().asChar()).empty() ? std::string() : partPlug.asString().asChar();
            const std::string flowText = FlowSet::fromJson(flowPlug.asString().asChar()).empty() ? std::string() : flowPlug.asString().asChar();
            std::vector<std::string> transferWarnings;
            const GroomTransferTexts out = transferGroomTexts(guidePlug.asString().asChar(), partText, flowText, *mapping,
                                                              groomScaleOf(groom.node()), &transferWarnings);
            moved = out.guidesMoved;
            guideJson = out.hierarchyJson;
            partJson = out.partsJson;
            flowJson = out.flowJson;
            for (const std::string& warning : transferWarnings) MGlobal::displayWarning(MString(kName) + ": " + warning.c_str());
            ScalpMaps maps = ScalpMaps::fromJson(mapsPlug.asString().asChar());
            if (db.isFlagSet(kMaps[0])) {
                const std::vector<std::string> projected = projectMaps(maps, {}, *mapping, groom.node(), groom);
                if (!projected.empty()) setMaps = true;
                if (patch > 0.0) {
                    // (Every host's: patch_placement.h.)
                    const std::string graph = graphPlug.asString().asChar();
                    const std::size_t before = maps.maps.size();
                    std::vector<std::string> warnings;
                    graphJson = keepGroomToPatch(graph, maps, {projected.begin(), projected.end()}, *mapping, static_cast<float>(patch),
                                                 projectionFiles(groom.node(), groom), &warnings);
                    if (graphJson == graph) graphJson.clear();
                    setMaps = setMaps || maps.maps.size() != before;
                    for (const std::string& warning : warnings) MGlobal::displayWarning(MString(kName) + ": " + warning.c_str());
                }
            } else {
                // Not projected: the vertex maps cannot fit another scalp, so they go; textures stay
                // (every host's: groom_transfer.h).
                for (const std::string& name : dropVertexMaps(maps)) {
                    MGlobal::displayWarning(MString(kName) + ": the vertex map " + name.c_str() + " was dropped (not projected)");
                    setMaps = true;
                }
            }
            if (setMaps) mapsJson = maps.toJson();
        } catch (const std::exception& e) {
            return fail(kName, e.what());
        }

        for (const char* live : {"guideCurves", "simGuides"}) {
            MPlug p = fn.findPlug(live, true);
            const bool connected = p.isArray() ? p.numConnectedElements() > 0 : p.isConnected();
            if (connected) {
                MGlobal::displayWarning(MString(kName) + ": " + live +
                                        " are connected and stay where they are; re-create them for the new scalp");
            }
        }

        if (!oldSource.isNull()) modifier_.disconnect(oldSource, inMesh);
        modifier_.connect(worldMesh, inMesh);
        MPlug restMesh = fn.findPlug("restMesh", true);
        if (!restMesh.source().isNull()) modifier_.disconnect(restMesh.source(), restMesh);
        // Moved on purpose: the new scalp is the groom's (its topology, as the guides are rooted on it now).
        modifier_.newPlugValueString(fn.findPlug("scalpTopology", true), scalpFingerprintText(to->topologyFingerprint()).c_str());
        if (!guideJson.empty()) modifier_.newPlugValueString(guidePlug, guideJson.c_str());
        if (partPlug.asString().length() > 0) modifier_.newPlugValueString(partPlug, partJson.c_str());
        if (flowPlug.asString().length() > 0) modifier_.newPlugValueString(flowPlug, flowJson.c_str());
        if (setMaps) modifier_.newPlugValueString(mapsPlug, mapsJson.c_str());
        if (!graphJson.empty()) modifier_.newPlugValueString(graphPlug, graphJson.c_str());
        // What was made on the old scalp goes, as every host's transfer drops it (the app's, the
        // Blender helper's): the guide cache and the simulation's bakes.
        for (const char* stale : {"guideCache", "guideCacheObject", "simCaches"}) {
            MPlug plug = fn.findPlug(stale, true);
            if (!plug.isNull() && plug.asString().length() > 0) modifier_.newPlugValueString(plug, "");
        }
        if (!markersJson.empty()) modifier_.newPlugValueString(markersPlug, markersJson.c_str());
        undoable_ = true;
        setResult(static_cast<int>(moved));
        return redoIt();
    });
}

MStatus TransferCmd::redoIt() {
    return groomlab::maya::guarded("TransferCmd::redoIt", [&]() -> MStatus {
        noteFileWritten();  // texture files may change: what kept their bytes reads them again
        for (const WrittenFile& file : written_) putFileBytes(file.path, file.bytes, kName);
        return modifier_.doIt();
    });
}

MStatus TransferCmd::undoIt() {
    return groomlab::maya::guarded("TransferCmd::undoIt", [&]() -> MStatus {
        noteFileWritten();  // texture files may change: what kept their bytes reads them again
        const MStatus status = modifier_.undoIt();
        std::error_code ec;
        for (const WrittenFile& file : written_) std::filesystem::remove(std::filesystem::u8path(file.path), ec);
        return status;
    });
}

// ---------------------------------------------------------------------------

namespace {
const char* kSource[] = {"-src", "-source"};
const char* kColorSet[] = {"-cs", "-colorSet"};
}  // namespace

struct CopyColorSetsCmd::ColorSet {
    MString name;
    MColorArray colors;  // one per face-vertex, in face-vertex order
    MFnMesh::MColorRepresentation representation = MFnMesh::kRGBA;
    bool clamped = false;
};

const char* CopyColorSetsCmd::kName = "groomLabCopyColorSets";

void* CopyColorSetsCmd::creator() { return new CopyColorSetsCmd(); }

MSyntax CopyColorSetsCmd::newSyntax() {
    MSyntax s;
    s.addFlag(kSource[0], kSource[1], MSyntax::kString);
    s.addFlag(kColorSet[0], kColorSet[1], MSyntax::kString);
    s.makeFlagMultiUse(kColorSet[0]);
    s.setObjectType(MSyntax::kStringObjects, 1, 1);
    return s;
}

MStatus CopyColorSetsCmd::doIt(const MArgList& args) {
    return groomlab::maya::guarded("CopyColorSetsCmd::doIt", [&]() -> MStatus {
        MStatus status;
        MArgDatabase db(syntax(), args, &status);
        if (!status) return status;
        MStringArray objects;
        db.getObjects(objects);
        MDagPath source;
        if (objects.length() != 1 || !meshPath(objects[0], &target_)) return fail(kName, "give the mesh to copy onto");
        if (!db.isFlagSet(kSource[0]) || !meshPath(flagString(db, kSource[0]), &source)) {
            return fail(kName, "give the mesh to copy from with -source");
        }
        MFnMesh from(source), to(target_);
        if (from.numFaceVertices() != to.numFaceVertices() || from.numPolygons() != to.numPolygons()) {
            return fail(kName, "the meshes differ in topology");
        }
        MStringArray have;
        to.getColorSetNames(have);
        current_ = to.currentColorSetName().asChar();
        for (unsigned i = 0; i < db.numberOfFlagUses(kColorSet[0]); ++i) {
            MArgList use;
            db.getFlagArgumentList(kColorSet[0], i, use);
            auto set = std::make_shared<ColorSet>();
            set->name = use.asString(0);
            bool exists = false;
            for (unsigned k = 0; k < have.length(); ++k) exists = exists || have[k] == set->name;
            if (exists) continue;
            MStringArray theirs;
            from.getColorSetNames(theirs);
            bool found = false;
            for (unsigned k = 0; k < theirs.length(); ++k) found = found || theirs[k] == set->name;
            if (!found) return fail(kName, objects[0] + ": the source has no color set " + set->name);
            const MColor unset(0.0f, 0.0f, 0.0f, 1.0f);
            from.getFaceVertexColors(set->colors, &set->name, &unset);
            set->representation = from.getColorRepresentation(set->name);
            set->clamped = from.isColorClamped(set->name);
            sets_.push_back(set);
        }
        MStringArray made;
        for (const auto& set : sets_) made.append(set->name);
        setResult(made);
        return redoIt();
    });
}

MStatus CopyColorSetsCmd::redoIt() {
    return groomlab::maya::guarded("CopyColorSetsCmd::redoIt", [&]() -> MStatus {
        MFnMesh to(target_);
        MIntArray ids;
        for (const auto& set : sets_) {
            MString name = set->name;
            MStatus status = to.createColorSet(name, nullptr, set->clamped, set->representation);
            CHECK_MSTATUS_AND_RETURN_IT(status);
            status = to.setColors(set->colors, &name, set->representation);
            CHECK_MSTATUS_AND_RETURN_IT(status);
            if (ids.length() != set->colors.length()) {
                ids.setLength(set->colors.length());
                for (unsigned i = 0; i < ids.length(); ++i) ids[i] = static_cast<int>(i);
            }
            status = to.assignColors(ids, &name);
            CHECK_MSTATUS_AND_RETURN_IT(status);
        }
        if (current_.empty() && !sets_.empty()) to.setCurrentColorSetName(sets_.front()->name);
        return MS::kSuccess;
    });
}

MStatus CopyColorSetsCmd::undoIt() {
    return groomlab::maya::guarded("CopyColorSetsCmd::undoIt", [&]() -> MStatus {
        MFnMesh to(target_);
        for (auto it = sets_.rbegin(); it != sets_.rend(); ++it) to.deleteColorSet((*it)->name);
        if (!current_.empty()) to.setCurrentColorSetName(MString(current_.c_str()));
        return MS::kSuccess;
    });
}

}  // namespace groomlab::maya
