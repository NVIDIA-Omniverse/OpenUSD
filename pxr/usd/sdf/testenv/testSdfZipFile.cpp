//
// Copyright 2021 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//

#include "pxr/pxr.h"

#include "pxr/usd/sdf/zipFile.h"
#include "pxr/usd/ar/asset.h"
#include "pxr/usd/ar/filesystemAsset.h"
#include "pxr/usd/ar/resolvedPath.h"
#include "pxr/base/tf/diagnosticLite.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

static void
TestIterators()
{
    SdfZipFile zipFile = SdfZipFile::Open("test_reader.usdz");
    TF_AXIOM(zipFile);

    // Test various operators.
    {
        SdfZipFile::Iterator i = zipFile.begin();
        TF_AXIOM(i != SdfZipFile::Iterator());

        SdfZipFile::Iterator j = i;
        TF_AXIOM(i == j);
        ++j;
        TF_AXIOM(i != j);
        i++;
        TF_AXIOM(i == j);

        SdfZipFile::Iterator k = std::move(i);
        TF_AXIOM(j == k);

        SdfZipFile::Iterator l(std::move(j));
        TF_AXIOM(k == l);
    }

    // Test iterating over files in zip archive.
    {
        SdfZipFile::Iterator i = zipFile.begin(), e = zipFile.end();
        TF_AXIOM(std::distance(i, e) == 4);

        TF_AXIOM(*i == "a.test"); // Test operator*
        TF_AXIOM(strcmp(i->c_str(), "a.test") == 0); // Test operator->
        TF_AXIOM(i == std::next(zipFile.begin(), 0));
        TF_AXIOM(i != std::next(zipFile.begin(), 1));
        TF_AXIOM(i != std::next(zipFile.begin(), 2));
        TF_AXIOM(i != std::next(zipFile.begin(), 3));
        TF_AXIOM(i != std::next(zipFile.begin(), 4));
        ++i;

        TF_AXIOM(*i == "b.png");
        TF_AXIOM(strcmp(i->c_str(), "b.png") == 0);
        TF_AXIOM(i != std::next(zipFile.begin(), 0));
        TF_AXIOM(i == std::next(zipFile.begin(), 1));
        TF_AXIOM(i != std::next(zipFile.begin(), 2));
        TF_AXIOM(i != std::next(zipFile.begin(), 3));
        TF_AXIOM(i != std::next(zipFile.begin(), 4));
        ++i;

        TF_AXIOM(*i == "sub/c.png");
        TF_AXIOM(strcmp(i->c_str(), "sub/c.png") == 0);
        TF_AXIOM(i != std::next(zipFile.begin(), 0));
        TF_AXIOM(i != std::next(zipFile.begin(), 1));
        TF_AXIOM(i == std::next(zipFile.begin(), 2));
        TF_AXIOM(i != std::next(zipFile.begin(), 3));
        TF_AXIOM(i != std::next(zipFile.begin(), 4));
        ++i;

        TF_AXIOM(*i == "sub/d.txt");
        TF_AXIOM(strcmp(i->c_str(), "sub/d.txt") == 0);
        TF_AXIOM(i != std::next(zipFile.begin(), 0));
        TF_AXIOM(i != std::next(zipFile.begin(), 1));
        TF_AXIOM(i != std::next(zipFile.begin(), 2));
        TF_AXIOM(i == std::next(zipFile.begin(), 3));
        TF_AXIOM(i != std::next(zipFile.begin(), 4));
        ++i;

        TF_AXIOM(i != std::next(zipFile.begin(), 0));
        TF_AXIOM(i != std::next(zipFile.begin(), 1));
        TF_AXIOM(i != std::next(zipFile.begin(), 2));
        TF_AXIOM(i != std::next(zipFile.begin(), 3));
        TF_AXIOM(i == std::next(zipFile.begin(), 4));
        TF_AXIOM(i == e);
    }
}

// An asset that provides neither a buffer nor a FILE*, only Read. Serves
// the first \p size bytes of \p source.
class _ReadOnlyAsset : public ArAsset
{
public:
    _ReadOnlyAsset(std::shared_ptr<ArAsset> source, size_t size)
        : _source(std::move(source)), _size(size)
    { }

