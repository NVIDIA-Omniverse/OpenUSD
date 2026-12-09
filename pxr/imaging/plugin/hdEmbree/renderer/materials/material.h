//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#ifndef PXR_IMAGING_PLUGIN_HD_EMBREE_RENDERER_MATERIAL_H
#define PXR_IMAGING_PLUGIN_HD_EMBREE_RENDERER_MATERIAL_H

#include <renderer/materials/MaterialXCpp/graph.h>
#include <renderer/materials/MaterialXCpp/value.h>

#include "pxr/base/tf/token.h"
#include "pxr/usd/sdf/path.h"
#include "pxr/pxr.h"

#include <cstdint>
#include <string>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
namespace ty {

class PrimvarSampler;

using MaterialBindingIndex = uint32_t;

/// Sprim-owned stable handle. Graphs are non-owning observers of the Sprim's
/// unique_ptrs; replacement and destruction require stopped render workers.
struct MaterialData
{
    /// Process-unique stopped-sync revision, including failed/empty compiles.
    /// Meshes track only their geometry binding to invalidate displacement;
    /// a replacement Sprim must not reuse its predecessor's revision.
    uint64_t revision = 0;
    ::mxcpp::EvalGraph const* surfaceGraph = nullptr;
    ::mxcpp::EvalGraph const* volumeGraph = nullptr;
    ::mxcpp::EvalGraph const* displacementGraph = nullptr;
    /// Status refers to the original terminal, before surface/volume synthesis.
    ::mxcpp::CompileStatus surfaceStatus = ::mxcpp::CompileStatus::AbsentTerminal;
    ::mxcpp::CompileStatus volumeStatus = ::mxcpp::CompileStatus::AbsentTerminal;
    ::mxcpp::CompileStatus displacementStatus = ::mxcpp::CompileStatus::AbsentTerminal;
    std::string surfaceDiagnostic;
    std::string volumeDiagnostic;
    /// Preserve the default material's existing combined-terminal support.
    /// Some models compile as terminals but are not registered graph nodes.
    bool surfaceVolumeCompatible = true;
    /// Handle space shared by all graphs. Prototype resolved bindings are
    /// sized and indexed against this table.
    std::vector<std::string> geomPropNames;
    /// Interned form of geomPropNames used when prototypes refresh bindings.
    /// Equal in size and order to geomPropNames.
    std::vector<TfToken> geomPropTokens;
};

/// One stopped-sync snapshot of a resolved material and its geomprop handles.
/// materialId is retained only for sync-time Sprim resolution, never hit lookup.
/// material observes the Sprim; samplers observe PrototypeContext::primvarMap.
/// Both tables have exactly material->geomPropTokens.size() entries when bound.
/// Rebuild the whole record after graph or sampler replacement. Do not retain
/// a pointer to this record across binding-vector replacement or reallocation.
struct ResolvedMaterialBinding
{
    SdfPath materialId;
    MaterialData const* material = nullptr;
    std::vector<PrimvarSampler*> geomPropSamplers;
    std::vector<::mxcpp::Value> geomPropUniformValues;
};

} // namespace ty
PXR_NAMESPACE_CLOSE_SCOPE

#endif
