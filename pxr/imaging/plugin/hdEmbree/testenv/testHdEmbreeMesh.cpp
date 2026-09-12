//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license/.
//
#include <delegate/material.h>
#include <delegate/mesh.h>
#include <delegate/renderBuffer.h>
#include <delegate/renderDelegate.h>
#include <delegate/renderParam.h>
#include <delegate/rendererPlugin.h>
#include <renderer/geometry/context.h>
#include <renderer/geometry/meshHit.h>
#include <renderer/geometry/meshSamplers.h>
#include <renderer/geometry/primvarSampling.h>
#include <renderer/geometry/surfaceDerivatives.h>
#include <renderer/geometry/surfaceMaterial.h>
#include <renderer/integrator/sss.h>
#include <renderer/renderer.h>
#include <renderer/sampling/sampling.h>

#include "pxr/base/tf/diagnostic.h"
#include "pxr/base/tf/diagnosticMgr.h"
#include "pxr/imaging/hd/camera.h"
#include "pxr/imaging/hd/renderIndex.h"
#include "pxr/imaging/hd/renderPass.h"
#include "pxr/imaging/hd/renderPassState.h"
#include "pxr/imaging/hd/renderThread.h"
#include "pxr/imaging/hd/unitTestDelegate.h"
#include "pxr/imaging/hdsi/legacyDisplayStyleOverrideSceneIndex.h"
#include "pxr/imaging/pxOsd/tokens.h"
#include "pxr/usd/sdf/layer.h"
#include "pxr/usd/sdf/types.h"
#include "pxr/usd/usd/attribute.h"
#include "pxr/usd/usd/relationship.h"
#include "pxr/usd/usd/stage.h"
#include "pxr/usdImaging/usdImaging/delegate.h"
#include "pxr/usdImaging/usdImaging/sceneIndex.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE

namespace {

#define CHECK(condition) do { if (!(condition)) { \
    throw std::runtime_error(std::string(__func__) + ": " + #condition); \
} } while (false)

class _Warnings final : public TfDiagnosticMgr::Delegate
{
public:
    _Warnings() { TfDiagnosticMgr::GetInstance().AddDelegate(this); }
    ~_Warnings() override { TfDiagnosticMgr::GetInstance().RemoveDelegate(this); }
    void IssueWarning(TfWarning const& warning) override
    {
        messages.push_back(warning.GetCommentary());
    }
    void IssueError(TfError const& error) override { errors.push_back(error.GetCommentary()); }
    void IssueFatalError(TfCallContext const&, std::string const& text) override
    {
        errors.push_back(text);
    }
    void IssueStatus(TfStatus const&) override {}
    std::vector<std::string> messages;
    std::vector<std::string> errors;
};

HdGeomSubset _Subset(char const* name, char const* material, VtIntArray indices)
{
    return {HdGeomSubset::TypeFaceSet, SdfPath(name),
        *material ? SdfPath(material) : SdfPath(), std::move(indices)};
}

HdMaterialNetwork2 _Surface(GfVec3f const& color)
{
    HdMaterialNetwork2 network;
    HdMaterialNode2 surface;
    surface.nodeTypeId = TfToken("UsdPreviewSurface");
    surface.parameters[TfToken("diffuseColor")] = VtValue(color);
    network.nodes[SdfPath("/Surface")] = surface;
    network.terminals[HdMaterialTerminalTokens->surface] =
        {SdfPath("/Surface"), TfToken("out")};
    return network;
}

class _Scene : public HdUnitTestDelegate
{
public:
    using HdUnitTestDelegate::HdUnitTestDelegate;

    HdMeshTopology GetMeshTopology(SdfPath const& id) override
    {
        ++topologyReads;
        HdMeshTopology topology = HdUnitTestDelegate::GetMeshTopology(id);
        if (!orientation.IsEmpty()) {
            topology = HdMeshTopology(topology.GetScheme(), orientation,
                topology.GetFaceVertexCounts(), topology.GetFaceVertexIndices(),
                topology.GetRefineLevel());
        }
        topology.SetGeomSubsets(subsets);
        topology.SetHoleIndices(holes);
        return topology;
    }

    HdGeomSubsets subsets;
    VtIntArray holes;
    TfToken orientation;
    HdCullStyle cullStyle = HdCullStyleDontCare;
    HdCullStyle GetCullStyle(SdfPath const&) override { return cullStyle; }
    PxOsdSubdivTags tags;
    VtVec3fArray editedPoints;
    PxOsdSubdivTags GetSubdivTags(SdfPath const&) override { return tags; }
    VtValue Get(SdfPath const& id, TfToken const& key) override
    {
        if (key == HdTokens->points && !editedPoints.empty()) {
            return VtValue(editedPoints);
        }
        return HdUnitTestDelegate::Get(id, key);
    }
    bool doubleSided = false;
    bool GetDoubleSided(SdfPath const& id) override
    {
        return doubleSided || HdUnitTestDelegate::GetDoubleSided(id);
    }
    int topologyReads = 0;
};

struct _Context
{
    HdEmbreeRenderDelegate renderer;
    RTCScene root = static_cast<HdEmbreeRenderParam*>(renderer.GetRenderParam())->AcquireSceneForEdit();
    std::unique_ptr<HdRenderIndex> index{
        HdRenderIndex::New(&renderer, HdDriverVector())};
    _Scene scene{index.get(), SdfPath::AbsoluteRootPath()};
    SdfPath meshId{"/Mesh"};
    TfToken repr;

