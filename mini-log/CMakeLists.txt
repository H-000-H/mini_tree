# Standalone build for the mini-log component.

cmake_minimum_required(VERSION 3.20)

if(NOT CMAKE_SYSTEM_NAME)
    set(CMAKE_SYSTEM_NAME Generic)
endif()
if(NOT CMAKE_SYSTEM_PROCESSOR)
    set(CMAKE_SYSTEM_PROCESSOR arm)
endif()
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# Optional space-free compiler junction for clangd.
set(MINI_LOG_GCC_JUNCTION "${CMAKE_CURRENT_SOURCE_DIR}/.arm-gcc/bin/arm-none-eabi-gcc.exe")
if(EXISTS "${MINI_LOG_GCC_JUNCTION}")
    set(CMAKE_C_COMPILER "${MINI_LOG_GCC_JUNCTION}")
    set(CMAKE_ASM_COMPILER "${MINI_LOG_GCC_JUNCTION}")
else()
    find_program(MINI_LOG_GCC arm-none-eabi-gcc)
    if(MINI_LOG_GCC)
        set(CMAKE_C_COMPILER "${MINI_LOG_GCC}")
        set(CMAKE_ASM_COMPILER "${MINI_LOG_GCC}")
    endif()
endif()

project(mini_log C)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

get_filename_component(ARM_TOOLCHAIN_ROOT "${CMAKE_C_COMPILER}/../.." ABSOLUTE)
file(GLOB ARM_GCC_INTERNAL_INC "${ARM_TOOLCHAIN_ROOT}/lib/gcc/arm-none-eabi/*/include")
foreach(_inc IN LISTS ARM_GCC_INTERNAL_INC)
    if(EXISTS "${_inc}")
        add_compile_options("-I${_inc}")
    endif()
endforeach()
if(EXISTS "${ARM_TOOLCHAIN_ROOT}/arm-none-eabi/include")
    add_compile_options("-I${ARM_TOOLCHAIN_ROOT}/arm-none-eabi/include")
endif()

file(GLOB MINI_LOG_SRC CONFIGURE_DEPENDS src/*.c)

add_library(mini_log STATIC
    ${MINI_LOG_SRC}
    inc/log_config.h
    inc/log_err.h)

target_include_directories(mini_log PUBLIC inc)
