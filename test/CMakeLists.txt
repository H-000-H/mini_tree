cmake_minimum_required(VERSION 3.22)

# ==========================================================================
# mini-tree 集成测试固件 (STM32H743 / Cortex-M7, 跑在 Renode 上)
#
# 这是一个**独立工程**：只编译测试自己的板级 + 用例，再链接 mini-tree 已经构建
# 好的静态库。所有头文件路径 / CONFIG_* 宏 / 库路径都由 mini-tree 导出的
# `${MT_BUILD}/mini_tree-usage.cmake` 提供（见根 CMakeLists 的 mini_tree_usage），
# 这里不再手抄任何 -I —— 抄漏一个就会变成"上电没输出"。
#
# 用法:
#   cmake -S test -B test/build \
#         -DCMAKE_TOOLCHAIN_FILE=... (或直接用 run.sh)
#         -DMT_BUILD=<mini-tree 静态库构建目录>
#   cmake --build test/build
# ==========================================================================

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
# 裸机没有异常、RTTI 与线程安全静态初始化，关掉省 libstdc++ 运行时依赖
set(CMAKE_CXX_FLAGS "${CMAKE_C_FLAGS} -std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit")
# 必须写成单个字符串：set() 收到多个参数会拼成列表，链接时冒出多余的 ";"
set(CMAKE_EXE_LINKER_FLAGS
    "${CPU_FLAGS} -T${CMAKE_CURRENT_LIST_DIR}/board/linker/stm32h743.ld -T${MT_ROOT}/error_symbols.ld \
     -Wl,--gc-sections --specs=nano.specs --specs=nosys.specs -nostartfiles -Wl,-e,Reset_Handler")

# ---- 被测库（由 run.sh 先构建）------------------------------------------
set(MT_BUILD "" CACHE PATH "mini-tree 静态库构建目录（含 libmini_tree.a 与 mini_tree-usage.cmake）")
set(MT_USAGE "${MT_BUILD}/mini_tree-usage.cmake")
set(MT_TARGET_LIB "${MT_BUILD}/libmini_tree.a")

if(MT_BUILD STREQUAL "")
    message(FATAL_ERROR "请用 -DMT_BUILD=<mini-tree 构建目录> 指定静态库位置（run.sh 会自动传）")
endif()
if(NOT EXISTS "${MT_TARGET_LIB}" OR NOT EXISTS "${MT_USAGE}")
    message(FATAL_ERROR "缺少 ${MT_TARGET_LIB} 或 ${MT_USAGE}：先构建 mini-tree 库")
endif()

include("${MT_USAGE}")   # MINI_TREE_INCLUDE_DIRS / MINI_TREE_COMPILE_DEFINITIONS / MINI_TREE_LIBRARY
# 魔数宏由 CMake -D 注入，所有组件目标都必须拿到这份定义（不只是最终固件目标）。
add_compile_definitions(${MINI_TREE_COMPILE_DEFINITIONS})

# ---- 运行期参数 ---------------------------------------------------------
set(TEST_BACKEND "bare" CACHE STRING "OS 后端标签，仅用于打印 (bare/freertos/mini_os/rtthread)")
set(TEST_FILTER  ""     CACHE STRING "用例筛选：all/hal/vfs/runtime 或标签、编号、区间，逗号分隔；空=默认全跑")

# ---- 组件 ---------------------------------------------------------------
add_subdirectory(common)
add_subdirectory(board)
add_subdirectory(cases/hal)
add_subdirectory(cases/vfs)
add_subdirectory(cases/runtime)
add_subdirectory(app)

# ---- 固件 ---------------------------------------------------------------
add_executable(mini_tree_test main/main.cc main/hardfault.c)

target_include_directories(mini_tree_test PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/main
    ${MINI_TREE_INCLUDE_DIRS}
)

target_compile_definitions(mini_tree_test PRIVATE
    TEST_BACKEND="${TEST_BACKEND}"
)

# 库这边把 OS 内核编成独立归档（FreeRTOS / mini-os / RT-Thread），链接时一并带上；
# 静态库互相引用，用 --start-group 避免顺序问题
# 内核归档落在各自子目录（lib/freeRTOS/libfreertos_kernel.a、lib/mini-os/libmini-os.a…）
file(GLOB_RECURSE MT_KERNEL_ARCHIVES "${MT_BUILD}/*.a")
list(REMOVE_ITEM MT_KERNEL_ARCHIVES "${MT_TARGET_LIB}")

# 静态库之间互相引用（用例 → mini-tree；mini-tree → OS 内核），单遍链接会因顺序
# 丢符号，所以所有归档放进一个 --start-group。
# 组件要显式列全：CMake 会把 target 的传递依赖排到 --end-group 之后。
target_link_libraries(mini_tree_test PRIVATE
    "-Wl,--start-group"
    app_component
    board_component
    hal_cases_component
    vfs_cases_component
    runtime_cases_component
    common_component
    "${MT_TARGET_LIB}"
    ${MT_KERNEL_ARCHIVES}
    "-Wl,--end-group"
)

set_target_properties(mini_tree_test PROPERTIES
    LINK_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/board/linker/stm32h743.ld"
    SUFFIX ".elf"
)
