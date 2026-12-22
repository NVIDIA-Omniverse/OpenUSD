set(PXR_PREFIX fixture)
set(PXR_PACKAGE nativeProbe)
set(dependencies "")
if(PXR_ENABLE_PYTHON_SUPPORT)
    set(dependencies tf)
endif()
pxr_library(nativeProbe
    LIBRARIES ${dependencies}
    CPPFILES native.cpp
    PUBLIC_HEADERS probe.h
    DISABLE_PRECOMPILED_HEADERS)
if(PXR_ENABLE_PYTHON_SUPPORT)
    target_compile_definitions(nativeProbe PRIVATE EXPECT_NATIVE_POLICY)
endif()

pxr_library(pythonFreeProbe CPPFILES native.cpp
    PUBLIC_HEADERS probe.h DISABLE_PRECOMPILED_HEADERS)
if(PXR_ENABLE_PYTHON_SUPPORT)
    target_compile_definitions(pythonFreeProbe PRIVATE EXPECT_NATIVE_POLICY)
endif()
target_compile_definitions(pythonFreeProbe PRIVATE NATIVEPROBE_EXPORTS)
get_target_property(freeLinks pythonFreeProbe LINK_LIBRARIES)
if(freeLinks MATCHES "[Pp]ython|BoostPython")
    message(FATAL_ERROR "Compile enforcement introduced a Python dependency")
endif()

pxr_library(runtimeProbe PYTHON_CPPFILES runtime.cpp
    CPPFILES runtimeAnchor.cpp DISABLE_PRECOMPILED_HEADERS)
if(PXR_ENABLE_PYTHON_SUPPORT)
    get_target_property(runtimeLinks runtimeProbe LINK_LIBRARIES)
    if(NOT "pythonRuntime" IN_LIST runtimeLinks OR runtimeLinks MATCHES "BoostPython")
        message(FATAL_ERROR "Native Python fields did not select the neutral runtime")
    endif()
    # Exercise actual binding target construction under monolithic core scope,
    # as well as the downstream link remapping checked by the parent project.
    if(VERIFY_MONOLITHIC_LINKS)
        set(_building_core TRUE)
        set(_building_monolithic TRUE)
        set(PXR_BUILD_MONOLITHIC ON)
    endif()
    if(VERIFY_STATIC_BINDING_RUNTIME)
        set(BUILD_SHARED_LIBS OFF)
    endif()
    pxr_library(supportProbe PYTHON_BINDING_SUPPORT
        LIBRARIES Python3::Python CPPFILES full.cpp
        DISABLE_PRECOMPILED_HEADERS)
    if(VERIFY_MONOLITHIC_LINKS)
        set(_building_core FALSE)
        set(_building_monolithic FALSE)
        set(PXR_BUILD_MONOLITHIC OFF)
        get_target_property(supportType supportProbe TYPE)
        get_target_property(supportPrefix supportProbe PREFIX)
        if(NOT supportType STREQUAL "SHARED_LIBRARY"
                OR NOT supportPrefix STREQUAL "${CMAKE_SHARED_LIBRARY_PREFIX}usd_"
                OR "supportProbe" IN_LIST PXR_CORE_LIBS
                OR "supportProbe" IN_LIST PXR_OBJECT_LIBS)
            message(FATAL_ERROR "Shared binding runtime entered native monolithic aggregation")
        endif()
    endif()
    set(BUILD_SHARED_LIBS ON)
    if(ILLEGAL_PYTHON_API)
        pxr_library(illegalProbe PYTHON_CPPFILES full.cpp
            DISABLE_PRECOMPILED_HEADERS)
    endif()
    if(BINDING_DEPENDENCY OR WRAPPED_BINDING_DEPENDENCY)
        add_library(bindingProxy INTERFACE)
        if(WRAPPED_BINDING_DEPENDENCY)
            target_link_libraries(bindingProxy INTERFACE
                "$<LINK_ONLY:$<LINK_LIBRARY:WHOLE_ARCHIVE,supportProbe>>")
        else()
            target_link_libraries(bindingProxy INTERFACE supportProbe)
        endif()
        target_link_libraries(nativeProbe PRIVATE bindingProxy)
    endif()
endif()
