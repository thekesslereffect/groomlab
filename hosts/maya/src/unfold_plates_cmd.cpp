// SPDX-License-Identifier: Apache-2.0
#include "unfold_plates_cmd.h"

#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include <maya/MArgDatabase.h>
#include <maya/MDagPath.h>
#include <maya/MFloatArray.h>
#include <maya/MFloatPointArray.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnMesh.h>
#include <maya/MGlobal.h>
#include <maya/MIntArray.h>

#include "command_args.h"
#include "groom_shape.h"
#include "groomlab/plate_uvs.h"
#include "groomlab/scales.h"
#include "groomlab/strand_geometry.h"
#include "guarded.h"
#include "maya_inputs.h"

namespace groomlab::maya {

const char* UnfoldPlatesCmd::kName = "groomLabUnfoldPlates";

void* UnfoldPlatesCmd::creator() { return new UnfoldPlatesCmd(); }

MSyntax UnfoldPlatesCmd::newSyntax() {
    MSyntax s;
    s.setObjectType(MSyntax::kSelectionList, 1, 1);
    s.useSelectionAsDefault(true);
    s.enableQuery(false);
    s.enableEdit(false);
    return s;
}

namespace {

// One plate to unfold: its scale mesh and its place in it.
struct Job {
    std::shared_ptr<const ScaleMesh> mesh;
    std::size_t scale = 0;
};

}  // namespace

MStatus UnfoldPlatesCmd::doIt(const MArgList& args) {
    return guarded("UnfoldPlatesCmd::doIt", [&]() -> MStatus {
        MStatus status;
        MArgDatabase db(syntax(), args, &status);
        if (!status) return status;
        MDagPath path;
        if (!groomArgument(kName, db, &path)) return MS::kFailure;
        GroomShape* shape = groomShapeOf(path);
        if (!shape) return fail(kName, "select or name a groomLabShape");
        MeshPtr scalp;
        const std::vector<StrandMeshSource> sources = shape->strandMeshSourcesNow(&scalp);
        std::map<std::string, InstancePrototype> scene;  // the instances' prototypes, read once each
        const PrototypeLookup prototypes = [&scene](const std::string& name) -> const InstancePrototype* {
            auto it = scene.find(name);
            if (it == scene.end()) {
                it = scene.emplace(name, InstancePrototype{}).first;
                readInstancePrototype(name, it->second);
            }
            return it->second.found ? &it->second : nullptr;
        };
        // The plates no unfold of is kept yet (each once).
        std::vector<Job> jobs;
        std::map<std::uint64_t, bool> seen;
        for (const StrandMeshSource& s : sources) {
            if (!s.strands || !s.strands->instances()) continue;
            const std::shared_ptr<const ScaleMesh> mesh = buildScaleMesh(*s.strands, scalp, prototypes);
            if (!mesh) continue;
            std::vector<Uv> kept;
            for (std::size_t k = 0; k < mesh->scales.size(); ++k) {
                const std::uint64_t key = mesh->scales[k].uvKey;
                if (key == 0 || seen.count(key) || findPlateUvs(key, &kept)) continue;
                seen[key] = true;
                jobs.push_back({mesh, k});
            }
        }
        if (jobs.empty()) {
            setResult(0);
            return MS::kSuccess;
        }
        // One mesh of them all: each plate's points welded where they are one (its UVs' seams as the
        // core cut them, each vertex its own UV), its triangles (none of no size).
        MFloatPointArray points;
        MIntArray counts, connects, uvIds;
        MFloatArray us, vs;
        std::vector<std::size_t> uvBase(jobs.size());
        for (std::size_t j = 0; j < jobs.size(); ++j) {
            const ScaleMesh& m = *jobs[j].mesh;
            const ScaleMesh::Scale& sc = m.scales[jobs[j].scale];
            uvBase[j] = us.length();
            std::map<std::tuple<float, float, float>, int> weld;
            std::vector<int> vertexOf(sc.vertexCount);
            for (std::uint32_t v = 0; v < sc.vertexCount; ++v) {
                const Vec3f& p = m.points[sc.firstVertex + v];
                const auto [it, added] = weld.emplace(std::make_tuple(p.x, p.y, p.z), static_cast<int>(points.length()));
                if (added) points.append(MFloatPoint(p.x, p.y, p.z));
                vertexOf[v] = it->second;
                us.append(m.uvs[sc.firstVertex + v][0]);
                vs.append(m.uvs[sc.firstVertex + v][1]);
            }
            for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
                const std::uint32_t* tri = &m.triangles[3 * t];
                const int a = vertexOf[tri[0] - sc.firstVertex], b = vertexOf[tri[1] - sc.firstVertex], c = vertexOf[tri[2] - sc.firstVertex];
                if (a == b || b == c || a == c) continue;
                counts.append(3);
                for (int k = 0; k < 3; ++k) {
                    connects.append(vertexOf[tri[k] - sc.firstVertex]);
                    uvIds.append(static_cast<int>(uvBase[j] + (tri[k] - sc.firstVertex)));
                }
            }
        }
        MFnMesh fn;
        MObject made = fn.create(static_cast<int>(points.length()), static_cast<int>(counts.length()), points, counts, connects, us, vs,
                                       MObject::kNullObj, &status);
        if (!status || made.isNull()) return fail(kName, "could not make the plates' mesh to unfold");
        auto removeMade = [&] { MGlobal::deleteNode(made); };
        if (fn.assignUVs(counts, uvIds) != MS::kSuccess) {
            removeMade();
            return fail(kName, "could not give the plates' mesh its UVs");
        }
        MGlobal::executeCommand("if (!`pluginInfo -q -l Unfold3D`) loadPlugin -qt Unfold3D;", false, false);
        const MString name = MFnDagNode(made).fullPathName();
        if (MGlobal::executeCommand("u3dUnfold -ite 2 -p 0 -bi 1 -tf 1 -ms 1024 -rs 2 \"" + name + "\"", false, false) != MS::kSuccess) {
            removeMade();
            return fail(kName, "Unfold3D (u3dUnfold) failed; the core's own unfold stays");
        }
        // Each plate's vertices' UVs as unfolded, by the UV each corner has.
        MFloatArray outU, outV;
        fn.getUVs(outU, outV);
        std::size_t unfolded = 0;
        for (std::size_t j = 0; j < jobs.size(); ++j) {
            const ScaleMesh& m = *jobs[j].mesh;
            const ScaleMesh::Scale& sc = m.scales[jobs[j].scale];
            std::vector<Uv> laid(sc.vertexCount), after(sc.vertexCount);
            std::vector<Vec3f> local(sc.vertexCount);
            for (std::uint32_t v = 0; v < sc.vertexCount; ++v) {
                laid[v] = m.uvs[sc.firstVertex + v];
                local[v] = m.points[sc.firstVertex + v];
                const std::size_t id = uvBase[j] + v;
                after[v] = id < outU.length() ? Uv{outU[static_cast<unsigned>(id)], outV[static_cast<unsigned>(id)]} : laid[v];
            }
            std::vector<std::uint32_t> tris;
            tris.reserve(3u * sc.triangleCount);
            for (std::uint32_t t = 3 * sc.firstTriangle; t < 3 * (sc.firstTriangle + sc.triangleCount); ++t) tris.push_back(m.triangles[t] - sc.firstVertex);
            storePlateUvs(sc.uvKey, finishPlateUvs(tris, local, sc.z, laid, after));
            ++unfolded;
        }
        removeMade();
        // The groom's mesh made again with them.
        MGlobal::executeCommand("dgdirty \"" + path.fullPathName() + ".outMesh\"", false, false);
        MGlobal::displayInfo(MString(kName) + ": " + static_cast<unsigned>(unfolded) + " plate(s) unfolded by Unfold3D on " + path.partialPathName());
        setResult(static_cast<int>(unfolded));
        return MS::kSuccess;
    });
}

}  // namespace groomlab::maya
