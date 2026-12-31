cmake_minimum_required(VERSION 4.4.0)

project(TianShu
    VERSION 0.1.0
    DESCRIPTION "TianShu composable cross-platform C++23 foundation library"
    LANGUAGES CXX
)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(cmake/TianShuManifest.cmake)
include(cmake/TianShuComponent.cmake)

option(TIANSHU_ENABLE_MODULES "Build and install C++23 named module entries" ON)
option(TIANSHU_BUILD_TESTS "Build TianShu test suites" ${PROJECT_IS_TOP_LEVEL})
option(TIANSHU_BUILD_HARNESS "Build H00 non-product verification probe harness" ${PROJECT_IS_TOP_LEVEL})
set(TIANSHU_COMPONENTS "ALL" CACHE STRING "Semicolon-separated TianShu components to build (or ALL)")

if(TIANSHU_COMPONENTS STREQUAL "ALL")
    set(TIANSHU_REQUESTED_COMPONENTS ${TIANSHU_ALL_PUBLIC_COMPONENTS})
else()
    set(TIANSHU_REQUESTED_COMPONENTS ${TIANSHU_COMPONENTS})
endif()

tianshu_resolve_closure("${TIANSHU_REQUESTED_COMPONENTS}" TIANSHU_SELECTED_CLOSURE)
message(STATUS "TianShu selected closure (${CMAKE_SYSTEM_NAME}): ${TIANSHU_SELECTED_CLOSURE}")

# Component registration directories (populated progressively across stages S1..S6)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/CMakeLists.txt")
    add_subdirectory(src)
endif()

# Package configuration files (relocatable; independent per-component exports installed by each component)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/TianShuConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/TianShuConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/TianShu"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/TianShuConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/TianShuConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/TianShuConfigVersion.cmake"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/TianShuManifest.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/TianShu"
)

if(TIANSHU_BUILD_TESTS OR TIANSHU_BUILD_HARNESS)
    enable_testing()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
        add_subdirectory(tests)
    endif()
endif()
