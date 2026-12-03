# Standalone core library.
#
# The combined build compiles these sources into mini_tree; this file only
# builds core by itself and expects KCONFIG_GEN_DIR from the parent project.

get_filename_component(MINI_TREE_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT DEFINED KCONFIG_GEN_DIR)
    set(KCONFIG_GEN_DIR "${CMAKE_BINARY_DIR}/generated/kconfig/mini_tree")
endif()

add_library(core STATIC
    src/event_bus.c
    src/mini_backend_bare.c
    src/mini_backend_freertos.c
    src/mini_backend_mini_os.c
    src/mini_backend_rtthread.c
    src/mini_panic.c
    src/mini_slot.c
    src/mini_time.c
    src/status.c)

target_include_directories(core
    PUBLIC
        include
        "${KCONFIG_GEN_DIR}"
    PRIVATE
        "${MINI_TREE_ROOT}/system/include"
        "${MINI_TREE_ROOT}/board/include")

target_link_libraries(core PUBLIC system)

if(TARGET kconfig_generate)
    add_dependencies(core kconfig_generate)
endif()
