set(HAL_CASES_COMPONENT_NAME hal_cases_component)

set(HAL_CASES_COMPONENT_SRC
    ${CMAKE_CURRENT_SOURCE_DIR}/smoke/src/hal-smoke-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/gpio/src/hal-gpio-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/uart/src/hal-uart-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/spi/src/hal-spi-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/adc/src/hal-adc-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/can/src/hal-can-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/i2c/src/hal-i2c-case.cc
)

set(HAL_CASES_COMPONENT_INC
    ${CMAKE_CURRENT_SOURCE_DIR}/smoke/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/gpio/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/uart/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/spi/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/adc/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/can/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/i2c/inc
)

set(HAL_CASES_COMPONENT_HEADS
    ${CMAKE_CURRENT_SOURCE_DIR}/smoke/inc/hal-smoke-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/gpio/inc/hal-gpio-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/uart/inc/hal-uart-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/spi/inc/hal-spi-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/adc/inc/hal-adc-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/can/inc/hal-can-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/i2c/inc/hal-i2c-case.hh
)

add_library(${HAL_CASES_COMPONENT_NAME} STATIC
    ${HAL_CASES_COMPONENT_SRC}
    ${HAL_CASES_COMPONENT_HEADS}
)

target_include_directories(${HAL_CASES_COMPONENT_NAME} PUBLIC
    ${HAL_CASES_COMPONENT_INC}
    ${MINI_TREE_INCLUDE_DIRS}
)

target_link_libraries(${HAL_CASES_COMPONENT_NAME} PUBLIC
    common_component
)
