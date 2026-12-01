# mini-os kernel tests

内核测试，**不依赖 mini-tree、不依赖厂商 SDK、不依赖 F103**。裸机固件跑在 QEMU 的
`mps2-an500`（Cortex-M7，CMSDK 外设）上，共 **286 项**，按阶段分文件。

## 跑

```sh
./run.sh                # 全部阶段，边跑边打印
./run.sh 05 11          # 只跑指定阶段
./run.sh --list         # 列出阶段编号
```

输出是**流式**的：每完成一项立刻打印 `[ok]` / `[FAIL]`，每个阶段前有

```
== phase 05: stress
```

末行 `RESULT: N pass, M fail`；有失败时脚本返回非 0，适合接 CI。

阶段选择是**编译期**传参（`-DTEST_PHASES="05;11"` 写进固件），换阶段会重编一次（约 2 秒）。

## 文件

| 文件 | 内容 |
| :--- | :--- |
| `board.c` | 向量表、复位、CMSDK UART 控制台、故障诊断（打印 CFSR/PC/PSP） |
| `mps2_an500.ld` | code SRAM 0x0 / data SRAM 0x20000000，堆 512 KB（与 F103 基准一致） |
| `main.c` | 启动内核，依次调用各阶段，打印汇总 |
| `tst.h` | 公共宏：`CHECK`、`HAL_GetTick()` 兼容垫片、阶段常量 |
| `fixtures.c/.h` | 跨阶段共享的 worker / 回调 / 状态 |
| `t00_basics.c` | tick/延时、信号量、队列、互斥、PI、事件、定时器、堆、churn、tick 回绕、**FPU 上下文**、cache 维护 |
| `t01_functional.c` | 基本功能冒烟（堆/信号量/互斥/队列/事件/定时器/线程/延时/抢占） |
| `t02_boundary_tests.c` | 边界：堆耗尽、队列满/空、信号量上限、递归锁等 |
| `t03_special_tests.c` | mini-os 特有语义：PI、跨线程解锁、kill |
| `t04_diff_tests.c` | 与 FreeRTOS 的差异点：删除持锁线程、suspend、绝对延时 |
| `t05_stress_tests.c` | 压力：6 线程 × 120 轮、churn |
| `t06_lifecycle_tests.c` | 对象生命周期与泄漏 |
| `t07_uncovered_tests.c` | 未覆盖模块：二值信号量、静态创建、注册表、自旋锁 |
| `t08_isr_static_kill_tests.c` | ISR 变体、static 变体、kill 路径、碎片 |
| `t09_timeslice_deadline_pool_tests.c` | 时间片、EDF、低层内存池 |
| `t10_extra_boundary_tests.c` | API 参数边界、事件组语义、对象池、堆随机、PI 链 |
| `t11_abuse_boundary_tests.c` | 滥用：信号量超发、乱解锁、大规模创建删除、事件/定时器高频 |
| `t12_remaining_tests.c` | 优先级抢占、SOFT 定时器、delete 语义、cleanup |
| `t13_deadline_and_wrap_tests.c` | DEADLINE 实调度（throttle/miss/finish）、tick 回绕 |

## 三个必须知道的前提

1. **`.init_array` 必须保留**：内核靠构造函数建堆、建 idle 线程、建注册表，漏了只会得到
   一个"堆为 0"的内核。
2. **newlib 的 `_sbrk` 不能和内核堆共用**：两者都从 `.bss` 末尾长，共用会让 printf 的内部
   分配踩坏内核堆。这里给 newlib 单独 8 KB arena。
3. **向量表直接指向 `pendsv_handler` / `svc_handler`**：包一层 C 函数会破坏 `LR` 里的
   EXC_RETURN，PendSV 就拿不到正确的栈。

## 已知限制

- **QEMU 不模拟硬件 L1 Cache 数据阵列与一致性**：QEMU TCG 直接读写统一虚拟 RAM，M7 的 `CLIDR`/`CCSIDR` 与 `CCR.IC/DC` 均读回 `0`，但维护寄存器（`ICIALLU`/`ICIMVAU`/`DCISW`/`DCCISW`/`DCIMVAC`/`DCCMVAC`/`DCCIMVAC`）均作为合法的 RAZ/WI 空操作放行。因此本测试套件在 QEMU 上完整验证全部 6 个内核 Cache API 的执行流、AAPCS 寄存器保护（`r4-r11`/`lr`）与边界参数（`ops=0`、`size=0` 非对齐等），而 **DMA 脏行回写 / 失效丢脏行 / 自修改代码取指一致性** 仍必须在真实 Cortex-M7 芯片上验证。
- 静态线程的 TCB/栈必须 **8 字节对齐**（`__attribute__((aligned(8)))`），否则创建失败。
- 单核模型：**双核 AMP 无法在此验证**（Renode 的 H747 也只建了 M7 一侧）。
