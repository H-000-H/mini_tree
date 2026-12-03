set(RUNTIME_CASES_COMPONENT_NAME runtime_cases_component)

set(RUNTIME_CASES_COMPONENT_SRC
    ${CMAKE_CURRENT_SOURCE_DIR}/task/src/runtime-backend-task-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/coroutine/src/runtime-coroutine-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/event-bus/src/runtime-event-bus-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/syscmd/src/runtime-syscmd-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/bottom-half/src/runtime-bottom-half-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/net-api/src/runtime-net-api-case.cc
)

set(RUNTIME_CASES_COMPONENT_INC
    ${CMAKE_CURRENT_SOURCE_DIR}/task/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/coroutine/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/event-bus/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/syscmd/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/bottom-half/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/net-api/inc
)

set(RUNTIME_CASES_COMPONENT_HEADS
    ${CMAKE_CURRENT_SOURCE_DIR}/task/inc/runtime-backend-task-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/coroutine/inc/runtime-coroutine-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/event-bus/inc/runtime-event-bus-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/syscmd/inc/runtime-syscmd-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/bottom-half/inc/runtime-bottom-half-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/net-api/inc/runtime-net-api-case.hh
)

add_library(${RUNTIME_CASES_COMPONENT_NAME} STATIC
    ${RUNTIME_CASES_COMPONENT_SRC}
    ${RUNTIME_CASES_COMPONENT_HEADS}
)

target_include_directories(${RUNTIME_CASES_COMPONENT_NAME} PUBLIC
    ${RUNTIME_CASES_COMPONENT_INC}
    ${MINI_TREE_INCLUDE_DIRS}
)

target_link_libraries(${RUNTIME_CASES_COMPONENT_NAME} PUBLIC
    common_component
)
