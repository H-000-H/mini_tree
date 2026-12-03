# Standalone algorithm library (buffer utilities).

add_library(algorithm STATIC
    buffer/circle_fifo_buffer.c
    buffer/double_buffer.c)

target_include_directories(algorithm PUBLIC buffer)

if(TARGET kconfig_generate)
    add_dependencies(algorithm kconfig_generate)
endif()
