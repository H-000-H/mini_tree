cmake_minimum_required(VERSION 3.22)

# Standalone mini-os kernel tests on QEMU mps2-an385 (Cortex-M3).
# No mini-tree, no vendor SDK: only lib/mini-os sources + this board layer.

set(CMAKE_C_STANDARD 11)
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(MINI_OS_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." CACHE PATH "lib/mini-os root")

set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)

project(mini_os_qemu C ASM)

set(CPU_FLAGS "-mcpu=cortex-m7 -mthumb -mfloat-abi=hard -mfpu=fpv5-d16")
set(CMAKE_C_FLAGS "${CPU_FLAGS} -Os -g -ffunction-sections -fdata-sections -fno-common")
set(CMAKE_ASM_FLAGS "${CPU_FLAGS} -g")
set(CMAKE_EXE_LINKER_FLAGS "${CPU_FLAGS} -T${CMAKE_CURRENT_LIST_DIR}/mps2_an500.ld -Wl,--gc-sections -Wl,-Map=mini_os_qemu.map --specs=nano.specs --specs=nosys.specs -nostartfiles -Wl,-e,Reset_Handler")

# minimal feature set: everything the tests touch, no Kconfig involved
# phase selection: -DTEST_PHASES="00;05" or empty (all). run.sh passes it.
set(TEST_PHASES "" CACHE STRING "phases to run, e.g. 00;05;11 (empty = all)")

add_definitions(
    -DMINI_OS_CPU_CLOCK_HZ=25000000
    -DCONFIG_ARCH=3
    -DCONFIG_MINI_OS_USE_FPU=1
    -DCONFIG_MINI_OS_EVENT=1
    -DCONFIG_MINI_OS_TIMER=1
    -DCONFIG_MINI_OS_THREAD_DETACH=1
    -DCONFIG_MINI_OS_TIME_SLICE=1
    -DCONFIG_MINI_OS_FIND_BY_NAME=1
    -DCONFIG_MINI_OS_THREAD_EDF=1
    -DCONFIG_MINI_OS_THREAD_DEADLINE=1
    -DCONFIG_MINI_OS_SPINLOCK=1
    -DTEST_PHASES="${TEST_PHASES}"
    -DCONFIG_MINI_OS_SPINLOCK=1
    -DTEST_PHASES="${TEST_PHASES}"
)

include_directories(${MINI_OS_ROOT}/inc ${CMAKE_CURRENT_LIST_DIR})

file(GLOB TEST_SRC "${CMAKE_CURRENT_LIST_DIR}/t*.c")

add_executable(mini_os_qemu
    board.c
    main.c
    fixtures.c
    ${TEST_SRC}
    ${MINI_OS_ROOT}/src/memory.c
    ${MINI_OS_ROOT}/src/queue.c
    ${MINI_OS_ROOT}/src/schedule.c
    ${MINI_OS_ROOT}/src/thread.c
    ${MINI_OS_ROOT}/src/mutex.c
    ${MINI_OS_ROOT}/src/semaphore.c
    ${MINI_OS_ROOT}/src/event.c
    ${MINI_OS_ROOT}/src/timer.c
    ${MINI_OS_ROOT}/arch/arm/cortex-m/port/port.c
    ${MINI_OS_ROOT}/arch/arm/cortex-m/port/port.S
)

target_link_libraries(mini_os_qemu m)
set_target_properties(mini_os_qemu PROPERTIES
    LINK_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/mps2_an500.ld")
