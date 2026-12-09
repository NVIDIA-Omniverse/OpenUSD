//
// Copyright 2017 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#ifndef PXR_IMAGING_PLUGIN_HD_EMBREE_MESH_H
#define PXR_IMAGING_PLUGIN_HD_EMBREE_MESH_H

#include "geomSubset.h"

#include <renderer/embreeCompat.h>
#include <renderer/geometry/meshSamplers.h>
#include <renderer/lights/lightLinking.h>

#include "pxr/base/gf/matrix4d.h"
#include "pxr/base/gf/matrix4f.h"
#include "pxr/base/gf/rect2i.h"
#include "pxr/imaging/hd/enums.h"
#include "pxr/imaging/hd/mesh.h"
#include "pxr/imaging/hd/vertexAdjacency.h"
#include "pxr/pxr.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE

namespace ty {
struct InstanceContext;
struct MaterialEvalServices;
struct MaterialData;
struct PrototypeContext;
} // namespace ty

/// Translate USD/OpenSubdiv face-varying boundary rules to the four modes
/// Embree can represent. Exposed so the intentional three-to-one corner-rule
/// approximation has a direct regression test.
RTCSubdivisionMode HdEmbreeGetFaceVaryingSubdivisionMode(
    TfToken const& rule);

/// \class HdEmbreeMesh
///
/// An HdEmbree representation of a subdivision surface or poly-mesh object.
/// This class is an example of a hydra Rprim, or renderable object, and it
/// gets created on a call to HdRenderIndex::InsertRprim() with a type of
/// HdPrimTypeTokens->mesh.
///
/// The prim object's main function is to bridge the scene description and the
/// renderable representation. The Hydra image generation algorithm will call
/// HdRenderIndex::SyncAll() before any drawing; this, in turn, will call
/// Sync() for each mesh with new data.
///
/// Sync() is passed a set of dirtyBits, indicating which scene buffers are
/// dirty. It uses these to pull all of the new scene data and constructs
/// updated embree geometry objects.  Rebuilding the top-level acceleration
/// datastructures is deferred to the start of HdEmbreeRender::Render().
///
/// An rprim's state is lazily populated in Sync(); matching this, Finalize()
/// does the heavy work of releasing state (such as handles into the top-level
/// embree scene), so that object population and existence aren't tied to
/// each other.
///
class HdEmbreeMesh final : public HdMesh {
public:
    HF_MALLOC_TAG_NEW("new HdEmbreeMesh");

    /// HdEmbreeMesh constructor.
    ///   \param id The scene-graph path to this mesh.
    HdEmbreeMesh(SdfPath const& id);

    /// HdEmbreeMesh destructor.
    /// (Note: Embree resources are released in Finalize()).
    virtual ~HdEmbreeMesh();

    /// Inform the scene graph which state needs to be downloaded in the
    /// first Sync() call: in this case, topology and points data to build
    /// the geometry object in the embree scene graph.
    ///   \return The initial dirty state this mesh wants to query.
    virtual HdDirtyBits GetInitialDirtyBitsMask() const override;

    /// Pull invalidated scene data and prepare/update the renderable
    /// representation.
    ///
    /// This function is told which scene data to pull through the
    /// dirtyBits parameter. The first time it's called, dirtyBits comes
    /// from _GetInitialDirtyBits(), which provides initial dirty state,
    /// but after that it's driven by invalidation tracking in the scene
    /// delegate.
    ///
    /// The contract for this function is that the prim can only pull on scene
    /// delegate buffers that are marked dirty. Scene delegates can and do
    /// implement just-in-time data schemes that mean that pulling on clean
    /// data will be at best incorrect, and at worst a crash.
    ///
    /// This function is called in parallel from worker threads, so it needs
    /// to be threadsafe; calls into HdSceneDelegate are ok.
    ///
    /// Reprs are used by hydra for controlling per-item draw settings like
    /// flat/smooth shaded, wireframe, refined, etc.
    ///   \param sceneDelegate The data source for this geometry item.
    ///   \param renderParam An HdEmbreeRenderParam object containing top-level
    ///                      embree state.
    ///   \param dirtyBits A specifier for which scene data has changed.
    ///   \param reprToken A specifier for which representation to draw with.
    ///
    virtual void Sync(HdSceneDelegate* sceneDelegate,
                      HdRenderParam*   renderParam,
                      HdDirtyBits*     dirtyBits,
                      TfToken const    &reprToken) override;

    /// Release any resources this class is holding onto: in this case,
    /// destroy the geometry object in the embree scene graph.
    ///   \param renderParam An HdEmbreeRenderParam object containing top-level
    ///                      embree state.
    virtual void Finalize(HdRenderParam *renderParam) override;

