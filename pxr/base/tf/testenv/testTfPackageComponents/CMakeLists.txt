cmake_minimum_required(VERSION 3.26)
project(TfPackageComponents LANGUAGES CXX)

if(PREFIND_PYTHON)
    find_package(Python3 REQUIRED COMPONENTS Interpreter Development Development.SABIModule)
endif()
if(PACKAGE_COMPONENT STREQUAL "default")
    find_package(pxr CONFIG REQUIRED PATHS "${USD_PREFIX}" NO_DEFAULT_PATH)
elseif(PACKAGE_COMPONENT STREQUAL "optional")
    find_package(pxr CONFIG REQUIRED OPTIONAL_COMPONENTS unavailable
        PATHS "${USD_PREFIX}" NO_DEFAULT_PATH)
    if(pxr_unavailable_FOUND)
        message(FATAL_ERROR "An unknown optional component was reported available")
    endif()
else()
    find_package(pxr CONFIG REQUIRED COMPONENTS ${PACKAGE_COMPONENT}
        PATHS "${USD_PREFIX}" NO_DEFAULT_PATH)
endif()

if(PACKAGE_COMPONENT STREQUAL "tf" OR PACKAGE_COMPONENT STREQUAL "trace"
        OR PACKAGE_COMPONENT STREQUAL "vt"
        OR PACKAGE_COMPONENT STREQUAL "ar" OR PACKAGE_COMPONENT STREQUAL "sdf"
        OR PACKAGE_COMPONENT STREQUAL "pcp" OR PACKAGE_COMPONENT STREQUAL "usd"
        OR PACKAGE_COMPONENT STREQUAL "usd_m")
    if(TARGET Python3::Python OR NOT TARGET Python3::SABIModule)
        message(FATAL_ERROR "Core discovery must supply only the stable Python target")
    endif()
    get_target_property(coreType ${PACKAGE_COMPONENT} TYPE)
    set(coreLink ${PACKAGE_COMPONENT})
    set(expectedLibraries ${PACKAGE_COMPONENT})
    if(coreType STREQUAL "STATIC_LIBRARY")
        set(coreLink "$<LINK_LIBRARY:WHOLE_ARCHIVE,${PACKAGE_COMPONENT}>")
        if(WIN32)
            list(APPEND expectedLibraries Shlwapi.lib Dbghelp.lib)
        endif()
    endif()
    if(NOT PXR_LIBRARIES STREQUAL expectedLibraries)
        message(FATAL_ERROR "Core component exposes unrelated libraries: ${PXR_LIBRARIES}")
    endif()
    # On Unix an embedding application selects its own interpreter. This
    # dependency belongs to the executable, never the imported core target.
    if(NOT WIN32)
        find_package(Python3 3.10 REQUIRED COMPONENTS Development.Embed)
    endif()
    set(componentIncludes "")
    set(componentCheck "")
    if(PACKAGE_COMPONENT STREQUAL "trace")
        set(componentIncludes "#include <pxr/base/trace/collector.h>")
        set(componentCheck "valid = valid && !PXR_NS::TraceCollector::GetInstance().IsPythonTracingEnabled();")
    endif()
    if(PACKAGE_COMPONENT STREQUAL "vt")
        set(componentIncludes "#include <pxr/base/vt/value.h>")
        set(componentCheck "PXR_NS::VtValue vtValue(42); valid = valid && vtValue.Get<int>() == 42;")
    endif()
    if(PACKAGE_COMPONENT STREQUAL "ar")
        set(componentIncludes "#include <pxr/usd/ar/defaultResolverContext.h>\n#include <pxr/usd/ar/resolverContext.h>")
        set(componentCheck "PXR_NS::ArResolverContext context{PXR_NS::ArDefaultResolverContext()}; valid = valid && context.Get<PXR_NS::ArDefaultResolverContext>() != nullptr;")
    endif()
    if(PACKAGE_COMPONENT STREQUAL "sdf")
        set(componentIncludes "#include <pxr/usd/sdf/types.h>\n#include <pxr/base/vt/dictionary.h>")
        set(componentCheck "PXR_NS::VtDictionary dictionary; dictionary[\"value\"] = PXR_NS::VtValue(42); std::string error; valid = valid && PXR_NS::SdfConvertToValidMetadataDictionary(&dictionary, &error) && error.empty();")
    endif()
    if(PACKAGE_COMPONENT STREQUAL "pcp")
        set(componentIncludes "#include <pxr/usd/pcp/mapFunction.h>")
        set(componentCheck "valid = valid && PXR_NS::PcpMapFunction::Identity().MapSourceToTarget(PXR_NS::SdfPath(\"/Root\")) == PXR_NS::SdfPath(\"/Root\");")
    endif()
    if(PACKAGE_COMPONENT STREQUAL "usd" OR PACKAGE_COMPONENT STREQUAL "usd_m")
        set(componentIncludes "#include <pxr/usd/usd/timeCode.h>")
        set(componentCheck "valid = valid && PXR_NS::UsdTimeCode(42).GetValue() == 42;")
    endif()
    if(PACKAGE_COMPONENT STREQUAL "usd_m" AND coreType STREQUAL "STATIC_LIBRARY")
        set(componentIncludes "#include <pxr/usd/usd/stage.h>\n#include <pxr/usd/usd/prim.h>\n#include <pxr/base/plug/registry.h>")
        # A statically embedded core has no installed DLL location from which
        # to infer resources. The embedding application supplies that location.
        set(componentCheck "PXR_NS::PlugRegistry::GetInstance().RegisterPlugins(\"${USD_PREFIX}/lib/usd\"); auto stage = PXR_NS::UsdStage::CreateInMemory(); valid = valid && stage && stage->DefinePrim(PXR_NS::SdfPath(\"/Root\"));")
    endif()
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/consumer.cpp" "
#include <pxr/base/tf/token.h>
#include <pxr/base/tf/pyLock.h>
#include <cstdio>
${componentIncludes}
static_assert(PY_MINOR_VERSION == ${PYTHON_MINOR}, \"Incorrect consumer Python headers\");
#ifdef EXPECT_FULL_HEADERS
#ifdef Py_LIMITED_API
#error The core must not restrict consumer headers
#endif
static_assert(sizeof(PyTypeObject) > 0, \"Full consumer headers must remain usable\");
#endif
int main() {
    Py_Initialize();
    PXR_NS::TfPyLock lock;
    PXR_NS::TfToken token(\"version-neutral consumer\");
    PyObject *value = PyLong_FromLong(42);
    if (!value) return 1;
    bool valid = PyLong_AsLong(value) == 42;
    Py_DECREF(value);
    ${componentCheck}
    std::puts(Py_GetVersion());
    return valid && token.GetString() == \"version-neutral consumer\" ? 0 : 1;
}
")
    add_executable(tfPackageConsumer "${CMAKE_CURRENT_BINARY_DIR}/consumer.cpp")
    target_compile_features(tfPackageConsumer PRIVATE cxx_std_17)
    target_compile_definitions(tfPackageConsumer PRIVATE Py_LIMITED_API=0x030A0000
        NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(tfPackageConsumer PRIVATE ${coreLink})
    add_executable(tfPackageConsumerFullHeaders "${CMAKE_CURRENT_BINARY_DIR}/consumer.cpp")
    target_compile_features(tfPackageConsumerFullHeaders PRIVATE cxx_std_17)
    target_compile_definitions(tfPackageConsumerFullHeaders PRIVATE EXPECT_FULL_HEADERS
        NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(tfPackageConsumerFullHeaders PRIVATE ${coreLink})
    if(NOT WIN32)
        target_link_libraries(tfPackageConsumer PRIVATE Python3::Python)
        target_link_libraries(tfPackageConsumerFullHeaders PRIVATE Python3::Python)
    endif()
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/probe.cpp" "
#include <pxr/base/tf/token.h>
#include <pxr/base/tf/pySafePython.h>
${componentIncludes}
extern \"C\"
#ifdef _WIN32
__declspec(dllexport)
#endif
int ProbeAnswer() {
    PXR_NS::TfToken token(\"stable core\");
    PyObject *value = PyLong_FromLong(42);
    if (!value) return -1;
    long result = PyLong_AsLong(value);
    Py_DECREF(value);
    bool valid = result == 42;
    ${componentCheck}
    return valid && token.GetString() == \"stable core\" ? int(result) : -1;
}
extern \"C\"
#ifdef _WIN32
__declspec(dllexport)
#endif
const char *ProbePythonVersion() { return Py_GetVersion(); }
")
    add_library(tfPackageProbe SHARED "${CMAKE_CURRENT_BINARY_DIR}/probe.cpp")
    target_compile_features(tfPackageProbe PRIVATE cxx_std_17)
    target_compile_definitions(tfPackageProbe PRIVATE Py_LIMITED_API=0x030A0000
        NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(tfPackageProbe PRIVATE ${coreLink})
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/probe-$<CONFIG>.txt"
        CONTENT "$<TARGET_FILE:tfPackageProbe>\n")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/core-$<CONFIG>.txt"
        CONTENT "$<TARGET_FILE:${PACKAGE_COMPONENT}>\n")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/dependency-dirs-$<CONFIG>.txt"
        CONTENT "$<TARGET_FILE_DIR:TBB::tbb>\n")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/consumer-$<CONFIG>.txt"
        CONTENT "$<TARGET_FILE:tfPackageConsumer>\n$<TARGET_FILE:tfPackageConsumerFullHeaders>\n")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/linker.txt" "${CMAKE_LINKER}")
elseif(NOT PACKAGE_COMPONENT STREQUAL "optional")
    if(NOT TARGET Python3::Python)
        message(FATAL_ERROR "Binding discovery must supply the versioned Python target")
    endif()
    set(bindingIncludes "")
    set(bindingCheck "")
    if(TARGET usd_m)
        get_target_property(bindingCoreType usd_m TYPE)
        if(bindingCoreType STREQUAL "STATIC_LIBRARY")
            set(bindingIncludes "#include <pxr/usd/usd/stage.h>\n#include <pxr/usd/usd/prim.h>\n#include <pxr/base/plug/registry.h>")
            set(bindingCheck "PXR_NS::PlugRegistry::GetInstance().RegisterPlugins(\"${USD_PREFIX}/lib/usd\"); auto stage = PXR_NS::UsdStage::CreateInMemory(); if (!stage || !stage->DefinePrim(PXR_NS::SdfPath(\"/Root\"))) return -1;")
        endif()
    endif()
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/binding.cpp" "
#include <pxr/external/boost/python.hpp>
${bindingIncludes}
static_assert(PY_MINOR_VERSION == ${PYTHON_MINOR}, \"Incorrect binding Python headers\");
#ifdef Py_LIMITED_API
#error Binding consumers require full headers
#endif
int Answer() { ${bindingCheck} return 42; }
PXR_BOOST_PYTHON_MODULE(packageBindingProbe) {
    PXR_BOOST_NAMESPACE::python::def(\"answer\", Answer);
}
")
    add_library(packageBindingProbe MODULE "${CMAKE_CURRENT_BINARY_DIR}/binding.cpp")
    target_compile_features(packageBindingProbe PRIVATE cxx_std_17)
    target_link_libraries(packageBindingProbe PRIVATE ${PXR_LIBRARIES})
    if(bindingCoreType STREQUAL "STATIC_LIBRARY")
        # Retain all native registration objects and give this module sole
        # ownership of its static core, including default-package consumers.
        set_property(TARGET packageBindingProbe PROPERTY LINK_LIBRARY_OVERRIDE_usd_m WHOLE_ARCHIVE)
    endif()
    set_target_properties(packageBindingProbe PROPERTIES PREFIX "")
    if(WIN32)
        set_target_properties(packageBindingProbe PROPERTIES SUFFIX ".pyd")
        target_compile_definitions(packageBindingProbe PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    elseif(APPLE)
        set_target_properties(packageBindingProbe PROPERTIES SUFFIX ".so")
    endif()
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/binding-$<CONFIG>.txt"
        CONTENT "$<TARGET_FILE:packageBindingProbe>\n")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/dependency-dirs-$<CONFIG>.txt"
        CONTENT "$<TARGET_FILE_DIR:TBB::tbb>\n")
endif()
