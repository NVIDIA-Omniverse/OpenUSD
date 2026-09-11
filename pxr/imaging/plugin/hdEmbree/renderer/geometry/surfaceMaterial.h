//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#ifndef PXR_IMAGING_PLUGIN_HD_EMBREE_SURFACE_MATERIAL_H
#define PXR_IMAGING_PLUGIN_HD_EMBREE_SURFACE_MATERIAL_H

#include "context.h"
#include "primvarSampling.h"

#include <renderer/materials/MaterialXCpp/surfaceShaderUtils.h>

PXR_NAMESPACE_OPEN_SCOPE
namespace ty {

/// Both independently evaluated graphs share the hit geometry. A volume-only
/// position node must request exact object position even on subset surfaces.
inline bool
SurfaceMaterialRequiresObjectSpacePosition(
    PrototypeContext const& prototype, int authoredFaceId)
{
    MaterialData const* const surface =
        prototype.GetSurfaceMaterialBinding(authoredFaceId).material;
    MaterialData const* const geometry =
        prototype.GetGeometryMaterialBinding().material;
    return (surface && surface->surfaceGraph &&
            surface->surfaceGraph->RequiresObjectSpacePosition()) ||
           (geometry && geometry->volumeGraph &&
            geometry->volumeGraph->RequiresObjectSpacePosition());
}

/// Common camera/indirect/visibility evaluation. ctx.faceId is authored face
/// identity; the raw Embree hit is used only for geometry sampling. Every borrowed
/// record/graph/sampler must remain immutable for this call. Borrowed callback
/// fields in ctx are restored before returning. False requests the existing
/// displayColor fallback. SSS synthetic exits bypass this API.
inline bool
EvaluateSurfaceMaterial(
    PrototypeContext const& prototype,
    RTCHit const& hit,
    mxcpp::ShadingContext& ctx,
    mxcpp::EvalOptions const& options,
    mxcpp::SurfaceClosure* outClosure)
{
    if (!outClosure) {
        return false;
    }
    ResolvedMaterialBinding const& selected =
        prototype.GetSurfaceMaterialBinding(ctx.faceId);
    ResolvedMaterialBinding const& geometry =
        prototype.GetGeometryMaterialBinding();
    MaterialData const* const surface = selected.material;
    MaterialData const* const volume = geometry.material;

    // Curves keep the former combined-compile failure policy. Meshes retain
    // a valid surface when only the independent volume failed to compile.
    bool const curve = prototype.geometryKind == GeometryKind::roundCurve ||
        prototype.geometryKind == GeometryKind::orientedRibbon;
    if (curve && volume && volume->volumeStatus == mxcpp::CompileStatus::Invalid) {
        return false;
    }

    if (&selected == &geometry && surface && !surface->surfaceVolumeCompatible) {
        return false;
    }

    PrimvarLookup lookup{
        &selected.geomPropSamplers, hit.primID, hit.u, hit.v};
    // Borrow only the callback slots; copying the full shading context (with
    // transforms and string state) adds work at every camera and shadow hit.
    // Restore the caller's values before the local lookup leaves scope.
    struct RestoreGeomProps {
        mxcpp::ShadingContext& context;
        mxcpp::ShadingContext::GeomPropFn callback;
        void const* userData;
        std::vector<mxcpp::Value> const* uniforms;
        ~RestoreGeomProps()
        {
            context.geomPropLookup = callback;
            context.geomPropUserData = userData;
            context.uniformProps = uniforms;
        }
    } const restore{ctx, ctx.geomPropLookup, ctx.geomPropUserData, ctx.uniformProps};
    ctx.geomPropLookup = &SamplePrimvar;
    ctx.geomPropUserData = &lookup;
    ctx.uniformProps = &selected.geomPropUniformValues;
    if (surface && surface->surfaceGraph) {
        *outClosure = surface->surfaceGraph->Evaluate(ctx, options);
    } else if (&selected == &geometry && surface &&
               surface->surfaceStatus == mxcpp::CompileStatus::AbsentTerminal &&
               volume->volumeGraph) {
        // Only the default binding may synthesize a volume-only boundary.
        // A missing/invalid subset surface must retain displayColor fallback.
        *outClosure = mxcpp::MakeVolumeSurfaceClosure(mxcpp::VdfClosure{});
    } else {
        return false;
    }

    if (volume && volume->volumeGraph) {
        // Independent volume owns its own geomprop handle space. Never use
        // the selected surface's observers, even for an all-subset mesh.
        lookup.primvars = &geometry.geomPropSamplers;
        ctx.uniformProps = &geometry.geomPropUniformValues;
        *outClosure = mxcpp::ApplyVolumeToSurfaceClosure(
            std::move(*outClosure), volume->volumeGraph->Evaluate(ctx, options));
    }
    return true;
}

} // namespace ty
PXR_NAMESPACE_CLOSE_SCOPE

#endif