    size_t GetSize() const override { return _size; }

    std::shared_ptr<const char> GetBuffer() const override { return nullptr; }

    size_t Read(void* buffer, size_t count, size_t offset) const override
    {
        if (offset >= _size) {
            return 0;
        }
        return _source->Read(buffer, std::min(count, _size - offset), offset);
    }

    std::pair<FILE*, size_t> GetFileUnsafe() const override
    {
        return std::make_pair(nullptr, 0);
    }

private:
    std::shared_ptr<ArAsset> _source;
    size_t _size;
};

static void
TestOpenWithoutBuffer()
{
    std::shared_ptr<ArAsset> fileAsset =
        ArFilesystemAsset::Open(ArResolvedPath("test_reader.usdz"));
    TF_AXIOM(fileAsset);

    const SdfZipFile expected = SdfZipFile::Open(fileAsset);
    TF_AXIOM(expected);
    TF_AXIOM(expected.HasBuffer());

    const SdfZipFile zipFile = SdfZipFile::Open(
        std::make_shared<_ReadOnlyAsset>(fileAsset, fileAsset->GetSize()));
    TF_AXIOM(zipFile);
    TF_AXIOM(!zipFile.HasBuffer());

    // The same files, info and contents as when read from a buffer.
    {
        SdfZipFile::Iterator i = zipFile.begin(), e = zipFile.end();
        SdfZipFile::Iterator j = expected.begin();
        for (; i != e; ++i, ++j) {
            TF_AXIOM(j != expected.end());
            TF_AXIOM(*i == *j);

            const SdfZipFile::FileInfo info = i.GetFileInfo();
            const SdfZipFile::FileInfo expectedInfo = j.GetFileInfo();
            TF_AXIOM(info.dataOffset == expectedInfo.dataOffset);
            TF_AXIOM(info.size == expectedInfo.size);
            TF_AXIOM(info.uncompressedSize == expectedInfo.uncompressedSize);
            TF_AXIOM(info.crc == expectedInfo.crc);
            TF_AXIOM(info.compressionMethod == expectedInfo.compressionMethod);

            const char* data = i.GetFile();
            TF_AXIOM(data);
            TF_AXIOM(memcmp(data, j.GetFile(), info.size) == 0);

            // The file is read once and then kept.
            TF_AXIOM(i.GetFile() == data);
        }
        TF_AXIOM(j == expected.end());
        TF_AXIOM(std::distance(zipFile.begin(), zipFile.end()) == 4);
    }

    // Copied iterators stay valid after the original moves on.
    {
        SdfZipFile::Iterator i = zipFile.begin();
        SdfZipFile::Iterator copy = i;
        ++i;
        TF_AXIOM(*copy == "a.test");
        TF_AXIOM(*i == "b.png");
    }

    // Find.
    {
        SdfZipFile::Iterator i = zipFile.Find("sub/c.png");
        TF_AXIOM(i != zipFile.end());
        TF_AXIOM(*i == "sub/c.png");
        TF_AXIOM(memcmp(i.GetFile(), expected.Find("sub/c.png").GetFile(),
                        i.GetFileInfo().size) == 0);
        TF_AXIOM(zipFile.Find("bogus") == zipFile.end());
    }

    // A truncated archive yields the files that are complete.
    {
        const size_t size = std::next(expected.begin(), 2).GetFileInfo()
            .dataOffset + 1;
        const SdfZipFile truncated = SdfZipFile::Open(
            std::make_shared<_ReadOnlyAsset>(fileAsset, size));
        TF_AXIOM(truncated);
        TF_AXIOM(std::distance(truncated.begin(), truncated.end()) == 2);
    }

    // An asset that is not a zip archive has no files.
    {
        std::shared_ptr<ArAsset> notZip =
            ArFilesystemAsset::Open(ArResolvedPath("src/a.test"));
        TF_AXIOM(notZip);
        const SdfZipFile zip = SdfZipFile::Open(
            std::make_shared<_ReadOnlyAsset>(notZip, notZip->GetSize()));
        TF_AXIOM(zip.begin() == zip.end());
    }
}

int main(int argc, char** argv)
{
    TestIterators();
    TestOpenWithoutBuffer();

    return 0;
}
