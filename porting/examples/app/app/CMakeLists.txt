# -----------------------------------------------------------------------------
# 应用层 (C++): app 组件库
#   依赖 mini-tree 的公共头 / 配置宏 (vfs-gpio.h、status.h、CONFIG_* 等)
#   统一 ABI 编译参数由根 CMakeLists 注入 (CH307_COMPILE_OPTIONS)
# -----------------------------------------------------------------------------
set(COMPONENT_NAME_APP app)

file(GLOB_RECURSE SRC_APP CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/*.cc")

set(INC_APP
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/console"
        "${CMAKE_CURRENT_SOURCE_DIR}/console/thread"
        "${CMAKE_CURRENT_SOURCE_DIR}/led"
        "${CMAKE_CURRENT_SOURCE_DIR}/led/thread"
        "${CMAKE_CURRENT_SOURCE_DIR}/thread"
)

add_library(${COMPONENT_NAME_APP} STATIC ${SRC_APP})

target_include_directories(${COMPONENT_NAME_APP} PUBLIC ${INC_APP})

target_link_libraries(${COMPONENT_NAME_APP} PUBLIC mini_tree_usage)

# 线程类直接使用 FreeRTOS 原生 API (xTaskCreate / vTaskDelay),
# 与 ESP32 项目 app 组件的 REQUIRES freertos 对应
if(TARGET freertos_kernel)
    target_link_libraries(${COMPONENT_NAME_APP} PUBLIC freertos_kernel)
endif()
