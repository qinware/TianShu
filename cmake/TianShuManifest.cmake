# Declarative build manifest for TianShu components.
# Must match docs/modules/overview.md and docs/engineering/verification.md#直接依赖依据.
# Verified independently by tools/verify_dependency_graph.py.

set(TIANSHU_ALL_PUBLIC_COMPONENTS
    IO.Reader
    Text.Utf
    Buffers
    IO.Files
    IO.FileReader
    IO.FileMapping
    Memory.Budgeted
    Resources.Budget
    Memory.Arena
    IO.Writer
    IO.Staging
    IO.FilePublication
    IO.FileStaging
    Resources.Hierarchy
    Resources.Lease
    Tasks.Contract
    Handles
    Tasks.Scope
    IO.Buffered
    SystemInfo
    Memory.Virtual
    Concurrency.Threads
    DynamicLibrary
    Process
    IPC
    Numerics
)

set(TIANSHU_ALL_INTERNAL_RESPONSIBILITIES
    IO.MemoryReader
    Diagnostics
    Memory.Tracked
    Collections.Slots
)

# Direct interface dependencies (12 total across all 29 internal responsibilities)
set(TIANSHU_INTERFACE_DEPS_IO.Reader "")
set(TIANSHU_INTERFACE_DEPS_Text.Utf "")
set(TIANSHU_INTERFACE_DEPS_Buffers "")
set(TIANSHU_INTERFACE_DEPS_IO.MemoryReader "IO.Reader;Buffers")
set(TIANSHU_INTERFACE_DEPS_IO.Files "")
set(TIANSHU_INTERFACE_DEPS_IO.FileReader "IO.Reader")
set(TIANSHU_INTERFACE_DEPS_IO.FileMapping "IO.Files")
set(TIANSHU_INTERFACE_DEPS_Memory.Budgeted "")
set(TIANSHU_INTERFACE_DEPS_Resources.Budget "")
set(TIANSHU_INTERFACE_DEPS_Memory.Arena "")
set(TIANSHU_INTERFACE_DEPS_Diagnostics "")
set(TIANSHU_INTERFACE_DEPS_Memory.Tracked "Diagnostics")
set(TIANSHU_INTERFACE_DEPS_IO.Writer "")
set(TIANSHU_INTERFACE_DEPS_IO.Staging "IO.Writer")
set(TIANSHU_INTERFACE_DEPS_IO.FilePublication "IO.Files")
set(TIANSHU_INTERFACE_DEPS_IO.FileStaging "IO.Staging;IO.Writer")
set(TIANSHU_INTERFACE_DEPS_Resources.Hierarchy "")
set(TIANSHU_INTERFACE_DEPS_Resources.Lease "")
set(TIANSHU_INTERFACE_DEPS_Collections.Slots "")
set(TIANSHU_INTERFACE_DEPS_Tasks.Contract "")
set(TIANSHU_INTERFACE_DEPS_Handles "Resources.Lease")
set(TIANSHU_INTERFACE_DEPS_Tasks.Scope "Tasks.Contract")
set(TIANSHU_INTERFACE_DEPS_IO.Buffered "IO.Reader")
set(TIANSHU_INTERFACE_DEPS_SystemInfo "")
set(TIANSHU_INTERFACE_DEPS_Memory.Virtual "")
set(TIANSHU_INTERFACE_DEPS_Concurrency.Threads "")
set(TIANSHU_INTERFACE_DEPS_DynamicLibrary "")
set(TIANSHU_INTERFACE_DEPS_Process "")
set(TIANSHU_INTERFACE_DEPS_IPC "")
set(TIANSHU_INTERFACE_DEPS_Numerics "")

