cmake_minimum_required(VERSION 4.4.0)
project(TianShuProbe VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(PROBE_ENABLE_MODULES "Install C++23 named module target" ON)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    set(_probe_warnings /W4 /WX /utf-8 -Wno-unused-command-line-argument)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    set(_probe_warnings -Wall -Wextra -Wpedantic -Werror)
elseif(MSVC)
    set(_probe_warnings /W4 /WX /utf-8)
else()
    set(_probe_warnings "")
endif()

add_library(TianShuProbe_Headers STATIC src/probe.cpp)
set_target_properties(TianShuProbe_Headers PROPERTIES
    EXPORT_NAME "Headers.Probe"
    CXX_SCAN_FOR_MODULES OFF
    POSITION_INDEPENDENT_CODE ON
)
target_compile_features(TianShuProbe_Headers PUBLIC cxx_std_23)
target_compile_options(TianShuProbe_Headers PRIVATE ${_probe_warnings})
target_sources(TianShuProbe_Headers
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/include"
        FILES include/tianshu_probe/probe.hpp
)
target_include_directories(TianShuProbe_Headers PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

install(TARGETS TianShuProbe_Headers
    EXPORT TianShuProbeHeadersTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
install(EXPORT TianShuProbeHeadersTargets
    NAMESPACE TianShuProbe::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/TianShuProbe"
)

if(PROBE_ENABLE_MODULES)
    add_library(TianShuProbe_Module STATIC)
    set_target_properties(TianShuProbe_Module PROPERTIES
        EXPORT_NAME "Probe"
        CXX_SCAN_FOR_MODULES ON
        POSITION_INDEPENDENT_CODE ON
    )
    target_compile_features(TianShuProbe_Module PUBLIC cxx_std_23)
    target_compile_options(TianShuProbe_Module PRIVATE ${_probe_warnings})
    target_sources(TianShuProbe_Module
        PUBLIC
            FILE_SET CXX_MODULES
            BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/modules"
            FILES modules/probe.cppm
    )
    target_link_libraries(TianShuProbe_Module PUBLIC TianShuProbe_Headers)

    install(TARGETS TianShuProbe_Module
        EXPORT TianShuProbeModuleTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        FILE_SET CXX_MODULES DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/TianShuProbe/modules"
    )
    install(EXPORT TianShuProbeModuleTargets
        NAMESPACE TianShuProbe::
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/TianShuProbe"
        CXX_MODULES_DIRECTORY "cxx-modules"
    )
endif()

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/TianShuProbeConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/TianShuProbeConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/TianShuProbe"
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/TianShuProbeConfig.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/TianShuProbe"
)
