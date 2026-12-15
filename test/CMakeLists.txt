cmake_minimum_required(VERSION 3.22)

# Integration test firmware for STM32H743 (Cortex-M7) under Renode.
#
# This is a standalone project: it compiles the test board and cases, then
# links against the already-built mini-tree static library.  Include paths and
# CONFIG_* macros come from mini_tree-usage.cmake exported by the library build.

set(CMAKE_C_STANDARD 11)
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_CXX_COMPILER arm-none-eabi-g++)
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)

project(mini_tree_test C CXX ASM)

set(MT_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(CPU_FLAGS "-mcpu=cortex-m7 -mthumb -mfloat-abi=hard -mfpu=fpv5-d16")

set(CMAKE_C_FLAGS "${CPU_FLAGS} -Os -g -ffunction-sections -fdata-sections -fno-common -Wall")
set(CMAKE_CXX_FLAGS "${CMAKE_C_FLAGS} -std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit")
set(CMAKE_ASM_FLAGS "${CPU_FLAGS} -g")
set(CMAKE_EXE_LINKER_FLAGS
    "${CPU_FLAGS} -T${CMAKE_CURRENT_LIST_DIR}/board/linker/stm32h743.ld \
     -Wl,--gc-sections --specs=nano.specs --specs=nosys.specs -nostartfiles -Wl,-e,Reset_Handler")

set(MT_BUILD "" CACHE PATH "mini-tree library build directory")
set(MT_USAGE "${MT_BUILD}/mini_tree-usage.cmake")
set(MT_TARGET_LIB "${MT_BUILD}/libmini_tree.a")

if(MT_BUILD STREQUAL "")
    message(FATAL_ERROR "Set -DMT_BUILD=<mini-tree build directory> (run.sh does this)")
endif()
if(NOT EXISTS "${MT_TARGET_LIB}" OR NOT EXISTS "${MT_USAGE}")
    message(FATAL_ERROR "Missing ${MT_TARGET_LIB} or ${MT_USAGE}; build the mini-tree library first")
endif()

include("${MT_USAGE}")
if(MINI_TREE_COMPILE_DEFINITIONS)
    add_compile_definitions(${MINI_TREE_COMPILE_DEFINITIONS})
endif()

set(TEST_BACKEND "bare" CACHE STRING "OS backend label (bare/freertos/mini_os/rtthread)")
set(TEST_FILTER  ""     CACHE STRING "Case filter: all/hal/vfs/runtime, tags, ids or ranges")
set(TEST_FAULT_DEMO ""  CACHE STRING "Build fault-dump demo firmware instead of the suite (1=on)")

add_subdirectory(common)
add_subdirectory(board)
add_subdirectory(cases/hal)
add_subdirectory(cases/vfs)
add_subdirectory(cases/runtime)
add_subdirectory(app)

add_executable(mini_tree_test
    main/main.cc
    "${MT_ROOT}/mini-log/port/debug-screen-err-log-cortex-m.S")
# 故障转储的 FPU 现场保存只在有硬件 FPU 的平台打开, 由库的 usage.cmake
# 按 Kconfig 平台推导导出, 不再无条件写死 (否则 CM3/CM0 编出非法 VFP 指令).
if(MINI_TREE_HAS_FPU)
    set_source_files_properties("${MT_ROOT}/mini-log/port/debug-screen-err-log-cortex-m.S"
        PROPERTIES COMPILE_DEFINITIONS MINI_LOG_USE_FPU)
endif()

target_include_directories(mini_tree_test PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/main"
    ${MINI_TREE_INCLUDE_DIRS})

target_compile_definitions(mini_tree_test PRIVATE TEST_BACKEND="${TEST_BACKEND}")
if(TEST_FAULT_DEMO)
    target_compile_definitions(mini_tree_test PRIVATE TEST_FAULT_DEMO=1)
endif()

# Link exactly the extra archives exported by the library build (kernel, net,
# mini-ota, registered static libraries).  Do not glob the build tree: stale
# archives from earlier configurations would be picked up as well.
target_link_libraries(mini_tree_test PRIVATE
    "-Wl,--start-group"
    app_component
    board_component
    hal_cases_component
    vfs_cases_component
    runtime_cases_component
    common_component
    "${MT_TARGET_LIB}"
    ${MINI_TREE_LINK_ARCHIVES}
    "-Wl,--end-group")

set_target_properties(mini_tree_test PROPERTIES
    LINK_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/board/linker/stm32h743.ld"
    SUFFIX ".elf")
