# ETL — 上层 C++ 基础设施（无堆容器/字符串等）。
#
# 默认**不再随仓 vendor**：本地收益很小（体积 8MB+，而 libstdc++ 近版本已覆盖大部分
# 容器/算法；ETL 真正有价值的只有 vector / stack 这类嵌入式容器），因此改为按需拉取：
#   MINI_TREE_ETL_LOCAL=OFF（默认） -> 配置期用 FetchContent 拉指定 tag
#   MINI_TREE_ETL_LOCAL=ON          -> 用 MINI_TREE_ETL_LOCAL_DIR 指向的本地 checkout
#                                      （离线构建 / 内网镜像时用，可指向任意镜像目录）
include("${CMAKE_CURRENT_LIST_DIR}/dep_fetch.cmake")

if(TARGET etl::etl)
    return()
endif()

set(MINI_TREE_ETL_VERSION "20.48.1" CACHE STRING "ETL release tag")
option(MINI_TREE_ETL_LOCAL "Use a local ETL checkout instead of fetching it" OFF)
set(MINI_TREE_ETL_LOCAL_DIR "${CMAKE_CURRENT_LIST_DIR}/../lib/etl" CACHE PATH
    "Local ETL source dir (only used when MINI_TREE_ETL_LOCAL=ON)")

if(MINI_TREE_ETL_LOCAL)
    set(_etl_local_dir "${MINI_TREE_ETL_LOCAL_DIR}")
else()
    # 指向一个必然不存在的路径, 让 dep_fetch 走 FetchContent 分支
    set(_etl_local_dir "${CMAKE_BINARY_DIR}/_deps/_etl_not_local")
endif()

mini_tree_dep_get(_etl_source_dir
    NAME etl
    LOCAL_DIR "${_etl_local_dir}"
    MARKER "include/etl/vector.h"
    GIT_REPOSITORY https://github.com/ETLCPP/etl
    GIT_TAG ${MINI_TREE_ETL_VERSION}
)
add_subdirectory("${_etl_source_dir}" "${CMAKE_BINARY_DIR}/mini_tree_etl"
    EXCLUDE_FROM_ALL)

function(mini_tree_link_etl target)
    if(NOT TARGET etl::etl)
        message(FATAL_ERROR "mini_tree_link_etl: etl::etl target missing")
    endif()
    target_link_libraries(${target} PUBLIC etl::etl)
    # 不再定义 ETL_NO_STL: 允许 ETL 与标准库共存 (ETL_USING_STL = 1)
endfunction()
