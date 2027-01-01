# S1: Reading core & storage
tianshu_add_public_component(
    NAME IO.Reader
    HEADER_ONLY
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/io/reader.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/io/reader.cppm"
)

tianshu_add_public_component(
    NAME Text.Utf
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/text/utf.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/text/utf.cppm"
    SOURCES "${PROJECT_SOURCE_DIR}/src/storage/text_utf.cpp"
)

tianshu_add_public_component(
    NAME Buffers
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/buffers.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/storage/buffers.cppm"
    SOURCES "${PROJECT_SOURCE_DIR}/src/storage/buffers.cpp"
)

# S2: File identity, positional reading, and read-only mapping
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_tianshu_files_src "${PROJECT_SOURCE_DIR}/src/platform/files/linux/files_linux.cpp")
    set(_tianshu_mapping_src "${PROJECT_SOURCE_DIR}/src/platform/file_mapping/linux/file_mapping_linux.cpp")
elseif(WIN32)
    set(_tianshu_files_src "${PROJECT_SOURCE_DIR}/src/platform/files/windows/files_windows.cpp")
    set(_tianshu_mapping_src "${PROJECT_SOURCE_DIR}/src/platform/file_mapping/windows/file_mapping_windows.cpp")
endif()

if(DEFINED _tianshu_files_src)
    tianshu_add_public_component(
        NAME IO.Files
        HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/io/files.hpp"
        MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/io/files.cppm"
        SOURCES "${_tianshu_files_src}"
        PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/files"
    )

    tianshu_add_public_component(
        NAME IO.FileReader
        HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/io/file_reader.hpp"
        MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/io/file_reader.cppm"
        SOURCES "${PROJECT_SOURCE_DIR}/src/io/file_reader.cpp"
        PUBLIC_DEPS IO.Reader
        IMPL_DEPS IO.Files
    )

    tianshu_add_public_component(
        NAME IO.FileMapping
        HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/io/file_mapping.hpp"
        MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/io/file_mapping.cppm"
        SOURCES "${_tianshu_mapping_src}"
        PUBLIC_DEPS IO.Files
        PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/file_mapping"
    )
endif()

# S3: Budgeted allocation wrapper, single ledger, and checkpointing arena
tianshu_add_public_component(
    NAME Memory.Budgeted
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/memory/budgeted.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/resources/memory_budgeted.cppm"
    SOURCES "${PROJECT_SOURCE_DIR}/src/resources/memory_budgeted.cpp"
)

tianshu_add_public_component(
    NAME Resources.Budget
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/resources/budget.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/resources/budget.cppm"
    SOURCES "${PROJECT_SOURCE_DIR}/src/resources/budget.cpp"
)

tianshu_add_public_component(
    NAME Memory.Arena
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/memory/arena.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/resources/memory_arena.cppm"
    SOURCES "${PROJECT_SOURCE_DIR}/src/resources/memory_arena.cpp"
)

# S4: Reliable writing, neutral staging, and atomic file publication
tianshu_add_public_component(
    NAME IO.Writer
    HEADER_ONLY
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/io/writer.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/io/writer.cppm"
)

tianshu_add_public_component(
    NAME IO.Staging
    HEADER_ONLY
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/io/staging.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/io/staging.cppm"
    PUBLIC_DEPS IO.Writer
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_tianshu_publication_src "${PROJECT_SOURCE_DIR}/src/platform/file_publication/linux/file_publication_linux.cpp")
elseif(WIN32)
    set(_tianshu_publication_src "${PROJECT_SOURCE_DIR}/src/platform/file_publication/windows/file_publication_windows.cpp")
endif()

if(DEFINED _tianshu_publication_src)
    tianshu_add_public_component(
        NAME IO.FilePublication
        HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/io/file_publication.hpp"
        MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/io/file_publication.cppm"
        SOURCES "${_tianshu_publication_src}"
        PUBLIC_DEPS IO.Files
        PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/file_publication"
    )

    tianshu_add_public_component(
        NAME IO.FileStaging
        HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/io/file_staging.hpp"
        MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/io/file_staging.cppm"
        SOURCES "${PROJECT_SOURCE_DIR}/src/io/file_staging.cpp"
        PUBLIC_DEPS IO.Staging IO.Writer
        IMPL_DEPS IO.FilePublication
    )
endif()

