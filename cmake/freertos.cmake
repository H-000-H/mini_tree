# Build FreeRTOS from an external kernel tree via its own top-level CMake.
# Register it with:  mini_tree_register(LIBS FreeRTOS <local-path>)

include_guard(GLOBAL)

function(_mini_tree_freertos_source OUT_VAR)
    set(_src "${MINI_TREE_OS_SOURCE}")
    if(_src MATCHES "^(https?://|git@|ssh://)")
        message(FATAL_ERROR
            "FreeRTOS: only a local source path is supported (got ${_src})")
    endif()
    if(NOT _src)
        foreach(_candidate
            "${MINI_TREE_SOURCE_DIR}/../FreeRTOS/FreeRTOS/Source"
            "${MINI_TREE_SOURCE_DIR}/../FreeRTOS-Kernel")
            if(EXISTS "${_candidate}/tasks.c")
                set(_src "${_candidate}")
                break()
            endif()
        endforeach()
    endif()
    if(NOT _src OR NOT EXISTS "${_src}/tasks.c")
        message(FATAL_ERROR
            "FreeRTOS source not found.\n"
            "  mini_tree_register(LIBS FreeRTOS <local-path>)\n"
            "  or -DMINI_TREE_FREERTOS_SOURCE=<local-path>")
    endif()
    set(${OUT_VAR} "${_src}" PARENT_SCOPE)
endfunction()

function(mini_tree_use_freertos)
    if(TARGET freertos_kernel)
        return()
    endif()
    _mini_tree_freertos_source(_src)

    if(NOT TARGET freertos_config)
        add_library(freertos_config INTERFACE)
        target_include_directories(freertos_config SYSTEM INTERFACE
            "${MINI_TREE_SOURCE_DIR}/cmake/config/freertos"
            "${MINI_TREE_KCONFIG_GEN_DIR}"
            "${MINI_TREE_BOARD_GEN_DIR}"
            "${MINI_TREE_SOURCE_DIR}/board/include")
        if(TARGET mini_tree_usage)
            target_link_libraries(freertos_config INTERFACE mini_tree_usage)
        endif()
    endif()

    # mini-tree owns the portable-layer mapping: derive it from the selected
    # platform on every configure.  A stale CMakeCache FREERTOS_PORT (e.g. left
    # behind by an older board/port choice) must not silently win.  Override
    # explicitly with -DMINI_TREE_FREERTOS_PORT_OVERRIDE=<port>; that name is
    # never written by mini-tree, so it can only come from the user.
    if(MINI_TREE_FREERTOS_PORT_OVERRIDE)
        set(_freertos_port "${MINI_TREE_FREERTOS_PORT_OVERRIDE}")
    else()
        set(_platform "")
        if(DEFINED KCONFIG_DOT AND EXISTS "${KCONFIG_DOT}")
            file(STRINGS "${KCONFIG_DOT}" _platform REGEX "^CONFIG_PLATFORM_")
        endif()
        if(_platform STREQUAL "CONFIG_PLATFORM_ARM_CM7=y")
            # Cortex-M7 uses the well-tested CM4F port (same as the old build).
            # The ARM_CM7/r0p1 port implements vPortRaiseBASEPRI() as
            # "cpsid i / msr basepri / cpsie i"; that trailing cpsie clears the
            # PRIMASK mini-tree sets in mini_critical_enter(), so a FreeRTOS
            # API called inside a mini-tree critical section would re-enable
            # interrupts and let the scheduler preempt it.
            set(_freertos_port GCC_ARM_CM4F)
        elseif(_platform STREQUAL "CONFIG_PLATFORM_ARM_CM4F=y")
            set(_freertos_port GCC_ARM_CM4F)
        elseif(_platform STREQUAL "CONFIG_PLATFORM_ARM_CM3=y")
            set(_freertos_port GCC_ARM_CM3)
        elseif(_platform STREQUAL "CONFIG_PLATFORM_ARM_CM0=y")
            set(_freertos_port GCC_ARM_CM0)
        elseif(_platform STREQUAL "CONFIG_PLATFORM_RISCV=y")
            set(_freertos_port GCC_RISC_V)
        else()
            set(_freertos_port GCC_POSIX)
        endif()
    endif()
    set(FREERTOS_PORT "${_freertos_port}" CACHE STRING
        "FreeRTOS portable layer" FORCE)
    if(NOT FREERTOS_HEAP OR FREERTOS_HEAP STREQUAL "")
        set(FREERTOS_HEAP "4")
    endif()
    set(FREERTOS_HEAP "${FREERTOS_HEAP}" CACHE STRING "" FORCE)

    add_subdirectory("${_src}" "${CMAKE_BINARY_DIR}/_mini_tree/freertos")

    # Upstream keeps include dirs on helper targets; mirror them onto the kernel
    # so mini_tree-usage.cmake can export them to standalone consumers.
    target_include_directories(freertos_kernel PUBLIC
        "${_src}/include"
        "${MINI_TREE_SOURCE_DIR}/cmake/config/freertos")
    foreach(_helper freertos_kernel_include freertos_kernel_port_headers)
        if(TARGET ${_helper})
            get_target_property(_incs ${_helper} INTERFACE_INCLUDE_DIRECTORIES)
            if(_incs)
                target_include_directories(freertos_kernel PUBLIC ${_incs})
            endif()
        endif()
    endforeach()

    if(TARGET kconfig_generate)
        add_dependencies(freertos_kernel kconfig_generate)
    endif()
    if(TARGET board_dts_generate)
        add_dependencies(freertos_kernel board_dts_generate)
    endif()

    # Kernel sources do not include config.h; pass the switches explicitly.
    set(_events OFF)
    set(_timers OFF)
    if(DEFINED KCONFIG_DOT AND EXISTS "${KCONFIG_DOT}")
        file(STRINGS "${KCONFIG_DOT}" _events_line REGEX "^CONFIG_FREERTOS_EVENT_GROUPS=y$")
        file(STRINGS "${KCONFIG_DOT}" _timers_line REGEX "^CONFIG_FREERTOS_USE_TIMERS=y$")
        if(_events_line)
            set(_events ON)
        endif()
        if(_timers_line)
            set(_timers ON)
        endif()
    endif()
    if(_events)
        set(_timers ON)
        target_compile_definitions(freertos_kernel PUBLIC MINI_TREE_FREERTOS_EVENT_GROUPS=1)
    endif()
    if(_timers)
        target_compile_definitions(freertos_kernel PUBLIC MINI_TREE_FREERTOS_USE_TIMERS=1)
    endif()
endfunction()