    bool EmbreeMeshIsDoubleSided() const
    {
        return _doubleSided;
    }

    bool EmbreeMeshIsRefined() const
    {
        return _refined;
    }

    /// Keep subdivision edges near the Hydra screen-space complexity target.
    /// Detect revisions of the geometry material, independently of subset
    /// bindings. forceDisplacementRebuild also refreshes animated inputs when
    /// the caller changes frame/time. Rendering must be stopped. Returns true
    /// after committing changed prototype geometry and its instances.
    bool UpdateSubdivisionLevels(
        GfMatrix4d const& viewMatrix,
        GfMatrix4d const& projectionMatrix,
        GfRect2i const& dataWindow,
        bool forceDisplacementRebuild = false);

    /// Diagnostic count of prototype geometry/scene commit pairs. Read only
    /// during stopped scene edits; instance and root-scene commits are excluded.
    uint64_t GetPrototypeCommitCount() const { return _prototypeCommitCount; }

    /// Re-resolve material geomprop handles against this prototype.
    ///
    /// Rendering must be stopped. Missing materials and primvars produce
    /// empty binding vectors and fallback node values.
    void RefreshMaterialBindings();

    /// Clear observers before a material Sprim is destroyed. Rendering must
    /// be stopped; retained IDs allow the next refresh to resolve replacements.
    void InvalidateMaterialBinding(ty::MaterialData const* material);

    /// Access cached vertex positions for surface derivative computation.
    VtVec3fArray const& GetPoints() const { return _points; }

    /// Access triangulated indices for surface derivative computation.
    VtVec3iArray const& GetTriangulatedIndices() const {
        return _triangulatedIndices;
    }

    /// Access cached per-triangle geometric surface derivatives.
    VtVec3fArray const& GetTriangleDPdu() const { return _triangleDPdu; }
    VtVec3fArray const& GetTriangleDPdv() const { return _triangleDPdv; }

protected:
    // Initialize the given representation of this Rprim.
    // This is called prior to syncing the prim, the first time the repr
    // is used.
    //
    // reprToken is the name of the repr to initalize.
    //
    // dirtyBits is an in/out value.  It is initialized to the dirty bits
    // from the change tracker.  InitRepr can then set additional dirty bits
    // if additional data is required from the scene delegate when this
    // repr is synced.  InitRepr occurs before dirty bit propagation.
    //
    // See HdRprim::InitRepr()
    virtual void _InitRepr(TfToken const &reprToken,
                           HdDirtyBits *dirtyBits) override;

    // This callback from Rprim gives the prim an opportunity to set
    // additional dirty bits based on those already set.  This is done
    // before the dirty bits are passed to the scene delegate, so can be
    // used to communicate that extra information is needed by the prim to
    // process the changes.
    //
    // The return value is the new set of dirty bits, which replaces the bits
    // passed in.
    //
    // See HdRprim::PropagateRprimDirtyBits()
    virtual HdDirtyBits _PropagateDirtyBits(HdDirtyBits bits) const override;

private:
    uint64_t _geometryMaterialRevision = 0;
    uint64_t _prototypeCommitCount = 0;
    HdRenderIndex* _renderIndex = nullptr; // RenderIndex outlives its Rprims.
    std::string _volumeDiagnostic;
    HdEmbreeGeomSubsetAssignment _subsetAssignment;
    std::string _subsetDiagnostic;
    // One record owns all state for one top-level Embree instance. Embree
    // borrows the stable address owned by context for geometry user data.
    struct _Instance {
        unsigned rtcId = RTC_INVALID_GEOMETRY_ID;
        RTCGeometry geometry = nullptr;
        std::unique_ptr<ty::InstanceContext> context;
    };

    // Rebuild this rprim's top-level Embree instances from the current
    // instancer state. Sizes _instances to the instancer's instance count
    // (one identity instance when the rprim is un-instanced), creating and
    // releasing Embree instance geometries and their
    // ty::InstanceContext objects as the count changes, then writes each
    // instance's object-to-world/world-to-object transform and its resolved
    // light-linking category set.
    //
    // Requires _rtcMeshScene to exist, current _transform and _categories,
    // and completed _UpdateInstancer() and
    // HdInstancer::_SyncInstancerAndParents() calls. _rtcMeshScene must be
    // committed before the caller commits these instances. Commits neither
    // the instance geometries nor the root scene; the caller must run
    // _CommitPrototypeInstances() and then commit the root scene.
    //
    // An empty instancer id yields exactly one identity instance; an existing
    // instancer returning no instance data yields none. Embree errors use the
    // configured device callback; this method has no local recovery or
    // failure result.
    void _UpdateInstances(HdSceneDelegate* sceneDelegate,
                          RTCScene scene,
                          RTCDevice device);

