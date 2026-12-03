mini_tree_register(
    DTS "${CMAKE_CURRENT_LIST_DIR}/board/dts/board.dts")

if(MINI_TREE_TEST_OS MATCHES "^(freertos|net-freertos)$")
    if(NOT MINI_TREE_TEST_FREERTOS_SOURCE)
        message(FATAL_ERROR
            "freertos backend needs -DMINI_TREE_TEST_FREERTOS_SOURCE=<FreeRTOS-Kernel dir>"
            " (or FREERTOS_SOURCE=<dir> in the environment)")
    endif()
    mini_tree_register(LIB freertos "${MINI_TREE_TEST_FREERTOS_SOURCE}")
elseif(MINI_TREE_TEST_OS MATCHES "^(rtthread|net-rtthread)$")
    if(NOT MINI_TREE_TEST_RTTHREAD_SOURCE)
        message(FATAL_ERROR
            "rtthread backend needs -DMINI_TREE_TEST_RTTHREAD_SOURCE=<rt-thread dir>"
            " (or RTTHREAD_SOURCE=<dir> in the environment)")
    endif()
    mini_tree_register(LIB rt-thread "${MINI_TREE_TEST_RTTHREAD_SOURCE}")
elseif(MINI_TREE_TEST_OS MATCHES "^(mini_os|net-mini_os)$")
    mini_tree_register(LIB mini-os "${CMAKE_CURRENT_LIST_DIR}/../lib/mini-os")
endif()

if(MINI_TREE_TEST_OS MATCHES "^net")
    foreach(_var
            MINI_TREE_TEST_LWIP_SOURCE
            MINI_TREE_TEST_COREMQTT_SOURCE
            MINI_TREE_TEST_COREHTTP_SOURCE
            MINI_TREE_TEST_MBEDTLS_SOURCE)
        if(NOT ${_var})
            message(FATAL_ERROR "net backend needs -D${_var}=<local-path>")
        endif()
    endforeach()
    mini_tree_register(
        LIB lwip     "${MINI_TREE_TEST_LWIP_SOURCE}"
        LIB coremqtt "${MINI_TREE_TEST_COREMQTT_SOURCE}"
        LIB corehttp "${MINI_TREE_TEST_COREHTTP_SOURCE}"
        LIB mbedtls  "${MINI_TREE_TEST_MBEDTLS_SOURCE}")
endif()
