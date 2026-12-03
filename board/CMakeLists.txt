# Standalone board library.
#
# Inside the mini_tree build these sources are compiled into the mini_tree
# target; this file exists for projects that build the board layer on its own.

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR AND NOT CMAKE_SCRIPT_MODE_FILE)
    cmake_minimum_required(VERSION 3.20)
    project(mini_tree_board LANGUAGES C CXX ASM)
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(MINI_TREE_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
include("${MINI_TREE_ROOT}/cmake/mini_tree.cmake")
include("${MINI_TREE_ROOT}/hal/paths.cmake")

set(KCONFIG_DOT "${MINI_TREE_ROOT}/.config" CACHE FILEPATH "Kconfig .config used for this build")
set(MINI_TREE_DOTCONFIG "${KCONFIG_DOT}")

mini_tree_kconfig_bool(MINI_TREE_SYSTEM    SYSTEM)
mini_tree_kconfig_bool(MINI_TREE_EVENT_BUS EVENT_BUS)
mini_tree_kconfig_bool(MINI_TREE_SYSTEM_CMD SYSTEM_CMD)
mini_tree_kconfig_bool(MINI_TREE_SCRUBBER  SYSTEM_SCRUBBER)
mini_tree_kconfig_bool(MINI_TREE_USB       USB)

mini_tree_register(
    DTS          "${CMAKE_CURRENT_LIST_DIR}/dts/board.dts"
    DTSI         "${CMAKE_CURRENT_LIST_DIR}/dtsi"
    BINDINGS_DIR "${CMAKE_CURRENT_LIST_DIR}/dt-bindings")

mini_tree_collect()
mini_tree_codegen(kconfig)
mini_tree_common_sources()
mini_tree_includes(MINI_TREE_INCLUDE_DIRS)

add_library(board STATIC
    src/task_config.c
    src/task_utils.c
    src/board_device.c
    src/bus.c
    src/dev_lifecycle.c
    src/board_driver.c
    src/config_store.c
    ${MINI_TREE_BOARD_GEN_SRCS})

target_include_directories(board PUBLIC include ${MINI_TREE_INCLUDE_DIRS})
target_compile_definitions(board PUBLIC ${MINI_TREE_MAGIC_DEFINITIONS})
target_link_libraries(board PUBLIC core)
add_dependencies(board mini_tree_gen)
