cmake_minimum_required(VERSION 3.22)

set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/gcc-arm-none-eabi.cmake"
    CACHE FILEPATH "ARM Cortex-M3 toolchain")

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)

project(f103_app_test VERSION 1.0.0 LANGUAGES C CXX ASM)

if(NOT DEFINED MINI_TREE_DIR OR NOT EXISTS "${MINI_TREE_DIR}/CMakeLists.txt")
    get_filename_component(_mt_root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
    set(MINI_TREE_DIR "${_mt_root}" CACHE PATH "mini-tree root" FORCE)
endif()
set(MINI_TREE_BOARD_PORT "${CMAKE_CURRENT_SOURCE_DIR}/board/board_port.cmake" CACHE FILEPATH "board port")
set(KCONFIG_DOT "${CMAKE_CURRENT_SOURCE_DIR}/board/config/bare.config" CACHE FILEPATH "Kconfig")

add_subdirectory("${MINI_TREE_DIR}" "${CMAKE_BINARY_DIR}/_mini_tree")
add_subdirectory(hal)

set(LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/STM32F103C8_FLASH.ld")

add_executable(${PROJECT_NAME}
    board/startup_it.c
    app/led/app_led.cc
    app/led/thread/led-thread.cc
    app/uart/app_uart.cc
    app/uart/thread/console-thread.cc
    app/spi/app_spi.cc
    app/sensor/app_sensor.cc
    app/sensor/thread/sensor-thread.cc
    app/display/app_display.cc
    app/display/thread/display-thread.cc
    app/thread/app-thread.cc
    app/main.cc
)

target_include_directories(${PROJECT_NAME} PRIVATE
    app/led
    app/led/thread
    app/uart
    app/uart/thread
    app/spi
    app/sensor
    app/sensor/thread
    app/display
    app/display/thread
    app/telemetry
    app/thread
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    mini_tree
    board_hal
    stm32f1_periph
    m
)

target_link_options(${PROJECT_NAME} PRIVATE
    -T "${LINKER_SCRIPT}"
    --specs=nano.specs
    -Wl,-Map=${PROJECT_NAME}.map,--gc-sections,--print-memory-usage
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    SUFFIX ".elf"
    LINK_DEPENDS "${LINKER_SCRIPT}"
)
