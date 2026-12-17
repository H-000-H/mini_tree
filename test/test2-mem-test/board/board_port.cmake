mini_tree_register(
    DTS "${CMAKE_CURRENT_LIST_DIR}/dts/board.dts"
    VENDOR_INC_DIRS
        "${CMAKE_CURRENT_LIST_DIR}/../Drivers/CMSIS/Device/ST/STM32F1xx/Include"
        "${CMAKE_CURRENT_LIST_DIR}/../Drivers/CMSIS/Include"
        "${CMAKE_CURRENT_LIST_DIR}/../Drivers/STM32F1xx_HAL_Driver/Inc"
    VENDOR_DEFINES
        STM32F103xB
        USE_FULL_LL_DRIVER
)
