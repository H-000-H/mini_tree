# mini-tree 芯片移植清单

> 直接在编辑器或任务工具中勾选 `[x]` 跟踪移植进度；每项均标注模板/源码路径与关键约定。

---

## 1. 工程接入与设备树 (`DTS` / `Kconfig`)

- [ ] **创建板级注入脚本** `[必选]` — `<proj>/board/board_port.cmake`
  - 只需 `mini_tree_register(DTS ...)`；`board/dtsi`、`board/dt-bindings` 由 mini-tree 按 DTS 所在目录自动推断，按需追加 `mini_tree_register(LIB ...)` 注册 OS / 第三方库。
- [ ] **配置 Kconfig** `[必选]` — `<proj>/board/config/*.config`
  - 选择 `CONFIG_PLATFORM_*`（`ARM_CMx` / `RISCV` / `ESP32`）与 `CONFIG_OS_*`，通过 `-DKCONFIG_DOT` 传入。
- [ ] **编写板级 DTS 与芯片 DTSI** `[必选]` — `../board/dtsi/example-soc.dtsi` → `<proj>/board/dts/board.dts`
  - 配置 `/cpus/cpu@0 clock-frequency` 与 `/chosen { tick-rate; scheduler-tim; }`，打开所需外设 `status = "okay"`。
  - 声明了 `/cpus/cpu@0` 就必须填真实主频，否则 `dt_config_gen.h` 直接 `#error`；完全不写 `cpus` 节点则兜底 16 MHz，SysTick 定时不准。
  - **`.dtsi` 绝不放入 `-I` / `VENDOR_INC_DIRS`**：那会被当厂商头文件只提宏、整段节点静默丢弃（`DEV_ID_COUNT == 1` 且 0 error）。SoC 节点直接内联进 `board.dts`，或用 `/include/` 从非 `-I` 目录引入；`-I` 只放纯 C 宏头。
  - **非静默加固**：构建立即检查 `DEV_ID_COUNT > 1`，若等于 1 直接报错退出（做法见 [PORTING_GUIDE.md 专题 A.1](PORTING_GUIDE.md)）。
- [ ] **HAL 强符号设为 `OBJECT` 库（免 `error_symbols.ld`）** `[必选]` — `<proj>/hal/CMakeLists.txt` | 模板：[template/hal/CMakeLists.txt](template/hal/CMakeLists.txt)
  - 必须用 `add_library(... OBJECT ...)` 覆盖 `libmini_tree.a` 弱桩；`ERR_BASE` 已内置于 `status.h`，无需额外链接脚本。
  - 用 `STATIC` 库编译能过但弱桩不会被覆盖，现象是"硬件没反应"——见 [PORTING_GUIDE.md 专题 A.2](PORTING_GUIDE.md)。
  - glob 只收 `hal_*.c`：用不到的外设直接删文件，`arch_tick_port.c` 默认不参与构建（避免顶掉默认 SysTick）。
  - **非静默加固**：链接后用 `nm`/`.map` 断言板级 `hal_*` 已解析到强实现而非 `MINI_WEAK` 桩（命令见 [PORTING_GUIDE.md 专题 A.2](PORTING_GUIDE.md)）。
- [ ] **自定义驱动按需简化 `open`/`close`** `[按需]` — `../board/include/device.h` (`file_operations`)
  - 在 `probe()` 完成初始化的常驻驱动可将 `open`/`init`/`close` 留 `NULL`，`probe` 后自动进入 `RUNNING`。

---

## 2. 架构原语与节拍源 (`arch` / `tick`)

- [ ] **确认架构汇编层** `[必选]` — `../arch/arm/cortex-m/arch_asm.S` | `../arch/riscv/arch_asm.S` | `../arch/esp/arch_esp.c`
  - 由 Kconfig 自动选择，提供 `arch_irq_save/restore/disable/enable`、`arch_in_isr`、`arch_wfi`、`arch_nop`、`arch_dmb/dsb/isb`。
- [ ] **配置调度器节拍源** `[必选]` — 模板：[template/hal/arch_tick_port.c](template/hal/arch_tick_port.c)
  - ARM 默认自带 SysTick；RISC-V 在 DTS 配 `chosen { scheduler-tim }`，或强覆盖 `arch_tick_init/deinit` 并在节拍 ISR 调用 `arch_tick_irq_handler()`。
  - 用 `arch_tick_port.c` 时须手动加进 `board_hal` 源列表（glob 不收它），否则默认 SysTick 会被顶掉。
