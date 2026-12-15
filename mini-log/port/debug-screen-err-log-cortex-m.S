@本文件注释会比较详细,因为异常处理函数和寄存器的值要参照Cortex‑M的异常处理机制写 少有人会不忘这些值
/*
 * FPU 现场保存由 MINI_LOG_USE_FPU && __ARM_FP 双重守门:
 *   即使构建脚本误定义了 MINI_LOG_USE_FPU, 只要编译器目标无 FPU
 *   (__ARM_FP 未定义, 如 -mcpu=cortex-m3), 就自动走基础帧 (84B) 分支,
 *   不编出 vldmia/vstmia s0-s15 等非法指令。

 * ===================== 寄存器 / 栈布局速查 =====================
 *
 * 一、硬件自动压入的异常帧（SP 指向最低地址）
 *
 *   基础帧（EXC_RETURN bit4 = 1，无 FP 上下文）:
 *   +--------+--------+--------------------------------------+
 *   | 偏移   | 寄存器 | 说明                                 |
 *   +--------+--------+--------------------------------------+
 *   | +0x00  | R0     | 参数 / 返回值                        |
 *   | +0x04  | R1     | 参数 / 返回值                        |
 *   | +0x08  | R2     | 参数 / 返回值                        |
 *   | +0x0C  | R3     | 参数 / 返回值                        |
 *   | +0x10  | R12    | 临时寄存器 (IP)                      |
 *   | +0x14  | LR     | 异常发生前的返回地址 (R14)           |
 *   | +0x18  | PC     | 出错指令地址 (R15)                   |
 *   | +0x1C  | xPSR   | 状态 / 当前异常号                    |
 *   +--------+--------+--------------------------------------+
 *
 *   扩展帧（EXC_RETURN bit4 = 0，带 FP 上下文）:
 *   +--------+------------+----------------------------------+
 *   | 偏移   | 寄存器     | 说明                             |
 *   +--------+------------+----------------------------------+
 *   | +0x00  | S0 ~ S15   | 16 个单精度浮点寄存器            |
 *   | +0x40  | FPSCR      | 浮点状态 / 控制                  |
 *   | +0x44  | 保留       | 对齐用                           |
 *   | +0x48  | R0 ~ xPSR | 核心帧，布局同基础帧，整体 +0x48 |
 *   +--------+------------+----------------------------------+
 *
 *   EXC_RETURN（异常发生时的 LR，不是普通地址）:
 *   +-----+---------------------------------------------------+
 *   | bit | 含义                                              |
 *   +-----+---------------------------------------------------+
 *   |  2  | 0 = 异常前用 MSP；1 = 用 PSP                      |
 *   |  4  | 1 = 基础帧（无 FP）；0 = 扩展帧（带 FP）          |
 *   +-----+---------------------------------------------------+
 *   +------------------+---------------+-----+-------------+
 *   | 典型值           | 模式          | 栈  | 帧类型      |
 *   +------------------+---------------+-----+-------------+
 *   | 0xFFFFFFF1       | Handler       | MSP | 基础帧      |
 *   | 0xFFFFFFF9       | Thread        | MSP | 基础帧      |
 *   | 0xFFFFFFFD       | Thread        | PSP | 基础帧      |
 *   | 0xFFFFFFE1/E9/ED | 同上三种      | 同  | 扩展帧      |
 *   +------------------+---------------+-----+-------------+
 *
 * 二、fault_log 内存布局与打印顺序
 *
 *   +--------+-----------+-----------+------------------------------------+
 *   | 偏移   | 非 FPU    | FPU       | 内容 / 打印标签                    |
 *   +--------+-----------+-----------+------------------------------------+
 *   | +0x00  | 32 字节   | 32 字节   | R4 ~ R11                           |
 *   | +0x20  | 4 字节    | 4 字节    | EXC_RETURN                         |
 *   | +0x24  | 32 字节   | 32 字节   | R0,R1,R2,R3,R12,LR,PC,xPSR         |
 *   | +0x44  | 16 字节   | 16 字节   | CFSR,HFSR,MMFAR,BFAR               |
 *   | +0x54  | -         | 16 字节   | 预留（未使用）                     |
 *   | +0x64  | -         | 4 字节    | 帧类型（1 = 扩展帧，0 = 基础帧）   |
 *   | +0x68  | -         | 64 字节   | S0 ~ S15                           |
 *   | +0xA8  | -         | 4 字节    | FPSCR                              |
 *   | 总计   | 84 字节   | 172 字节  | 17 个现场字 + 4 个故障状态字       |
 *   +--------+-----------+-----------+------------------------------------+
 *
 *   打印时从 fault_log 起始连续输出 21 行，格式为 "标签 = 0xXXXXXXXX"：
 *     R4 ~ R11 (顺序) -> EXC_RETURN -> R0,R1,R2,R3 -> R12,LR,PC,xPSR
 *     -> CFSR,HFSR,MMFAR,BFAR
 *   标签串由本文件的 fault_log_names 表给出，与 fault_log 顺序一一对应。
 *
 * 三、输出钩子（故障路径不直接依赖任何 C 符号名）
 *
 *   本文件在 .data 导出一个函数指针槽：
 *       void (*mini_log_putc_hook)(char c);   // 初值 NULL
 *   C 侧通过 mini_log_set_putc(fn) 注册，例如：
 *       mini_log_set_putc(my_uart_putc);
 *   故障处理用寄存器间接调用它；未注册(NULL)时直接丢弃输出，不会跑飞。
 *   打印/取字符全部用无栈汇编实现，不依赖“可能已经挂了”的故障栈。
 *
 * 四、D-cache（可选，定义 MINI_LOG_USE_DCACHE 打开）
 *
 *   若 fault_log 所在区域是 cacheable：
 *     - CPU 自己写、自己读打印不受影响（同核缓存一致）；
 *     - 但调试器(DAP)/DMA 在 clean 之前可能读到旧数据。
 *   打开后会在进入 bkpt 前调用本文件的 mini_log_dcache_clean_range()：
 *     纯汇编、无栈，读 CCSIDR 得到 cache line 大小，逐行 DCCMVAC 写回。
 *   只用 clean(写回)，不要用 invalidate（会把还没写回的脏数据丢掉）。
 *   若 fault_log 已在 non-cacheable 区，则不需要定义这个宏。
 * =============================================================
 */
