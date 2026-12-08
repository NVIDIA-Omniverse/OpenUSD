//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#include "pxr/pxr.h"
#include "pxr/usd/ar/asset.h"
#include "pxr/usd/ar/defineResolver.h"
#include "pxr/usd/ar/filesystemAsset.h"
#include "pxr/usd/ar/resolvedPath.h"
#include "pxr/usd/ar/resolver.h"
#include "pxr/usd/ar/writableAsset.h"
#include "pxr/base/tf/fileUtils.h"
#include "pxr/base/tf/pathUtils.h"
#include "pxr/base/tf/stringUtils.h"

#include <memory>
#include <string>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

// Test resolver for the "nobuffer:" URI scheme. "nobuffer:<path>" opens the
// file at <path> as an asset that provides neither a buffer nor a FILE*, so
// its contents can only be read via ArAsset::Read.

namespace
{

const std::string _scheme = "nobuffer:";

std::string
_StripScheme(const std::string& path)
{
    return TfStringStartsWith(path, _scheme) ?
        path.substr(_scheme.size()) : path;
}

class _ReadOnlyAsset : public ArAsset
{
public:
    explicit _ReadOnlyAsset(std::shared_ptr<ArAsset>&& source)
        : _source(std::move(source))
    { }

    size_t GetSize() const override
    {
        return _source->GetSize();
    }

    std::shared_ptr<const char> GetBuffer() const override
    {
        return nullptr;
    }

    size_t Read(void* buffer, size_t count, size_t offset) const override
    {
        return _source->Read(buffer, count, offset);
    }

    std::pair<FILE*, size_t> GetFileUnsafe() const override
    {
        return std::make_pair(nullptr, 0);
    }

private:
    std::shared_ptr<ArAsset> _source;
};

} // end anonymous namespace

class Sdf_TestNoBufferResolver : public ArResolver
{
protected:
    std::string _CreateIdentifier(
        const std::string& assetPath,
        const ArResolvedPath& anchorAssetPath) const override
    {
        if (TfStringStartsWith(assetPath, _scheme) || anchorAssetPath.empty()) {
            return assetPath;
        }
        // Anchor relative paths to the anchor's directory, keeping the
        // scheme.
        const std::string anchorDir =
            TfGetPathName(_StripScheme(anchorAssetPath));
        return _scheme + TfStringCatPaths(anchorDir, assetPath);
    }

    std::string _CreateIdentifierForNewAsset(
        const std::string& assetPath,
        const ArResolvedPath& anchorAssetPath) const override
    {
        return _CreateIdentifier(assetPath, anchorAssetPath);
    }

    ArResolvedPath _Resolve(const std::string& assetPath) const override
    {
        return TfIsFile(_StripScheme(assetPath)) ?
            ArResolvedPath(assetPath) : ArResolvedPath();
    }

    ArResolvedPath _ResolveForNewAsset(
        const std::string& assetPath) const override
    {
        return ArResolvedPath(assetPath);
    }

    std::shared_ptr<ArAsset> _OpenAsset(
        const ArResolvedPath& resolvedPath) const override
    {
        std::shared_ptr<ArAsset> source = ArFilesystemAsset::Open(
            ArResolvedPath(_StripScheme(resolvedPath)));
        if (!source) {
            return nullptr;
        }
        return std::make_shared<_ReadOnlyAsset>(std::move(source));
    }

    std::shared_ptr<ArWritableAsset> _OpenAssetForWrite(
        const ArResolvedPath& resolvedPath,
        WriteMode writeMode) const override
    {
        return nullptr;
    }
};

PXR_NAMESPACE_OPEN_SCOPE

AR_DEFINE_RESOLVER(Sdf_TestNoBufferResolver, ArResolver);

PXR_NAMESPACE_CLOSE_SCOPE
