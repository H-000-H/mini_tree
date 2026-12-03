# Resolve a dependency from a board-registered local path. No network fetching.
include_guard(GLOBAL)

# mini_tree_dep_get(<out_var>
#   NAME <id> [LOCAL_DIR <path>] MARKER <file>)
#
# The local path comes from mini_tree_register(LIB <name> <path>); LOCAL_DIR is
# a legacy fallback for libraries that still live in a known local directory.
function(mini_tree_dep_get out_source_dir)
    set(options GIT_SUBMODULES_RECURSE)
    set(one NAME LOCAL_DIR MARKER GIT_REPOSITORY GIT_TAG)
    cmake_parse_arguments(ARG "${options}" "${one}" "" ${ARGN})

    if(NOT ARG_NAME OR NOT ARG_MARKER)
        message(FATAL_ERROR "mini_tree_dep_get: NAME and MARKER are required")
    endif()

    mini_tree_lib_source("${ARG_NAME}" _registered)
    if(_registered)
        if(NOT EXISTS "${_registered}/${ARG_MARKER}")
            message(FATAL_ERROR
                "mini_tree ${ARG_NAME}: '${ARG_MARKER}' not found under ${_registered}")
        endif()
        set(${out_source_dir} "${_registered}" PARENT_SCOPE)
        return()
    endif()

    if(ARG_LOCAL_DIR AND EXISTS "${ARG_LOCAL_DIR}/${ARG_MARKER}")
        set(${out_source_dir} "${ARG_LOCAL_DIR}" PARENT_SCOPE)
        return()
    endif()

    message(FATAL_ERROR
        "mini_tree ${ARG_NAME}: local source not found.\n"
        "  register it: mini_tree_register(LIB ${ARG_NAME} <local-path>)\n"
        "  expected marker: ${ARG_MARKER}")
endfunction()
