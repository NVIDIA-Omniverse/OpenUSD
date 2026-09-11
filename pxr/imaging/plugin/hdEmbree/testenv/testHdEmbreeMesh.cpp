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
#include <renderer/geometry/surfaceMaterial.h>
#include <renderer/integrator/sss.h>
#include <renderer/renderer.h>
#include <renderer/sampling/sampling.h>

#include "pxr/base/tf/diagnostic.h"
#include "pxr/base/tf/diagnosticMgr.h"
#include "pxr/imaging/hd/renderIndex.h"
#include "pxr/imaging/hd/renderPass.h"
#include "pxr/imaging/hd/renderPassState.h"
#include "pxr/imaging/hd/renderThread.h"
#include "pxr/imaging/hd/unitTestDelegate.h"
#include "pxr/imaging/pxOsd/tokens.h"
#include "pxr/usd/sdf/layer.h"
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
        topology.SetGeomSubsets(subsets);
        topology.SetHoleIndices(holes);
        return topology;
    }

    HdGeomSubsets subsets;
    VtIntArray holes;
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

    _Context()
    {
        // Separate polygons give every fan triangle an unambiguous probe.
        scene.AddMesh(meshId, GfMatrix4f(1.0f), VtVec3fArray{
            {0, 0, -2}, {2, 0, -2}, {2, 2, -2}, {0, 2, -2},
            {4, 0, -2}, {6, 0, -2}, {7, 1, -2}, {6, 2, -2}, {4, 2, -2},
            {8, 0, -2}, {10, 0, -2}, {9, 2, -2},
            {12, 0, -2}, {14, 0, -2}, {14, 2, -2}, {12, 2, -2}},
            VtIntArray{4, 5, 3, 4},
            VtIntArray{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
            false, SdfPath(), PxOsdOpenSubdivTokens->none);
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
        Mesh()->InitRepr(&scene, HdReprTokens->smoothHull, &bits);
        bits = Mesh()->PropagateRprimDirtyBits(bits);
        Mesh()->Sync(&scene, renderer.GetRenderParam(), &bits, HdReprTokens->smoothHull);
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
    CHECK(ty::DecodeMeshFaceId({}, 4, 3, &decoded) && decoded == 3);
    CHECK(!ty::DecodeMeshFaceId({}, 4, 4, &decoded) && decoded == 3);
    CHECK(!ty::DecodeMeshFaceId({}, 0, 0, &decoded));
    CHECK(!ty::DecodeMeshFaceId(VtIntArray{-1}, 4, 0, &decoded));
    CHECK(!ty::DecodeMeshFaceId(VtIntArray{16}, 4, 0, &decoded));
    CHECK(!ty::DecodeMeshFaceId(VtIntArray{0}, 4, 1, &decoded));
    CHECK(!ty::DecodeMeshFaceId({}, 4, std::numeric_limits<unsigned int>::max(), &decoded));
}

mxcpp::SurfaceClosure _Evaluate(
    ty::PrototypeContext const& prototype, unsigned int triangle, bool* outValid = nullptr)
{
    mxcpp::ShadingContext shading;
    CHECK(ty::DecodeMeshFaceId(prototype.primitiveParams,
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

void TestSubsetTerminalPolicy()
{
    _Context context;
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

void TestSelectedGeompropsAndVolume()
{
    _Context context;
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
            VtValue(i == 0 ? 0.25f : 0.75f), HdInterpolationConstant, TfToken());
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
        mxcpp::SurfaceClosure const closure = _Evaluate(*prototype, faceTriangles[face]);
        CHECK(std::abs(closure.roughness - roughness[face]) < 1e-5f);
        CHECK(std::abs(closure.opacity - (face % 2 == 0 ? 0.25f : 0.75f)) < 1e-5f);
        CHECK(_Close(closure.baseColor, face % 2 == 0 ? GfVec3f(0.2f, 0.4f, 0.6f) : GfVec3f(0.6f, 0.4f, 0.2f)));
        CHECK(_Close(closure.normal, face % 2 == 0 ? GfVec3f(0.6f, 0, 0.8f) : GfVec3f(0, 0.6f, 0.8f)));
        CHECK(_Close(closure.interiorMedium.absorption, GfVec3f(0.15f)));
        GfVec2f st;
        CHECK(prototype->primvarMap.at(TfToken("st"))->Sample(faceTriangles[face], 0.2f, 0.3f, &st));
        CHECK((st - GfVec2f(face == 2 ? 0.2f : 0.5f)).GetLength() < 1e-5f);
    }
    // All faces are assigned, but vacuum still comes from the mesh owner.
    _AddVolume(&base, GfVec3f(0));
    context.Material(SdfPath("/Base"), base);
    context.Mesh()->RefreshMaterialBindings();
    CHECK(!_Evaluate(*prototype, 0).hasInteriorMedium);
}

void TestSurfaceMediumPrecedence()
{
    _Context context;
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

void TestTransportAcrossSubsets()
{
    _Context context;
    context.scene.Remove(context.meshId);
    context.scene.AddCube(context.meshId, GfMatrix4f(1.0f), false, SdfPath(), PxOsdOpenSubdivTokens->none);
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
    CHECK(ty::DecodeMeshFaceId(prototype->primitiveParams, 6, entryHit.hit.primID, &entryFace));
    CHECK(ty::DecodeMeshFaceId(prototype->primitiveParams, 6, backHit.hit.primID, &backFace));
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
    input.posEntryWld = GfVec3f(0, 0, 1 - 1e-4f);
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
        CHECK(ty::DecodeMeshFaceId(prototype->primitiveParams, 6, output.exitPrimId, &face));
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
        CHECK(ty::DecodeMeshFaceId(prototype->primitiveParams, 4, i, &face));
        CHECK(face == expected[i]);
    }
    CHECK(prototype->faceMaterialBindings.size() == 4);
    CHECK(prototype->GetSurfaceMaterialBinding(2).materialId == SdfPath("/Red"));
    CHECK(_RenderElement(context.renderer, GfVec3f(5.0f, 0.5f, -2)) == -1);
    CHECK(_RenderElement(context.renderer, GfVec3f(9.0f, 0.5f, -2)) == 2);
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
    UsdStageRefPtr stage;
    HdRenderPassSharedPtr pass;

    explicit _UsdWorld(bool sceneIndex)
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
        if (sceneIndex) {
            HdEmbreeRendererPlugin plugin;
            native = UsdImagingSceneIndex::New(plugin.GetSceneIndexCreateArgs(), {});
            index->InsertSceneIndex(native, SdfPath::AbsoluteRootPath());
            native->SetStage(stage);
        } else {
            legacy = std::make_unique<UsdImagingDelegate>(index.get(), SdfPath::AbsoluteRootPath());
            legacy->Populate(stage->GetPseudoRoot());
            legacy->SetTime(UsdTimeCode::Default());
        }
        renderer.SetRenderSetting(
            HdEmbreeRenderSettingsTokens->convergedSamplesPerPixel, VtValue(4));
        pass = renderer.CreateRenderPass(index.get(), HdRprimCollection(
            HdTokens->geometry, HdReprSelector(HdReprTokens->smoothHull)));
    }

    ~_UsdWorld()
    {
        pass.reset();
        if (native) {
            index->RemoveSceneIndex(native);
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

void TestUsdLiveEdits(bool sceneIndex)
{
    _UsdWorld world(sceneIndex);
    world.Sync();
    ty::PrototypeContext* const prototype = world.Prototype();
    CHECK(prototype->geometryKind == ty::GeometryKind::triangleMesh);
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
        TestSubsetTerminalPolicy();
        TestSelectedGeompropsAndVolume();
        TestSurfaceMediumPrecedence();
        TestTransportAcrossSubsets();
        TestHolesKeepAuthoredFaceIds();
        TestUsdLiveEdits(false);
        TestUsdLiveEdits(true);
    } catch (std::exception const& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    std::puts("Mesh tests passed");
    return 0;
}
