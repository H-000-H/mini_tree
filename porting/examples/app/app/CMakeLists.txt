# -----------------------------------------------------------------------------
# 应用层示例 (C++): app 组件库 (芯片无关)
#   仅依赖 mini-tree 公共接口 (vfs-gpio.h / vfs-uart.h / buffer.h / status.h)
#   与 FreeRTOS 任务 API; 平台编译参数由宿主板级根 CMakeLists 统一注入
# -----------------------------------------------------------------------------
set(COMPONENT_NAME_APP app)

file(GLOB_RECURSE SRC_APP CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/*.cc")

set(INC_APP
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/console"
        "${CMAKE_CURRENT_SOURCE_DIR}/console/thread"
        "${CMAKE_CURRENT_SOURCE_DIR}/interrupt"
        "${CMAKE_CURRENT_SOURCE_DIR}/led"
        "${CMAKE_CURRENT_SOURCE_DIR}/led/thread"
        "${CMAKE_CURRENT_SOURCE_DIR}/thread"
)

add_library(${COMPONENT_NAME_APP} STATIC ${SRC_APP})

target_include_directories(${COMPONENT_NAME_APP} PUBLIC ${INC_APP})

target_link_libraries(${COMPONENT_NAME_APP} PUBLIC mini_tree_usage)

if(TARGET freertos_kernel)
    target_link_libraries(${COMPONENT_NAME_APP} PUBLIC freertos_kernel)
endif()
