Advanced Build Configuration
============================

## Table of Contents
- [Building With Build Script](#building-with-build-script)
- [Building With CMake](#building-with-cmake)
- [Optional Components](#optional-components)
- [Imaging Plugins](#imaging-plugins)
- [Third Party Plugins](#third-party-plugins)
- [Tests](#tests)
- [Other Build Options](#other-build-options)
- [USD Developer Options](#usd-developer-options)
- [Optimization Options](#optimization-options)
- [Linker Options](#linker-options)
- [Build Issues FAQ](#build-issues-faq)

## Building With Build Script

The simplest way to build USD is to run the supplied `build_usd.py`
script. This script will download required dependencies and build 
and install them along with USD in a given directory. 

See instructions and examples in [README.md](README.md#getting-and-building-the-code).

## Building With CMake

Users may specify libraries to build USD against and other build options by
passing arguments when running cmake. Documentation for these arguments
are below.

Some examples:

#### On Linux

```bash
cmake                                       \
-DTBB_ROOT_DIR=/path/to/tbb                 \
-DOPENSUBDIV_ROOT_DIR=/path/to/opensubdiv   \
/path/to/USD/source

cmake --build . --target install -- -j <NUM_CORES>
```

#### On macOS

The following will generate an Xcode project that can be used to build USD.

```bash
cmake                                       \
-G "Xcode"                                  \
-DTBB_ROOT_DIR=/path/to/tbb                 \
-DOPENSUBDIV_ROOT_DIR=/path/to/opensubdiv   \
/path/to/USD/source

cmake --build . --target install -- -j <NUM_CORES>
```

#### On Windows

The following will generate a Visual Studio 2017 solution that can be used to
build USD.

```cmd.exe
"C:\Program Files\CMake\bin\cmake.exe"      ^
-G "Visual Studio 15 2017 Win64"            ^
-DTBB_ROOT_DIR=C:\path\to\tbb               ^
-DOPENSUBDIV_ROOT_DIR=C:\path\to\opensubdiv ^
\path\to\USD\source

cmake --build . --target install -- /m:%NUMBER_OF_PROCESSORS%
```

For other versions of Visual Studio, use the following cmake arguments:

- For VS2019: `-G "Visual Studio 16 2019" -A x64`
- For VS2022: `-G "Visual Studio 17 2022" -A x64`

For more information on Visual Studio generators for cmake, see 
[Visual Studio Generators](https://cmake.org/cmake/help/latest/manual/cmake-generators.7.html#visual-studio-generators).


#### WebAssembly

To produce a Wasm build, you will first need to
[download and install the Emscripten Compiler Toolchain](https://emscripten.org/docs/getting_started/downloads.html).

USD requires oneTBB, which can be built for 32 and 64 bit wasm out of the box.
Begin by [Downloading](https://github.com/oneapi-src/oneTBB/archive/refs/tags/v2021.12.0.zip),
building for Wasm, and installing the library.

Next build USD:
```bash
emcmake cmake \
    -DCMAKE_INSTALL_PREFIX="/path/to/build/openusd_wasm" \
    -DCMAKE_PREFIX_PATH="/path/to/build/openusd_wasm" \
    -DPXR_BUILD_TESTS=ON \
    -DPXR_BUILD_EXAMPLES=OFF \
    -DPXR_BUILD_IMAGING=OFF \
    -DCMAKE_FIND_ROOT_PATH="/path/to/build/tbb_wasm" \
    -DBUILD_SHARED_LIBS=OFF \
    -DCMAKE_CXX_FLAGS="-pthread --use-port=zlib" \
    -DCMAKE_C_FLAGS="-pthread --use-port=zlib" \
    -DCMAKE_EXE_LINKER_FLAGS="-pthread" \
    "/path/to/src/OpenUSD"

emmake cmake --build . --config Release --target install -j 8
```

By default, 32 bit Wasm is built.  To produce 64 bit output, ensure that
`-sMEMORY64=1` is appended to `CMAKE_C_FLAGS` above. Additionally, ensure that
you have built a Wasm64 version of oneTBB as well.

When performing a Wasm build, resource files will be embedded in the resulting
binary as part of the linking process.  These files, which consist of the
`plugInfo.json` files required for the usd library to correctly load types
and schemas are placed under `/usd` in the virtual file system.

## Optional Components

USD contains several optional components that are enabled by default
but may be disabled when invoking cmake. Disabling these components
removes the need for their dependencies when building USD.

##### Python

Some optional USD components use Python:
- [The USD Toolset](https://graphics.pixar.com/usd/docs/USD-Toolset.html)
- [Third Party Plugins](https://graphics.pixar.com/usd/docs/USD-3rd-Party-Plugins.html)
- Python language bindings for the USD C++ API
- Unit tests using Python

Python-enabled builds require Python 3.11 or newer. See
[VERSIONS.md](VERSIONS.md) for Python requirements and dependency version information.

Support for Python can optionally be disabled by specifying the cmake flag
`PXR_ENABLE_PYTHON_SUPPORT=FALSE`.

##### OpenGL

Support for OpenGL can optionally be disabled by specifying the cmake flag
`PXR_ENABLE_GL_SUPPORT=FALSE`.  This will skip components and libraries
that depend on GL, including:
- usdview
- Hydra GL imaging

##### Metal

Building USD with Metal enabled requires macOS Mojave (10.14) or newer.
Support for Metal can optionally be disabled by specifying the cmake flag
`PXR_ENABLE_METAL_SUPPORT=FALSE`.  This will skip components and libraries
that depend on Metal, including:
- Hydra imaging

##### Vulkan

Vulkan support for USD is currently experimental and disabled by default.

Building USD with Vulkan enabled requires the Vulkan SDK and glslang to
be installed. If you wish to build a debug build on Windows, please make sure 
you have the optional component "Shader Toolchain Debug Symbols" installed as 
part of the Vulkan SDK.

The VULKAN_SDK environment variable must point to the location of the SDK. The 
glslang compiler headers must be locatable during the build process.

Support for Vulkan can optionally be enabled by specifying the cmake flag
`PXR_ENABLE_VULKAN_SUPPORT=TRUE`.

##### MaterialX

Enable [MaterialX](https://github.com/materialx/materialx) support in the 
build by specifying the cmake flag `PXR_ENABLE_MATERIALX_SUPPORT=TRUE` when
invoking cmake. Note that MaterialX with shared library support is required.

When building via build_usd.py, MaterialX support is enabled by default. The
default can be overriden using the --materialx and --no-materialx flags.

The additional dependencies that must be supplied when invoking cmake are:

| Dependency Name    | Description                                                 |
| ------------------ |-----------------------------------------------------------  |
| MaterialX_DIR      | Path to the CMake package config of a MaterialX SDK install.|

See [3rd Party Library and Application Versions](VERSIONS.md) for version information.

##### OSL (OpenShadingLanguage)

Support for OSL is disabled by default, and can optionally be enabled by
specifying the cmake flag `PXR_ENABLE_OSL_SUPPORT=TRUE`.  This will
enable components and libraries that depend on OSL.

Enabling OSL suport allows the Shader Definition Registry (sdr) to
parse metadata from OSL shaders.

##### Documentation

Doxygen documentation can optionally be generated by specifying the cmake flag
`PXR_BUILD_DOCUMENTATION=TRUE`.

There are two documentation sub-components, controlled by setting
`PXR_BUILD_HTML_DOCUMENTATION` and `PXR_BUILD_PYTHON_DOCUMENTATION`. See the
sections below for descriptions of precisely what they control.  Neither sub-
component will have any effect if `PXR_BUILD_DOCUMENTATION` is not `TRUE`.

The additional dependencies that must be supplied for enabling documentation
generation are:

| Dependency Name    | Description                             |
| ------------------ |---------------------------------------  |
| DOXYGEN_EXECUTABLE | The location of Doxygen                 |

See [3rd Party Library and Application Versions](VERSIONS.md) for version
information, including supported Doxygen versions.

##### HTML Documentation

If `PXR_BUILD_HTML_DOCUMENTATION` evaluates `TRUE` then building of the HTML
documentation is enabled.  This includes USD overview and general concepts, and
the C++ API documentation.  It defaults to `TRUE`, and so is built by default
when `PXR_BUILD_DOCUMENTATION` is also enabled (but has no effect if
`PXR_BUILD_DOCUMENTATION` is not set.)

The additional dependencies that must be supplied for enabling HTML
documentation generation are:

| Dependency Name    | Description                             |
| ------------------ |---------------------------------------  |
| DOT_EXECUTABLE     | The location of Dot(from GraphViz).     |

See [3rd Party Library and Application Versions](VERSIONS.md) for version
information, including supported GraphViz versions.

##### Python Documentation

Python docstrings for Python entities can be generated by specifying the cmake
flag `PXR_BUILD_PYTHON_DOCUMENTATION`. This process requires that Python support
(`PXR_ENABLE_PYTHON_SUPPORT`) and documentation (`PXR_BUILD_DOCUMENTATION`) are
enabled. It defaults to `FALSE`.

This process uses the scripts in the docs/python subdirectory. Relevant
documentation from generated doxygen XML data is extracted and matched with
associated Python classes, functions, and properties in the built Python 
modules. A `__DOC.py` file is generated and installed in each of the directories 
of the installed Python modules. The `__DOC.py` file adds the docstrings to the 
Python entities when the module is loaded.

##### Imaging

This component contains Hydra, a high-performance graphics rendering engine.

Disable this component by specifying the cmake flag `PXR_BUILD_IMAGING=FALSE` when
invoking cmake. Disabling this component will also disable the [USD Imaging](#usd-imaging)
component and any [Imaging Plugins](#imaging-plugins).

##### USD Imaging

This component provides the USD imaging delegates for Hydra, as well as
usdview, a standalone native viewer for USD files.

Disable this component by specifying the cmake flag `PXR_BUILD_USD_IMAGING=FALSE` when
invoking cmake. usdview may also be disabled independently by specifying the cmake flag 
`PXR_BUILD_USDVIEW=FALSE`.

##### Command-line Tools

USD by default builds several helpful command-line tools for validating and 
manipulating USD files. For more information on the tools, see [USD Toolset](https://graphics.pixar.com/usd/release/toolset.html).

Disable building the command-line tools by specifying the cmake flag 
`PXR_BUILD_USD_TOOLS=FALSE` when invoking cmake. 

##### Examples

USD by default builds several example projects that demonstrate how to develop
various extensions and plugins.

Disable building the examples by specifying the cmake flag 
`PXR_BUILD_EXAMPLES=FALSE` when invoking cmake. 

##### Tutorials

USD by default builds USD and Python files used for the [USD Tutorials](https://graphics.pixar.com/usd/release/tut_usd_tutorials.html).

Disable building the tutorial support files by specifying the cmake flag 
`PXR_BUILD_TUTORIALS=FALSE` when invoking cmake. 

## Imaging Plugins

Hydra's rendering functionality can be extended with these optional plugins.

##### Ptex

Support for Ptex is disabled by default and can be enabled by specifying the 
cmake flag `PXR_ENABLE_PTEX_SUPPORT=TRUE`.

##### OpenImageIO 

This plugin can optionally be enabled by specifying the cmake flag
`PXR_BUILD_OPENIMAGEIO_PLUGIN=TRUE`. When enabled, OpenImageIO provides
broader support for reading and writing different image formats as textures. 
If OpenImageIO is disabled, imaging by default supports the image formats bmp, 
jpg, png, tga, and hdr. With OpenImageIO enabled, support extends to exr, tif, 
zfile, and tx file formats, which allows for the use of more advanced features
like subimages and mipmaps.

##### OpenColorIO 

This plugin can optionally be enabled by specifying the cmake flag
`PXR_BUILD_OPENCOLORIO_PLUGIN=TRUE`. When enabled, OpenColorIO provides
color management for Hydra viewports. 

##### Embree Rendering

This component contains an example rendering backend for Hydra and usdview, 
based on the embree raycasting library. Enable the plugin in the build by 
specifying the cmake flag `PXR_BUILD_EMBREE_PLUGIN=TRUE` when invoking
cmake.

The additional dependencies that must be supplied when invoking cmake are:

| Dependency Name       | Description                                 |
| --------------        | -----------------------------------         |
| EMBREE_LOCATION       | The root path to an embree library install. |

See [3rd Party Library and Application Versions](VERSIONS.md) for version information.

##### RenderMan Rendering

This plugin uses Pixar's RenderMan as a rendering backend for Hydra and 
usdview. Enable the plugin in the build by specifying the cmake flag 
`PXR_BUILD_PRMAN_PLUGIN=TRUE` when invoking cmake.

The additional dependencies that must be supplied when invoking cmake are:

| Dependency Name       | Description                                 |
| --------------        | -----------------------------------         |
| RENDERMAN_LOCATION    | The root path to an RenderMan install.      |

See [3rd Party Library and Application Versions](VERSIONS.md) for version information.

More documentation is available [here](http://openusd.org/docs/RenderMan-USD-Imaging-Plugin.html).

## Third Party Plugins

USD provides several plugins for integration with third-party software packages. 
There is additional documentation on each plugin
[here](http://openusd.org/docs/USD-3rd-Party-Plugins.html).
These plugins are not built by default and must be enabled via the instructions below.

The USD Maya plugins can be found in the Autodesk-supported repo available
[here](https://github.com/Autodesk/maya-usd).

The USD Katana plugins can be found in the Foundry-supported repo available
[here](https://github.com/TheFoundryVisionmongers/KatanaUsdPlugins).

##### Alembic Plugin

Enable the [Alembic](https://github.com/alembic/alembic) plugin in the build
by specifying the cmake flag `PXR_BUILD_ALEMBIC_PLUGIN=TRUE` when invoking cmake.

The additional dependencies that must be supplied when invoking cmake are:

| Dependency Name                   | Description                                       |
| ----------------------------------|-------------------------------------------------- |
| ALEMBIC_DIR                       | The location of [Alembic](https://https://github.com/alembic/alembic)   | 
| OPENEXR_LOCATION                  | The location of [OpenEXR](http://www.openexr.com) |
| Imath_DIR (If not using OpenEXR)  | Path to the CMake package config of a Imath SDK install. (With OpenEXR 3+, Imath can be used explicitly instead of OpenEXR.)|

Either OpenEXR or Imath is required depending on which library is used by the
Alembic library specified in ALEMBIC_DIR.

See [3rd Party Library and Application Versions](VERSIONS.md) for version information.

Support for Alembic files using the HDF5 backend can be enabled by specifying
the cmake flag `PXR_ENABLE_HDF5_SUPPORT=TRUE`. HDF5 support requires the
following dependencies:

| Dependency Name    | Description     |
| ------------------ |---------------- |
| HDF5_LOCATION      | The location of [HDF5](https://www.hdfgroup.org/HDF5/) |

For further information see the documentation on the Alembic plugin [here](http://openusd.org/docs/Alembic-USD-Plugin.html).

##### Draco Plugin

Enable the [Draco](https://github.com/google/draco) plugin in the build by specifying the cmake flag `PXR_BUILD_DRACO_PLUGIN=TRUE`
when invoking cmake. This plugin is compatible with Draco 1.3.4. The additional dependencies that must be supplied when invoking cmake are:

| Dependency Name    | Description                              | Version |
| ------------------ |----------------------------------------  | ------- |
| DRACO_ROOT         | The root path to a Draco SDK install.    | 1.3.4   |

## Tests

Tests are built by default but can be disabled by specifying the cmake flag 
`PXR_BUILD_TESTS=FALSE` when invoking cmake.

##### Running Tests
Run tests by invoking ctest from the build directory, which is typically the 
directory in which cmake was originally invoked. For example, to run all tests 
in a release build with verbose output:

```bash
ctest -C Release -V
```

The "-R" argument may be used to specify a regular expression matching the names 
of tests to be run. For example, to run all tests in a release build matching 
"testUsdShade" with verbose output:

```bash
ctest -C Release -R testUsdShade -V
```

See the [ctest documentation](https://cmake.org/cmake/help/latest/manual/ctest.1.html) for more options.

##### Test Run Directories

Each test is run out of an automatically-created temporary directory containing any additional files required by the test. Set the cmake
option `PXR_TEST_RUN_TEMP_DIR_PREFIX` to prepend a prefix string to the name of these directories. For example, setting this option to
"foo-" will create test run directories named "foo-<test dir>"

##### Diagnosing Failed Tests

In order to aid with diagnosing of failing tests, test generated files for failing test are explicitly put in the following directories, where
<ctest_run_timestamp> (formatted as "%Y-%m-%dT%H.%M.%S") represents the timestamp when ctest was run for the failing test.
```
${CMAKE_BINARY_DIR}/Testing/Failed-Diffs/<ctest_run_timestamp>/${TEST_NAME}/${filename}.result.${ext}
${CMAKE_BINARY_DIR}/Testing/Failed-Diffs/<ctest_run_timestamp>/${TEST_NAME}/${filename}.baseline.${ext}
```

## Other Build Options

##### Custom Task Management System

USD uses task-based parallelism to improve scalability and performance. This foundation for this is located in the
"work" library in pxr/base/work. By default, this library is implemented using the Intel TBB or oneAPI oneTBB
library.

Users may substitute their own task management system by providing a custom implementation for the work library.
To do so, set the cmake variable `PXR_WORK_IMPL` to the name of the CMake package providing the custom implementation.
USD must be able to locate a package with that name via a call to `find_package(${PXR_WORK_IMPL}` CONFIG)`, which
may require specifying additional CMake variables. The package must provide a library target named
`${PXR_WORK_IMPL}::${PXR_WORK_IMPL}` that specifies interface definitions (include directories, shared libraries,
etc.) needed to use that library. The library must implement the required functions and classes and have a header
named `impl.h` that supplies their declarations (either directly or in header files included in `impl.h`). This
header must be able to be included via `#include <${PXR_WORK_IMPL}/impl.h>`.

For example, a custom work implementation named `workExample` must provide a `workExampleConfig.cmake` file
specifying a library target named `workExample::workExample`. This library must at minimum provide an `impl.h`
header with the required implementations and set up interface include directories so that the header can
be located via an include statement like `#include <workExample/impl.h>`.

##### Plugin Metadata Location

Each library in the USD core generally has an associated file named 'plugInfo.json' that contains metadata about that library,
such as the schema types provided by that library. These files are consumed by USD's internal plugin system to lazily load
libraries when needed.

The plugin system requires knowledge of where these metadata files are located. The cmake build will ensure this is set up
properly based on the install location of the build. However, if you plan to relocate these files to a new location after
the build, you must inform the build by setting the cmake variable `PXR_INSTALL_LOCATION` to the intended final
directory where these files will be located. This variable may be a ':'-delimited list of paths.

Another way USD is locating plugins is the `PXR_PLUGINPATH_NAME` environment variable. This variable
may be a list of paths. If you do not want your USD build to use this default variable name, you can override the name
of the environment variable using the following CMake option:

```
-DPXR_OVERRIDE_PLUGINPATH_NAME=CUSTOM_USD_PLUGINPATHS
```

By doing this, USD will check the `CUSTOM_USD_PLUGINPATHS` environment variable for paths, instead of the default
`PXR_PLUGINPATH_NAME` one.

The values specified in `PXR_PLUGINPATH_NAME` or `PXR_INSTALL_LOCATION`
have the following characteristics:

- Values may contain any number of paths.

- Paths ending with slash ('/') have 'plugInfo.json' appended automatically.

- '*' may be used anywhere to match any character except slash.

- '**' may be used anywhere to match any character including slash.

- Paths follow Unix '$PATH'-like conventions; when duplicate definitions exist
  in the path, the first one found is used.

##### Shared library prefix

By default shared libraries will have the prefix 'lib'. This means, for a given
component such as [usdGeom](pxr/usd/lib/usdGeom), the build will generate a corresponding
libusdGeom object (libusdGeom.so on Linux, libusdGeom.dll on Windows
and libusdGeom.dylib on Mac). You can change the prefix (or remove it) through
`PXR_LIB_PREFIX`. For example,

```
-DPXR_LIB_PREFIX=pxr
```

Will generate pxrusdGeom.so on Linux, pxrusdGeom.dll on Windows and
pxrusdGeom.dylib on Mac for the usdGeom component.

> Note: This prefix does not apply to shared objects used for Python bindings.

##### Address Sanitizer

Address Sanitizer's memory leak detection will trigger many assertions that
are more the responsibility of Leak Sanitizer than Address Sanitizer. To get an
address sanitized build of OpenUSD without leak detection, build with 
the flag `-fsanitize=address` and set the following option:

```bash
export ASAN_OPTIONS=detect_leaks=0
```

This can also be defaulted within code by defining the following function
(see [ASAN runtime flags](https://github.com/google/sanitizers/wiki/AddressSanitizerFlags#run-time-flags))

```cpp
const char *__asan_default_options() {
  return "detect_leaks=0";
}
```

## USD Developer Options

##### C++ Namespace Configuration

USD comes with options to enable and customize C++ namespaces via the following
flags:

| Option Name                    | Description                             | Default |
| ------------------------------ |-----------------------------------------| ------- |
| PXR_SET_EXTERNAL_NAMESPACE     | The outer namespace identifier          | `pxr`     |
| PXR_SET_INTERNAL_NAMESPACE     | The internal namespace identifier       | `pxrInternal_v_x_y` (for version x.y.z) |
| PXR_ENABLE_NAMESPACES          | Enable namespaces                       | `ON`    |

When enabled, there are a set of macros provided in a generated header,
pxr/pxr.h, which facilitates using namespaces:

| Macro Name                     | Description                             |
| ------------------------------ |-----------------------------------------|
| PXR_NAMESPACE_OPEN_SCOPE       | Opens the namespace scope.                                           |
| PXR_NAMESPACE_CLOSE_SCOPE      | Closes the namespace.                                                |
| PXR_NS                         | Explicit qualification on items, e.g. `PXR_NS::TfToken foo = ...`|
| PXR_NAMESPACE_USING_DIRECTIVE  | Enacts a using-directive, e.g. `using namespace PXR_NS;`         |

##### USD Schema Generation

USD generates some code through a process called [schema
generation]. This process requires the following python modules be installed
and available on the syspath. You can learn more about Schemas and why you
might want to generate them
[here](http://openusd.org//docs/Generating-New-Schema-Classes.html).

| Python Module Name                         | Description                    |
| ------------------------------------------ |------------------------------- |
| [Jinja2](http://jinja.pocoo.org/docs/dev/) | Jinja is the core code generator of usdGenSchema                     |
| [Argparse](https://docs.python.org/3/library/argparse.html) | Argparse is used for basic command line arguments   |

See [3rd Party Library and Application Versions](VERSIONS.md) for version information.


## Optimization Options

There are certain optimizations that can be enabled in the build.

##### Malloc Library

We've found that USD performs best with allocators such as [Jemalloc](https://github.com/jemalloc/jemalloc).
In support of this, you can specify your own allocator through `PXR_MALLOC_LIBRARY`.
This variable should be set to a path to a shared object for the allocator. For example,

```bash
-DPXR_MALLOC_LIBRARY:path=/usr/local/lib/libjemalloc.so
```

If none are specified, the default allocator will be used. More information on getting the most out of
USD can be found [Getting the Best Performance with USD](http://openusd.org/docs/Maximizing-USD-Performance.html).

## Linker Options

There are four ways to link USD controlled by the following options:

| Option Name            | Default   | Description                               |
| ---------------------- | --------- | ----------------------------------------- |
| BUILD_SHARED_LIBS      | `ON`      | Build shared or static libraries          |
| PXR_BUILD_MONOLITHIC   | `OFF`     | Build single or several libraries         |
| PXR_MONOLITHIC_IMPORT  |           | CMake file defining usd_m import library  |

##### Shared Libraries

The default creates several shared libraries.  This option allows loading
just the libraries necessary for a given task.

| Option Name            | Value     |
| ---------------------- | --------- |
| BUILD_SHARED_LIBS      | `ON`      |
| PXR_BUILD_MONOLITHIC   | `OFF`     |
| PXR_MONOLITHIC_IMPORT  |           |

```bash
cmake -DBUILD_SHARED_LIBS=ON ...
```

##### Static Libraries

This mode builds several static libraries.  This option allows embedding
just the libraries necessary for a given task.  However, it does not allow
USD plugins or Python modules since that would necessarily cause multiple
symbol definitions;  for any given symbol we'd have an instance in the main
application and another in each plugin/module.

| Option Name            | Value     |
| ---------------------- | --------- |
| BUILD_SHARED_LIBS      | `OFF`     |
| PXR_BUILD_MONOLITHIC   | `OFF`     |
| PXR_MONOLITHIC_IMPORT  |           |

```bash
cmake -DBUILD_SHARED_LIBS=OFF ...
```

##### Internal Monolithic Library

This mode builds the core libraries (i.e. everything under `pxr/`) into a
single library, `usd_m`. The monolithic library will be static or shared based
on the value of `BUILD_SHARED_LIBS`. It builds plugins outside of `pxr/`
and Python modules as usual except they link against 'usd_m' instead of the
individual libraries of the default mode.  Plugins inside of `pxr/` are compiled
into 'usd_m'.  plugInfo.json files under `pxr/` refer to 'usd_m'.

This mode is useful to reduce the number of installed files and simplify
linking against USD.

| Option Name            | Value        |
| ---------------------- | ----------   |
| BUILD_SHARED_LIBS      | `ON` / `OFF` |
| PXR_BUILD_MONOLITHIC   | `ON`         |
| PXR_MONOLITHIC_IMPORT  |              |

```bash
# Configuring to build a monolithic shared USD library
cmake -DPXR_BUILD_MONOLITHIC=ON -DBUILD_SHARED_LIBS=ON ...

# Configuring to build a monolithic static USD library
cmake -DPXR_BUILD_MONOLITHIC=ON -DBUILD_SHARED_LIBS=OFF ...
```

> [!NOTE]
> For historical consistency, the output filename of the USD shared monolithic
> library is `usd_ms` while the static monolithic library is named `usd_m`. In
> both cases the CMake target is `usd_m`.

###### Choosing a Downstream Link Target

Core component target names, such as `tf`, do not always represent separate
library files:

| Configuration | `tf` target | Where Tf's implementation lives |
| --- | --- | --- |
| Non-monolithic | Shared or static library | Separate Tf library |
| Monolithic build tree | Object library | Objects incorporated into `usd_m` |
| Installed monolithic package | Interface library carrying usage requirements | Inside `usd_m` |

Downstream consumers link `tf` for a non-monolithic package or `usd_m` for a
monolithic package. There is no need to explicitly link both. Header include
paths remain the same. An installed monolithic `tf` target alone supplies no
compiled implementation. Static monolithic consumers must use the whole-archive
linkage described in [Linking Whole Archives](#linking-whole-archives).

`usd_m` is the CMake target name, not a required filename. CMake resolves the
target's configured prefix (including `PXR_LIB_PREFIX`) and output name, or its
`IMPORTED_LOCATION` for an external monolith supplied through
`PXR_MONOLITHIC_IMPORT`. Link the target
rather than constructing a library filename.

Native consumers of a monolith built by OpenUSD can select stable Python
discovery explicitly:

```cmake
find_package(pxr CONFIG REQUIRED COMPONENTS usd_m)
target_link_libraries(myApplication PRIVATE usd_m)
```

This selects Python 3.11+ stable runtime requirements and permits a compatible
consumer Python minor version. On Unix, embedding applications also discover
`Development.Embed` and privately link their selected `Python3::Python`, as
shown below. For a static archive, use
`$<LINK_LIBRARY:WHOLE_ARCHIVE,usd_m>` in the link call to retain registration
objects. The `usd_m` component is unavailable for externally supplied monoliths,
whose stable ABI boundary is not established.
It is also unavailable in non-monolithic packages. Requesting a binding component
alongside `usd_m` requires the bindings' exact Python minor version.
Discovery without components preserves complete-package linking: with Python
enabled, `PXR_LIBRARIES` includes both `usd_m` and the separate `python` binding
runtime target.

Downstream Python modules using Tf's Boost.Python helpers can use one interface
in either configuration:

```cmake
find_package(pxr CONFIG REQUIRED COMPONENTS tfBoostPython)
target_link_libraries(myPythonModule PRIVATE tfBoostPython)
```

`tfBoostPython` supplies the binding requirements and selects `tf` or `usd_m`,
including whole-archive linkage for a static monolith. The `tf` package component
is available only in non-monolithic packages. Both shared and static monolithic
builds keep the version-specific Boost.Python runtime in a separate shared library.

Native libraries and plugins declared with `pxr_library()`/`pxr_plugin()` compile
with private `Py_LIMITED_API=0x030B0000` when Python support is enabled. There is
no per-library opt-in. The compile guard adds no Python header or link dependency
to Python-free targets. Conditional native `PYTHON_*` sources/headers select
the `pythonRuntime` interface target, which supplies headers and runtime linkage
without imposing the compile restriction on consumers. It uses the stable import
library on Windows. On Linux/macOS, native libraries leave Python symbols for
the host interpreter to supply, using dynamic lookup on macOS. They record no
dependency on a minor-version libpython or Python framework. The host must make
its Python symbols available when loading these libraries.
Windows consumers may keep full Python headers; implicit versioned auto-link
directives are suppressed. Consumers that call full-API functions must explicitly
link their versioned Python target, as the binding interfaces do.
No Python runtime is copied or installed by OpenUSD.

Python extension modules remain full API. Compiled binding support explicitly
uses `PYTHON_BINDING_SUPPORT` in its library declaration; the bundled Boost.Python
runtime and its support target use this role. Native target dependency graphs
are checked against binding modules/support and full-Python linkage on all platforms.
`PXR_PYTHON_ROLE` records this compilation role; it does not classify a target
as a public package component or distinguish linkable APIs from runtime plugins.
Both shared and static monoliths built here have the native role and are subject
to the same dependency checks, including private static-link expressions.

Native consumers of a non-monolithic package request `COMPONENTS trace` and link `trace`
to select stable Python discovery. Native tracing
callbacks use the `TfPyTraceEvent` constants from `tf/pyTracing.h` instead of
CPython's full-API `PyTrace_*` macros. `TfPyTraceInfo::what` retains its `int`
type and existing numeric values for source and ABI compatibility. Trace's
Python extension remains a separate full-API binding module.

The same distinction applies to Vt: use the `vt` component and target for its
stable core in a non-monolithic package, or `vtBoostPython` for downstream
Boost.Python modules. Core components `tf`, `gf`, `trace`, `vt`, `ar`, `sdf`, `pcp`, and `usd` do not
request the bindings' exact Python minor version. Binding components and the
default complete package retain that requirement. Python runtime deployment
belongs to the consuming application.

On Linux/macOS, a native application embedding Python selects its interpreter
explicitly. That executable may depend on a particular runtime while the core
shared libraries remain reusable. For example:

```cmake
find_package(pxr CONFIG REQUIRED COMPONENTS usd)
find_package(Python3 3.11 REQUIRED COMPONENTS Development.Embed)
target_link_libraries(myApplication PRIVATE usd Python3::Python)
```

The application's selected runtime must match any Python binding modules it
loads. Applications built within OpenUSD receive this private embedding
dependency automatically when their link graph uses Python. Python-free
applications acquire no interpreter dependency from this policy. A core plugin
loaded into an existing interpreter links only its core requirements; it does
not select another runtime. Python headers and runtime selection must describe
the same supported interpreter configuration.

`testTfPackageComponents` exercises both native embedding and loading a shared
native probe from Python. To validate reuse with a second installed Python,
run its driver with the build's Python and add `--alternate-python`:

```sh
python3 pxr/base/tf/testenv/testTfPackageComponents.py \
  --prefix /path/to/usd-install \
  --source-dir "$PWD/pxr/base/tf/testenv/testTfPackageComponents" \
  --build-dir /path/to/package-check --cmake cmake \
  --generator Ninja --config Release --alternate-python /path/to/python3.13
```

The driver checks runtime dependencies and loads the same unchanged probe and
core library in both interpreters. Binding/default package discovery still
rejects the incompatible minor version. The CMake-only
`testPXRUnixPythonRuntime` also checks Unix discovery and embedding decisions
with test doubles on any host; it does not validate Unix binaries.
The alternate interpreter may be older or newer than the build's interpreter,
provided it meets the native minimum. Add `--unsupported-python /path/to/python`
to check that an interpreter below that minimum is rejected, including when
Python has already been discovered by the consumer.

For a monolithic installation, add `--core-component usd_m` to the same
driver command. `testPXRMonolithicPackageComponents` runs this package check in
Python-enabled monolithic test builds. Static consumers additionally exercise
native stage creation and plugin registration from the complete archive.
The driver also checks mixed
native/binding discovery and uses the package's resolved TBB runtime directory
when TBB is installed outside the OpenUSD prefix.

Custom resolver context binding modules similarly use the `arBoostPython`
component and target, and include `pxr/usd/ar/boost/pyResolverContext.h`.
This interface target supplies headers and binding dependencies without another
compiled library, and selects the appropriate core linkage in either build
mode. Native resolver plugins include `pxr/usd/ar/resolverContext.h` directly.
For a non-monolithic package, `COMPONENTS ar` selects the core library and its
stable Python dependency; `arBoostPython` selects the version-specific
binding interface. Link native consumers to `ar` and binding modules to
`arBoostPython`.

Sdf's reusable wrapping helpers use the `sdfBoostPython` component and target,
with headers under `pxr/usd/sdf/boost/`. This is also an interface target with
no compiled helper library. Downstream binding modules can use its spec/proxy
adapters and inline file-format argument conversion without linking to the
`_sdf` Python module. Former flat `sdf/py*.h` binding includes must be updated
and affected binding modules rebuilt.

For native Sdf consumers in a non-monolithic package, request `COMPONENTS sdf`
and link `sdf`. On Windows this selects the stable Python dependency without
requiring the Python minor version used to build the bindings. Sdf's core
sources compile with `Py_LIMITED_API`; the definition is private and does not
restrict downstream binding modules. Python-disabled builds retain native
Sdf functionality without a Python dependency.

Pcp's Python dictionary-to-variant-fallback-map adapter is installed as
`pxr/usd/pcp/boost/pyUtils.h`. Downstream binding modules request
`COMPONENTS pcpBoostPython` and link `pcpBoostPython`, an interface target that
supplies the header, binding requirements, and appropriate core linkage in
ordinary and monolithic builds. It adds no compiled library. Replace the former
`pxr/usd/pcp/pyUtils.h` include and rebuild affected binding modules; the helper
is now inline and is no longer exported by core Pcp.

Native consumers of a non-monolithic Windows package request `COMPONENTS pcp`
and link `pcp`. Core Pcp compiles with a private `Py_LIMITED_API` definition;
its exported interface carries the stable Python dependency through its core
dependencies, without requiring the bindings' exact Python minor version.
Python-disabled builds support native composition without Python.

Usd's binding-neutral conversion services are declared in
`pxr/usd/usd/pyConversionRuntime.h`. They use Vt's shared conversion registries,
the Python Limited API, and native Sdf schema validation. Boost.Python modules
request `COMPONENTS usdBoostPython` and link the header-only `usdBoostPython`
interface target, which selects `usd` or the configured monolith through
`tfBoostPython`. Its two headers are `pxr/usd/usd/boost/pyConversions.h` and
`pxr/usd/usd/boost/pyEditContext.h`. The edit-context carrier remains a shared,
backend-neutral C++ type used by Usd, UsdShade, and downstream modules; its
constructors and conversion adapters are inline. Update former flat includes
and rebuild affected binding modules. Core Usd no longer owns these headers or
exports the carrier constructors. All core Usd sources compile with a private
`Py_LIMITED_API` definition. Native consumers of a non-monolithic Windows package
request `COMPONENTS usd` and link `usd`; this selects the stable Python dependency
without requiring the bindings' Python minor version. Python-disabled builds
retain native stage composition, values, metadata, variants, and serialization.

Monolithic builds keep the compiled Boost.Python runtime (`python`,
typically named `usd_python`) and its `boost` helper outside the native `usd_m`
binary. All extension modules and downstream binding adapters share this runtime
through the existing binding targets. Deploy the runtime matching the Python
minor version alongside those bindings. With the default monolithic library
prefix, binding support adds `usd_` to distinguish it from the Python interpreter
(`python.dll` on Windows or `libpython` on Unix). The native monolith retains its stable
Python API support without linking the full-API binding runtime. Select
`COMPONENTS usd_m` for native stable discovery. Package discovery without
components, or with any binding component, still requires the build's Python
minor version.

With Python enabled, a static monolithic build still produces a shared binding
runtime beside the native archive; `BUILD_SHARED_LIBS=OFF` describes the native
core packaging. The standard Python extension modules remain disabled in this
configuration. An application or downstream binding owner links the native
archive with whole-archive semantics and supplies the installed plugin/resource
location, for example through `PlugRegistry::RegisterPlugins`. Keep one owner of
the native archive's registries in each process: linking the archive separately
into several Python extension modules creates independent native state. Binding
adapters supply whole-archive linkage; the separate Boost.Python runtime keeps
its own shared converter registry and must match the host Python minor version.

Native and Python targets use separate declarations. `pxr_library()` (or
`pxr_plugin()`) owns native sources, public headers, resources and dependencies.
`pxr_module()` owns wrapper sources, Python/UI files and binding requirements:

```cmake
pxr_library(mySchema
    INCLUDE_SCHEMA_FILES
    LIBRARIES usd
)
pxr_module(mySchema
    LIBRARY mySchema
    INCLUDE_SCHEMA_FILES
    LIBRARIES usdBoostPython
    PYTHON_FILES __init__.py
)
```

`LIBRARY` identifies the wrapped native target; it can differ from the module
name, and its declaration must precede the module declaration. Module
`LIBRARIES` apply privately to the extension and do not enter the native
library's link interface or generated module dependencies. The native target's
`moduleDeps.cpp` remains native runtime registration metadata, attached when the
compiled module is declared. Core `PYTHON_*` sources remain conditional native
sources. `pxr_library()` no longer accepts `PYMODULE_*` or `PYSIDE_UI_FILES`.

Both declarations use `INCLUDE_SCHEMA_FILES` to select their respective sections
of the generated schema manifest. Schema templates emit the two calls. Python-only
packages use `pxr_module()` without `LIBRARY` or `CPPFILES`. Codeless schema
packages can associate Python files with a resource-only native declaration.
Modules skip cleanly
when Python support is disabled. Their PCH and extra include-directory settings
are specified independently from the native library. Wrapped and additional native
dependencies use the configured monolithic target when appropriate, including
whole-archive linkage for static monolithic builds. Existing extension filenames,
Python package names, installation paths and monolithic linkage are preserved.
Standalone downstream modules using ordinary CMake targets continue to use
`target_link_libraries(myModule PRIVATE usdBoostPython)` after package discovery.

> [!WARNING]
> Due to the need to link to the static monolithic library with the
> `WHOLE_ARCHIVE` option (see [Linking Whole Archives](#linking-whole-archives)),
> consumers should be aware that resulting executables and shared libraries will
> be quite large as they are effectively bringing in every object file from USD.


##### External Monolithic Library

This mode is similar to the
[Internal Monolithic Library](#internal-monolithic-library) except the
client has control of building the monolithic shared library.  This mode
is useful to embed USD into another shared library.  The build steps are
significantly more complicated and are described below.

| Option Name            | Value                 |
| ---------------------- | ----------            |
| BUILD_SHARED_LIBS      | _Don't care_          |
| PXR_BUILD_MONOLITHIC   | `ON`                  |
| PXR_MONOLITHIC_IMPORT  | _Path-to-import-file_ |

To build in this mode:

1. Choose a path where the import file will be.  You'll be creating a cmake
file with `add_library(usd_m SHARED IMPORTED)` and one or more `set_property`
calls.  The file doesn't need to exist.  If it does exist it should be empty
or valid cmake code.
1. Configure the build in the usual way but with `PXR_BUILD_MONOLITHIC=ON`
and `PXR_MONOLITHIC_IMPORT` set to the path in step 1.
1. Build the usual way except the target is `monolithic`.
1. Create your shared library. If using cmake you can include the file
`pxr/usd-targets-<CONFIG>` under the USD binary (build) directory, where
`<CONFIG>` is the configuration you built in step 3. Then you can link your
library against 'usd_m'.  However, this isn't as simple as
`target_link_libraries(mylib PUBLIC usd_m)` because you must get
**everything** from 'usd_m'.  See [Linking Whole Archives](#linking-whole-archives)
for more details.
1. Edit the import file to describe your library.  Your cmake build may
be able to generate the file directly via `export()`.  The USD build
will include this file and having done so must be able to link against
your library by adding 'usd_m' as a target link library.  The file
should look something like this:
    ```cmake
    add_library(usd_m SHARED IMPORTED)
    set_property(TARGET usd_m PROPERTY IMPORTED_LOCATION ...)
    # The following is necessary on Windows.
    #set_property(TARGET usd_m PROPERTY IMPORTED_IMPLIB ...)
    set_property(TARGET usd_m PROPERTY INTERFACE_COMPILE_DEFINITIONS ...)
    set_property(TARGET usd_m PROPERTY INTERFACE_INCLUDE_DIRECTORIES ...)
    set_property(TARGET usd_m PROPERTY INTERFACE_LINK_LIBRARIES ...)
    ```
1. Complete the USD build by building the usual way, either with the
default target or the 'install' target.

Two notes:
1. Your library does **not** need to be named usd_m. That's simply the
name given to it by the import file. The IMPORTED_LOCATION  has the real
name and path to your library.
1. USD currently only supports installations where your library is in
the same directory the USD library/libraries would have been relative
to the other installed USD files.  Specifically, the location of your
library will be used to find plugInfo.json files using the relative
paths `../share/usd/plugins` and `../plugin/usd`.

###### Linking Whole Archives

Normally when linking against a static library the linker will only pull
in object files that provide a needed symbol. USD has many files that
have static global objects with constructors with side effects.  If
nothing uses any visible symbol from those object files then a normal
link would not include them. The side effects will not occur and USD
will not work.

To include everything you need to tell the linker to include the whole
archive.  The exact link flags to achieve this are platform-dependent
but CMake 3.24 and above support the following platform-agnostic generator
expression:

```cmake
target_link_libraries(mylib "$<LINK_LIBRARY:WHOLE_ARCHIVE,usd_m>")
```

###### Python runtime linkage

Native libraries use the stable runtime policy described above. On Linux/macOS,
Python bindings and their compiled support normally link the build's Python
runtime. To instead resolve their Python symbols from the host interpreter, use

```
-DPXR_PY_UNDEFINED_DYNAMIC_LOOKUP=ON
```

This option is useful for wheel packaging and interpreters that export Python
symbols from the executable. It controls binding-runtime linkage; it does not
make Boost.Python bindings compatible with another Python minor version.
Native applications embedding Python still select an embedding runtime, and
native libraries never acquire a version-specific runtime dependency from this
option. No Python runtime is bundled by OpenUSD.

Note that this flag has no effect on Windows, see 
[here for more info](https://docs.python.org/3/extending/windows.html)
    

## Spline Options

Splines (keyframe animation) are implemented by the library `pxr/base/ts`.

#### Default Anti-Regression Authoring Mode

A `Ts` spline provides a function from time to attribute value.  Bezier math
permits long tangents to create shapes that go backwards in time, resulting in
non-functions.  This is typically prevented at authoring time, and there are
several strategies available.  See
[pxr/base/ts/doxygen/regression.md](./pxr/base/ts/doxygen/regression.md) for
details of the different choices.

The hard-coded default is `TsAntiRegressionKeepRatio`.  To set a different
default:

* With `build_usd.py`:
`--build-args USD,"-DPXR_TS_DEFAULT_ANTI_REGRESSION_AUTHORING_MODE=TsAntiRegression..."`

* With cmake:
`-DPXR_TS_DEFAULT_ANTI_REGRESSION_AUTHORING_MODE=TsAntiRegression...`

Client code can also override the default as needed.


## Build Issues FAQ

1. Windows DLL dependency search (non-Anaconda)
Supported Python versions on Windows do not search PATH for DLL dependencies.
Instead, clients can call `os.add_dll_directory(p)` to set paths to search.
By default on that platform USD will iterate over PATH and add all paths using
`os.add_dll_directory()` when importing Python modules. Users may override
this by setting the environment variable `PXR_USD_WINDOWS_DLL_PATH` to a PATH-like
string. If this is set, USD will use these paths instead.

Note that the above does not apply to Anaconda python 3.8+ interpreters, as they
are modified to behave like pre-3.8 python interpreters, and so continue to use
the PATH for DLL dependencies.  When running under Anaconda users should
configure their system the same way they did for pre-python 3.8.
