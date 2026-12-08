//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//

#include "pxr/pxr.h"

#include "pxr/usd/ar/asset.h"
#include "pxr/usd/ar/resolvedPath.h"
#include "pxr/usd/ar/resolver.h"
#include "pxr/usd/sdf/layer.h"

#include "pxr/base/arch/fileSystem.h"
#include "pxr/base/arch/systemInfo.h"
#include "pxr/base/plug/plugin.h"
#include "pxr/base/plug/registry.h"
#include "pxr/base/tf/diagnostic.h"
#include "pxr/base/tf/pathUtils.h"
#include "pxr/base/tf/stringUtils.h"

#include <algorithm>
#include <iostream>
#include <memory>
#include <string>

PXR_NAMESPACE_USING_DIRECTIVE;

// Test reading .usdz files through assets that provide neither a buffer nor
// a FILE*. See TestSdfNoBufferResolver for the "nobuffer:" scheme.

static void
SetupPlugins()
{
    ArSetPreferredResolver("ArDefaultResolver");

    // The build system installs the plugin to the SdfPlugins subdirectory
    // next to this test.
    const std::string pluginPath =
        TfStringCatPaths(
            TfGetPathName(ArchGetExecutablePath()),
            "SdfPlugins/lib/TestSdfNoBufferResolver*/Resources/") + "/";

    PlugPluginPtrVector plugins =
        PlugRegistry::GetInstance().RegisterPlugins(pluginPath);
    TF_AXIOM(plugins.size() == 1);
    TF_AXIOM(plugins[0]->GetName() == "TestSdfNoBufferResolver");
}

// Files inside a .usdz package opened through an asset without a buffer
// must serve the same bytes as the source files through Read and GetBuffer.
static void
TestOpenAsset()
{
    std::cout << "TestOpenAsset..." << std::endl;

    ArResolver& resolver = ArGetResolver();

    // The package asset itself has no buffer or FILE*.
    {
        std::shared_ptr<ArAsset> package =
            resolver.OpenAsset(ArResolvedPath("nobuffer:test.usdz"));
        TF_AXIOM(package);
        TF_AXIOM(!package->GetBuffer());
        TF_AXIOM(!package->GetFileUnsafe().first);
    }

    // Opening a nonexistent file within a package fails cleanly.
    TF_AXIOM(!resolver.OpenAsset(
        ArResolvedPath("nobuffer:test.usdz[bogus.file]")));

    auto testAsset = [&resolver](
        const std::string& packageRelativePath,
        const std::string& srcFilePath,
        size_t expectedSize) {

        std::cout << "  - " << packageRelativePath << std::endl;

        std::shared_ptr<ArAsset> asset =
            resolver.OpenAsset(ArResolvedPath(packageRelativePath));
        TF_AXIOM(asset);
        TF_AXIOM(asset->GetSize() == expectedSize);

        ArchConstFileMapping srcFile = ArchMapFileReadOnly(srcFilePath);
        TF_AXIOM(srcFile);
        TF_AXIOM(ArchGetFileMappingLength(srcFile) == expectedSize);

        // Whole-file and partial reads go through the package asset.
        std::unique_ptr<char[]> arr(new char[expectedSize]);
        TF_AXIOM(asset->Read(arr.get(), expectedSize, 0) == expectedSize);
        TF_AXIOM(std::equal(arr.get(), arr.get() + expectedSize,
                            srcFile.get()));

        const size_t offset = 100;
        const size_t numToRead = expectedSize - offset;
        TF_AXIOM(asset->Read(arr.get(), numToRead, offset) == numToRead);
        TF_AXIOM(std::equal(arr.get(), arr.get() + numToRead,
                            srcFile.get() + offset));

        // Reads past the end of the file fail.
        TF_AXIOM(asset->Read(arr.get(), 2, expectedSize - 1) == 0);

        // A buffer is still available for the file itself. Asking twice
        // returns the same bytes.
        std::shared_ptr<const char> buffer = asset->GetBuffer();
        TF_AXIOM(buffer);
        TF_AXIOM(std::equal(buffer.get(), buffer.get() + expectedSize,
                            srcFile.get()));
        std::shared_ptr<const char> buffer2 = asset->GetBuffer();
        TF_AXIOM(buffer2.get() == buffer.get());

        // There is no underlying FILE* to forward.
        TF_AXIOM(!asset->GetFileUnsafe().first);
    };

    testAsset("nobuffer:test.usdz[file_1.usdc]", "src/file_1.usdc", 683);
    testAsset("nobuffer:test.usdz[file_2.usdc]", "src/file_2.usdc", 625);
    testAsset("nobuffer:test.usdz[subdir/file_3.usdc]",
              "src/subdir/file_3.usdc", 644);
    testAsset("nobuffer:test.usdz[nested.usdz]", "src/nested.usdz", 2478);
    testAsset("nobuffer:test.usdz[nested.usdz[file_1.usdc]]",
              "src/file_1.usdc", 683);
    testAsset("nobuffer:test.usdz[nested.usdz[file_2.usdc]]",
              "src/file_2.usdc", 625);
    testAsset("nobuffer:test.usdz[nested.usdz[subdir/file_3.usdc]]",
              "src/subdir/file_3.usdc", 644);
}

// A .usdz layer opened through an asset without a buffer has the same
// contents as the same layer opened from the file system.
static void
TestOpenLayer()
{
    std::cout << "TestOpenLayer..." << std::endl;

    SdfLayerRefPtr expected = SdfLayer::FindOrOpen("test.usdz");
    TF_AXIOM(expected);
    SdfLayerRefPtr layer = SdfLayer::FindOrOpen("nobuffer:test.usdz");
    TF_AXIOM(layer);

    std::string expectedText, text;
    TF_AXIOM(expected->ExportToString(&expectedText));
    TF_AXIOM(layer->ExportToString(&text));
    TF_AXIOM(!text.empty());
    TF_AXIOM(text == expectedText);

    // A layer inside a nested package.
    SdfLayerRefPtr nested =
        SdfLayer::FindOrOpen("nobuffer:test.usdz[nested.usdz]");
    SdfLayerRefPtr expectedNested =
        SdfLayer::FindOrOpen("test.usdz[nested.usdz]");
    TF_AXIOM(nested && expectedNested);
    TF_AXIOM(nested->ExportToString(&text));
    TF_AXIOM(expectedNested->ExportToString(&expectedText));
    TF_AXIOM(text == expectedText);
}

int main(int argc, char** argv)
{
    SetupPlugins();
    TestOpenAsset();
    TestOpenLayer();

    std::cout << "Passed!" << std::endl;

    return EXIT_SUCCESS;
}
