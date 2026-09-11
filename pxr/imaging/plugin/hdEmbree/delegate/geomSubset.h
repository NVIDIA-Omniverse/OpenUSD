//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license/.
//
#ifndef PXR_IMAGING_PLUGIN_HD_EMBREE_GEOM_SUBSET_H
#define PXR_IMAGING_PLUGIN_HD_EMBREE_GEOM_SUBSET_H

#include <renderer/materials/material.h>

#include "pxr/imaging/hd/geomSubset.h"
#include "pxr/pxr.h"

#include <cstddef>
#include <string>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE

/// Value-only assignment snapshot. Slot zero is always the geometry binding;
/// subset paths share other slots, even when a path equals the geometry path.
/// Keeping those roles distinct prevents a volume-only subset from becoming
/// the default material's synthesized volume boundary.
struct HdEmbreeGeomSubsetAssignment
{
    SdfPathVector materialPaths;
    std::vector<ty::MaterialBindingIndex> faceBindings;
    std::vector<ty::MaterialBindingIndex> subsetBindings;
    std::string diagnostic;
};

/// Keep the first nonempty material ID in Hydra input order. Reject invalid
/// face indices before any table access; empty indices/IDs do not claim faces.
/// Returns a complete snapshot and diagnostic text without accessing a render
/// index or emitting warnings. Empty faceBindings selects the default for all.
HdEmbreeGeomSubsetAssignment HdEmbreeAssignGeomSubsets(
    size_t faceCount, SdfPath const& defaultMaterial, HdGeomSubsets const& subsets);

PXR_NAMESPACE_CLOSE_SCOPE

#endif