.syntax unified
.thumb

.section .severe_fault_log, "aw" ,%nobits
.align 2

fault_log:          @异常寄存器r4-r11的保存地址
#if defined(MINI_LOG_USE_FPU) && defined(__ARM_FP)
    .space 172
#else
    .space 84
#endif

@故障日志的单字符输出钩子; 初值 NULL, 由 C 侧 mini_log_set_putc() 注册
.section .data
.align 2
.global mini_log_putc_hook
.type mini_log_putc_hook, %object
mini_log_putc_hook:
    .word 0

.section .text
.align 2

.global HARD_FAULT_Handler
.type HARD_FAULT_Handler, %function
.thumb_func
HARD_FAULT_Handler:
    cpsid i         @先ban中断以防fault_log被中断
    ldr r2, =fault_log
    stmia r2!, {r4-r11} @保存异常寄存器r4-r11到fault_log (+0x00..0x1F)
    mov r3 , lr @保存异常寄存器lr先移到r3
    str r3, [r2], #4 @保存EXC_RETURN到 +0x20，r2 -> +0x24

    @加载用户注册的 putc 钩子到 r11（故障现场的 r11 已保存，可复用）
    ldr r11, =mini_log_putc_hook
    ldr r11, [r11]

    tst r3, #4  @拿到到底是什么模式死的bit 2 = 0 为MSP bit 2 = 1 为 PSP
    ite eq
    mrseq r0 , msp
    mrsne r0 , psp
