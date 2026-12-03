set(APP_COMPONENT_NAME app_component)

set(APP_COMPONENT_SRC
    ${CMAKE_CURRENT_SOURCE_DIR}/runner/src/test-suite-runner.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/thread/src/app-thread.cc
)

set(APP_COMPONENT_INC
    ${CMAKE_CURRENT_SOURCE_DIR}/runner/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/thread/inc
)

set(APP_COMPONENT_HEADS
    ${CMAKE_CURRENT_SOURCE_DIR}/runner/inc/test-suite-runner.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/thread/inc/app-thread.hh
)

add_library(${APP_COMPONENT_NAME} STATIC
    ${APP_COMPONENT_SRC}
    ${APP_COMPONENT_HEADS}
)

target_include_directories(${APP_COMPONENT_NAME} PUBLIC
    ${APP_COMPONENT_INC}
    ${MINI_TREE_INCLUDE_DIRS}
)

target_compile_definitions(${APP_COMPONENT_NAME} PRIVATE
    TEST_FILTER="${TEST_FILTER}"
)

target_link_libraries(${APP_COMPONENT_NAME} PUBLIC
    common_component
    hal_cases_component
    vfs_cases_component
    runtime_cases_component
)