    // Embree instance bounds depend on the committed state of the instanced
    // scene. Recommit every instance after changing that prototype scene.
    void _CommitPrototypeInstances();

    // Synchronize effective displacement, the geometry material revision and
    // the Embree callback. Requires a live prototype geometry and context.
    // Returns true when the caller must recommit changed geometry.
    bool _RefreshDisplacementState();

    // Resolve the bound material's shared handle space against this
    // prototype's varying samplers and constant string primvar sources.
    void _ResolveGeomPropBindings();

    void _WarnIfInstancedDisplacementIsLimited(
        ty::PrototypeContext const* prototypeContext);

    std::vector<float> _ComputeAdaptiveSubdivisionLevels(
        GfMatrix4d const& viewMatrix,
        GfMatrix4d const& projectionMatrix,
        GfRect2i const& dataWindow) const;

    // Populate the Embree prototype and instances using only data selected by
    // dirtyBits. This call may replace the prototype geometry/context and
    // resize the owned instance records; Embree borrows each context address.
    //
    // On failure, geometry created by this call is released, no Embree object
    // retains destroyed user data, and the prototype members describe either
    // one live committed prototype or an empty prototype scene. Existing
    // instances reference that committed prototype scene or its committed
    // empty state. dirtyBits remain set so Sync can retry.
    //
    // The caller has stopped rendering before entry and commits the root scene
    // after return. This call commits the prototype before its instances.
    void _PopulateRtMesh(HdSceneDelegate *sceneDelegate,
                         RTCScene scene,
                         RTCDevice device,
                         ty::MaterialEvalServices const*
                             materialEvalServices,
                         HdDirtyBits *dirtyBits,
                         HdMeshReprDesc const &desc);

    // Populate _primvarSourceMap (our local cache of primvar data) based on
    // authored scene data.
    // Primvars will be turned into samplers in _PopulateRtMesh,
    // through the help of the _CreatePrimvarSampler() method.
    void _UpdatePrimvarSources(HdSceneDelegate* sceneDelegate,
                               HdDirtyBits dirtyBits,
                               bool* requiresRefinedGeometryRebuild);

    // Populate _primvarSourceMap with primvars that are computed.
    // Return successfully evaluated primvar names, including unchanged values.
    // outPointsChanged must be non-null and initially false; changed computed
    // points set it true. Failed computations retain the existing sources.
    TfTokenVector _UpdateComputedPrimvarSources(HdSceneDelegate* sceneDelegate,
                                                HdDirtyBits dirtyBits,
                                                bool* requiresRefinedGeometryRebuild,
                                                bool* outPointsChanged);

    // Compute cached per-triangle surface derivatives for coarse triangle
    // meshes. The cached values remain in object space and are looked up
    // directly during shading instead of being recomputed per hit.
    void _UpdateSurfaceDerivativeCache();

    // Compute a smooth tangent frame as face-varying data for coarse triangle
    // meshes. Tangent and bitangent are orthonormalized against the effective
    // shading normal and uploaded as face-varying primvars. Corners are
    // averaged only within groups sharing a vertex index and exact normalized
    // normal, preserving tangent discontinuities across normal splits. Refined
    // geometry, a missing prototype context, an invalid or mis-sized derivative
    // cache, empty topology, or an inconsistent triangulated-corner mapping
    // clear the outputs and leave the cache invalid.
    void _UpdateTangentFrameCache();

    // Populate a single primvar, with given name and data, in the prototype
    // context. Overwrites the current mapping for the name, if necessary.
    // This function's main purpose is to resolve the (interpolation, refined)
    // tuple into the concrete primvar sampler type.
    void _CreatePrimvarSampler(TfToken const& name, VtValue const& data,
                               HdInterpolation interpolation,
                               bool refined,
                               unsigned int topologyId = 0);

    // Configure the distinct index topology required by each face-varying
    // primvar. Different primvars can author different seams.
    void _ConfigureSubdivAttributeTopologies(RTCGeometry geometry);

    // Create, attach, and populate one subdivision prototype. Outputs are set
    // only on success; failure releases all geometry created by this call.
    bool _CreateEmbreeSubdivMesh(
        RTCScene scene, RTCDevice device,
        RTCGeometry* geometry, unsigned* rtcId);
    // Create, attach, and populate one triangle prototype. Outputs are set
    // only on success; failure releases all geometry created by this call.
    bool _CreateEmbreeTriangleMesh(
        RTCScene scene, RTCDevice device,
        RTCGeometry* geometry, unsigned* rtcId);

private:
    // Every HdEmbreeMesh is treated as instanced; if there's no instancer,
    // the prototype has a single identity instance. The prototype is stored
    // as _rtcMeshId, in _rtcMeshScene.
    unsigned _rtcMeshId;
    RTCScene _rtcMeshScene;
    // The mesh owns its prototype context while Embree borrows its address as
    // geometry user data.
    std::unique_ptr<ty::PrototypeContext> _prototypeContext;