#if defined(MINI_LOG_USE_FPU) && defined(__ARM_FP)
    tst r3, #0x10 @判断是否扩展帧还是基础帧 bit4 0=扩展帧 1=基础帧
    ite eq
    moveq r1, #1 @扩展帧
    movne r1, #0 @基础帧
    str r1, [r2, #64] @帧类型保存到 +0x64（此时r2=+0x24, +0x40=+0x64）

    cmp r1, #1 @判断是否扩展帧
    bne 0f @基础帧直接跳转
    add r0, r0, #72 @扩展帧：源栈指针跳过 S0-S15/FPSCR/保留，指向核心帧
0:
    @  保存核心异常帧：r0-r3、r12、lr、pc、xpsr  -> +0x24..0x43
    ldmia r0!, {r3-r6}
    stmia r2!, {r3-r6} @把r3-r6到fault_log给下文
    ldmia r0!, {r3-r6} @拿r3-r6到r0-r6
    stmia r2!, {r3-r6} @把r3-r6到fault_log给下文

    @ 打印用指针/计数（FPU 分支必须在这里初始化，否则 r4 还是故障现场的 r4）
    ldr r4, =fault_log
    ldr r6, =fault_log_names
    movs r5, #21

    @扩展帧的处理  S0-S15 和 FPSCR
    ldr r3, =fault_log
    ldr r1, [r3, #100] @拿已经保存的帧类型 (+0x64)
    cmp r1, #0 @0 = 基础帧
    beq 1f @基础帧跳过 FP 保存

    ldr r1, [r3, #32] @拿 EXC_RETURN (+0x20)
    tst r1, #4
    ite eq
    mrseq r0, msp @再次判断是否是MSP或者PSP
    mrsne r0, psp

    ldr r2, =fault_log @使用干净的r2指向fault_log的地址
    add r2, r2, #104 @S0-S15 保存到 +0x68
    vldmia r0!, {s0-s15} @把s0-s15从栈中取出来
    vstmia r2!, {s0-s15} @把s0-s15到fault_log给下文
    vmrs r1, fpscr @取FPSCR
    str r1, [r2] @FPSCR 保存到 +0xA8
#else
    @Cortex‑M 硬件自动压入栈的顺序r0, r1, r2, r3, r12, LR, PC, xPSR
    ldmia r0, {r4-r7} @拿一般存放参数的r0-r3放到r4-r7
    stmia r2!, {r4-r7} @把r4-r7到fault_log给下文 (+0x24..0x33)
    /*
    - [r0 + 0] → r0
    - [r0 + 4] → r1
    - [r0 + 8] → r2
    - [r0 +12] → r3
    - [r0 +16] → r12
    - [r0 +20] → LR
    - [r0 +24] → PC
    - [r0 +28] → xPSR
    */
    ldr     r4, [r0, #16]@r12
    ldr     r5, [r0, #20]@LR
    ldr     r6, [r0, #24]@PC
    ldr     r7, [r0, #28]@xPSR
    stmia r2!, {r4-r7} @把剩下的r12 LR PC xPSR到fault_log给下文 (+0x34..0x43)

    ldr r4,=fault_log @使用干净的r4指向fault_log的地址
    ldr r6,=fault_log_names @标签串表
    movs r5, #21 @即将输出的21个寄存器
#endif
    @故障状态寄存器 (sticky, 只读不清): CFSR/HFSR/MMFAR/BFAR -> +0x44..0x53
    ldr r0, =fault_log
    ldr r1, =0xE000ED28        @CFSR (MMFSR/BFSR/UFSR 组合视图)
    ldr r2, [r1]
    str r2, [r0, #68]          @+0x44 CFSR
    ldr r2, [r1, #4]           @HFSR
    str r2, [r0, #72]          @+0x48 HFSR
    ldr r2, [r1, #12]          @MMFAR
    str r2, [r0, #76]          @+0x4C MMFAR
    ldr r2, [r1, #16]          @BFAR
    str r2, [r0, #80]          @+0x50 BFAR
1:
    /*for(r5 = 21; r5 > 0; r5--) { 标签; 值; CRLF; }*/
    ldr r1, [r6], #4 @取本项标签串 ("R4         = 0x")
    bl mini_log_puts_z
    ldr r0 ,[r4], #4
    bl print_hex32
    movs r0 ,#'\r'
    bl mini_log_putc_call
    movs r0 ,#'\n'
    bl mini_log_putc_call
    subs r5, #1
    bne 1b

#ifdef MINI_LOG_USE_DCACHE
    @让调试器/DMA 能看到 fault_log：clean（写回）一次，无栈
    ldr r0, =fault_log
#if defined(MINI_LOG_USE_FPU) && defined(__ARM_FP)
    movs r1, #172
#else
    movs r1, #84
#endif
    bl mini_log_dcache_clean_range
#endif
2:
    bkpt #0 @触发断点
    wfi
    b 2b

@------------------------------------------------------------------
@ void print_hex32(uint32_t value) —— 无栈实现
@ 用 r7(返回地址) / r8(待打印值) / r9(移位)，这些寄存器已存进 fault_log，
@ 可以随便覆盖；不 push/pop，避免依赖故障栈。
@------------------------------------------------------------------
.type print_hex32, %function
.thumb_func
print_hex32:
    mov r7, lr
    mov r8, r0
    movs r9, #28 @纯粹偏移量找最高 4 位
.Lhex_loop:
    lsrs r0, r8, r9 @把值右移r9位好让r0输出
    ands r0, r0, #0x0f @只保留低 4 位，得到 0～15
    cmp r0, #10
    blo .Lhex_digit @ <10 → 数字分支
    adds r0, #'A' - 10 @ ≥10 → A~F
    b .Lhex_out
.Lhex_digit:
    adds r0, #'0' @ 0～9 转 ASCII 数字
.Lhex_out:
    bl mini_log_putc_call
    subs r9, #4 @下一位
    bpl .Lhex_loop
    bx r7

@------------------------------------------------------------------
@ void mini_log_putc_call(char c) —— 无栈
@ r0 = 字符；通过 r11 指向的钩子输出，钩子为 NULL 时丢弃。
@ r11 在 HARD_FAULT_Handler 入口加载；r10 用来暂存返回地址。
@------------------------------------------------------------------
.type mini_log_putc_call, %function
.thumb_func
mini_log_putc_call:
    cmp r11, #0
    beq .Lputc_ret
    mov r10, lr
    blx r11
    bx r10
.Lputc_ret:
    bx lr

@------------------------------------------------------------------
@ void mini_log_puts_z(const char *s) —— 无栈, 逐字符输出 NUL 结尾字符串
@ r1 = 字符串指针, 转存到 callee-saved 的 r9 (putc 钩子是 C 函数, 会破坏 r1)
@ r7 暂存返回地址 (print_hex32 也用它, 两者不嵌套)
@------------------------------------------------------------------
.type mini_log_puts_z, %function
.thumb_func
mini_log_puts_z:
    mov r7, lr
    mov r9, r1
.Lputs_loop:
    ldrb r0, [r9], #1
    cmp r0, #0
    beq .Lputs_ret
    bl mini_log_putc_call
    b .Lputs_loop
.Lputs_ret:
    bx r7

@------------------------------------------------------------------
@ void mini_log_dcache_clean_range(void *addr, uint32_t size) —— 无栈
@ 纯寄存器实现 clean-by-address，只用 r0-r3、r12，不碰故障栈。
@ 仅用于带 D-cache 的核（Cortex-M7 等）：
@   从 CCSIDR 读 cache line 大小，对 [addr, addr+size) 逐行 DCCMVAC 写回。
@------------------------------------------------------------------
.type mini_log_dcache_clean_range, %function
.thumb_func
mini_log_dcache_clean_range:
    adds r3, r0, r1             @ r3 = end
    ldr r12, =0xE000ED84        @ SCB->CSSELR
    movs r1, #0
    str r1, [r12]               @ 选择 L1 D-cache
    dsb sy
    ldr r12, =0xE000ED80        @ SCB->CCSIDR
    ldr r2, [r12]
    ands r2, r2, #7
    adds r2, r2, #4             @ log2(cache line bytes)
    movs r1, #1
    lsls r1, r1, r2             @ r1 = cache line bytes
    subs r2, r1, #1             @ r2 = line mask
    bics r0, r0, r2             @ 起始地址向下对齐到 cache line
    ldr r12, =0xE000EF68        @ SCB->DCCMVAC: clean by MVA to PoC
.Ldcache_loop:
    str r0, [r12]
    adds r0, r0, r1
    cmp r0, r3
    blo .Ldcache_loop
    dsb sy
    bx lr

@------------------------------------------------------------------
@ 打印标签表: 固定 21 项, 顺序与 fault_log 一一对应
@ 每项已含 " = 0x", 打完标签直接跟 8 位十六进制值
@------------------------------------------------------------------
.align 2
fault_log_names:
    .word .Lname_r4
    .word .Lname_r5
    .word .Lname_r6
    .word .Lname_r7
    .word .Lname_r8
    .word .Lname_r9
    .word .Lname_r10
    .word .Lname_r11
    .word .Lname_exc_return
    .word .Lname_r0
    .word .Lname_r1
    .word .Lname_r2
    .word .Lname_r3
    .word .Lname_r12
    .word .Lname_lr
    .word .Lname_pc
    .word .Lname_xpsr
    .word .Lname_cfsr
    .word .Lname_hfsr
    .word .Lname_mmfar
    .word .Lname_bfar

.Lname_r4:         .asciz "R4         = 0x"
.Lname_r5:         .asciz "R5         = 0x"
.Lname_r6:         .asciz "R6         = 0x"
.Lname_r7:         .asciz "R7         = 0x"
.Lname_r8:         .asciz "R8         = 0x"
.Lname_r9:         .asciz "R9         = 0x"
.Lname_r10:        .asciz "R10        = 0x"
.Lname_r11:        .asciz "R11        = 0x"
.Lname_exc_return: .asciz "EXC_RETURN = 0x"
.Lname_r0:         .asciz "R0         = 0x"
.Lname_r1:         .asciz "R1         = 0x"
.Lname_r2:         .asciz "R2         = 0x"
.Lname_r3:         .asciz "R3         = 0x"
.Lname_r12:        .asciz "R12        = 0x"
.Lname_lr:         .asciz "LR         = 0x"
.Lname_pc:         .asciz "PC         = 0x"
.Lname_xpsr:       .asciz "xPSR       = 0x"
.Lname_cfsr:       .asciz "CFSR       = 0x"
.Lname_hfsr:       .asciz "HFSR       = 0x"
.Lname_mmfar:      .asciz "MMFAR      = 0x"
.Lname_bfar:       .asciz "BFAR       = 0x"