# S5: Hierarchical budget, lease, internal slot table, tasks, handles, and buffered reader
tianshu_add_public_component(
    NAME Resources.Hierarchy
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/resources/hierarchy.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/resources/hierarchy.cppm"
    SOURCES "${PROJECT_SOURCE_DIR}/src/resources/hierarchy.cpp"
)

tianshu_add_public_component(
    NAME Resources.Lease
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/resources/lease.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/resources/lease.cppm"
    SOURCES "${PROJECT_SOURCE_DIR}/src/resources/lease.cpp"
)

tianshu_add_public_component(
    NAME Tasks.Contract
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/tasks/contract.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/concurrency/tasks_contract.cppm"
    SOURCES "${PROJECT_SOURCE_DIR}/src/concurrency/tasks_contract.cpp"
)

tianshu_add_public_component(
    NAME Handles
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/handles.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/resources/handles.cppm"
    SOURCES "${PROJECT_SOURCE_DIR}/src/resources/handles.cpp"
    PUBLIC_DEPS Resources.Lease
    IMPL_DEPS Collections.Slots
    PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src/storage"
)

tianshu_add_public_component(
    NAME Tasks.Scope
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/tasks/scope.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/concurrency/tasks_scope.cppm"
    SOURCES "${PROJECT_SOURCE_DIR}/src/concurrency/tasks_scope.cpp"
    PUBLIC_DEPS Tasks.Contract
)

tianshu_add_public_component(
    NAME IO.Buffered
    HEADER_ONLY
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/io/buffered.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/io/buffered.cppm"
    PUBLIC_DEPS IO.Reader
)

# S6: Remaining platform capabilities (SystemInfo, Memory.Virtual, Concurrency.Threads,
# DynamicLibrary, Process, IPC, and optional Process+IPC protected bridge)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_tianshu_sysinfo_src "${PROJECT_SOURCE_DIR}/src/platform/system_info/linux/system_info_linux.cpp")
    set(_tianshu_memvirt_src "${PROJECT_SOURCE_DIR}/src/platform/memory_virtual/linux/memory_virtual_linux.cpp")
    set(_tianshu_threads_src "${PROJECT_SOURCE_DIR}/src/platform/concurrency_threads/linux/threads_linux.cpp")
    set(_tianshu_threads_libs pthread)
    set(_tianshu_dynlib_src "${PROJECT_SOURCE_DIR}/src/platform/dynamic_library/linux/dynamic_library_linux.cpp")
    set(_tianshu_dynlib_libs ${CMAKE_DL_LIBS} pthread)
    set(_tianshu_process_src "${PROJECT_SOURCE_DIR}/src/platform/process/linux/process_linux.cpp")
    set(_tianshu_ipc_src "${PROJECT_SOURCE_DIR}/src/platform/ipc/linux/ipc_linux.cpp")
    set(_tianshu_bridge_src "${PROJECT_SOURCE_DIR}/src/platform/process_ipc_bridge/linux/process_ipc_bridge_linux.cpp")
elseif(WIN32)
    set(_tianshu_sysinfo_src "${PROJECT_SOURCE_DIR}/src/platform/system_info/windows/system_info_windows.cpp")
    set(_tianshu_memvirt_src "${PROJECT_SOURCE_DIR}/src/platform/memory_virtual/windows/memory_virtual_windows.cpp")
    set(_tianshu_threads_src "${PROJECT_SOURCE_DIR}/src/platform/concurrency_threads/windows/threads_windows.cpp")
    set(_tianshu_threads_libs "")
    set(_tianshu_dynlib_src "${PROJECT_SOURCE_DIR}/src/platform/dynamic_library/windows/dynamic_library_windows.cpp")
    set(_tianshu_dynlib_libs "")
    set(_tianshu_process_src "${PROJECT_SOURCE_DIR}/src/platform/process/windows/process_windows.cpp")
    set(_tianshu_ipc_src "${PROJECT_SOURCE_DIR}/src/platform/ipc/windows/ipc_windows.cpp")
    set(_tianshu_bridge_src "${PROJECT_SOURCE_DIR}/src/platform/process_ipc_bridge/windows/process_ipc_bridge_windows.cpp")
endif()

