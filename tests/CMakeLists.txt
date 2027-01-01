if(TIANSHU_BUILD_HARNESS)
    add_executable(tianshu_test_h00_baseline harness/test_h00_baseline.cpp)
    target_compile_features(tianshu_test_h00_baseline PRIVATE cxx_std_23)
    target_include_directories(tianshu_test_h00_baseline PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/support")
    tianshu_apply_warnings(tianshu_test_h00_baseline PRIVATE)
    set_target_properties(tianshu_test_h00_baseline PROPERTIES CXX_SCAN_FOR_MODULES OFF)
    add_test(NAME H00.BaselineFaultSequences COMMAND tianshu_test_h00_baseline)

    if(TARGET TianShu::Headers.Text.Utf AND TARGET TianShu::Headers.Buffers AND
       TARGET TianShu::Headers.IO.Files AND TARGET TianShu::Headers.IO.FileReader AND
       TARGET TianShu::Headers.IO.FileMapping AND TARGET TianShu::Headers.Memory.Arena AND
       TARGET TianShu::Headers.Memory.Budgeted AND TARGET TianShu::Headers.Resources.Budget AND
       TARGET TianShu::Headers.Resources.Hierarchy AND TARGET TianShu::Headers.Handles AND
       TARGET TianShu::Headers.Tasks.Scope)
        add_executable(tianshu_bench harness/bench_tianshu.cpp)
        target_compile_features(tianshu_bench PRIVATE cxx_std_23)
        target_link_libraries(tianshu_bench PRIVATE
            TianShu::Headers.Text.Utf TianShu::Headers.Buffers
            TianShu::Headers.IO.Files TianShu::Headers.IO.FileReader
            TianShu::Headers.IO.FileMapping TianShu::Headers.Memory.Arena
            TianShu::Headers.Memory.Budgeted TianShu::Headers.Resources.Budget
            TianShu::Headers.Resources.Hierarchy TianShu::Headers.Handles
            TianShu::Headers.Tasks.Scope)
        tianshu_apply_warnings(tianshu_bench PRIVATE)
        set_target_properties(tianshu_bench PROPERTIES CXX_SCAN_FOR_MODULES OFF)
    endif()
endif()

function(tianshu_add_unit_test test_name target_name source_file)
    cmake_parse_arguments(ARG "" "" "LIBS;INCLUDES" ${ARGN})
    add_executable(${target_name} ${source_file})
    target_compile_features(${target_name} PRIVATE cxx_std_23)
    target_include_directories(${target_name} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/support"
        ${ARG_INCLUDES}
    )
    target_link_libraries(${target_name} PRIVATE ${ARG_LIBS})
    tianshu_apply_warnings(${target_name} PRIVATE)
    set_target_properties(${target_name} PROPERTIES CXX_SCAN_FOR_MODULES OFF)
    add_test(NAME ${test_name} COMMAND ${target_name})
endfunction()

if(TIANSHU_BUILD_TESTS)
    # S1 tests
    if(TARGET TianShu::Headers.IO.Reader)
        tianshu_add_unit_test(C01.IO.Reader tianshu_test_io_reader io/test_io_reader.cpp
            LIBS TianShu::Headers.IO.Reader)
    endif()
    if(TARGET TianShu::Headers.Text.Utf)
        tianshu_add_unit_test(C02.Text.Utf tianshu_test_text_utf storage/test_text_utf.cpp
            LIBS TianShu::Headers.Text.Utf)
    endif()
    if(TARGET TianShu::Headers.Buffers)
        tianshu_add_unit_test(C03.Buffers tianshu_test_buffers storage/test_buffers.cpp
            LIBS TianShu::Headers.Buffers)
    endif()
    if(TARGET TianShu::Headers.IO.Reader AND TARGET TianShu::Headers.Buffers)
        tianshu_add_unit_test(C04.IO.MemoryReader tianshu_test_memory_reader io/test_memory_reader.cpp
            LIBS TianShu::Headers.IO.Reader TianShu::Headers.Buffers
            INCLUDES "${PROJECT_SOURCE_DIR}/examples")
    endif()
    if(TARGET TianShu::Headers.IO.Reader AND TARGET TianShu::Headers.Buffers AND TARGET TianShu::Headers.Text.Utf)
        tianshu_add_unit_test(V01.SegmentedText tianshu_test_v01 integration/test_v01_segmented_text.cpp
            LIBS TianShu::Headers.IO.Reader TianShu::Headers.Buffers TianShu::Headers.Text.Utf
            INCLUDES "${PROJECT_SOURCE_DIR}/examples")
    endif()

    # S2 tests
    if(TARGET TianShu::Headers.IO.Files)
        tianshu_add_unit_test(C05.IO.Files tianshu_test_io_files platform/test_io_files.cpp
            LIBS TianShu::Headers.IO.Files)
    endif()
    if(TARGET TianShu::Headers.IO.FileReader)
        tianshu_add_unit_test(C06.IO.FileReader tianshu_test_file_reader io/test_file_reader.cpp
            LIBS TianShu::Headers.IO.FileReader)
    endif()
    if(TARGET TianShu::Headers.IO.FileMapping)
        tianshu_add_unit_test(C07.IO.FileMapping tianshu_test_file_mapping platform/test_file_mapping.cpp
            LIBS TianShu::Headers.IO.FileMapping)
    endif()
    if(TARGET TianShu::Headers.IO.Reader AND TARGET TianShu::Headers.IO.Files AND TARGET TianShu::Headers.IO.FileMapping)
        tianshu_add_unit_test(V02.VerifiedFile tianshu_test_v02 integration/test_v02_verified_file.cpp
            LIBS TianShu::Headers.IO.Reader TianShu::Headers.IO.Files TianShu::Headers.IO.FileMapping)
    endif()

    # S3 tests
    if(TARGET TianShu::Headers.Memory.Budgeted)
        tianshu_add_unit_test(C08.Memory.Budgeted tianshu_test_memory_budgeted resources/test_memory_budgeted.cpp
            LIBS TianShu::Headers.Memory.Budgeted)
    endif()
    if(TARGET TianShu::Headers.Resources.Budget)
        tianshu_add_unit_test(C09.Resources.Budget tianshu_test_resources_budget resources/test_resources_budget.cpp
            LIBS TianShu::Headers.Resources.Budget)
    endif()
    if(TARGET TianShu::Headers.Memory.Arena)
        tianshu_add_unit_test(C10.Memory.Arena tianshu_test_memory_arena resources/test_memory_arena.cpp
            LIBS TianShu::Headers.Memory.Arena)
    endif()
    tianshu_add_unit_test(C11.Diagnostics tianshu_test_diagnostics concurrency/test_diagnostics.cpp)
    tianshu_add_unit_test(C12.Memory.Tracked tianshu_test_memory_tracked resources/test_memory_tracked.cpp)
    if(TARGET TianShu::Headers.Memory.Budgeted AND TARGET TianShu::Headers.Resources.Budget AND TARGET TianShu::Headers.Memory.Arena)
        tianshu_add_unit_test(V03.BudgetedArena tianshu_test_v03 integration/test_v03_budgeted_arena.cpp
            LIBS TianShu::Headers.Memory.Budgeted TianShu::Headers.Resources.Budget TianShu::Headers.Memory.Arena)
    endif()
    if(TARGET TianShu::Headers.IO.Reader AND TARGET TianShu::Headers.Buffers AND
       TARGET TianShu::Headers.Memory.Budgeted AND TARGET TianShu::Headers.Resources.Budget AND
       TARGET TianShu::Headers.Memory.Arena)
        tianshu_add_unit_test(V04.RewindDelayedRelease tianshu_test_v04 integration/test_v04_rewind_delayed_release.cpp
            LIBS TianShu::Headers.IO.Reader TianShu::Headers.Buffers
                 TianShu::Headers.Memory.Budgeted TianShu::Headers.Resources.Budget TianShu::Headers.Memory.Arena
            INCLUDES "${PROJECT_SOURCE_DIR}/examples")
    endif()

    # S4 tests
    if(TARGET TianShu::Headers.IO.Writer)
        tianshu_add_unit_test(C13.IO.Writer tianshu_test_io_writer io/test_io_writer.cpp
            LIBS TianShu::Headers.IO.Writer)
    endif()
    if(TARGET TianShu::Headers.IO.Staging)
        tianshu_add_unit_test(C14.IO.Staging tianshu_test_io_staging io/test_io_staging.cpp
            LIBS TianShu::Headers.IO.Staging)
    endif()
    if(TARGET TianShu::Headers.IO.FilePublication)
        tianshu_add_unit_test(C15.IO.FilePublication tianshu_test_file_publication platform/test_file_publication.cpp
            LIBS TianShu::Headers.IO.FilePublication)
    endif()
    if(TARGET TianShu::Headers.IO.FileStaging)
        tianshu_add_unit_test(C16.IO.FileStaging tianshu_test_file_staging io/test_file_staging.cpp
            LIBS TianShu::Headers.IO.FileStaging)
    endif()
    if(TARGET TianShu::Headers.IO.Staging AND TARGET TianShu::Headers.IO.FileStaging)
        tianshu_add_unit_test(V05.CommitRecovery tianshu_test_v05 integration/test_v05_commit_recovery.cpp
            LIBS TianShu::Headers.IO.Staging TianShu::Headers.IO.FileStaging)
    endif()
    if(TARGET TianShu::Headers.Text.Utf AND TARGET TianShu::Headers.IO.FileReader AND
       TARGET TianShu::Headers.Resources.Budget AND TARGET TianShu::Headers.IO.FileStaging)
        tianshu_add_unit_test(V06.BudgetedFileRW tianshu_test_v06 integration/test_v06_budgeted_file_rw.cpp
            LIBS TianShu::Headers.Text.Utf TianShu::Headers.IO.FileReader
                 TianShu::Headers.Resources.Budget TianShu::Headers.IO.FileStaging)
    endif()
    if(TARGET TianShu::Headers.Text.Utf AND TARGET TianShu::Headers.Buffers AND
       TARGET TianShu::Headers.Resources.Budget AND TARGET TianShu::Headers.IO.FileStaging)
        tianshu_add_unit_test(V07.ImmutableOutput tianshu_test_v07 integration/test_v07_immutable_output.cpp
            LIBS TianShu::Headers.Text.Utf TianShu::Headers.Buffers
                 TianShu::Headers.Resources.Budget TianShu::Headers.IO.FileStaging)
    endif()

    # S5 tests
    if(TARGET TianShu::Headers.Resources.Hierarchy)
        tianshu_add_unit_test(C17.Resources.Hierarchy tianshu_test_resources_hierarchy resources/test_resources_hierarchy.cpp
            LIBS TianShu::Headers.Resources.Hierarchy)
    endif()
    if(TARGET TianShu::Headers.Resources.Lease)
        tianshu_add_unit_test(C18.Resources.Lease tianshu_test_resources_lease resources/test_resources_lease.cpp
            LIBS TianShu::Headers.Resources.Lease)
    endif()
    tianshu_add_unit_test(C19.Collections.Slots tianshu_test_slots storage/test_slots.cpp)
    if(TARGET TianShu::Headers.Tasks.Contract)
        tianshu_add_unit_test(C20.Tasks.Contract tianshu_test_tasks_contract concurrency/test_tasks_contract.cpp
            LIBS TianShu::Headers.Tasks.Contract)
    endif()
    if(TARGET TianShu::Headers.Handles)
        tianshu_add_unit_test(C21.Handles tianshu_test_handles resources/test_handles.cpp
            LIBS TianShu::Headers.Handles)
    endif()
    if(TARGET TianShu::Headers.Tasks.Scope)
        tianshu_add_unit_test(C22.Tasks.Scope tianshu_test_tasks_scope concurrency/test_tasks_scope.cpp
            LIBS TianShu::Headers.Tasks.Scope)
    endif()
    if(TARGET TianShu::Headers.IO.Buffered)
        tianshu_add_unit_test(C23.IO.Buffered tianshu_test_io_buffered io/test_io_buffered.cpp
            LIBS TianShu::Headers.IO.Buffered)
    endif()
    if(TARGET TianShu::Headers.Memory.Budgeted AND TARGET TianShu::Headers.Resources.Budget AND
       TARGET TianShu::Headers.Resources.Hierarchy)
        tianshu_add_unit_test(V08.SharedLimit tianshu_test_v08 integration/test_v08_shared_limit.cpp
            LIBS TianShu::Headers.Memory.Budgeted TianShu::Headers.Resources.Budget
                 TianShu::Headers.Resources.Hierarchy)
    endif()
    if(TARGET TianShu::Headers.Buffers AND TARGET TianShu::Headers.IO.FileReader AND
       TARGET TianShu::Headers.Memory.Budgeted AND TARGET TianShu::Headers.Resources.Budget AND
       TARGET TianShu::Headers.Resources.Lease AND TARGET TianShu::Headers.Tasks.Scope)
        tianshu_add_unit_test(V09.AsyncRead tianshu_test_v09 integration/test_v09_async_read.cpp
            LIBS TianShu::Headers.Buffers TianShu::Headers.IO.FileReader
                 TianShu::Headers.Memory.Budgeted TianShu::Headers.Resources.Budget
                 TianShu::Headers.Resources.Lease TianShu::Headers.Tasks.Scope
            INCLUDES "${PROJECT_SOURCE_DIR}/examples")
    endif()
    if(TARGET TianShu::Headers.Memory.Budgeted AND TARGET TianShu::Headers.Resources.Budget AND
       TARGET TianShu::Headers.Memory.Arena AND TARGET TianShu::Headers.Handles)
        tianshu_add_unit_test(V10.BatchObjects tianshu_test_v10 integration/test_v10_batch_objects.cpp
            LIBS TianShu::Headers.Memory.Budgeted TianShu::Headers.Resources.Budget
                 TianShu::Headers.Memory.Arena TianShu::Headers.Handles)
    endif()
    if(TARGET TianShu::Headers.Buffers AND TARGET TianShu::Headers.IO.Buffered)
        tianshu_add_unit_test(V11.OwningWindow tianshu_test_v11 integration/test_v11_owning_window.cpp
            LIBS TianShu::Headers.Buffers TianShu::Headers.IO.Buffered
            INCLUDES "${PROJECT_SOURCE_DIR}/examples")
    endif()
    if(TARGET TianShu::Headers.Memory.Budgeted AND TARGET TianShu::Headers.Resources.Hierarchy AND
       TARGET TianShu::Headers.Tasks.Scope AND TARGET TianShu::Headers.IO.Buffered)
        tianshu_add_unit_test(V12.HierarchyRangeRead tianshu_test_v12 integration/test_v12_hierarchy_range_read.cpp
            LIBS TianShu::Headers.Memory.Budgeted TianShu::Headers.Resources.Hierarchy
                 TianShu::Headers.Tasks.Scope TianShu::Headers.IO.Buffered)
    endif()
    if(TARGET TianShu::Headers.IO.FileStaging AND TARGET TianShu::Headers.Tasks.Scope)
        tianshu_add_unit_test(V13.AsyncPublish tianshu_test_v13 integration/test_v13_async_publish.cpp
            LIBS TianShu::Headers.IO.FileStaging TianShu::Headers.Tasks.Scope)
    endif()

    # S6 tests
    if(TARGET TianShu::Headers.SystemInfo)
        tianshu_add_unit_test(C24.SystemInfo tianshu_test_system_info platform/test_system_info.cpp
            LIBS TianShu::Headers.SystemInfo
            INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/system_info")
    endif()
    if(TARGET TianShu::Headers.Memory.Virtual)
        tianshu_add_unit_test(C25.Memory.Virtual tianshu_test_memory_virtual platform/test_memory_virtual.cpp
            LIBS TianShu::Headers.Memory.Virtual
            INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/memory_virtual")
    endif()
    if(TARGET TianShu::Headers.Concurrency.Threads)
        tianshu_add_unit_test(C26.Concurrency.Threads tianshu_test_concurrency_threads platform/test_concurrency_threads.cpp
            LIBS TianShu::Headers.Concurrency.Threads
            INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/concurrency_threads")
    endif()
    if(TARGET TianShu::Headers.DynamicLibrary)
        add_library(tianshu_test_plugin SHARED platform/test_plugin_lib.cpp)
        target_compile_features(tianshu_test_plugin PRIVATE cxx_std_23)
        tianshu_apply_warnings(tianshu_test_plugin PRIVATE)
        set_target_properties(tianshu_test_plugin PROPERTIES CXX_SCAN_FOR_MODULES OFF)

        add_library(tianshu_test_a06_a SHARED platform/test_a06_plugin_a.cpp)
        target_compile_features(tianshu_test_a06_a PRIVATE cxx_std_23)
        if(NOT WIN32)
            target_compile_options(tianshu_test_a06_a PRIVATE -fvisibility=hidden)
        endif()
        target_link_libraries(tianshu_test_a06_a PRIVATE TianShu::Headers.Buffers TianShu::Headers.Resources.Budget)
        tianshu_apply_warnings(tianshu_test_a06_a PRIVATE)
        set_target_properties(tianshu_test_a06_a PROPERTIES CXX_SCAN_FOR_MODULES OFF)

        add_library(tianshu_test_a06_b SHARED platform/test_a06_plugin_b.cpp)
        target_compile_features(tianshu_test_a06_b PRIVATE cxx_std_23)
        if(NOT WIN32)
            target_compile_options(tianshu_test_a06_b PRIVATE -fvisibility=hidden)
        endif()
        target_link_libraries(tianshu_test_a06_b PRIVATE TianShu::Headers.Buffers TianShu::Headers.Resources.Budget)
        tianshu_apply_warnings(tianshu_test_a06_b PRIVATE)
        set_target_properties(tianshu_test_a06_b PROPERTIES CXX_SCAN_FOR_MODULES OFF)

        tianshu_add_unit_test(C27.DynamicLibrary tianshu_test_dynamic_library platform/test_dynamic_library.cpp
            LIBS TianShu::Headers.DynamicLibrary)
        target_compile_definitions(tianshu_test_dynamic_library PRIVATE
            TIANSHU_TEST_PLUGIN_DIR="$<TARGET_FILE_DIR:tianshu_test_plugin>"
            TIANSHU_TEST_PLUGIN_FILE="$<TARGET_FILE_NAME:tianshu_test_plugin>"
            TIANSHU_TEST_A06_A_FILE="$<TARGET_FILE_NAME:tianshu_test_a06_a>"
            TIANSHU_TEST_A06_B_FILE="$<TARGET_FILE_NAME:tianshu_test_a06_b>")
        add_dependencies(tianshu_test_dynamic_library tianshu_test_plugin tianshu_test_a06_a tianshu_test_a06_b)
    endif()
    if(TARGET TianShu::Headers.Process)
        tianshu_add_unit_test(C28.Process tianshu_test_process platform/test_process.cpp
            LIBS TianShu::Headers.Process
            INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/process")
    endif()
    if(TARGET TianShu::Headers.IPC)
        tianshu_add_unit_test(C29.IPC tianshu_test_ipc platform/test_ipc.cpp
            LIBS TianShu::Headers.IPC
            INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/ipc")
    endif()
    if(TARGET TianShu::Headers.Process AND TARGET TianShu::Headers.IPC AND TARGET TianShu::Internal.ProcessIPCBridge)
        tianshu_add_unit_test(V14.ProcessIPC tianshu_test_v14 integration/test_v14_process_ipc.cpp
            LIBS TianShu::Headers.Process TianShu::Headers.IPC
                 "$<LINK_LIBRARY:WHOLE_ARCHIVE,TianShu::Internal.ProcessIPCBridge>"
            INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/process" "${PROJECT_SOURCE_DIR}/src/platform/ipc")
    endif()
    if(TARGET TianShu::Headers.Handles AND TARGET TianShu::Headers.Process AND
       TARGET TianShu::Headers.IPC AND TARGET TianShu::Internal.ProcessIPCBridge)
        tianshu_add_unit_test(V15.LocalHandlesIPC tianshu_test_v15 integration/test_v15_local_handles_ipc.cpp
            LIBS TianShu::Headers.Handles TianShu::Headers.Process TianShu::Headers.IPC
                 "$<LINK_LIBRARY:WHOLE_ARCHIVE,TianShu::Internal.ProcessIPCBridge>"
            INCLUDES "${PROJECT_SOURCE_DIR}/src/platform/ipc")
    endif()

    # Deterministic performance & zero-alloc verification suite (P01-P06)
    if(TARGET TianShu::Headers.IO.Reader AND TARGET TianShu::Headers.Text.Utf AND
       TARGET TianShu::Headers.Buffers AND TARGET TianShu::Headers.IO.Buffered AND
       TARGET TianShu::Headers.Memory.Arena AND TARGET TianShu::Headers.Memory.Budgeted AND
       TARGET TianShu::Headers.Resources.Budget AND TARGET TianShu::Headers.Resources.Hierarchy AND
       TARGET TianShu::Headers.Tasks.Scope)
        tianshu_add_unit_test(Perf.P01_P06 tianshu_test_perf_p01_p06 harness/test_perf_p01_p07.cpp
            LIBS TianShu::Headers.IO.Reader TianShu::Headers.Text.Utf TianShu::Headers.Buffers
                 TianShu::Headers.IO.Buffered TianShu::Headers.Memory.Arena
                 TianShu::Headers.Memory.Budgeted TianShu::Headers.Resources.Budget
                 TianShu::Headers.Resources.Hierarchy TianShu::Headers.Tasks.Scope
            INCLUDES "${PROJECT_SOURCE_DIR}/examples")
    endif()

    # Exhaustive E01-E07 fault-injection & branch coverage suite
    if(TARGET TianShu::Headers.IO.Reader AND TARGET TianShu::Headers.Text.Utf AND
       TARGET TianShu::Headers.Buffers AND TARGET TianShu::Headers.IO.Files AND
       TARGET TianShu::Headers.IO.FileReader AND TARGET TianShu::Headers.IO.FileMapping AND
       TARGET TianShu::Headers.Memory.Budgeted AND TARGET TianShu::Headers.Resources.Budget AND
       TARGET TianShu::Headers.Memory.Arena AND TARGET TianShu::Headers.IO.Writer AND
       TARGET TianShu::Headers.IO.Staging AND TARGET TianShu::Headers.IO.FilePublication AND
       TARGET TianShu::Headers.IO.FileStaging AND TARGET TianShu::Headers.Resources.Hierarchy AND
       TARGET TianShu::Headers.Resources.Lease AND TARGET TianShu::Headers.Tasks.Contract AND
       TARGET TianShu::Headers.Handles AND TARGET TianShu::Headers.Tasks.Scope AND
       TARGET TianShu::Headers.IO.Buffered AND TARGET TianShu::Headers.SystemInfo AND
       TARGET TianShu::Headers.Memory.Virtual AND TARGET TianShu::Headers.Concurrency.Threads AND
       TARGET TianShu::Headers.DynamicLibrary AND TARGET TianShu::Headers.Process AND
       TARGET TianShu::Headers.IPC)
        tianshu_add_unit_test(Harness.ExhaustiveEdgeCases tianshu_test_exhaustive_edges
            harness/test_exhaustive_edge_cases.cpp
            LIBS TianShu::Headers.IO.Reader TianShu::Headers.Text.Utf TianShu::Headers.Buffers
                 TianShu::Headers.IO.Files TianShu::Headers.IO.FileReader TianShu::Headers.IO.FileMapping
                 TianShu::Headers.Memory.Budgeted TianShu::Headers.Resources.Budget TianShu::Headers.Memory.Arena
                 TianShu::Headers.IO.Writer TianShu::Headers.IO.Staging TianShu::Headers.IO.FilePublication
                 TianShu::Headers.IO.FileStaging TianShu::Headers.Resources.Hierarchy TianShu::Headers.Resources.Lease
                 TianShu::Headers.Tasks.Contract TianShu::Headers.Handles TianShu::Headers.Tasks.Scope
                 TianShu::Headers.IO.Buffered TianShu::Headers.SystemInfo TianShu::Headers.Memory.Virtual
                 TianShu::Headers.Concurrency.Threads TianShu::Headers.DynamicLibrary
                 TianShu::Headers.Process TianShu::Headers.IPC
            INCLUDES "${PROJECT_SOURCE_DIR}/src/storage")
    endif()

    # S7: Numerics unit tests, dual-entry observation emitters, and P08 regional benchmark
    if(TARGET TianShu::Headers.Numerics)
        set(_tianshu_test_numerics_fp_opts "")
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            set(_tianshu_test_numerics_fp_opts /clang:-ffp-contract=off)
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
            set(_tianshu_test_numerics_fp_opts -ffp-contract=off)
        elseif(MSVC)
            set(_tianshu_test_numerics_fp_opts /fp:precise /fp:contract-)
        endif()

        tianshu_add_unit_test(C30.Numerics tianshu_test_numerics numerics/test_numerics.cpp
            LIBS TianShu::Headers.Numerics)
        if(_tianshu_test_numerics_fp_opts)
            target_compile_options(tianshu_test_numerics PRIVATE ${_tianshu_test_numerics_fp_opts})
        endif()

        add_executable(tianshu_numerics_emit_header numerics/emit_observations.cpp)
        target_compile_features(tianshu_numerics_emit_header PRIVATE cxx_std_23)
        target_link_libraries(tianshu_numerics_emit_header PRIVATE TianShu::Headers.Numerics)
        tianshu_apply_warnings(tianshu_numerics_emit_header PRIVATE)
        if(_tianshu_test_numerics_fp_opts)
            target_compile_options(tianshu_numerics_emit_header PRIVATE ${_tianshu_test_numerics_fp_opts})
        endif()
        set_target_properties(tianshu_numerics_emit_header PROPERTIES CXX_SCAN_FOR_MODULES OFF)

        if(TARGET TianShu::Numerics)
            add_executable(tianshu_numerics_emit_module numerics/emit_observations.cpp)
            target_compile_features(tianshu_numerics_emit_module PRIVATE cxx_std_23)
            target_compile_definitions(tianshu_numerics_emit_module PRIVATE TIANSHU_USE_MODULE=1)
            target_link_libraries(tianshu_numerics_emit_module PRIVATE TianShu::Numerics)
            tianshu_apply_warnings(tianshu_numerics_emit_module PRIVATE)
            if(_tianshu_test_numerics_fp_opts)
                target_compile_options(tianshu_numerics_emit_module PRIVATE ${_tianshu_test_numerics_fp_opts})
            endif()
            set_target_properties(tianshu_numerics_emit_module PROPERTIES CXX_SCAN_FOR_MODULES ON)
        endif()

        add_executable(tianshu_bench_numerics benchmarks/bench_numerics.cpp)
        target_compile_features(tianshu_bench_numerics PRIVATE cxx_std_23)
        target_link_libraries(tianshu_bench_numerics PRIVATE TianShu::Headers.Numerics)
        tianshu_apply_warnings(tianshu_bench_numerics PRIVATE)
        if(_tianshu_test_numerics_fp_opts)
            target_compile_options(tianshu_bench_numerics PRIVATE ${_tianshu_test_numerics_fp_opts})
        endif()
        set_target_properties(tianshu_bench_numerics PROPERTIES CXX_SCAN_FOR_MODULES OFF)
    endif()
endif()