- [ ] **启动代码显式配置主频，与 DTS 时钟一致** `[必选]` — 模板：[template/User/main.c](template/User/main.c)
  - 芯片厂商启动模板常停在上电默认主频（如 CubeF1 的 `SystemInit()` 默认 HSI 8 MHz）；不手动切到目标时钟（HSE×9 → 72 MHz）则所有波特率 / 定时成比例错，现象是"能跑但乱码"。
  - 保证启动代码实际主频 == DTS `/cpus/cpu@0 clock-frequency`（即生成的 `DTC_GEN_CPU_CLOCK_HZ`）；**非静默加固**：加一条上电自检，主频不符立刻 `error`/停机（可抄代码见 [PORTING_GUIDE.md §4.3](PORTING_GUIDE.md#43-c-隐含前提没建立)）。
- [ ] **接入系统异常与启动入口** `[必选]` — 模板：[template/User/main.c](template/User/main.c) · [template/User/it_template.c](template/User/it_template.c)
  - 板级只提供 `NMI_Handler` / `HardFault_Handler`（`enter_safe_state()` 必须带 `reason` 参数）。
  - **不要**自己定义 `SysTick_Handler`：裸机由 `arch_tick.c` 弱实现提供，RT-Thread 由 `mini_backend_rtthread.c` 强实现提供，同为强符号会重复定义。
  - `main()` 用 `mini_tree_init()` + `mini_tree_start_with_schedule()`（框架按后端自动接管调度）；自写主循环时改用 `mini_tree_init()` + `mini_tree_start()` + `mini_tree_system_loop()`。

---

## 3. 系统安全与中断 (`hal/amp` / `hal/system`)

- [ ] **实现中断控制与核心查询 (`hal_amp.c`)** `[必选]` — 模板：[../hal/amp/hal_amp.c](../hal/amp/hal_amp.c)
  - 实现 `hal_cpu_emergency_stop_all_cores`、`hal_cpu_get_id`；RISC-V 等非 Cortex-M 须强覆盖 `hal_irq_enable/disable/set_priority/get_priority` 与 `hal_is_in_isr`。
- [ ] **实现安全停机回调 (`hal_platform_safety.c`)** `[必选]` — 模板：[../hal/system/hal_platform_safety.c](../hal/system/hal_platform_safety.c)
  - 实现 `hal_platform_critical_hardware_lock`、`hal_pwm_force_stop_all`、`hal_platform_nmi_emergency_stamp`。

---

## 4. 基础 IO、定时与看门狗 HAL (`hal/*`)

- [ ] **GPIO (`hal_gpio.c`)** `[按需]` — 模板：[../hal/gpio/hal_gpio.c](../hal/gpio/hal_gpio.c)
  - `init` 配置模式/上下拉/初值；`deinit` 恢复浮空输入或模拟态；不接管业务 EXTI 向量。
- [ ] **定时器 (`hal_tim.c`)** `[按需]` — 模板：[../hal/tim/hal_tim.c](../hal/tim/hal_tim.c)
  - `init` 只配硬件不启动；`start`/`stop` 控制使能；PWM 占空比与极性按 `hal_tim.h` 契约对齐。
- [ ] **独立看门狗 (`hal_iwdg.c`)** `[按需]` — 模板：[../hal/iwdg/hal_iwdg.c](../hal/iwdg/hal_iwdg.c)
  - `init` 只缓存不启动；`start` 仅首次 `open` 调用；`set_long_timeout` 保留正常超时以便 `restore` 恢复。
- [ ] **窗口看门狗 (`hal_wwdg.c`)** `[按需]` — 模板：[../hal/wwdg/hal_wwdg.c](../hal/wwdg/hal_wwdg.c)
  - 喂狗需在窗口区间内；不私自吞掉早唤醒中断状态。
- [ ] **实时时钟 (`hal_rtc.c`)** `[按需]` — 模板：[../hal/rtc/hal_rtc.c](../hal/rtc/hal_rtc.c)
  - `init`/`open` 保留已有备份域走时；`close` 不停主计时；`set_alarm` 须允许 `cb == NULL`。

---

## 5. 通信总线 HAL (`hal/*`)

> 协议总线统一由 `board/src/bus.c` 管理生命周期与 O(1) 客户端句柄（无 `bus_controller_ops` 虚表与 `strcmp`）。

- [ ] **UART (`hal_uart.c`)** `[按需]` — 模板：[../hal/uart/hal_uart.c](../hal/uart/hal_uart.c)
  - `dev_init` 与 `hw_open` 分离；`read`/`write` 勿缓存临时栈指针；未实现 DMA 返回 `MINI_ERR_NOTSUPP`。
- [ ] **SPI (`hal_spi.c`)** `[按需]` — 模板：[../hal/spi/hal_spi.c](../hal/spi/hal_spi.c)
  - 支持仅 TX / 仅 RX；`dev_hw_close` 维持 CS 高电平；运行期改 `cfg` 后再次 `dev_hw_open` 须生效且保留 Master 位。
- [ ] **I2C (`hal_i2c.c`)** `[按需]` — 模板：[../hal/i2c/hal_i2c.c](../hal/i2c/hal_i2c.c)
  - `hw_open`/`close` 按生命周期开关硬件与时钟；传输校验地址与超时，不吞总线错误码。
- [ ] **CAN (`hal_can.c`)** `[按需]` — 模板：[../hal/can/hal_can.c](../hal/can/hal_can.c)
  - `hw_open`/`close` 严格按共享引用计数嵌套；空 FIFO 在 `timeout==0` 返回 `MINI_ERR_AGAIN`；多节点消息 RAM 须隔离。
- [ ] **I2S (`hal_i2s.c`)** `[按需]` — 模板：[../hal/i2s/hal_i2s.c](../hal/i2s/hal_i2s.c)
  - 异步传输回调须触发完成通知，不可丢弃异步句柄。
- [ ] **USB (`hal_usb.c` + TinyUSB 端口)** `[按需]` — 模板：[../hal/usb/hal_usb.c](../hal/usb/hal_usb.c)
  - `bus_host_init` 不提前开中断也不接管 TinyUSB 状态机，中断由 `hal_usb_irq_enable`/`disable` 控制。

---

## 6. 模拟外设、片内 Flash 与以太网 / 算力 HAL

- [ ] **ADC (`hal_adc.c`)** `[按需]` — 模板：[../hal/adc/hal_adc.c](../hal/adc/hal_adc.c)
  - `init` 不提前启动转换；`deinit_all_adcx` 不清 host 指针；`deinit_adcx_channel` 同步更新扫描长度。
- [ ] **DAC (`hal_dac.c`)** `[按需]` — 模板：[../hal/dac/hal_dac.c](../hal/dac/hal_dac.c)
  - `set_value` 直接写硬件码值（`vfs-dac` 已做缩放校准）；`force_stop` 立即停输出但不清 host 指针。
- [ ] **OPA 可编程运放 (`hal_opa.c`)** `[按需]` — 模板：[../hal/opa/hal_opa.c](../hal/opa/hal_opa.c)
  - `init` 配置模拟引脚、输入多路选择与增益但不提前开输出；`vfs-opa` 在 `probe` 后自动使能并 `RUNNING`。
- [ ] **片内 Flash (`hal_flash.c`)** `[按需]` — 模板：[../hal/flash/hal_flash.c](../hal/flash/hal_flash.c)
  - `write` 不得偷偷整页擦除；`erase`/`write` 必须校验对齐与防越界，操作后恢复加锁。一份移植同时服务 `vfs-flash` / `mini-log` / `mini-ota`。
- [ ] **绑定 `mini-log` / `mini-ota` Flash 槽位** `[按需]` — 接口：[../system/include/flash_bridge.h](../system/include/flash_bridge.h)
  - 调用 `mini_log_flash_bind_dev()` 与 `mini_ota_flash_bind_devs()`，通过 `vfs-flash` 的 `FLASH_CMD_*` ioctl 转发。
- [ ] **片内以太网 (`hal_eth.c`)** `[按需]` — 模板：[../hal/eth/hal_eth.c](../hal/eth/hal_eth.c)
  - `hal_eth` 只处理二层原始帧收发与 MDIO 链路查询（零 lwIP 依赖）；开启 lwIP 时通过 `ethif_init_dev()` 挂载 `net/port/ethif`。
- [ ] **硬件真随机数 (`hal_rng.c`, HAL-Only)** `[按需]` — 模板：[../hal/rng/hal_rng.c](../hal/rng/hal_rng.c)
  - 不走 VFS，内部加锁按字节填充随机缓冲；`tls_client.c` 的 `mbedtls_hardware_poll` 会自动优先使用。
- [ ] **硬件 CRC (`hal_crc.c`, HAL-Only)** `[按需]` — 模板：[../hal/crc/hal_crc.c](../hal/crc/hal_crc.c)
  - 不走 VFS，共享寄存器必须互斥保护；不支持 16 位硬件模式时返回 `MINI_ERR_NOTSUPP`。

---

## 7. 编译与契约验证（三类静默坑的非静默自检）

- [ ] **全量编译与强符号覆盖检查** `[必选]` — `cmake --build build/Debug`
  - 确认 0 error / 0 warning，且 `.map` / `nm` 中板级 `hal_*` 强符号已覆盖 `libmini_tree.a` 弱桩。
- [ ] **A 类自检：设备树节点真的进来了** `[必选]` — 打开 `<build>/generated/board/mini_tree/board_nodes.h`
  - `DEV_ID_COUNT > 1` 且目标外设的 `DEV_ID_*` 存在；等于 1 说明节点被 `-I` 当宏源丢了，回头查 include 路径。
- [ ] **B 类自检：强实现真的链接进来了** `[必选]` — `arm-none-eabi-nm -C build/Debug/xxx.elf | grep hal_uart_init`
  - 命中板级 `.o`（`T`/`t`）而非 `libmini_tree.a` 的 `W` 弱桩；若只有 `W`，说明 HAL 被编进了 `STATIC` 库，改 `OBJECT`。
- [ ] **C 类自检：主频前提真的建立了** `[必选]` — 上电回环串口 / 测 tick 周期
  - 实际波特率与配置一致；启动代码主频 == `DTC_GEN_CPU_CLOCK_HZ`。乱码或定时成比例偏差先查时钟树，再查业务。
  - 三条坑的完整原理、非静默加固代码与排查顺序见 [PORTING_GUIDE.md §4](PORTING_GUIDE.md#4-三类静默坑非静默加固与排查)。
