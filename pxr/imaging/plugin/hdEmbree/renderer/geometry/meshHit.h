//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license/.
//
#ifndef PXR_IMAGING_PLUGIN_HD_EMBREE_MESH_HIT_H
#define PXR_IMAGING_PLUGIN_HD_EMBREE_MESH_HIT_H

#include "context.h"

#include "pxr/imaging/hd/meshUtil.h"
#include "pxr/pxr.h"

#include <cstddef>
#include <limits>

PXR_NAMESPACE_OPEN_SCOPE
namespace ty {

/// Decode a triangle's coarse-face parameter, or a native subdivision face.
/// Geometry kind selects the numbering contract, even with stale/empty
/// parameters. Reject curves and invalid array/domain access without changing
/// outFaceId. Native subdivision retains holes in the authored face domain.
/// Material selection, uniform sampling and elementId share this decoder.
inline bool DecodeMeshFaceId(
    GeometryKind kind, VtIntArray const& primitiveParams, size_t faceCount,
    unsigned int primitiveId, int* outFaceId)
{
    if (!outFaceId) {
        return false;
    }
    int faceId = 0;
    switch (kind) {
    case GeometryKind::triangleMesh:
        if (primitiveId >= primitiveParams.size() ||
            primitiveParams[primitiveId] < 0) {
            return false;
        }
        faceId = HdMeshUtil::DecodeFaceIndexFromCoarseFaceParam(
            primitiveParams[primitiveId]);
        break;
    case GeometryKind::subdivisionMesh:
        if (primitiveId > static_cast<unsigned int>(std::numeric_limits<int>::max())) {
            return false;
        }
        faceId = static_cast<int>(primitiveId);
        break;
    default:
        return false;
    }
    if (faceId < 0 || static_cast<size_t>(faceId) >= faceCount) {
        return false;
    }
    *outFaceId = faceId;
    return true;
}

} // namespace ty
PXR_NAMESPACE_CLOSE_SCOPE

#endif
