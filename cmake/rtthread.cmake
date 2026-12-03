# Build the RT-Thread kernel from an external source tree.
# Register it with:  mini_tree_register(LIBS rt-thread <local-path>)

include_guard(GLOBAL)

function(_mini_tree_rtthread_source OUT_VAR)
    set(_src "${MINI_TREE_OS_SOURCE}")
    if(NOT _src)
        foreach(_candidate
            "${MINI_TREE_SOURCE_DIR}/../rt-thread"
            "${MINI_TREE_SOURCE_DIR}/../rtthread")
            if(EXISTS "${_candidate}/src/thread.c"
               OR EXISTS "${_candidate}/rt-thread/src/thread.c")
                set(_src "${_candidate}")
                break()
            endif()
        endforeach()
    endif()
    if(NOT _src
       OR (NOT EXISTS "${_src}/src/thread.c" AND NOT EXISTS "${_src}/rt-thread/src/thread.c"))
        message(FATAL_ERROR
            "RT-Thread source not found.\n"
            "  mini_tree_register(LIB rt-thread <local-path>)\n"
            "  or -DMINI_TREE_RTTHREAD_SOURCE=<local-path>")
    endif()
    set(${OUT_VAR} "${_src}" PARENT_SCOPE)
endfunction()

function(mini_tree_use_rtthread)
    if(TARGET rtthread_kernel)
        return()
    endif()
    _mini_tree_rtthread_source(_src)

    # Nano repos keep the kernel one level down.
    set(_root "${_src}")
    if(EXISTS "${_src}/rt-thread/src/thread.c")
        set(_root "${_src}/rt-thread")
    endif()
    if(NOT EXISTS "${_root}/src/thread.c")
        message(FATAL_ERROR "RT-Thread kernel not found under ${_src}")
    endif()

    set(_port "arm/cortex-m4")
    if(DEFINED KCONFIG_DOT AND EXISTS "${KCONFIG_DOT}")
        file(STRINGS "${KCONFIG_DOT}" _platform REGEX "^CONFIG_PLATFORM_")
        if(_platform STREQUAL "CONFIG_PLATFORM_ARM_CM7=y")
            set(_port "arm/cortex-m7")
        elseif(_platform STREQUAL "CONFIG_PLATFORM_ARM_CM3=y")
            set(_port "arm/cortex-m3")
        elseif(_platform STREQUAL "CONFIG_PLATFORM_ARM_CM0=y")
            set(_port "arm/cortex-m0")
        elseif(_platform STREQUAL "CONFIG_PLATFORM_RISCV=y")
            set(_port "risc-v/common")
        endif()
    endif()

    # Standard RT-Thread has scheduler_up.c; Nano has scheduler.c.
    if(EXISTS "${_root}/src/scheduler_up.c")
        set(_files
            src/clock.c src/cpu_up.c src/defunct.c src/idle.c src/ipc.c src/irq.c
            src/klibc/kerrno.c src/klibc/kstdio.c src/klibc/kstring.c
            src/kservice.c src/mem.c src/object.c src/scheduler_comm.c
            src/scheduler_up.c src/thread.c src/timer.c)
    else()
        set(_files
            src/clock.c src/components.c src/cpu.c src/device.c src/idle.c src/ipc.c
            src/irq.c src/kservice.c src/mem.c src/memheap.c src/mempool.c src/object.c
            src/scheduler.c src/signal.c src/slab.c src/thread.c src/timer.c)
    endif()
    set(_srcs "")
    foreach(_file IN LISTS _files)
        if(EXISTS "${_root}/${_file}")
            list(APPEND _srcs "${_root}/${_file}")
        endif()
    endforeach()

    if(_port MATCHES "^arm/" AND NOT _port STREQUAL "arm/cortex-m0"
       AND EXISTS "${_root}/libcpu/arm/common/atomic_arm.c")
        list(APPEND _srcs "${_root}/libcpu/arm/common/atomic_arm.c")
    endif()

    if(_port STREQUAL "arm/cortex-m4" OR _port STREQUAL "arm/cortex-m7")
        list(APPEND _srcs
            "${_root}/libcpu/arm/cortex-m4/context_gcc.S"
            "${_root}/libcpu/arm/cortex-m4/cpuport.c")
    elseif(_port STREQUAL "arm/cortex-m3")
        list(APPEND _srcs
            "${_root}/libcpu/arm/cortex-m3/context_gcc.S"
            "${_root}/libcpu/arm/cortex-m3/cpuport.c")
    elseif(_port STREQUAL "arm/cortex-m0")
        list(APPEND _srcs
            "${_root}/libcpu/arm/cortex-m0/context_gcc.S"
            "${_root}/libcpu/arm/cortex-m0/cpuport.c")
    elseif(_port STREQUAL "risc-v/common")
        list(APPEND _srcs
            "${_root}/libcpu/risc-v/common/context_gcc.S"
            "${_root}/libcpu/risc-v/common/cpuport.c"
            "${_root}/libcpu/risc-v/common/interrupt_gcc.S"
            "${_root}/libcpu/risc-v/common/trap_common.c"
            "${_root}/libcpu/risc-v/common/atomic_riscv.c")
    endif()

    enable_language(ASM)
    add_library(rtthread_kernel STATIC ${_srcs})

    target_include_directories(rtthread_kernel
        PUBLIC
            "${MINI_TREE_SOURCE_DIR}/cmake/config/rtthread"
            "${_root}/include"
        PRIVATE
            "${_root}/libcpu/${_port}"
            "${MINI_TREE_SOURCE_DIR}/board/include"
            "${MINI_TREE_KCONFIG_GEN_DIR}")

    target_compile_definitions(rtthread_kernel PRIVATE
        __RT_KERNEL_SOURCE__
        RT_KLIBC_USING_LIBC_VSNPRINTF
        RT_KLIBC_USING_LIBC_VSSCANF)

    set(_events OFF)
    if(DEFINED KCONFIG_DOT AND EXISTS "${KCONFIG_DOT}")
        file(STRINGS "${KCONFIG_DOT}" _events_line REGEX "^CONFIG_RTTHREAD_EVENT=y$")
        if(_events_line)
            set(_events ON)
        endif()
    endif()
    if(_events)
        target_compile_definitions(rtthread_kernel PUBLIC MINI_TREE_RTTHREAD_EVENT=1)
    endif()

    if(TARGET kconfig_generate)
        add_dependencies(rtthread_kernel kconfig_generate)
    endif()
    if(TARGET board_dts_generate)
        add_dependencies(rtthread_kernel board_dts_generate)
    endif()
endfunction()
