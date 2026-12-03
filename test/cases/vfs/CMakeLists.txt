set(VFS_CASES_COMPONENT_NAME vfs_cases_component)

set(VFS_CASES_COMPONENT_SRC
    ${CMAKE_CURRENT_SOURCE_DIR}/dts/src/vfs-dts-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/core/src/vfs-core-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/periph/src/vfs-periph-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/wdt-rtc/src/vfs-wdt-rtc-case.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/iwdg-reset/src/vfs-iwdg-reset-case.cc
)

set(VFS_CASES_COMPONENT_INC
    ${CMAKE_CURRENT_SOURCE_DIR}/dts/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/core/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/periph/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/wdt-rtc/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/iwdg-reset/inc
)

set(VFS_CASES_COMPONENT_HEADS
    ${CMAKE_CURRENT_SOURCE_DIR}/dts/inc/vfs-dts-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/core/inc/vfs-core-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/periph/inc/vfs-periph-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/wdt-rtc/inc/vfs-wdt-rtc-case.hh
    ${CMAKE_CURRENT_SOURCE_DIR}/iwdg-reset/inc/vfs-iwdg-reset-case.hh
)

add_library(${VFS_CASES_COMPONENT_NAME} STATIC
    ${VFS_CASES_COMPONENT_SRC}
    ${VFS_CASES_COMPONENT_HEADS}
)

target_include_directories(${VFS_CASES_COMPONENT_NAME} PUBLIC
    ${VFS_CASES_COMPONENT_INC}
    ${MINI_TREE_INCLUDE_DIRS}
)

target_link_libraries(${VFS_CASES_COMPONENT_NAME} PUBLIC
    common_component
)
