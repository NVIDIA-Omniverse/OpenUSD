//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license/.
//
#ifndef PXR_IMAGING_PLUGIN_HD_EMBREE_MESH_HIT_H
#define PXR_IMAGING_PLUGIN_HD_EMBREE_MESH_HIT_H

#include "pxr/imaging/hd/meshUtil.h"
#include "pxr/pxr.h"

#include <cstddef>
#include <limits>

PXR_NAMESPACE_OPEN_SCOPE
namespace ty {

/// Decode a triangle's coarse-face parameter, or a native subdivision face.
/// Empty parameters mean native face numbering. Validate both array access
/// and the authored domain; leave outFaceId untouched on invalid input.
/// Material selection, uniform sampling and elementId share this decoder.
inline bool DecodeMeshFaceId(
    VtIntArray const& primitiveParams, size_t faceCount,
    unsigned int primitiveId, int* outFaceId)
{
    if (!outFaceId) {
        return false;
    }
    int faceId = 0;
    if (!primitiveParams.empty()) {
        if (primitiveId >= primitiveParams.size() ||
            primitiveParams[primitiveId] < 0) {
            return false;
        }
        faceId = HdMeshUtil::DecodeFaceIndexFromCoarseFaceParam(
            primitiveParams[primitiveId]);
    } else {
        if (primitiveId > static_cast<unsigned int>(std::numeric_limits<int>::max())) {
            return false;
        }
        faceId = static_cast<int>(primitiveId);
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