if(DEFINED _tianshu_sysinfo_src)
    tianshu_add_public_component(
        NAME SystemInfo
        HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/system_info.hpp"
        MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/platform/system_info.cppm"
        SOURCES "${_tianshu_sysinfo_src}"
        PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/system_info"
    )

    tianshu_add_public_component(
        NAME Memory.Virtual
        HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/memory/virtual.hpp"
        MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/platform/memory_virtual.cppm"
        SOURCES "${_tianshu_memvirt_src}"
        PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/memory_virtual"
    )

    tianshu_add_public_component(
        NAME Concurrency.Threads
        HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/concurrency/threads.hpp"
        MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/platform/concurrency_threads.cppm"
        SOURCES "${_tianshu_threads_src}"
        PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/concurrency_threads"
        PRIVATE_LIBS ${_tianshu_threads_libs}
    )

    tianshu_add_public_component(
        NAME DynamicLibrary
        HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/dynamic_library.hpp"
        MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/platform/dynamic_library.cppm"
        SOURCES "${_tianshu_dynlib_src}"
        PRIVATE_LIBS ${_tianshu_dynlib_libs}
    )

    tianshu_add_public_component(
        NAME Process
        HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/process.hpp"
        MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/platform/process.cppm"
        SOURCES "${_tianshu_process_src}"
        PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/process"
    )

    tianshu_add_public_component(
        NAME IPC
        HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/ipc.hpp"
        MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/platform/ipc.cppm"
        SOURCES "${_tianshu_ipc_src}"
        PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/ipc"
    )

    # Optional Process+IPC protected bridge: built and installed ONLY when BOTH Process and IPC are selected!
    tianshu_component_enabled("Process" _tianshu_has_process)
    tianshu_component_enabled("IPC" _tianshu_has_ipc)
    if(_tianshu_has_process AND _tianshu_has_ipc)
        add_library(TianShu_Bridge_ProcessIPC STATIC
            "${_tianshu_bridge_src}"
        )
        set_target_properties(TianShu_Bridge_ProcessIPC PROPERTIES
            EXPORT_NAME "Internal.ProcessIPCBridge"
            CXX_SCAN_FOR_MODULES OFF
            POSITION_INDEPENDENT_CODE ON
        )
        target_compile_features(TianShu_Bridge_ProcessIPC PUBLIC cxx_std_23)
        tianshu_apply_warnings(TianShu_Bridge_ProcessIPC PRIVATE)
        target_include_directories(TianShu_Bridge_ProcessIPC PRIVATE
            "${PROJECT_SOURCE_DIR}/src/platform/process"
            "${PROJECT_SOURCE_DIR}/src/platform/ipc"
        )
        target_link_libraries(TianShu_Bridge_ProcessIPC PRIVATE
            TianShu_Headers_Process
            TianShu_Headers_IPC
        )
        add_library(TianShu::Internal.ProcessIPCBridge ALIAS TianShu_Bridge_ProcessIPC)

        install(TARGETS TianShu_Bridge_ProcessIPC
            EXPORT TianShuBridge_ProcessIPCTargets
            ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
            LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        )
        install(EXPORT TianShuBridge_ProcessIPCTargets
            NAMESPACE "TianShu::"
            DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/TianShu"
        )
    endif()
endif()

# S7: Platform-neutral Numerics (C30) — strict IEEE 754 binary64, no implicit FMA contraction
set(_tianshu_numerics_fp_opts "")
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    set(_tianshu_numerics_fp_opts /clang:-ffp-contract=off)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    set(_tianshu_numerics_fp_opts -ffp-contract=off)
elseif(MSVC)
    set(_tianshu_numerics_fp_opts /fp:precise /fp:contract-)
endif()

tianshu_add_public_component(
    NAME Numerics
    HEADERS "${PROJECT_SOURCE_DIR}/include/tianshu/numerics.hpp"
    MODULE_FILE "${PROJECT_SOURCE_DIR}/modules/numerics/numerics.cppm"
    SOURCES
        "${PROJECT_SOURCE_DIR}/src/numerics/math_core.cpp"
        "${PROJECT_SOURCE_DIR}/src/numerics/root_core.cpp"
        "${PROJECT_SOURCE_DIR}/src/numerics/gamma_core.cpp"
        "${PROJECT_SOURCE_DIR}/src/numerics/beta_core.cpp"
        "${PROJECT_SOURCE_DIR}/src/numerics/quantile_core.cpp"
    PRIVATE_COMPILE_OPTIONS ${_tianshu_numerics_fp_opts}
)