    explicit _Context(TfToken const& scheme = PxOsdOpenSubdivTokens->none)
        : repr(scheme == PxOsdOpenSubdivTokens->none
            ? HdReprTokens->smoothHull : HdReprTokens->refined)
    {
        // Separate polygons give every fan triangle an unambiguous probe.
        scene.AddMesh(meshId, GfMatrix4f(1.0f), VtVec3fArray{
            {0, 0, -2}, {2, 0, -2}, {2, 2, -2}, {0, 2, -2},
            {4, 0, -2}, {6, 0, -2}, {7, 1, -2}, {6, 2, -2}, {4, 2, -2},
            {8, 0, -2}, {10, 0, -2}, {9, 2, -2},
            {12, 0, -2}, {14, 0, -2}, {14, 2, -2}, {12, 2, -2}},
            VtIntArray{4, 5, 3, 4},
            VtIntArray{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
            false, SdfPath(), scheme);
        scene.SetRefineLevel(meshId, 2);
        scene.AddPrimvar(meshId, TfToken("faceNumber"),
            VtValue(VtFloatArray{0, 1, 2, 3}), HdInterpolationUniform, TfToken());
    }

    HdEmbreeMesh* Mesh()
    {
        return static_cast<HdEmbreeMesh*>(
            const_cast<HdRprim*>(index->GetRprim(meshId)));
    }

    RTCScene Root()
    {
        return root;
    }

    void Sync(HdDirtyBits bits = HdChangeTracker::AllSceneDirtyBits)
    {
        Mesh()->InitRepr(&scene, repr, &bits);
        bits = Mesh()->PropagateRprimDirtyBits(bits);
        Mesh()->Sync(&scene, renderer.GetRenderParam(), &bits, repr);
        rtcCommitScene(Root());
    }

    ty::MaterialData const* Material(SdfPath const& id, HdMaterialNetwork2 const& network)
    {
        if (index->GetSprim(HdPrimTypeTokens->material, id)) {
            scene.UpdateMaterialResource(id, VtValue(network));
        } else {
            scene.AddMaterialResource(id, VtValue(network));
        }
        HdEmbreeMaterial* const material = static_cast<HdEmbreeMaterial*>(
            index->GetSprim(HdPrimTypeTokens->material, id));
        HdDirtyBits bits = HdMaterial::AllDirty;
        material->Sync(&scene, renderer.GetRenderParam(), &bits);
        return material->GetRenderMaterial();
    }

    ty::PrototypeContext* Prototype()
    {
        ty::InstanceContext* const instance = static_cast<ty::InstanceContext*>(
            rtcGetGeometryUserData(rtcGetGeometry(Root(), 0)));
        return static_cast<ty::PrototypeContext*>(rtcGetGeometryUserData(
            rtcGetGeometry(instance->rootScene, 0)));
    }
};

// Read the production AOV, rather than reproducing the renderer's decoder.
int _RenderElement(HdEmbreeRenderDelegate& delegate, GfVec3f const& pos)
{
    ty::Renderer* const renderer = static_cast<HdEmbreeRenderParam*>(
        delegate.GetRenderParam())->GetRenderer();
    GfMatrix4d view(1.0);
    view.SetTranslate(GfVec3d(-pos[0], -pos[1], 0));
    GfMatrix4d projection(1.0);
    projection.SetScale(GfVec3d(100, 100, 1));
    renderer->SetCamera(view, projection);
    renderer->SetDataWindow(GfRect2i(GfVec2i(0), 1, 1));
    HdEmbreeRenderBuffer element(SdfPath("/element"));
    CHECK(element.Allocate(GfVec3i(1, 1, 1), HdFormatInt32, false));
    HdRenderPassAovBinding binding;
    binding.aovName = HdAovTokens->elementId;
    binding.renderBuffer = &element;
    binding.clearValue = VtValue(-1);
    renderer->SetAovBindings({binding});
    ty::RenderSettings settings;
    settings.samplesToConvergence = 1;
    settings.randomNumberSeed = 1;
    renderer->SetRenderSettings(settings);
    renderer->SetLightingEnabled(false);
    renderer->ResetAccumulation();
    HdRenderThread thread;
    thread.StartRender();
    renderer->Render(&thread);
    thread.StopRender();
    CHECK(renderer->DidLastFrameProduceValidPixels());
    int const value = *static_cast<int const*>(element.Map());
    element.Unmap();
    renderer->SetAovBindings({});
    return value;
}

void TestCoarseFaceIdentity()
{
    _Context context;
    context.Sync();
    ty::PrototypeContext* const prototype = context.Prototype();
    CHECK(prototype->geometryKind == ty::GeometryKind::triangleMesh);
    VtVec3iArray const& triangles = context.Mesh()->GetTriangulatedIndices();
    VtVec3fArray const& points = context.Mesh()->GetPoints();
    int const faces[] = {0, 0, 1, 1, 1, 2, 3, 3};
    CHECK(triangles.size() == 8);
    for (size_t i = 0; i < triangles.size(); ++i) {
        GfVec3i const& triangle = triangles[i];
        GfVec3f const center =
            (points[triangle[0]] + points[triangle[1]] + points[triangle[2]]) / 3.0f;
        RTCRayHit hit{};
        hit.ray.org_x = center[0];
        hit.ray.org_y = center[1];
        hit.ray.dir_z = -1;
        hit.ray.tfar = 10;
        hit.ray.mask = 0xffffffffu;
        hit.hit.geomID = RTC_INVALID_GEOMETRY_ID;
        rtcIntersect1(context.Root(), &hit);
        CHECK(hit.hit.geomID != RTC_INVALID_GEOMETRY_ID);
        CHECK(hit.hit.primID == i);
        float uniform = -1;
        CHECK(prototype->primvarMap.at(TfToken("faceNumber"))->Sample(
            hit.hit.primID, hit.hit.u, hit.hit.v, &uniform));
        CHECK(uniform == faces[i]);
        int const element = _RenderElement(context.renderer, center);
        std::printf("triangle %zu: uniform=%g elementId=%d expected=%d\n",
            i, uniform, element, faces[i]);
        CHECK(element == faces[i]);
    }
}

void TestAssignments()
{
    SdfPath const base("/Base");
    HdGeomSubsets subsets{
        _Subset("/A", "/Red", {0, 0, -1, std::numeric_limits<int>::min(), 1, 4}),
        _Subset("/B", "/Blue", {1, 2, std::numeric_limits<int>::max()}),
        _Subset("/C", "/Red", {3}), _Subset("/Empty", "/Blue", {})};
    HdEmbreeGeomSubsetAssignment result = HdEmbreeAssignGeomSubsets(4, base, subsets);
    CHECK(result.materialPaths == SdfPathVector({base, SdfPath("/Red"), SdfPath("/Blue")}));
    CHECK(result.faceBindings == std::vector<ty::MaterialBindingIndex>({1, 1, 2, 1}));
    CHECK(result.subsetBindings == std::vector<ty::MaterialBindingIndex>({1, 2, 1, 0}));
    CHECK(result.diagnostic.find("invalid face -1") != std::string::npos);
    CHECK(result.diagnostic.find("keeps subset /A") != std::string::npos);
    CHECK(result.diagnostic.find("/Empty") == std::string::npos);
    std::swap(subsets[0], subsets[1]);
    result = HdEmbreeAssignGeomSubsets(4, base, subsets);
    CHECK(result.materialPaths[result.faceBindings[1]] == SdfPath("/Blue"));
    subsets = {_Subset("/EmptyId", "", {0, -1}), _Subset("/B", "/Blue", {0})};
    result = HdEmbreeAssignGeomSubsets(2, base, subsets);
    CHECK(result.faceBindings == std::vector<ty::MaterialBindingIndex>({1, 0}));
    CHECK(result.diagnostic.find("invalid face -1") != std::string::npos);
    CHECK(result.diagnostic.find("duplicate") == std::string::npos);
    result = HdEmbreeAssignGeomSubsets(0, base, subsets);
    CHECK(result.faceBindings.empty() && result.materialPaths.size() == 1);
    CHECK(!result.diagnostic.empty());
    result = HdEmbreeAssignGeomSubsets(4, base, {_Subset("/Empty", "/Red", {})});
    CHECK(result.faceBindings.empty() && result.diagnostic.empty());
    result = HdEmbreeAssignGeomSubsets(4, base, {_Subset("/EmptyId", "", {0, 1})});
    CHECK(result.faceBindings.empty() && result.diagnostic.empty());
    result = HdEmbreeAssignGeomSubsets(4, base, {});
    CHECK(result.faceBindings.empty() && result.materialPaths == SdfPathVector({base}));
    // A subset sharing the geometry material still has surface-only semantics.
    result = HdEmbreeAssignGeomSubsets(4, base, {_Subset("/A", "/Base", {0})});
    CHECK(result.materialPaths == SdfPathVector({base, base}));
    CHECK(result.faceBindings[0] != 0);

    int decoded = -7;
    ty::GeometryKind const subdiv = ty::GeometryKind::subdivisionMesh;
    ty::GeometryKind const triangle = ty::GeometryKind::triangleMesh;
    CHECK(ty::DecodeMeshFaceId(subdiv, {}, 4, 3, &decoded) && decoded == 3);
    CHECK(!ty::DecodeMeshFaceId(subdiv, {}, 4, 4, &decoded) && decoded == 3);
    CHECK(!ty::DecodeMeshFaceId(subdiv, {}, 0, 0, &decoded));
    CHECK(!ty::DecodeMeshFaceId(triangle, VtIntArray{-1}, 4, 0, &decoded));
    CHECK(!ty::DecodeMeshFaceId(triangle, VtIntArray{16}, 4, 0, &decoded));
    CHECK(!ty::DecodeMeshFaceId(triangle, VtIntArray{0}, 4, 1, &decoded));
    CHECK(!ty::DecodeMeshFaceId(subdiv, {}, 4, std::numeric_limits<unsigned int>::max(), &decoded));
    CHECK(!ty::DecodeMeshFaceId(triangle, {}, 4, 0, &decoded));
    CHECK(!ty::DecodeMeshFaceId(ty::GeometryKind::roundCurve, {}, 4, 0, &decoded));
    CHECK(ty::DecodeMeshFaceId(subdiv, VtIntArray{0}, 4, 2, &decoded) && decoded == 2);
}

mxcpp::SurfaceClosure _Evaluate(
    ty::PrototypeContext const& prototype, unsigned int triangle, bool* outValid = nullptr)
{
    mxcpp::ShadingContext shading;
    CHECK(ty::DecodeMeshFaceId(prototype.geometryKind, prototype.primitiveParams,
        prototype.faceVertexCounts.size(), triangle, &shading.faceId));
    RTCHit hit{};
    hit.primID = triangle;
    hit.u = 0.2f;
    hit.v = 0.3f;
    mxcpp::SurfaceClosure closure;
    bool const valid = ty::EvaluateSurfaceMaterial(
        prototype, hit, shading, mxcpp::EvalOptions{}, &closure);
    if (outValid) {
        *outValid = valid;
    } else {
        CHECK(valid);
    }
    return closure;
}

bool _Close(mxcpp::Vec3f const& value, GfVec3f const& expected)
{
    return std::abs(value.x - expected[0]) < 1e-5f &&
        std::abs(value.y - expected[1]) < 1e-5f && std::abs(value.z - expected[2]) < 1e-5f;
}

void TestSubsetSyncAndFallback()
{
    _Context context;
    GfVec3f const red(0.8f, 0.1f, 0.1f), blue(0.1f, 0.1f, 0.8f), base(0.2f);
    context.Material(SdfPath("/Base"), _Surface(base));
    context.Material(SdfPath("/Red"), _Surface(red));
    context.Material(SdfPath("/Blue"), _Surface(blue));
    context.scene.BindMaterial(context.meshId, SdfPath("/Base"));
    context.Sync();
    ty::PrototypeContext* const prototype = context.Prototype();
    ty::PrimvarSampler const* const uniform = prototype->primvarMap.at(TfToken("faceNumber")).get();
    ty::PrimvarSampler const* const tangent = prototype->computedTangentSampler;
    VtVec3iArray const triangles = context.Mesh()->GetTriangulatedIndices();
    VtVec3fArray const points = context.Mesh()->GetPoints();
    VtVec3fArray const derivatives = context.Mesh()->GetTriangleDPdu();
    context.scene.subsets = {_Subset("/A", "/Red", {0}),
        _Subset("/B", "/Blue", {1}), _Subset("/C", "/Red", {2})};
    context.Sync(HdChangeTracker::DirtyTopology);
    CHECK(context.Prototype() == prototype);
    CHECK(prototype->primvarMap.at(TfToken("faceNumber")).get() == uniform);
    CHECK(prototype->computedTangentSampler == tangent);
    CHECK(triangles == context.Mesh()->GetTriangulatedIndices());
    CHECK(points == context.Mesh()->GetPoints());
    CHECK(derivatives == context.Mesh()->GetTriangleDPdu());
    CHECK(prototype->materialBindings.size() == 3);
    GfVec3f const colors[] = {red, red, blue, blue, blue, red, base, base};
    for (unsigned int i = 0; i < 8; ++i) {
        CHECK(_Close(_Evaluate(*prototype, i).baseColor, colors[i]));
    }
    context.scene.subsets[0].indices = VtIntArray{3};
    context.Sync(HdChangeTracker::DirtyTopology);
    CHECK(_Close(_Evaluate(*prototype, 0).baseColor, base));
    CHECK(_Close(_Evaluate(*prototype, 7).baseColor, red));
    context.scene.subsets[0].indices.clear();
    context.Sync(HdChangeTracker::DirtyTopology);
    CHECK(_Close(_Evaluate(*prototype, 7).baseColor, base));
    context.scene.subsets[1].materialId = SdfPath("/Red");
    int const topologyReads = context.scene.topologyReads;
    context.Sync(HdChangeTracker::DirtyMaterialId);
    CHECK(context.scene.topologyReads == topologyReads + 1);
    CHECK(_Close(_Evaluate(*prototype, 3).baseColor, red));
    context.Sync(HdChangeTracker::DirtyTransform);
    CHECK(context.scene.topologyReads == topologyReads + 1);

    // A missing first material never transfers its face to mesh or later subset.
    context.scene.subsets = {_Subset("/First", "/Missing", {0}),
        _Subset("/Later", "/Blue", {0, 1})};
    _Warnings warnings;
    context.Sync(HdChangeTracker::DirtyTopology);
    CHECK(warnings.messages.size() == 1);
    CHECK(warnings.messages[0].find("material Sprim is missing") != std::string::npos);
    CHECK(warnings.messages[0].find("duplicate") != std::string::npos);
    bool valid = true;
    _Evaluate(*prototype, 0, &valid);
    CHECK(!valid);
    CHECK(prototype->GetSurfaceMaterialBinding(0).materialId == SdfPath("/Missing"));
    CHECK(_Close(_Evaluate(*prototype, 2).baseColor, blue));
    context.Mesh()->RefreshMaterialBindings();
    CHECK(warnings.messages.size() == 1);
    CHECK(warnings.errors.empty());
}

void _AddVolume(HdMaterialNetwork2* network, GfVec3f absorption)
{
    HdMaterialNode2 vdf;
    vdf.nodeTypeId = TfToken("ND_anisotropic_vdf");
    vdf.parameters[TfToken("absorption")] = VtValue(absorption);
    network->nodes[SdfPath("/Vdf")] = vdf;
    HdMaterialNode2 volume;
    volume.nodeTypeId = TfToken("ND_volume");
    volume.inputConnections[TfToken("vdf")] = {{SdfPath("/Vdf"), TfToken("out")}};
    network->nodes[SdfPath("/Volume")] = volume;
    network->terminals[TfToken("volume")] = {SdfPath("/Volume"), TfToken("out")};
}

void TestSubsetTerminalPolicy(TfToken const& scheme)
{
    _Context context(scheme);
    SdfPath const materialId("/Selected");
    GfVec3f const color(0.3f, 0.4f, 0.5f);
    context.Material(SdfPath("/Base"), _Surface(GfVec3f(0.2f)));
    context.scene.BindMaterial(context.meshId, SdfPath("/Base"));
    context.scene.subsets = {_Subset("/SelectedSubset", "/Selected", {0, 1, 2, 3})};
    context.Material(materialId, _Surface(color));
    context.Sync();
    ty::PrototypeContext* const prototype = context.Prototype();
    for (int state = 0; state < 10; ++state) {
        HdMaterialNetwork2 network = _Surface(color);
        if (state < 4) {
            network.terminals.erase(HdMaterialTerminalTokens->surface);
            if (state & 1) { _AddVolume(&network, GfVec3f(10)); }
            if (state & 2) {
                HdMaterialNode2 displacement;
                displacement.nodeTypeId = TfToken("ND_displacement_float");
                displacement.parameters[TfToken("displacement")] = VtValue(20.0f);
                network.nodes[SdfPath("/Displacement")] = displacement;
                network.terminals[TfToken("displacement")] = {SdfPath("/Displacement"), TfToken("out")};
            }
        } else if (state == 4) {
            network.terminals[HdMaterialTerminalTokens->surface].upstreamNode = SdfPath("/MissingNode");
        } else if (state == 5) {
            network.nodes[SdfPath("/Surface")].nodeTypeId = TfToken("ND_ticket1003_unsupported_surface");
        } else if (state < 8) {
            _AddVolume(&network, GfVec3f(10));
            if (state == 7) {
                network.nodes[SdfPath("/Volume")].nodeTypeId = TfToken("ND_ticket1003_invalid_volume");
            }
        } else {
            HdMaterialNode2 displacement;
            displacement.nodeTypeId = TfToken("ND_displacement_float");
            displacement.parameters[TfToken("displacement")] = VtValue(20.0f);
            if (state == 9) {
                displacement.inputConnections[TfToken("displacement")] =
                    {{SdfPath("/MissingNode"), TfToken("out")}};
            }
            network.nodes[SdfPath("/Displacement")] = displacement;
            network.terminals[TfToken("displacement")] =
                {SdfPath("/Displacement"), TfToken("out")};
        }
        _Warnings warnings;
        ty::MaterialData const* const material = context.Material(materialId, network);
        context.Mesh()->RefreshMaterialBindings();
        CHECK(context.Prototype() == prototype);
        CHECK(prototype->GetSurfaceMaterialBinding(0).materialId == materialId);
        bool valid = false;
        mxcpp::SurfaceClosure const closure = _Evaluate(*prototype, 0, &valid);
        CHECK(valid == (state >= 6));
        if (valid) {
            CHECK(_Close(closure.baseColor, color));
            CHECK(!closure.hasInteriorMedium);
        } else {
            CHECK(material->surfaceStatus == (state < 4 ? mxcpp::CompileStatus::AbsentTerminal : mxcpp::CompileStatus::Invalid));
        }
        size_t summaries = 0;
        for (std::string const& warning : warnings.messages) {
            if (warning.find("Mesh /Mesh GeomSubset") != std::string::npos) { ++summaries; }
        }
        // Invalidating only an ignored terminal may retain an identical warning.
        CHECK(summaries == (state == 7 || state == 9 ? 0 : 1));
        CHECK(warnings.errors.empty());
    }
    // A recoverable diagnostic must not discard an otherwise valid surface.
    HdMaterialNetwork2 recoverable = _Surface(color);
    HdMaterialNode2 geomprop;
    geomprop.nodeTypeId = TfToken("ND_geompropvalue_float");
    geomprop.parameters[TfToken("geomprop")] = VtValue(0.5f);
    geomprop.parameters[TfToken("default")] = VtValue(0.37f);
    recoverable.nodes[SdfPath("/Geomprop")] = geomprop;
    recoverable.nodes[SdfPath("/Surface")].inputConnections[TfToken("roughness")] =
        {{SdfPath("/Geomprop"), TfToken("out")}};
    ty::MaterialData const* const material = context.Material(materialId, recoverable);
    context.Mesh()->RefreshMaterialBindings();
    CHECK(material->surfaceStatus == mxcpp::CompileStatus::Valid);
    CHECK(!material->surfaceDiagnostic.empty());
    CHECK(std::abs(_Evaluate(*prototype, 0).roughness - 0.37f) < 1e-5f);

    // The same path has different terminal roles on assigned/unassigned faces.
    HdMaterialNetwork2 volumeOnly;
    _AddVolume(&volumeOnly, GfVec3f(0.5f));
    context.Material(materialId, volumeOnly);
    context.scene.BindMaterial(context.meshId, materialId);
    context.scene.subsets[0].indices = VtIntArray{0};
    context.Sync(HdChangeTracker::DirtyMaterialId);
    bool valid = true;
    _Evaluate(*prototype, 0, &valid);
    CHECK(!valid);
    CHECK(_Evaluate(*prototype, 2).isVolumeBoundary);
    CHECK(prototype->GetSurfaceMaterialBinding(0).material ==
        prototype->GetGeometryMaterialBinding().material);
}

void TestSelectedGeompropsAndVolume(TfToken const& scheme)
{
    _Context context(scheme);
    context.scene.BindMaterial(context.meshId, SdfPath("/Base"));
    context.scene.subsets = {_Subset("/A", "/A_Material", {0, 2}),
        _Subset("/B", "/B_Material", {1, 3})};
    for (int i = 0; i < 2; ++i) {
        std::string const suffix = i == 0 ? "A" : "B";
        HdMaterialNetwork2 network = _Surface(GfVec3f(0));
        HdMaterialNode2 tint;
        tint.nodeTypeId = TfToken("ND_geompropvalue_color3");
        tint.parameters[TfToken("geomprop")] = VtValue("tint" + suffix);
        tint.parameters[TfToken("default")] = VtValue(GfVec3f(-1));
        network.nodes[SdfPath("/Tint")] = tint;
        network.nodes[SdfPath("/Surface")].inputConnections[TfToken("diffuseColor")] =
            {{SdfPath("/Tint"), TfToken("out")}};
        HdMaterialNode2 roughness;
        roughness.nodeTypeId = TfToken("ND_geompropvalue_float");
        roughness.parameters[TfToken("geomprop")] = VtValue("roughness" + suffix);
        roughness.parameters[TfToken("default")] = VtValue(-1.0f);
        network.nodes[SdfPath("/Roughness")] = roughness;
        network.nodes[SdfPath("/Surface")].inputConnections[TfToken("roughness")] =
            {{SdfPath("/Roughness"), TfToken("out")}};
        HdMaterialNode2 opacity = roughness;
        opacity.parameters[TfToken("geomprop")] = VtValue("opacity" + suffix);
        network.nodes[SdfPath("/Opacity")] = opacity;
        network.nodes[SdfPath("/Surface")].inputConnections[TfToken("opacity")] =
            {{SdfPath("/Opacity"), TfToken("out")}};
        network.nodes[SdfPath("/Surface")].parameters[TfToken("normal")] =
            VtValue(i == 0 ? GfVec3f(0.6f, 0, 0.8f) : GfVec3f(0, 0.6f, 0.8f));
        // Distinct names and ordering make accidental default/other-binding
        // token spaces observable, even with the same geometric sampler owners.
        context.Material(SdfPath("/" + suffix + "_Material"), network);
        context.scene.AddPrimvar(context.meshId, TfToken("roughness" + suffix),
            VtValue(i == 0 ? VtFloatArray{0.1f, 0.2f, 0.3f, 0.4f} : VtFloatArray{0.5f, 0.6f, 0.7f, 0.8f}),
            HdInterpolationUniform, TfToken());
        context.scene.AddPrimvar(context.meshId, TfToken("opacity" + suffix),
            i == 0 ? VtValue(0.25f) : VtValue(VtFloatArray(16, 0.75f)),
            i == 0 ? HdInterpolationConstant : HdInterpolationVarying, TfToken());
        context.scene.AddPrimvar(context.meshId, TfToken("tint" + suffix),
            VtValue(VtVec3fArray(16, i == 0 ? GfVec3f(0.2f, 0.4f, 0.6f) : GfVec3f(0.6f, 0.4f, 0.2f))),
            i == 0 ? HdInterpolationVertex : HdInterpolationFaceVarying, TfToken());
    }
    context.scene.AddPrimvar(context.meshId, TfToken("st"),
        VtValue(VtVec2fArray{{0, 0}, {1, 1}}), HdInterpolationFaceVarying,
        TfToken(), VtIntArray{0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 1, 1, 0});
    HdMaterialNetwork2 base = _Surface(GfVec3f(0.9f));
    _AddVolume(&base, GfVec3f(0.15f));
    context.Material(SdfPath("/Base"), base);
    context.Sync();
    ty::PrototypeContext* const prototype = context.Prototype();
    unsigned int const faceTriangles[] = {0, 2, 5, 6};
    float const roughness[] = {0.1f, 0.6f, 0.3f, 0.8f};
    for (int face = 0; face < 4; ++face) {
        unsigned int const primitive = prototype->refined ? face : faceTriangles[face];
        mxcpp::SurfaceClosure const closure = _Evaluate(*prototype, primitive);
        CHECK(std::abs(closure.roughness - roughness[face]) < 1e-5f);
        CHECK(std::abs(closure.opacity - (face % 2 == 0 ? 0.25f : 0.75f)) < 1e-5f);
        CHECK(_Close(closure.baseColor, face % 2 == 0 ? GfVec3f(0.2f, 0.4f, 0.6f) : GfVec3f(0.6f, 0.4f, 0.2f)));
        CHECK(_Close(closure.normal, face % 2 == 0 ? GfVec3f(0.6f, 0, 0.8f) : GfVec3f(0, 0.6f, 0.8f)));
        CHECK(_Close(closure.interiorMedium.absorption, GfVec3f(0.15f)));
        GfVec2f st;
        CHECK(prototype->primvarMap.at(TfToken("st"))->Sample(primitive, 0.2f, 0.3f, &st));
        if (!prototype->refined) {
            CHECK((st - GfVec2f(face == 2 ? 0.2f : 0.5f)).GetLength() < 1e-5f);
        } else {
            CHECK(std::isfinite(st[0]) && std::isfinite(st[1]));
        }
    }
    // All faces are assigned, but vacuum still comes from the mesh owner.
    _AddVolume(&base, GfVec3f(0));
    context.Material(SdfPath("/Base"), base);
    context.Mesh()->RefreshMaterialBindings();
    CHECK(!_Evaluate(*prototype, 0).hasInteriorMedium);
}

void TestSurfaceMediumPrecedence(TfToken const& scheme)
{
    _Context context(scheme);
    HdMaterialNetwork2 surface;
    HdMaterialNode2 diffuse;
    diffuse.nodeTypeId = TfToken("ND_oren_nayar_diffuse_bsdf");
    surface.nodes[SdfPath("/Diffuse")] = diffuse;
    HdMaterialNode2 vdf;
    vdf.nodeTypeId = TfToken("ND_absorption_vdf");
    vdf.parameters[TfToken("absorption")] = VtValue(GfVec3f(0.7f));
    surface.nodes[SdfPath("/SurfaceVdf")] = vdf;
    HdMaterialNode2 layer;
    layer.nodeTypeId = TfToken("ND_layer_vdf");
    layer.inputConnections[TfToken("top")] = {{SdfPath("/Diffuse"), TfToken("out")}};
    layer.inputConnections[TfToken("base")] = {{SdfPath("/SurfaceVdf"), TfToken("out")}};
    surface.nodes[SdfPath("/Layer")] = layer;
    HdMaterialNode2 terminal;
    terminal.nodeTypeId = TfToken("ND_surface");
    terminal.inputConnections[TfToken("bsdf")] = {{SdfPath("/Layer"), TfToken("out")}};
    surface.nodes[SdfPath("/Surface")] = terminal;
    surface.terminals[TfToken("surface")] = {SdfPath("/Surface"), TfToken("out")};
    context.Material(SdfPath("/Entry"), surface);
    context.Material(SdfPath("/Base"), _Surface(GfVec3f(0.1f)));
    context.scene.BindMaterial(context.meshId, SdfPath("/Base"));
    context.scene.subsets = {_Subset("/A", "/Entry", {0, 1, 2, 3})};
    context.Sync();
    ty::PrototypeContext* const prototype = context.Prototype();
    CHECK(_Close(_Evaluate(*prototype, 0).interiorMedium.absorption, GfVec3f(0.7f)));
    for (int state = 0; state < 5; ++state) {
        HdMaterialNetwork2 meshMaterial = _Surface(GfVec3f(0.1f));
        if (state != 2) { _AddVolume(&meshMaterial, GfVec3f(state == 1 ? 0.0f : 0.15f)); }
        if (state == 3) { meshMaterial.nodes[SdfPath("/Volume")].nodeTypeId = TfToken("ND_invalid_volume"); }
        context.Material(SdfPath("/Base"), meshMaterial);
        context.Mesh()->RefreshMaterialBindings();
        float const expected = state == 1 ? 0 : (state == 2 || state == 3) ? 0.7f : 0.15f;
        CHECK(_Close(_Evaluate(*prototype, 0).interiorMedium.absorption, GfVec3f(expected)));
    }
    surface.nodes[SdfPath("/Surface")].parameters[TfToken("thin_walled")] = VtValue(true);
    context.Material(SdfPath("/Entry"), surface);
    context.Mesh()->RefreshMaterialBindings();
    CHECK(_Evaluate(*prototype, 0).thinWalled);
    CHECK(!_Evaluate(*prototype, 0).hasInteriorMedium);
}

struct _ProbeResult
{
    GfVec3f color;
    uint64_t sssSuccesses;
};

_ProbeResult _RenderLitProbe(_Context& context, GfVec3d const& eye)
{
    ty::Renderer* const renderer = static_cast<HdEmbreeRenderParam*>(
        context.renderer.GetRenderParam())->GetRenderer();
    GfMatrix4d view(1.0);
    view.SetLookAt(eye, GfVec3d(0), GfVec3d(0, 1, 0));
    GfMatrix4d projection(1.0);
    projection.SetScale(GfVec3d(100, 100, 1));
    renderer->SetCamera(view, projection);
    renderer->SetDataWindow(GfRect2i(GfVec2i(0), 1, 1));
    HdEmbreeRenderBuffer color(SdfPath("/probe"));
    CHECK(color.Allocate(GfVec3i(1, 1, 1), HdFormatFloat32Vec4, true));
    HdRenderPassAovBinding binding;
    binding.aovName = HdAovTokens->color;
    binding.renderBuffer = &color;
    binding.clearValue = VtValue(GfVec4f(0));
    renderer->SetAovBindings({binding});
    ty::RenderSettings settings;
    settings.samplesToConvergence = 64;
    settings.minSamplesBeforeAdaptive = 128;
    settings.maxBounces = 4;
    settings.randomNumberSeed = 1;
    renderer->SetRenderSettings(settings);
    renderer->SetLightingEnabled(true);
    renderer->ResetAccumulation();
    HdRenderThread thread;
    thread.StartRender();
    renderer->Render(&thread);
    thread.StopRender();
    CHECK(renderer->DidLastFrameProduceValidPixels());
    float const* const pixels = static_cast<float const*>(color.Map());
    _ProbeResult const result{GfVec3f(pixels[0], pixels[1], pixels[2]), renderer->GetSssSuccessCount()};
    std::printf("lit probe eyeZ=%g: rgb=(%g,%g,%g), sss=%llu\n", eye[2],
        pixels[0], pixels[1], pixels[2], static_cast<unsigned long long>(result.sssSuccesses));
    color.Unmap();
    renderer->SetAovBindings({});
    return result;
}

void TestTransportAcrossSubsets(TfToken const& scheme)
{
    _Context context(scheme);
    context.scene.Remove(context.meshId);
    context.scene.AddCube(context.meshId, GfMatrix4f(1.0f), false, SdfPath(), scheme);
    context.scene.SetRefineLevel(context.meshId, 2);
    context.scene.doubleSided = true;
    context.Sync();
    ty::PrototypeContext* const prototype = context.Prototype();
    const auto trace = [&](float z, float dir) {
        RTCRayHit hit{};
        hit.ray.org_z = z;
        hit.ray.dir_z = dir;
        hit.ray.tfar = 10;
        hit.ray.mask = 0xffffffffu;
        hit.hit.geomID = RTC_INVALID_GEOMETRY_ID;
        rtcIntersect1(context.Root(), &hit);
        CHECK(hit.hit.geomID != RTC_INVALID_GEOMETRY_ID);
        return hit;
    };
    RTCRayHit const entryHit = trace(3, -1);
    RTCRayHit const backHit = trace(-3, 1);
    int entryFace = -1, backFace = -1;
    CHECK(ty::DecodeMeshFaceId(prototype->geometryKind, prototype->primitiveParams, 6, entryHit.hit.primID, &entryFace));
    CHECK(ty::DecodeMeshFaceId(prototype->geometryKind, prototype->primitiveParams, 6, backHit.hit.primID, &backFace));
    CHECK(entryFace != backFace);
    VtIntArray exits;
    for (int face = 0; face < 6; ++face) { if (face != entryFace) { exits.push_back(face); } }
    context.scene.subsets = {_Subset("/EntrySubset", "/Entry", {entryFace}),
        _Subset("/ExitSubset", "/Exit", exits)};
    HdMaterialNetwork2 entry;
    HdMaterialNode2 subsurface;
    subsurface.nodeTypeId = TfToken("ND_subsurface_bsdf");
    subsurface.parameters[TfToken("color")] = VtValue(GfVec3f(0.8f));
    subsurface.parameters[TfToken("radius")] = VtValue(GfVec3f(8.0f));
    entry.nodes[SdfPath("/Subsurface")] = subsurface;
    HdMaterialNode2 surface;
    surface.nodeTypeId = TfToken("ND_surface");
    surface.inputConnections[TfToken("bsdf")] = {{SdfPath("/Subsurface"), TfToken("out")}};
    entry.nodes[SdfPath("/Surface")] = surface;
    entry.terminals[TfToken("surface")] = {SdfPath("/Surface"), TfToken("out")};
    context.Material(SdfPath("/Entry"), entry);
    HdMaterialNetwork2 exit;
    GfVec3f const emission(0.1f, 0.4f, 0.8f);
    HdMaterialNode2 emitter;
    emitter.nodeTypeId = TfToken("ND_surface_unlit");
    emitter.parameters[TfToken("emission_color")] = VtValue(emission);
    exit.nodes[SdfPath("/Surface")] = emitter;
    exit.terminals[TfToken("surface")] = {SdfPath("/Surface"), TfToken("out")};
    context.Material(SdfPath("/Exit"), exit);
    context.Sync(HdChangeTracker::DirtyTopology);
    mxcpp::SurfaceClosure const entryClosure = _Evaluate(*prototype, entryHit.hit.primID);
    CHECK(entryClosure.subsurfaceWeight > 0);
    ty::InstanceContext const* const instance = static_cast<ty::InstanceContext const*>(
        rtcGetGeometryUserData(rtcGetGeometry(context.Root(), entryHit.hit.instID[0])));
    ty::SssInput input;
    input.posEntryWld = GfVec3f(0, 0, 3 - entryHit.ray.tfar - 1e-4f);
    input.normalShdEntryGuideWldOut = GfVec3f(0, 0, 1);
    input.dirEntryWld = GfVec3f(0, 0, -1);
    input.albedo = GfVec3f(entryClosure.subsurfaceColor.x, entryClosure.subsurfaceColor.y, entryClosure.subsurfaceColor.z);
    input.radius = GfVec3f(entryClosure.subsurfaceRadius.x, entryClosure.subsurfaceRadius.y, entryClosure.subsurfaceRadius.z);
    input.anisotropy = entryClosure.subsurfaceAnisotropy;
    input.ownerInstanceId = entryHit.hit.instID[0];
    input.ownerGeomId = entryHit.hit.geomID;
    input.ownerScene = instance->rootScene;
    bool crossed = false;
    for (unsigned int sample = 0; sample < 64 && !crossed; ++sample) {
        ty::Sampler sampler(1, 0, 0, sample);
        ty::SssOutput const output = ty::RandomWalkSSS(input, sampler.RootDomain(), context.Root());
        if (!output.success) { continue; }
        int face = -1;
        CHECK(ty::DecodeMeshFaceId(prototype->geometryKind, prototype->primitiveParams, 6, output.exitPrimId, &face));
        if (face == entryFace) { continue; }
        crossed = true;
        CHECK(prototype->GetSurfaceMaterialBinding(face).materialId == SdfPath("/Exit"));
        CHECK(_Close(_Evaluate(*prototype, output.exitPrimId).emissiveColor, emission));
        std::printf("SSS crossed authored face %d -> %d, steps=%u\n", entryFace, face, output.walkSteps);
    }
    CHECK(crossed);
    // All non-entry faces emit. Successful camera-started walks must use the
    // synthetic exit closure and therefore must not collect that emission.
    _ProbeResult const sss = _RenderLitProbe(context, GfVec3d(0, 0, 3));
    CHECK(sss.sssSuccesses > 0);
    CHECK(sss.color.GetLength() < 1e-6f);
    CHECK((_RenderLitProbe(context, GfVec3d(0, 0, -3)).color - emission).GetLength() < 1e-5f);

    // Ordinary transparent camera/path traversal must evaluate the reached
    // exit subset instead of retaining the entry's material.
    HdMaterialNetwork2 transparent = exit;
    transparent.nodes[SdfPath("/Surface")].parameters[TfToken("opacity")] = VtValue(0.0f);
    context.Material(SdfPath("/Entry"), transparent);
    context.Mesh()->RefreshMaterialBindings();
    CHECK((_RenderLitProbe(context, GfVec3d(0, 0, 3)).color - emission).GetLength() < 1e-5f);
    for (bool thin : {false, true}) {
        HdMaterialNetwork2 transmission;
        HdMaterialNode2 dielectric;
        dielectric.nodeTypeId = TfToken("ND_dielectric_bsdf");
        dielectric.parameters[TfToken("scatter_mode")] = VtValue(std::string("T"));
        dielectric.parameters[TfToken("ior")] = VtValue(1.0f);
        dielectric.parameters[TfToken("roughness")] = VtValue(GfVec2f(0));
        transmission.nodes[SdfPath("/Dielectric")] = dielectric;
        HdMaterialNode2 terminal;
        terminal.nodeTypeId = TfToken("ND_surface");
        terminal.parameters[TfToken("thin_walled")] = VtValue(thin);
        terminal.inputConnections[TfToken("bsdf")] = {{SdfPath("/Dielectric"), TfToken("out")}};
        transmission.nodes[SdfPath("/Surface")] = terminal;
        transmission.terminals[TfToken("surface")] = {SdfPath("/Surface"), TfToken("out")};
        context.Material(SdfPath("/Entry"), transmission);
        context.Mesh()->RefreshMaterialBindings();
        CHECK(_Evaluate(*prototype, entryHit.hit.primID).thinWalled == thin);
        CHECK((_RenderLitProbe(context, GfVec3d(0, 0, 3)).color - emission).GetLength() < 1e-4f);
    }
}

void TestHolesKeepAuthoredFaceIds()
{
    _Context context;
    context.Material(SdfPath("/Red"), _Surface(GfVec3f(1, 0, 0)));
    context.scene.subsets = {_Subset("/A", "/Red", {1, 2})};
    context.scene.holes = VtIntArray{1};
    context.Sync();
    ty::PrototypeContext const* const prototype = context.Prototype();
    CHECK(context.Mesh()->GetTriangulatedIndices().size() == 5);
    int const expected[] = {0, 0, 2, 3, 3};
    for (unsigned int i = 0; i < 5; ++i) {
        int face = -1;
        CHECK(ty::DecodeMeshFaceId(prototype->geometryKind, prototype->primitiveParams, 4, i, &face));
        CHECK(face == expected[i]);
    }
    CHECK(prototype->faceMaterialBindings.size() == 4);
    CHECK(prototype->GetSurfaceMaterialBinding(2).materialId == SdfPath("/Red"));
    CHECK(_RenderElement(context.renderer, GfVec3f(5.0f, 0.5f, -2)) == -1);
    CHECK(_RenderElement(context.renderer, GfVec3f(9.0f, 0.5f, -2)) == 2);
}

// Probe actual Embree intersections and production limit-frame evaluation.
// Keep raw primitive/U/V for sampling and decode only the material/face identity.
struct _SurfaceProbe
{
    RTCRayHit hit{};
    GfVec3f normal{0}, dPdu{0}, dPdv{0};
};

_SurfaceProbe _Probe(_Context& context, GfVec3f const& pos,
                    GfVec3f const& dir = GfVec3f(0, 0, -1))
{
    _SurfaceProbe result;
    result.hit.ray.org_x = pos[0];
    result.hit.ray.org_y = pos[1];
    result.hit.ray.org_z = pos[2];
    result.hit.ray.dir_x = dir[0];
    result.hit.ray.dir_y = dir[1];
    result.hit.ray.dir_z = dir[2];
    result.hit.ray.tfar = 100;
    result.hit.ray.mask = 0xffffffffu;
    result.hit.hit.geomID = RTC_INVALID_GEOMETRY_ID;
    rtcIntersect1(context.Root(), &result.hit);
    if (result.hit.hit.geomID == RTC_INVALID_GEOMETRY_ID) { return result; }
    ty::InstanceContext const* const instance = static_cast<ty::InstanceContext*>(
        rtcGetGeometryUserData(rtcGetGeometry(context.Root(), result.hit.hit.instID[0])));
    ty::PrototypeContext const* const prototype = static_cast<ty::PrototypeContext*>(
        rtcGetGeometryUserData(rtcGetGeometry(instance->rootScene, result.hit.hit.geomID)));
    result.normal = ty::ResolveObjectSpaceNormal(
        prototype, instance->rootScene, result.hit.hit.geomID, result.hit);
    if (prototype->refined) {
        GfVec3f dNdu, dNdv;
        ty::ComputeSubdivSurfaceDerivatives(prototype, instance->rootScene,
            result.hit.hit.geomID, result.hit.hit.primID, result.hit.hit.u,
            result.hit.hit.v, result.normal, &result.dPdu, &result.dPdv, &dNdu, &dNdv);
    }
    return result;
}

void _CheckSameSurface(_SurfaceProbe const& before, _SurfaceProbe const& after)
{
    CHECK(before.hit.hit.geomID == after.hit.hit.geomID);
    CHECK(before.hit.hit.primID == after.hit.hit.primID);
    CHECK(before.hit.ray.tfar == after.hit.ray.tfar);
    CHECK(before.hit.hit.u == after.hit.hit.u && before.hit.hit.v == after.hit.hit.v);
    CHECK(before.hit.hit.Ng_x == after.hit.hit.Ng_x);
    CHECK(before.hit.hit.Ng_y == after.hit.hit.Ng_y);
    CHECK(before.hit.hit.Ng_z == after.hit.hit.Ng_z);
    CHECK(before.normal == after.normal);
    CHECK(before.dPdu == after.dPdu && before.dPdv == after.dPdv);
}

void TestRefinedFaceIdentity(TfToken const& scheme)
{
    _Context context(scheme);
    context.Material(SdfPath("/Base"), _Surface(GfVec3f(0.2f)));
    context.Material(SdfPath("/Red"), _Surface(GfVec3f(0.8f, 0.1f, 0.1f)));
    context.Material(SdfPath("/Blue"), _Surface(GfVec3f(0.1f, 0.1f, 0.8f)));
    context.scene.BindMaterial(context.meshId, SdfPath("/Base"));
    context.Sync();
    std::vector<GfVec3f> origins;
    std::vector<unsigned int> faces;
    size_t offset = 0;
    for (int count : context.Prototype()->faceVertexCounts) {
        GfVec3f center(0);
        for (int i = 0; i < count; ++i) { center += context.Mesh()->GetPoints()[offset + i]; }
        center /= static_cast<float>(count);
        for (int i = 0; i < count; ++i) {
            GfVec3f pos = 0.75f * center + 0.25f * context.Mesh()->GetPoints()[offset + i];
            pos[2] = 3;
            origins.push_back(pos);
        }
        offset += count;
    }
    faces = {0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 3, 3, 3, 3};
    SdfPath const expected[] = {SdfPath("/Red"), SdfPath("/Blue"), SdfPath("/Red"), SdfPath("/Base")};
    for (int state = 0; state < 4; ++state) {
        // Repeat with a hole, new points/refine level and camera-adaptive levels.
        context.scene.subsets.clear();
        if (state == 1) { context.scene.holes = VtIntArray{1}; }
        if (state == 2) {
            context.scene.editedPoints = context.Mesh()->GetPoints();
            for (GfVec3f& point : context.scene.editedPoints) { point[2] += 0.15f; }
            context.scene.SetRefineLevel(context.meshId, 3);
        }
        context.Sync(HdChangeTracker::DirtyTopology |
            (state == 2 ? HdChangeTracker::DirtyPoints | HdChangeTracker::DirtyDisplayStyle : 0));
        if (state == 3) {
            GfMatrix4d view(1.0), projection(1.0);
            view.SetTranslate(GfVec3d(-7, -1, 0));
            projection.SetScale(GfVec3d(0.125, 0.5, 1));
            CHECK(context.Mesh()->UpdateSubdivisionLevels(view, projection,
                GfRect2i(GfVec2i(0), 256, 256)));
            rtcCommitScene(context.Root());
        }
        ty::PrototypeContext* const prototype = context.Prototype();
        CHECK(prototype->geometryKind == ty::GeometryKind::subdivisionMesh);
        CHECK(prototype->primitiveParams.empty());
        std::vector<_SurfaceProbe> baseline;
        for (GfVec3f const& pos : origins) { baseline.push_back(_Probe(context, pos)); }
        uint64_t const commits = context.Mesh()->GetPrototypeCommitCount();
        std::vector<float> const levels = *prototype->subdivisionLevels;
        ty::PrimvarSampler const* const uniform = prototype->primvarMap.at(TfToken("faceNumber")).get();
        context.scene.subsets = {_Subset("/A", "/Red", {0, 2}), _Subset("/B", "/Blue", {1})};
        context.Sync(HdChangeTracker::DirtyTopology);
        CHECK(context.Prototype() == prototype);
        CHECK(context.Mesh()->GetPrototypeCommitCount() == commits);
        CHECK(*prototype->subdivisionLevels == levels);
        CHECK(prototype->primvarMap.at(TfToken("faceNumber")).get() == uniform);
        CHECK(prototype->faceMaterialBindings.size() == 4);
        for (size_t i = 0; i < origins.size(); ++i) {
            _SurfaceProbe const probe = _Probe(context, origins[i]);
            _CheckSameSurface(baseline[i], probe);
            if (state > 0 && faces[i] == 1) {
                CHECK(probe.hit.hit.geomID == RTC_INVALID_GEOMETRY_ID);
                continue;
            }
            CHECK(probe.hit.hit.geomID != RTC_INVALID_GEOMETRY_ID);
            CHECK(probe.hit.hit.primID == faces[i]);
            float value = -1;
            CHECK(uniform->Sample(probe.hit.hit.primID, probe.hit.hit.u, probe.hit.hit.v, &value));
            CHECK(value == faces[i]);
            CHECK(prototype->GetSurfaceMaterialBinding(faces[i]).materialId == expected[faces[i]]);
            CHECK(_RenderElement(context.renderer, origins[i]) == static_cast<int>(faces[i]));
        }
    }
    // Repr switches reconstruct geometry but preserve the authored assignment.
    for (TfToken const& repr : {HdReprTokens->smoothHull, HdReprTokens->refined,
                               HdReprTokens->hull, HdReprTokens->refined}) {
        context.repr = repr;
        context.Sync(HdChangeTracker::DirtyRepr);
        CHECK(context.Prototype()->GetSurfaceMaterialBinding(2).materialId == SdfPath("/Red"));
        CHECK(_RenderElement(context.renderer, origins[9]) == 2);
    }
}

void TestRefinedConnectedSurface(TfToken const& scheme)
{
    // Shared vertices, creases and corner tags must retain the same limit
    // surface and normals when neighboring faces acquire different materials.
    _Context context(scheme);
    context.scene.Remove(context.meshId);
    context.scene.AddCube(context.meshId, GfMatrix4f(1.0f), false, SdfPath(), scheme);
    context.scene.SetRefineLevel(context.meshId, 2);
    context.Material(SdfPath("/Red"), _Surface(GfVec3f(1, 0, 0)));
    context.Material(SdfPath("/Blue"), _Surface(GfVec3f(0, 0, 1)));
    GfVec3f const origins[] = {{0.13f, 0.21f, 3}, {0.13f, 0.21f, -3},
        {3, 0.13f, 0.21f}, {-3, 0.13f, 0.21f}, {0.13f, 3, 0.21f}, {0.13f, -3, 0.21f}};
    GfVec3f const dirs[] = {{0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}};
    for (TfToken const& rule : {PxOsdOpenSubdivTokens->none,
            PxOsdOpenSubdivTokens->edgeOnly, PxOsdOpenSubdivTokens->edgeAndCorner}) {
        context.scene.tags.SetVertexInterpolationRule(rule);
        context.scene.tags.SetCreaseIndices(VtIntArray{0, 1});
        context.scene.tags.SetCreaseLengths(VtIntArray{2});
        context.scene.tags.SetCreaseWeights(VtFloatArray{2});
        context.scene.tags.SetCornerIndices(VtIntArray{3});
        context.scene.tags.SetCornerWeights(VtFloatArray{1});
        context.scene.subsets.clear();
        context.Sync();
        std::vector<_SurfaceProbe> baseline;
        for (size_t i = 0; i < 6; ++i) {
            baseline.push_back(_Probe(context, origins[i], dirs[i]));
            CHECK(baseline.back().hit.hit.geomID != RTC_INVALID_GEOMETRY_ID);
        }
        context.scene.subsets = {_Subset("/A", "/Red", {0, 2, 4}), _Subset("/B", "/Blue", {1, 3, 5})};
        uint64_t const commits = context.Mesh()->GetPrototypeCommitCount();
        context.Sync(HdChangeTracker::DirtyTopology);
        CHECK(context.Mesh()->GetPrototypeCommitCount() == commits);
        for (size_t i = 0; i < 6; ++i) {
            _SurfaceProbe const probe = _Probe(context, origins[i], dirs[i]);
            _CheckSameSurface(baseline[i], probe);
            CHECK(context.Prototype()->GetSurfaceMaterialBinding(probe.hit.hit.primID).materialId ==
                SdfPath(probe.hit.hit.primID % 2 ? "/Blue" : "/Red"));
        }
    }
}

void _AddDisplacement(HdMaterialNetwork2* network, float value)
{
    HdMaterialNode2 displacement;
    displacement.nodeTypeId = TfToken("ND_displacement_float");
    displacement.parameters[TfToken("displacement")] = VtValue(value);
    network->nodes[SdfPath("/Displacement")] = displacement;
    network->terminals[TfToken("displacement")] = {SdfPath("/Displacement"), TfToken("out")};
}

void TestRefinedDisplacementOwnership(TfToken const& scheme)
{
    _Context context(scheme);
    HdMaterialNetwork2 base = _Surface(GfVec3f(0.2f));
    HdMaterialNetwork2 subset = _Surface(GfVec3f(0.8f, 0.1f, 0.1f));
    _AddDisplacement(&base, 0.125f);
    _AddDisplacement(&subset, 0.75f);
    context.Material(SdfPath("/Base"), base);
    context.Material(SdfPath("/Red"), subset);
    context.scene.BindMaterial(context.meshId, SdfPath("/Base"));
    context.scene.subsets = {_Subset("/A", "/Red", {0, 1, 2, 3})};
    context.Sync();
    const auto update = [&]() {
        context.Mesh()->RefreshMaterialBindings();
        bool const changed = context.Mesh()->UpdateSubdivisionLevels(
            GfMatrix4d(1), GfMatrix4d(1), GfRect2i(GfVec2i(0), 32, 32));
        rtcCommitScene(context.Root());
        return changed;
    };
    update();
    uint64_t commits = context.Mesh()->GetPrototypeCommitCount();
    _SurfaceProbe const before = _Probe(context, GfVec3f(1, 1, 3));
    CHECK(std::abs(before.hit.ray.tfar - 4.875f) < 1e-5f);
    _Warnings warnings;
    _AddDisplacement(&subset, -0.5f);
    context.Material(SdfPath("/Red"), subset);
    CHECK(!update());
    CHECK(context.Mesh()->GetPrototypeCommitCount() == commits);
    _CheckSameSurface(before, _Probe(context, GfVec3f(1, 1, 3)));
    // DirtyMaterialId includes subset-only edits even on a displaced mesh.
    context.scene.subsets[0].indices = VtIntArray{0, 2};
    context.Sync(HdChangeTracker::DirtyMaterialId);
    CHECK(context.Mesh()->GetPrototypeCommitCount() == commits);
    CHECK(!update());

    _AddDisplacement(&base, -0.25f);
    context.Material(SdfPath("/Base"), base);
    CHECK(update());
    CHECK(context.Mesh()->GetPrototypeCommitCount() == ++commits);
    CHECK(std::abs(_Probe(context, GfVec3f(1, 1, 3)).hit.ray.tfar - 5.25f) < 1e-5f);
    CHECK(!update());
    base.terminals.erase(TfToken("displacement"));
    context.Material(SdfPath("/Base"), base);
    CHECK(update());
    CHECK(context.Mesh()->GetPrototypeCommitCount() == ++commits);
    CHECK(!context.Prototype()->displaced);
    CHECK(std::abs(_Probe(context, GfVec3f(1, 1, 3)).hit.ray.tfar - 5.0f) < 1e-5f);
    // Sharing the mesh material still applies displacement only once to all faces.
    context.scene.subsets[0].materialId = SdfPath("/Base");
    context.Sync(HdChangeTracker::DirtyMaterialId);
    CHECK(context.Mesh()->GetPrototypeCommitCount() == commits);
    _AddDisplacement(&base, 0.25f);
    context.Material(SdfPath("/Base"), base);
    CHECK(update());
    CHECK(context.Mesh()->GetPrototypeCommitCount() == ++commits);
    for (float x : {1.0f, 5.5f, 9.0f, 13.0f}) {
        CHECK(std::abs(_Probe(context, GfVec3f(x, 1, 3)).hit.ray.tfar - 4.75f) < 1e-5f);
    }
    CHECK(!update());
    // Material destruction/recreation must survive allocator address reuse.
    uint64_t const revision = context.Prototype()->GetGeometryMaterialBinding().material->revision;
    context.index->RemoveSprim(HdPrimTypeTokens->material, SdfPath("/Base"));
    CHECK(update());
    CHECK(!context.Prototype()->displaced);
    context.Material(SdfPath("/Base"), base);
    CHECK(update());
    CHECK(context.Prototype()->GetGeometryMaterialBinding().material->revision != revision);
    CHECK(std::abs(_Probe(context, GfVec3f(1, 1, 3)).hit.ray.tfar - 4.75f) < 1e-5f);
    CHECK(warnings.errors.empty());
}

void TestRefinedPrimvarSeams(TfToken const& scheme)
{
    _Context context(scheme);
    context.scene.Remove(context.meshId);
    context.scene.AddMesh(context.meshId, GfMatrix4f(1),
        VtVec3fArray{{0,0,-2}, {1,0,-2}, {2.5f,0,-2}, {0,1,-2}, {1,1,-2}, {2.5f,1,-2}},
        VtIntArray{4,4}, VtIntArray{0,1,4,3,1,2,5,4}, false, SdfPath(), scheme);
    context.scene.SetRefineLevel(context.meshId, 2);
    context.scene.tags.SetFaceVaryingInterpolationRule(PxOsdOpenSubdivTokens->all);
    context.scene.AddPrimvar(context.meshId, TfToken("seamA"),
        VtValue(VtFloatArray{0,0.2f,0.6f,0.8f}), HdInterpolationFaceVarying,
        TfToken(), VtIntArray{0,1,1,0,2,3,3,2});
    context.scene.AddPrimvar(context.meshId, TfToken("seamB"),
        VtValue(VtFloatArray{0.3f,0.9f}), HdInterpolationFaceVarying,
        TfToken(), VtIntArray{0,0,1,1,1,1,0,0});
    context.scene.AddPrimvar(context.meshId, TfToken("st"),
        VtValue(VtVec2fArray{{0,0}, {1,0}, {1,1}, {0,1}, {2,0}, {2,1}}),
        HdInterpolationFaceVarying, TfToken(), VtIntArray{0,1,2,3,1,4,5,2});
    context.scene.AddPrimvar(context.meshId, TfToken("uvB"),
        VtValue(VtVec2fArray{{0,0}, {0,1}, {1,1}, {1,0}, {2,2}, {2,3}, {3,3}, {3,2}}),
        HdInterpolationFaceVarying, TfToken());
    HdMaterialNetwork2 material = _Surface(GfVec3f(0.5f));
    HdMaterialNode2 roughness;
    roughness.nodeTypeId = TfToken("ND_geompropvalue_float");
    roughness.parameters[TfToken("geomprop")] = VtValue(std::string("seamA"));
    material.nodes[SdfPath("/Roughness")] = roughness;
    material.nodes[SdfPath("/Surface")].inputConnections[TfToken("roughness")] =
        {{SdfPath("/Roughness"), TfToken("out")}};
    context.Material(SdfPath("/A"), material);
    material.nodes[SdfPath("/Roughness")].parameters[TfToken("geomprop")] = VtValue(std::string("seamB"));
    context.Material(SdfPath("/B"), material);
    context.scene.subsets = {_Subset("/Left", "/A", {0}), _Subset("/Right", "/B", {1})};
    context.Sync();
    ty::PrototypeContext* const prototype = context.Prototype();
    CHECK(std::abs(_Evaluate(*prototype, 0).roughness - 0.04f) < 1e-5f);
    CHECK(std::abs(_Evaluate(*prototype, 1).roughness - 0.72f) < 1e-5f);
    for (unsigned int face : {0u, 1u}) {
        GfVec2f st, uvB;
        CHECK(prototype->primvarMap.at(TfToken("st"))->Sample(face, 0.37f, 0.41f, &st));
        CHECK(prototype->primvarMap.at(TfToken("uvB"))->Sample(face, 0.37f, 0.41f, &uvB));
        CHECK((st - GfVec2f(face + 0.37f, 0.41f)).GetLength() < 1e-5f);
        CHECK((uvB - (GfVec2f(0.41f, 0.37f) + GfVec2f(2.0f * face))).GetLength() < 1e-5f);
    }
    ty::PrimvarSampler const* const sampler = prototype->primvarMap.at(TfToken("seamB")).get();
    uint64_t const commits = context.Mesh()->GetPrototypeCommitCount();
    context.Material(SdfPath("/A"), material);
    context.Mesh()->RefreshMaterialBindings();
    CHECK(std::abs(_Evaluate(*prototype, 0).roughness - 0.48f) < 1e-5f);
    CHECK(prototype->GetSurfaceMaterialBinding(0).geomPropSamplers[0] == sampler);
    CHECK(prototype->GetSurfaceMaterialBinding(1).geomPropSamplers[0] == sampler);
    CHECK(context.Mesh()->GetPrototypeCommitCount() == commits);
}

void TestRefinedOrientation(TfToken const& scheme)
{
    for (TfToken const& orientation : {HdTokens->rightHanded, HdTokens->leftHanded}) {
        _Context context(scheme);
        context.scene.orientation = orientation;
        context.Material(SdfPath("/Red"), _Surface(GfVec3f(1,0,0)));
        context.scene.subsets = {_Subset("/A", "/Red", {0})};
        for (bool doubleSided : {false, true}) {
            context.scene.doubleSided = doubleSided;
            context.scene.cullStyle = HdCullStyleBackUnlessDoubleSided;
            context.Sync();
            for (float side : {-1.0f, 1.0f}) {
                _SurfaceProbe const probe = _Probe(context, GfVec3f(1,1,-2 + side), GfVec3f(0,0,-side));
                bool const front = (side > 0) == (orientation == HdTokens->rightHanded);
                CHECK((probe.hit.hit.geomID != RTC_INVALID_GEOMETRY_ID) == (doubleSided || front));
                if (doubleSided || front) {
                    CHECK(probe.hit.hit.primID == 0);
                    CHECK(_Close(_Evaluate(*context.Prototype(), probe.hit.hit.primID).baseColor, GfVec3f(1,0,0)));
                }
            }
        }
    }
}

void TestRefinedInstancing(TfToken const& scheme)
{
    _Context context(scheme);
    context.Material(SdfPath("/Red"), _Surface(GfVec3f(1, 0, 0)));
    context.scene.subsets = {_Subset("/A", "/Red", {0, 1, 2, 3})};
    SdfPath const instancerId("/Instances");
    context.scene.AddInstancer(instancerId);
    context.scene.UpdateInstancer(context.meshId, instancerId);
    context.scene.SetInstancerProperties(instancerId, VtIntArray{0,0},
        VtVec3fArray{{1,1,1}, {2,1,0.5f}}, VtVec4fArray{{1,0,0,0}, {1,0,0,0}},
        VtVec3fArray{{0,0,0}, {20,0,0}});
    context.Sync();
    ty::InstanceContext const* const first = static_cast<ty::InstanceContext*>(
        rtcGetGeometryUserData(rtcGetGeometry(context.Root(), 0)));
    ty::InstanceContext const* const second = static_cast<ty::InstanceContext*>(
        rtcGetGeometryUserData(rtcGetGeometry(context.Root(), 1)));
    CHECK(first->rootScene == second->rootScene);
    _SurfaceProbe const left = _Probe(context, GfVec3f(1,1,3));
    _SurfaceProbe const right = _Probe(context, GfVec3f(22,1,3));
    CHECK(left.hit.hit.geomID == right.hit.hit.geomID);
    CHECK(left.hit.hit.primID == 0 && right.hit.hit.primID == 0);
    CHECK(left.hit.hit.instID[0] != right.hit.hit.instID[0]);
    CHECK(_Close(_Evaluate(*context.Prototype(), right.hit.hit.primID).baseColor, GfVec3f(1,0,0)));
    CHECK(std::abs(left.hit.ray.tfar - 5.0f) < 1e-5f);
    CHECK(std::abs(right.hit.ray.tfar - 4.0f) < 1e-5f);
}

struct _UsdWorld
{
    HdEmbreeRenderDelegate renderer;
    // Capture once before population. Inspections and test-side commits must
    // not notify scene changes and accidentally repair a missing invalidation.
    RTCScene root = static_cast<HdEmbreeRenderParam*>(renderer.GetRenderParam())->AcquireSceneForEdit();
    std::unique_ptr<HdRenderIndex> index{
        HdRenderIndex::New(&renderer, HdDriverVector())};
    std::unique_ptr<UsdImagingDelegate> legacy;
    UsdImagingSceneIndexRefPtr native;
    HdsiLegacyDisplayStyleOverrideSceneIndexRefPtr displayStyle;
    UsdStageRefPtr stage;
    HdRenderPassSharedPtr pass;

