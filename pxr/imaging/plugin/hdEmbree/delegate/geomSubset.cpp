//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license/.
//
#include "geomSubset.h"

#include <limits>
#include <sstream>
#include <unordered_map>

PXR_NAMESPACE_OPEN_SCOPE

HdEmbreeGeomSubsetAssignment
HdEmbreeAssignGeomSubsets(
    size_t faceCount, SdfPath const& defaultMaterial, HdGeomSubsets const& subsets)
{
    HdEmbreeGeomSubsetAssignment result;
    result.materialPaths.push_back(defaultMaterial);
    result.subsetBindings.resize(subsets.size(), 0);
    std::unordered_map<SdfPath, ty::MaterialBindingIndex, SdfPath::Hash> paths;
    std::vector<size_t> owners;
    std::ostringstream diagnostic;
    for (size_t i = 0; i < subsets.size(); ++i) {
        HdGeomSubset const& subset = subsets[i];
        if (subset.type != HdGeomSubset::TypeFaceSet) {
            continue;
        }
        for (int face : subset.indices) {
            // Even an empty material ID retains invalid-index diagnostics.
            if (face < 0 || static_cast<size_t>(face) >= faceCount) {
                diagnostic << "subset " << subset.id << " invalid face " << face
                           << " (face count " << faceCount << "); ";
                continue;
            }
            if (subset.materialId.IsEmpty()) {
                continue;
            }
            if (result.faceBindings.empty()) {
                result.faceBindings.resize(faceCount, 0);
                owners.resize(faceCount, 0);
            }
            if (result.faceBindings[face] != 0) {
                diagnostic << "face " << face << " keeps subset "
                           << subsets[owners[face]].id << ", ignores duplicate in "
                           << subset.id << "; ";
                continue;
            }
            ty::MaterialBindingIndex& binding = result.subsetBindings[i];
            if (binding == 0) {
                const auto found = paths.find(subset.materialId);
                if (found != paths.end()) {
                    binding = found->second;
                } else {
                    if (result.materialPaths.size() >=
                        std::numeric_limits<ty::MaterialBindingIndex>::max()) {
                        diagnostic << "too many subset materials; ";
                        continue;
                    }
                    binding = static_cast<ty::MaterialBindingIndex>(
                        result.materialPaths.size());
                    paths.emplace(subset.materialId, binding);
                    result.materialPaths.push_back(subset.materialId);
                }
            }
            result.faceBindings[face] = binding;
            owners[face] = i;
        }
    }
    result.diagnostic = diagnostic.str();
    return result;
}

PXR_NAMESPACE_CLOSE_SCOPE
