set(RUNTIME_CASES_COMPONENT_NAME runtime_cases_component)

set(RUNTIME_CASES_COMPONENT_SRC
    ${CMAKE_CURRENT_SOURCE_DIR}/task/src/runtime-backend-task-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/coroutine/src/runtime-coroutine-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/event-bus/src/runtime-event-bus-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/syscmd/src/runtime-syscmd-case.cc
)

set(RUNTIME_CASES_COMPONENT_INC
    ${CMAKE_CURRENT_SOURCE_DIR}/task/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/coroutine/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/event-bus/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/syscmd/inc
)

set(RUNTIME_CASES_COMPONENT_HEADS
    ${CMAKE_CURRENT_SOURCE_DIR}/task/inc/runtime-backend-task-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/coroutine/inc/runtime-coroutine-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/event-bus/inc/runtime-event-bus-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/syscmd/inc/runtime-syscmd-case.hh
)

add_library(${RUNTIME_CASES_COMPONENT_NAME} STATIC
    ${RUNTIME_CASES_COMPONENT_SRC}
    ${RUNTIME_CASES_COMPONENT_HEADS}
)

target_include_directories(${RUNTIME_CASES_COMPONENT_NAME} PUBLIC
    ${RUNTIME_CASES_COMPONENT_INC}
    ${MT_INCLUDE_DIRS}
)

target_link_libraries(${RUNTIME_CASES_COMPONENT_NAME} PUBLIC
    common_component
)