    _UsdWorld(bool sceneIndex, TfToken const& scheme)
    {
        SdfLayerRefPtr const layer = SdfLayer::CreateAnonymous(".usda");
        CHECK(layer->ImportFromString(R"USD(#usda 1.0
def Material "Base" {
    token outputs:surface.connect = </Base/Surface.outputs:surface>
    def Shader "Surface" {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:diffuseColor = (0.2, 0.2, 0.2)
        color3f inputs:emissiveColor = (0.2, 0.2, 0.2)
        token outputs:surface
    }
}
def Material "Red" {
    token outputs:surface.connect = </Red/Surface.outputs:surface>
    def Shader "Surface" {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:diffuseColor = (0.8, 0.1, 0.1)
        color3f inputs:emissiveColor = (0.8, 0.1, 0.1)
        token outputs:surface
    }
}
def Material "Blue" {
    token outputs:surface.connect = </Blue/Surface.outputs:surface>
    def Shader "Surface" {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:diffuseColor = (0.1, 0.1, 0.8)
        color3f inputs:emissiveColor = (0.1, 0.1, 0.8)
        token outputs:surface
    }
}
def Camera "Camera" {
    token projection = "orthographic"
    float horizontalAperture = 10
    float verticalAperture = 10
}
def Mesh "Mesh" (prepend apiSchemas = ["MaterialBindingAPI"]) {
    uniform token subdivisionScheme = "none"
    int[] faceVertexCounts = [4, 4]
    int[] faceVertexIndices = [0, 1, 2, 3, 4, 5, 6, 7]
    point3f[] points = [(-2,-2,-2), (2,-2,-2), (2,2,-2), (-2,2,-2),
                       (4,-2,-2), (8,-2,-2), (8,2,-2), (4,2,-2)]
    rel material:binding = </Base>
    uniform token subsetFamily:materialBind:familyType = "nonOverlapping"
    def GeomSubset "A" (prepend apiSchemas = ["MaterialBindingAPI"]) {
        uniform token elementType = "face"
        uniform token familyName = "materialBind"
        int[] indices = [0]
        rel material:binding = </Red>
    }
    def GeomSubset "B" (prepend apiSchemas = ["MaterialBindingAPI"]) {
        uniform token elementType = "face"
        uniform token familyName = "materialBind"
        int[] indices = [1]
        rel material:binding = </Blue>
    }
}
)USD"));
        stage = UsdStage::Open(layer);
        CHECK(stage);
        CHECK(stage->GetPrimAtPath(SdfPath("/Mesh"))
            .GetAttribute(TfToken("subdivisionScheme")).Set(scheme));
        if (sceneIndex) {
            HdEmbreeRendererPlugin plugin;
            native = UsdImagingSceneIndex::New(plugin.GetSceneIndexCreateArgs(), {});
            displayStyle = HdsiLegacyDisplayStyleOverrideSceneIndex::New(native);
            displayStyle->SetRefineLevelFallback(2);
            index->InsertSceneIndex(displayStyle, SdfPath::AbsoluteRootPath());
            native->SetStage(stage);
        } else {
            legacy = std::make_unique<UsdImagingDelegate>(index.get(), SdfPath::AbsoluteRootPath());
            legacy->Populate(stage->GetPseudoRoot());
            legacy->SetTime(UsdTimeCode::Default());
            legacy->SetRefineLevelFallback(2);
        }
        renderer.SetRenderSetting(
            HdEmbreeRenderSettingsTokens->convergedSamplesPerPixel, VtValue(4));
        pass = renderer.CreateRenderPass(index.get(), HdRprimCollection(
            HdTokens->geometry, HdReprSelector(scheme == PxOsdOpenSubdivTokens->none
                ? HdReprTokens->smoothHull : HdReprTokens->refined)));
    }

    ~_UsdWorld()
    {
        pass.reset();
        if (native) {
            index->RemoveSceneIndex(displayStyle);
        }
    }

    HdDirtyBits Sync()
    {
        if (native) {
            native->ApplyPendingUpdates();
        } else {
            legacy->ApplyPendingUpdates();
        }
        HdDirtyBits const incoming = index->GetChangeTracker().GetRprimDirtyBits(SdfPath("/Mesh"));
        pass->Sync();
        HdTaskSharedPtrVector tasks;
        HdTaskContext taskContext;
        index->SyncAll(&tasks, &taskContext);
        rtcCommitScene(root);
        return incoming;
    }

    ty::PrototypeContext* Prototype()
    {
        RTCGeometry const geometry = rtcGetGeometry(root, 0);
        CHECK(geometry);
        ty::InstanceContext* const instance = static_cast<ty::InstanceContext*>(rtcGetGeometryUserData(geometry));
        return static_cast<ty::PrototypeContext*>(rtcGetGeometryUserData(rtcGetGeometry(instance->rootScene, 0)));
    }
};

void TestUsdLiveEdits(bool sceneIndex, TfToken const& scheme)
{
    _UsdWorld world(sceneIndex, scheme);
    world.Sync();
    ty::PrototypeContext* const prototype = world.Prototype();
    CHECK(prototype->geometryKind == (scheme == PxOsdOpenSubdivTokens->none
        ? ty::GeometryKind::triangleMesh : ty::GeometryKind::subdivisionMesh));
    CHECK(prototype->GetSurfaceMaterialBinding(0).materialId == SdfPath("/Red"));
    CHECK(prototype->GetSurfaceMaterialBinding(1).materialId == SdfPath("/Blue"));
    // Record the actual bridge input order; a legacy emulation bridge is not
    // evidence of a native USD scene index upstream.
    HdSceneDelegate* const bridge = world.index->GetSceneDelegateForRprim(SdfPath("/Mesh"));
    HdMeshTopology const topology = bridge->GetMeshTopology(SdfPath("/Mesh"));
    for (HdGeomSubset const& subset : topology.GetGeomSubsets()) {
        std::printf("%s input: %s -> %s\n", sceneIndex ? "Scene Index" : "Legacy",
            subset.id.GetText(), subset.materialId.GetText());
    }

    HdEmbreeRenderBuffer color(SdfPath("/color"));
    CHECK(color.Allocate(GfVec3i(1, 1, 1), HdFormatFloat32Vec4, true));
    HdRenderPassAovBinding binding;
    binding.aovName = HdAovTokens->color;
    binding.renderBuffer = &color;
    binding.clearValue = VtValue(GfVec4f(0));
    HdRenderPassStateSharedPtr state = world.renderer.CreateRenderPassState();
    state->SetCamera(static_cast<HdCamera const*>(
        world.index->GetSprim(HdPrimTypeTokens->camera, SdfPath("/Camera"))));
    CHECK(state->GetCamera());
    state->SetViewport(GfVec4d(0, 0, 1, 1));
    state->SetLightingEnabled(true);
    state->SetAovBindings({binding});
    const auto render = [&](GfVec3f const& expected) {
        world.pass->Execute(state, {HdRenderTagTokens->geometry});
        std::chrono::steady_clock::time_point const deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!world.pass->IsConverged() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(world.pass->IsConverged());
        ty::Renderer* const renderer = static_cast<HdEmbreeRenderParam*>(
            world.renderer.GetRenderParam())->GetRenderer();
        CHECK(renderer->DidLastFrameProduceValidPixels());
        CHECK(renderer->GetCompletedSamples() == 4);
        float const* const pixels = static_cast<float const*>(color.Map());
        GfVec3f const actual(pixels[0], pixels[1], pixels[2]);
        color.Unmap();
        CHECK((actual - expected).GetLength() < 1e-5f);
    };
    render(GfVec3f(0.8f, 0.1f, 0.1f));
    UsdPrim const subset = world.stage->GetPrimAtPath(SdfPath("/Mesh/A"));
    CHECK(subset.GetAttribute(TfToken("indices")).Set(VtIntArray{}));
    HdDirtyBits const indicesBits = world.Sync();
    std::printf("%s indices dirty bits: %u\n", sceneIndex ? "Scene Index" : "Legacy", indicesBits);
    CHECK(world.Prototype() == prototype);
    CHECK(prototype->GetSurfaceMaterialBinding(0).materialId == SdfPath("/Base"));
    // The first completed render after real USD notices must contain only the
    // new color, and four samples, without a test-side ResetAccumulation call.
    render(GfVec3f(0.2f));
    CHECK(subset.GetAttribute(TfToken("indices")).Set(VtIntArray{0}));
    world.Sync();
    render(GfVec3f(0.8f, 0.1f, 0.1f));
    unsigned const rprimVersion = world.index->GetChangeTracker().GetRprimIndexVersion();
    CHECK(subset.GetRelationship(TfToken("material:binding")).SetTargets({SdfPath("/Blue")}));
    HdDirtyBits const bindingBits = world.Sync();
    std::printf("%s material dirty bits: %u\n", sceneIndex ? "Scene Index" : "Legacy", bindingBits);
    if (sceneIndex) {
        CHECK(world.index->GetChangeTracker().GetRprimIndexVersion() == rprimVersion);
        CHECK(world.Prototype() == prototype);
    } else {
        // UsdImagingDelegate::_RefreshUsdObject resyncs material:binding
        // edits to populate newly bound materials. The old rprim is gone;
        // allocator address reuse must not masquerade as stable ownership.
        CHECK(world.index->GetChangeTracker().GetRprimIndexVersion() != rprimVersion);
        CHECK(bindingBits & HdChangeTracker::InitRepr);
    }
    CHECK(world.Prototype()->GetSurfaceMaterialBinding(0).materialId == SdfPath("/Blue"));
    render(GfVec3f(0.1f, 0.1f, 0.8f));

    // A graph edit must refresh selected-binding observers and reset samples
    // through the production render pass, without mesh-side forced dirties.
    CHECK(world.stage->GetPrimAtPath(SdfPath("/Blue/Surface"))
        .GetAttribute(TfToken("inputs:emissiveColor")).Set(GfVec3f(0.3f, 0.6f, 0.1f)));
    world.Sync();
    render(GfVec3f(0.3f, 0.6f, 0.1f));
    CHECK(world.stage->GetPrimAtPath(SdfPath("/Blue/Surface"))
        .GetAttribute(TfToken("inputs:emissiveColor")).Set(GfVec3f(0.1f, 0.1f, 0.8f)));
    world.Sync();
    render(GfVec3f(0.1f, 0.1f, 0.8f));

    if (scheme != PxOsdOpenSubdivTokens->none) {
        const auto setDisplacement = [&](char const* material, float value) {
            SdfPath const materialPath(material);
            SdfPath const shaderPath = materialPath.AppendChild(TfToken("Displacement"));
            if (UsdPrim const shader = world.stage->GetPrimAtPath(shaderPath)) {
                CHECK(shader.GetAttribute(TfToken("inputs:displacement")).Set(value));
                return;
            }
            UsdPrim shader = world.stage->DefinePrim(shaderPath, TfToken("Shader"));
            CHECK(shader.CreateAttribute(TfToken("info:id"), SdfValueTypeNames->Token)
                .Set(TfToken("ND_displacement_float")));
            CHECK(shader.CreateAttribute(TfToken("inputs:displacement"), SdfValueTypeNames->Float).Set(value));
            shader.CreateAttribute(TfToken("outputs:out"), SdfValueTypeNames->Token);
            UsdPrim const owner = world.stage->GetPrimAtPath(materialPath);
            CHECK(owner.CreateAttribute(TfToken("outputs:mtlx:surface"), SdfValueTypeNames->Token)
                .SetConnections({materialPath.AppendChild(TfToken("Surface"))
                    .AppendProperty(TfToken("outputs:surface"))}));
            for (TfToken const& output : {TfToken("outputs:displacement"), TfToken("outputs:mtlx:displacement")}) {
                CHECK(owner.CreateAttribute(output, SdfValueTypeNames->Token)
                    .SetConnections({shaderPath.AppendProperty(TfToken("outputs:out"))}));
            }
        };
        const auto trace = [&]() {
            RTCRayHit hit{};
            hit.ray.org_z = 3;
            hit.ray.dir_z = -1;
            hit.ray.tfar = 10;
            hit.ray.mask = 0xffffffffu;
            hit.hit.geomID = RTC_INVALID_GEOMETRY_ID;
            rtcIntersect1(world.root, &hit);
            CHECK(hit.hit.geomID != RTC_INVALID_GEOMETRY_ID);
            return hit.ray.tfar;
        };
        setDisplacement("/Base", 0.125f);
        setDisplacement("/Blue", 1.0f);
        world.Sync();
        render(GfVec3f(0.1f, 0.1f, 0.8f));
        CHECK(std::abs(trace() - 4.875f) < 1e-5f);
        HdEmbreeMesh const* const mesh = static_cast<HdEmbreeMesh const*>(world.index->GetRprim(SdfPath("/Mesh")));
        uint64_t const commits = mesh->GetPrototypeCommitCount();
        uint64_t const baseRevision = world.Prototype()->GetGeometryMaterialBinding().material->revision;
        unsigned const graphRprimVersion = world.index->GetChangeTracker().GetRprimIndexVersion();
        setDisplacement("/Blue", -0.5f);
        HdDirtyBits const subsetGraphBits = world.Sync();
        CHECK(world.index->GetChangeTracker().GetRprimIndexVersion() == graphRprimVersion);
        CHECK(mesh == world.index->GetRprim(SdfPath("/Mesh")));
        uint64_t const commitsAfterSync = mesh->GetPrototypeCommitCount();
        render(GfVec3f(0.1f, 0.1f, 0.8f));
        std::printf("%s %s subset displacement: dirty=%u commits=%llu/%llu/%llu baseRevision=%llu/%llu\n",
            sceneIndex ? "Scene Index" : "Legacy", scheme.GetText(), subsetGraphBits,
            static_cast<unsigned long long>(commits), static_cast<unsigned long long>(commitsAfterSync),
            static_cast<unsigned long long>(mesh->GetPrototypeCommitCount()),
            static_cast<unsigned long long>(baseRevision),
            static_cast<unsigned long long>(world.Prototype()->GetGeometryMaterialBinding().material->revision));
        CHECK(mesh->GetPrototypeCommitCount() == commits);
        CHECK(std::abs(trace() - 4.875f) < 1e-5f);
        setDisplacement("/Base", -0.25f);
        world.Sync();
        render(GfVec3f(0.1f, 0.1f, 0.8f));
        CHECK(world.index->GetChangeTracker().GetRprimIndexVersion() == graphRprimVersion);
        std::printf("%s %s default displacement commits: %llu -> %llu, distance=%g\n",
            sceneIndex ? "Scene Index" : "Legacy", scheme.GetText(),
            static_cast<unsigned long long>(commits),
            static_cast<unsigned long long>(mesh->GetPrototypeCommitCount()), trace());
        CHECK(mesh->GetPrototypeCommitCount() == commits + 1);
        CHECK(std::abs(trace() - 5.25f) < 1e-5f);
    }

    // Recovery follows the order actually delivered by each USD path, without
    // assuming that USD child order or material-path sorting defines priority.
    UsdPrim const overlap = world.stage->GetPrimAtPath(SdfPath("/Mesh/B"));
    CHECK(overlap.GetAttribute(TfToken("indices")).Set(VtIntArray{0, 1}));
    CHECK(overlap.GetRelationship(TfToken("material:binding")).SetTargets({SdfPath("/Red")}));
    _Warnings warnings;
    world.Sync();
    HdMeshTopology const overlapTopology =
        world.index->GetSceneDelegateForRprim(SdfPath("/Mesh"))->GetMeshTopology(SdfPath("/Mesh"));
    SdfPath firstMaterial;
    for (HdGeomSubset const& input : overlapTopology.GetGeomSubsets()) {
        std::printf("%s overlap input: %s -> %s\n", sceneIndex ? "Scene Index" : "Legacy",
            input.id.GetText(), input.materialId.GetText());
        for (int face : input.indices) {
            if (face == 0 && firstMaterial.IsEmpty() && !input.materialId.IsEmpty()) {
                firstMaterial = input.materialId;
            }
        }
    }
    CHECK(firstMaterial == SdfPath("/Blue") || firstMaterial == SdfPath("/Red"));
    CHECK(world.Prototype()->GetSurfaceMaterialBinding(0).materialId == firstMaterial);
    CHECK(warnings.messages.size() == 1);
    CHECK(warnings.messages[0].find("duplicate") != std::string::npos);
    CHECK(warnings.errors.empty());
    render(firstMaterial == SdfPath("/Blue") ? GfVec3f(0.1f, 0.1f, 0.8f) : GfVec3f(0.8f, 0.1f, 0.1f));
    world.pass.reset();
}

} // namespace

int main()
{
    try {
        TestAssignments();
        TestCoarseFaceIdentity();
        TestSubsetSyncAndFallback();
        TestHolesKeepAuthoredFaceIds();
        for (TfToken const& scheme : {PxOsdOpenSubdivTokens->none,
                PxOsdOpenSubdivTokens->catmullClark, PxOsdOpenSubdivTokens->bilinear}) {
            std::printf("Subset surface/transport tests: %s\n", scheme.GetText());
            TestSubsetTerminalPolicy(scheme);
            TestSelectedGeompropsAndVolume(scheme);
            TestSurfaceMediumPrecedence(scheme);
            TestTransportAcrossSubsets(scheme);
            if (scheme != PxOsdOpenSubdivTokens->none) {
                TestRefinedFaceIdentity(scheme);
                TestRefinedConnectedSurface(scheme);
                TestRefinedDisplacementOwnership(scheme);
                TestRefinedPrimvarSeams(scheme);
                TestRefinedOrientation(scheme);
                TestRefinedInstancing(scheme);
            }
            TestUsdLiveEdits(false, scheme);
            TestUsdLiveEdits(true, scheme);
        }
    } catch (std::exception const& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    std::puts("Mesh tests passed");
    return 0;
}