# Direct implementation dependencies (3 total across all 30 internal responsibilities)
set(TIANSHU_IMPL_DEPS_IO.Reader "")
set(TIANSHU_IMPL_DEPS_Text.Utf "")
set(TIANSHU_IMPL_DEPS_Buffers "")
set(TIANSHU_IMPL_DEPS_IO.MemoryReader "")
set(TIANSHU_IMPL_DEPS_IO.Files "")
set(TIANSHU_IMPL_DEPS_IO.FileReader "IO.Files")
set(TIANSHU_IMPL_DEPS_IO.FileMapping "")
set(TIANSHU_IMPL_DEPS_Memory.Budgeted "")
set(TIANSHU_IMPL_DEPS_Resources.Budget "")
set(TIANSHU_IMPL_DEPS_Memory.Arena "")
set(TIANSHU_IMPL_DEPS_Diagnostics "")
set(TIANSHU_IMPL_DEPS_Memory.Tracked "")
set(TIANSHU_IMPL_DEPS_IO.Writer "")
set(TIANSHU_IMPL_DEPS_IO.Staging "")
set(TIANSHU_IMPL_DEPS_IO.FilePublication "")
set(TIANSHU_IMPL_DEPS_IO.FileStaging "IO.FilePublication")
set(TIANSHU_IMPL_DEPS_Resources.Hierarchy "")
set(TIANSHU_IMPL_DEPS_Resources.Lease "")
set(TIANSHU_IMPL_DEPS_Collections.Slots "")
set(TIANSHU_IMPL_DEPS_Tasks.Contract "")
set(TIANSHU_IMPL_DEPS_Handles "Collections.Slots")
set(TIANSHU_IMPL_DEPS_Tasks.Scope "")
set(TIANSHU_IMPL_DEPS_IO.Buffered "")
set(TIANSHU_IMPL_DEPS_SystemInfo "")
set(TIANSHU_IMPL_DEPS_Memory.Virtual "")
set(TIANSHU_IMPL_DEPS_Concurrency.Threads "")
set(TIANSHU_IMPL_DEPS_DynamicLibrary "")
set(TIANSHU_IMPL_DEPS_Process "")
set(TIANSHU_IMPL_DEPS_IPC "")
set(TIANSHU_IMPL_DEPS_Numerics "")

# Architectural layers for static direction checks
set(TIANSHU_LAYER_IO.Reader "neutral")
set(TIANSHU_LAYER_Text.Utf "neutral")
set(TIANSHU_LAYER_Buffers "neutral")
set(TIANSHU_LAYER_IO.MemoryReader "neutral")
set(TIANSHU_LAYER_IO.Files "platform")
set(TIANSHU_LAYER_IO.FileReader "adapter")
set(TIANSHU_LAYER_IO.FileMapping "platform")
set(TIANSHU_LAYER_Memory.Budgeted "neutral")
set(TIANSHU_LAYER_Resources.Budget "neutral")
set(TIANSHU_LAYER_Memory.Arena "neutral")
set(TIANSHU_LAYER_Diagnostics "neutral")
set(TIANSHU_LAYER_Memory.Tracked "neutral")
set(TIANSHU_LAYER_IO.Writer "neutral")
set(TIANSHU_LAYER_IO.Staging "neutral")
set(TIANSHU_LAYER_IO.FilePublication "platform")
set(TIANSHU_LAYER_IO.FileStaging "adapter")
set(TIANSHU_LAYER_Resources.Hierarchy "neutral")
set(TIANSHU_LAYER_Resources.Lease "neutral")
set(TIANSHU_LAYER_Collections.Slots "neutral")
set(TIANSHU_LAYER_Tasks.Contract "neutral")
set(TIANSHU_LAYER_Handles "neutral")
set(TIANSHU_LAYER_Tasks.Scope "neutral")
set(TIANSHU_LAYER_IO.Buffered "neutral")
set(TIANSHU_LAYER_SystemInfo "platform")
set(TIANSHU_LAYER_Memory.Virtual "platform")
set(TIANSHU_LAYER_Concurrency.Threads "platform")
set(TIANSHU_LAYER_DynamicLibrary "platform")
set(TIANSHU_LAYER_Process "platform")
set(TIANSHU_LAYER_IPC "platform")
set(TIANSHU_LAYER_Numerics "neutral")

function(tianshu_resolve_closure requested out_var)
    set(_all_valid ${TIANSHU_ALL_PUBLIC_COMPONENTS} ${TIANSHU_ALL_INTERNAL_RESPONSIBILITIES})
    set(_queue "")
    foreach(_item IN LISTS requested)
        string(REGEX REPLACE "^Headers\\." "" _base "${_item}")
        if(NOT _base IN_LIST _all_valid)
            message(FATAL_ERROR "TianShu: unknown component '${_item}'")
        endif()
        list(APPEND _queue "${_base}")
    endforeach()

    set(_visited "")
    while(_queue)
        list(POP_FRONT _queue _cur)
        if(_cur IN_LIST _visited)
            continue()
        endif()
        list(APPEND _visited "${_cur}")
        foreach(_dep IN LISTS TIANSHU_INTERFACE_DEPS_${_cur} TIANSHU_IMPL_DEPS_${_cur})
            if(NOT _dep IN_LIST _visited)
                list(APPEND _queue "${_dep}")
            endif()
        endforeach()
    endwhile()

    set(${out_var} "${_visited}" PARENT_SCOPE)
endfunction()
