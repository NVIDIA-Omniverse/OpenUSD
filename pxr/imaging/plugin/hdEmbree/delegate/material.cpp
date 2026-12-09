//
// Copyright 2024 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#include "material.h"
#include "renderParam.h"

#include <renderer/materials/mxcppAdapter.h>

#include "pxr/base/tf/diagnostic.h"
#include "pxr/imaging/hd/sceneDelegate.h"

#include <atomic>

PXR_NAMESPACE_OPEN_SCOPE

// Material Sync can run concurrently. This identifies graph snapshots across
// Sprim lifetimes without retaining pointers to destroyed materials.
static std::atomic<uint64_t> _nextMaterialRevision{0};

HdEmbreeMaterial::HdEmbreeMaterial(SdfPath const& id)
    : HdMaterial(id)
{
}

HdEmbreeMaterial::~HdEmbreeMaterial() = default;

HdDirtyBits
HdEmbreeMaterial::GetInitialDirtyBitsMask() const
{
    return HdMaterial::AllDirty;
}

void
HdEmbreeMaterial::Sync(HdSceneDelegate *sceneDelegate,
                       HdRenderParam   *renderParam,
                       HdDirtyBits     *dirtyBits)
{
    HD_TRACE_FUNCTION();

    _sceneDelegate = sceneDelegate;

    if (!(*dirtyBits & HdMaterial::AllDirty)) {
        *dirtyBits = HdMaterial::Clean;
        return;
    }

    if (renderParam) {
        // The render thread reads the compiled graph during shading, so stop
        // the current render and bump the scene version before replacing it.
        static_cast<HdEmbreeRenderParam*>(renderParam)
            ->NotifyMaterialChange();
    }

    SdfPath const& id = GetId();

    _renderMaterial.revision =
        _nextMaterialRevision.fetch_add(1, std::memory_order_relaxed) + 1;
    _surfaceGraph.reset();
    _volumeGraph.reset();
    _displacementGraph.reset();
    _renderMaterial.surfaceGraph = nullptr;
    _renderMaterial.volumeGraph = nullptr;
    _renderMaterial.surfaceStatus = mxcpp::CompileStatus::AbsentTerminal;
    _renderMaterial.volumeStatus = mxcpp::CompileStatus::AbsentTerminal;
    _renderMaterial.displacementStatus = mxcpp::CompileStatus::AbsentTerminal;
    _renderMaterial.surfaceDiagnostic.clear();
    _renderMaterial.volumeDiagnostic.clear();
    _renderMaterial.surfaceVolumeCompatible = true;
    _renderMaterial.displacementGraph = nullptr;
    _renderMaterial.geomPropNames.clear();
    _renderMaterial.geomPropTokens.clear();

    VtValue networkMapValue;
    try {
        networkMapValue = sceneDelegate->GetMaterialResource(id);
    } catch (...) {
        TF_WARN("HdEmbreeMaterial: exception in GetMaterialResource for %s",
                id.GetText());
        *dirtyBits = HdMaterial::Clean;
        return;
    }

    if (networkMapValue.IsEmpty()) {
        *dirtyBits = HdMaterial::Clean;
        return;
    }

    HdMaterialNetwork2 network;
    bool haveNetwork = false;

    if (networkMapValue.IsHolding<HdMaterialNetwork2>()) {
        network = networkMapValue.UncheckedGet<HdMaterialNetwork2>();
        haveNetwork = true;
    } else if (networkMapValue.IsHolding<HdMaterialNetworkMap>()) {
        HdMaterialNetworkMap const& networkMap =
            networkMapValue.UncheckedGet<HdMaterialNetworkMap>();
        network = HdConvertToHdMaterialNetwork2(networkMap);
        haveNetwork = true;
    } else {
        TF_WARN("HdEmbreeMaterial: unsupported material resource type '%s' "
                "for %s", networkMapValue.GetTypeName().c_str(),
                id.GetText());
    }

    if (haveNetwork) {
        ty::RenderColorSpace renderColorSpace =
            ty::RenderColorSpace::LinearRec709;
        if (renderParam) {
            ty::MaterialEvalServices const* const services =
                static_cast<HdEmbreeRenderParam*>(renderParam)
                    ->GetMaterialEvalServices();
            if (services) {
                renderColorSpace = services->renderColorSpace;
            }
        }

        // Surface shading runs at ray hits, but Embree requests displacement
        // while committing subdivision geometry. Compile the terminals
        // independently: hit-time surface selection must never choose an
        // independent volume or commit-time displacement from a subset.
        const mxcpp::MaterialGraph mxcppGraph =
            ty::ConvertHdNetworkToMxcppGraph(network, renderColorSpace);
        _renderMaterial.geomPropNames =
            mxcpp::CollectGeomPropNames(mxcppGraph);
        _renderMaterial.geomPropTokens.reserve(
            _renderMaterial.geomPropNames.size());
        for (const std::string& name : _renderMaterial.geomPropNames) {
            _renderMaterial.geomPropTokens.emplace_back(name);
        }
        mxcpp::CompileResult surfaceResult =
            mxcpp::EvalGraph::Compile(
                mxcppGraph, "surface", _renderMaterial.geomPropNames,
                mxcpp::SurfaceCompileMode::SurfaceOnly);
        mxcpp::CompileResult volumeResult =
            mxcpp::EvalGraph::Compile(
                mxcppGraph, "volume", _renderMaterial.geomPropNames);
        _renderMaterial.surfaceStatus = surfaceResult.status;
        _renderMaterial.surfaceDiagnostic = surfaceResult.diagnostic;
        _renderMaterial.volumeStatus = volumeResult.status;
        _renderMaterial.volumeDiagnostic = volumeResult.diagnostic;
        if (volumeResult.status == mxcpp::CompileStatus::Valid) {
            _volumeGraph = std::move(volumeResult.graph);
        }
        // Separation must not silently enable previously rejected default
        // surface+volume combinations. Retain the combined compiler's support
        // check only when both independent terminals succeeded; invalid volume
        // deliberately leaves a valid mesh surface usable.
        if (surfaceResult.status == mxcpp::CompileStatus::Valid &&
            volumeResult.status == mxcpp::CompileStatus::Valid) {
            mxcpp::CompileResult const combined = mxcpp::EvalGraph::Compile(
                mxcppGraph, "surface", _renderMaterial.geomPropNames);
            _renderMaterial.surfaceVolumeCompatible =
                combined.status == mxcpp::CompileStatus::Valid;
            if (!_renderMaterial.surfaceVolumeCompatible) {
                TF_WARN("HdEmbreeMaterial %s: invalid combined surface/volume terminal: %s",
                        id.GetText(), combined.diagnostic.c_str());
            }
        }
        mxcpp::CompileResult displacementResult =
            mxcpp::EvalGraph::Compile(
                mxcppGraph, "displacement",
                _renderMaterial.geomPropNames);
        _renderMaterial.displacementStatus = displacementResult.status;
        if (surfaceResult.status == mxcpp::CompileStatus::Valid) {
            _surfaceGraph = std::move(surfaceResult.graph);
            if (!surfaceResult.diagnostic.empty()) {
                TF_WARN(
                    "HdEmbreeMaterial %s: recoverable surface authoring: %s",
                    id.GetText(), surfaceResult.diagnostic.c_str());
            }
        } else if (surfaceResult.status == mxcpp::CompileStatus::Invalid) {
            TF_WARN(
                "HdEmbreeMaterial %s: invalid surface terminal: %s",
                id.GetText(), surfaceResult.diagnostic.c_str());
        } else if (
            volumeResult.status == mxcpp::CompileStatus::AbsentTerminal &&
            displacementResult.status ==
            mxcpp::CompileStatus::AbsentTerminal) {
            TF_WARN(
                "HdEmbreeMaterial %s: invalid surface terminal: terminal is "
                "absent",
                id.GetText());
        }

        if (displacementResult.status == mxcpp::CompileStatus::Valid) {
            _displacementGraph = std::move(displacementResult.graph);
            if (!displacementResult.diagnostic.empty() &&
                displacementResult.diagnostic != surfaceResult.diagnostic) {
                TF_WARN(
                    "HdEmbreeMaterial %s: recoverable displacement "
                    "authoring: %s",
                    id.GetText(), displacementResult.diagnostic.c_str());
            }
        } else if (
            displacementResult.status == mxcpp::CompileStatus::Invalid) {
            TF_WARN(
                "HdEmbreeMaterial %s: invalid displacement terminal: %s",
                id.GetText(), displacementResult.diagnostic.c_str());
        }
    }

    // Mesh prototype contexts retain this material handle, so keep the
    // handle stable and replace only the graphs it points at.
    _renderMaterial.surfaceGraph = _surfaceGraph.get();
    _renderMaterial.volumeGraph = _volumeGraph.get();
    _renderMaterial.displacementGraph = _displacementGraph.get();
    *dirtyBits = HdMaterial::Clean;
}

void
HdEmbreeMaterial::Finalize(HdRenderParam *renderParam)
{
    // Render worker threads dereference this material (and its compiled
    // eval graph) through the stable renderer handle held in prototype contexts, so the
    // render must be stopped before the render index deletes this sprim.
    // Bumping the scene version guarantees the render pass restarts only
    // after the affected rprims have re-synced their material bindings.
    if (renderParam) {
        static_cast<HdEmbreeRenderParam*>(renderParam)
            ->NotifyMaterialChange();
    }
}

void
HdEmbreeMaterial::ResyncForRenderSettingsChange(HdRenderParam *renderParam)
{
    if (!_sceneDelegate) {
        return;
    }

    HdDirtyBits dirtyBits = HdMaterial::DirtyResource;
    Sync(_sceneDelegate, renderParam, &dirtyBits);
}

PXR_NAMESPACE_CLOSE_SCOPE
