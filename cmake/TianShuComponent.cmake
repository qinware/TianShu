# Helper functions to define dual-entry (Header + C++23 Named Module) components.
# Single source of truth: public header defines declarations/templates;
# module interface includes the public header in the global module fragment and
# explicitly exports public symbols; compiled implementation is shared by both entries.

include(GNUInstallDirs)

function(tianshu_apply_warnings target_name visibility)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(${target_name} ${visibility}
            /W4 /WX /utf-8 -Wconversion -Wsign-conversion -Wno-unused-command-line-argument
        )
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target_name} ${visibility}
            -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror
        )
    elseif(MSVC)
        target_compile_options(${target_name} ${visibility}
            /W4 /WX /utf-8
        )
    endif()
endfunction()

function(tianshu_component_enabled comp out_var)
    if("${comp}" IN_LIST TIANSHU_SELECTED_CLOSURE)
        set(${out_var} TRUE PARENT_SCOPE)
    else()
        set(${out_var} FALSE PARENT_SCOPE)
    endif()
endfunction()

function(tianshu_add_public_component)
    cmake_parse_arguments(ARG
        "HEADER_ONLY"
        "NAME;MODULE_FILE"
        "HEADERS;SOURCES;PUBLIC_DEPS;IMPL_DEPS;PRIVATE_LIBS;PRIVATE_INCLUDES;PRIVATE_COMPILE_OPTIONS"
        ${ARGN}
    )

    if(NOT ARG_NAME)
        message(FATAL_ERROR "tianshu_add_public_component requires NAME")
    endif()

    tianshu_component_enabled("${ARG_NAME}" _enabled)
    if(NOT _enabled)
        return()
    endif()

    string(REPLACE "." "_" _safe "${ARG_NAME}")
    set(_hdr_target "TianShu_Headers_${_safe}")
    set(_mod_target "TianShu_Module_${_safe}")

    # 1. Header entry target (also carries compiled non-inline implementation when present)
    if(ARG_HEADER_ONLY OR NOT ARG_SOURCES)
        add_library(${_hdr_target} INTERFACE)
        set(_vis INTERFACE)
    else()
        add_library(${_hdr_target} STATIC ${ARG_SOURCES})
        set(_vis PUBLIC)
        set_target_properties(${_hdr_target} PROPERTIES
            CXX_SCAN_FOR_MODULES OFF
            POSITION_INDEPENDENT_CODE ON
        )
        tianshu_apply_warnings(${_hdr_target} PRIVATE)
    endif()

    set_target_properties(${_hdr_target} PROPERTIES
        EXPORT_NAME "Headers.${ARG_NAME}"
    )
    target_compile_features(${_hdr_target} ${_vis} cxx_std_23)
    target_sources(${_hdr_target}
        ${_vis}
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
            FILES ${ARG_HEADERS}
    )

    if(ARG_PRIVATE_COMPILE_OPTIONS AND NOT _vis STREQUAL "INTERFACE")
        target_compile_options(${_hdr_target} PRIVATE ${ARG_PRIVATE_COMPILE_OPTIONS})
    endif()

    if(ARG_PRIVATE_INCLUDES AND NOT _vis STREQUAL "INTERFACE")
        target_include_directories(${_hdr_target} PRIVATE ${ARG_PRIVATE_INCLUDES})
    endif()

    # Interface dependencies propagate to consumers
    foreach(_dep IN LISTS ARG_PUBLIC_DEPS)
        string(REPLACE "." "_" _dep_safe "${_dep}")
        target_link_libraries(${_hdr_target} ${_vis} "TianShu_Headers_${_dep_safe}")
    endforeach()

    # Implementation dependencies stay strictly PRIVATE (static link propagates link libs only,
    # NEVER leaking headers or include directories to consumers!)
    if(ARG_IMPL_DEPS)
        if(_vis STREQUAL "INTERFACE")
            message(FATAL_ERROR "Header-only component ${ARG_NAME} cannot have IMPL_DEPS")
        endif()
        foreach(_dep IN LISTS ARG_IMPL_DEPS)
            string(REPLACE "." "_" _dep_safe "${_dep}")
            if(_dep IN_LIST TIANSHU_ALL_INTERNAL_RESPONSIBILITIES)
                if(TARGET "TianShu_Internal_${_dep_safe}")
                    target_link_libraries(${_hdr_target} PRIVATE "TianShu_Internal_${_dep_safe}")
                endif()
            else()
                target_link_libraries(${_hdr_target} PRIVATE "TianShu_Headers_${_dep_safe}")
            endif()
        endforeach()
    endif()

    if(ARG_PRIVATE_LIBS AND NOT _vis STREQUAL "INTERFACE")
        target_link_libraries(${_hdr_target} PRIVATE ${ARG_PRIVATE_LIBS})
    endif()

    add_library("TianShu::Headers.${ARG_NAME}" ALIAS ${_hdr_target})

    install(TARGETS ${_hdr_target}
        EXPORT "TianShuHeaders_${ARG_NAME}Targets"
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    )
    install(EXPORT "TianShuHeaders_${ARG_NAME}Targets"
        NAMESPACE "TianShu::"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/TianShu"
    )

    # 2. Named C++23 module entry target (strictly separated so header-only builds never scan modules)
    if(TIANSHU_ENABLE_MODULES AND ARG_MODULE_FILE)
        add_library(${_mod_target} STATIC)
        set_target_properties(${_mod_target} PROPERTIES
            EXPORT_NAME "${ARG_NAME}"
            CXX_SCAN_FOR_MODULES ON
            POSITION_INDEPENDENT_CODE ON
        )
        target_compile_features(${_mod_target} PUBLIC cxx_std_23)
        tianshu_apply_warnings(${_mod_target} PRIVATE)
        if(ARG_PRIVATE_COMPILE_OPTIONS)
            target_compile_options(${_mod_target} PRIVATE ${ARG_PRIVATE_COMPILE_OPTIONS})
        endif()
        target_sources(${_mod_target}
            PUBLIC
                FILE_SET CXX_MODULES
                BASE_DIRS "${PROJECT_SOURCE_DIR}/modules"
                FILES "${ARG_MODULE_FILE}"
        )
        # Share the exact same header declaration and compiled non-inline implementation
        target_link_libraries(${_mod_target} PUBLIC ${_hdr_target})
        add_library("TianShu::${ARG_NAME}" ALIAS ${_mod_target})

        install(TARGETS ${_mod_target}
            EXPORT "TianShuModule_${ARG_NAME}Targets"
            ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
            LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
            FILE_SET CXX_MODULES DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/TianShu/modules"
        )
        install(EXPORT "TianShuModule_${ARG_NAME}Targets"
            NAMESPACE "TianShu::"
            DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/TianShu"
            CXX_MODULES_DIRECTORY "cxx-modules"
        )
    endif()
endfunction()