    // Each top-level instance owns its id, geometry handle, and stable context
    // in one record.
    std::vector<_Instance> _instances;

    // Cached scene data. VtArrays are reference counted, so as long as we
    // only call const accessors keeping them around doesn't incur a buffer
    // copy.
    HdMeshTopology _topology;
    GfMatrix4f _transform;
    VtVec3fArray _points;
    ty::CategorySet _categories;

    // Derived scene data:
    // - _triangulatedIndices holds a triangulation of the source topology,
    //   which can have faces of arbitrary arity.
    // - _trianglePrimitiveParams holds a mapping from triangle index (in
    //   the triangulated topology) to authored face index.
    // - _computedNormals holds per-vertex normals computed as an average of
    //   adjacent face normals.
    // - _triangleDPdu/_triangleDPdv hold geometric surface derivatives for
    //   the triangulated coarse mesh.
    // - _computedTangents/_computedBitangents hold smooth face-varying
    //   tangent frame vectors in the authored topology domain.
    VtVec3iArray _triangulatedIndices;
    VtIntArray _trianglePrimitiveParams;
    VtVec3fArray _computedNormals;
    VtVec3fArray _triangleDPdu;
    VtVec3fArray _triangleDPdv;
    VtVec3fArray _computedTangents;
    VtVec3fArray _computedBitangents;

    // Derived scene data. Hd_VertexAdjacency is an acceleration datastructure
    // for computing per-vertex smooth normals. _adjacencyValid indicates
    // whether the datastructure has been rebuilt with the latest topology,
    // and _normalsValid indicates whether _computedNormals has been
    // recomputed with the latest points data. The derivative and tangent
    // caches are only valid for coarse triangle meshes.
    Hd_VertexAdjacency _adjacency;
    bool _adjacencyValid;
    bool _normalsValid;
    bool _surfaceDerivativesValid;
    bool _tangentFrameValid;

    // Draw styles.
    TfToken _lastRequestedReprToken;
    bool _refined;
    bool _smoothNormals;
    bool _displacementEnabled;
    bool _warnedInstancedDisplacementIsLimited;
    bool _doubleSided;
    HdCullStyle _cullStyle;

    // A local cache of primvar scene data. "data" is a copy-on-write handle to
    // the actual primvar buffer, and "interpolation" is the interpolation mode
    // to be used. This cache is used in _PopulateRtMesh to populate the
    // primvar sampler map in the prototype context, which is used for shading.
    struct PrimvarSource {
        VtValue data;
        HdInterpolation interpolation = HdInterpolationConstant;
        VtIntArray indices;
        // True only for an effective value/layout change in this Sync. Hydra
        // may dirty every primvar when only a subset material was edited.
        bool changed = false;
        // Embree binds an attribute to one topology for its entire lifetime.
        // A stable ID lets newly discovered primvars coexist with samplers
        // already used by parallel displacement callbacks.
        unsigned int topologyId = 0;
    };
    TfHashMap<TfToken, PrimvarSource, TfToken::HashFunctor> _primvarSourceMap;

    // An object used to manage allocation of embree user vertex buffers to
    // primvars.
    ty::RtcBufferAllocator _embreeBufferAllocator;

    // Per-face-edge tessellation levels for Embree topology 0.
    std::vector<float> _subdivisionLevels;

    // Shared identity indices for unindexed face-varying primvars. Indexed
    // primvars retain their authored arrays in PrimvarSource instead.
    std::vector<unsigned int> _fvarIndices;
    unsigned int _nextFvarTopologyId;

    // Embree recommends after creating one should hold onto the geometry
    //
    //      "However, it is generally recommended to store the geometry handle
    //       inside the application's geometry representation and look up the
    //       geometry handle from that representation directly.""
    //
    // found this to be necessary in the case where multiple threads were
    // commiting to the scene at the same time, and a geometry needed to be
    // referenced again while other threads were committing
    RTCGeometry _geometry = nullptr;

    // This class does not support copying.
    HdEmbreeMesh(const HdEmbreeMesh&)             = delete;
    HdEmbreeMesh &operator =(const HdEmbreeMesh&) = delete;
};

PXR_NAMESPACE_CLOSE_SCOPE

#endif // PXR_IMAGING_PLUGIN_HD_EMBREE_MESH_H
