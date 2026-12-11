/**
 * @file compiler_compat.h
 * @author H-000-H
 * @brief compiler compat 头文件
 * @note compiler_compat — 编译器兼容性抽象层
 * @note 统一 GCC/Clang 的 __attribute__ 与内置函数差异, 功能受 Kconfig 开关控制
 * @note 提供 warn_unused_result、format、container_of、likely/unlikely、MINI_RAM_EXEC 等通用宏
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef COMPILER_COMPAT_H
#define COMPILER_COMPAT_H

#include "compiler_inline.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------- */
/* MINI_TYPEOF */
/* -------------------------------------------------------------------------- */

/**
 * @brief 获取表达式的类型
 * @param[in] expr 表达式
 */
#ifdef __cplusplus
#define MINI_TYPEOF(expr) decltype(expr)
#else
#define MINI_TYPEOF(expr) __typeof__(expr)
#endif

/* -------------------------------------------------------------------------- */
/* Kconfig 配置回退 */
/* -------------------------------------------------------------------------- */

#ifndef COMPAT_HAVE_KCONFIG
#define COMPAT_HAVE_KCONFIG 0
#if defined(__has_include)
#if __has_include("config.h")
/* IWYU pragma: keep — Kconfig 生成头 (cmake KCONFIG_GEN_DIR), 头里大量 CONFIG_* 宏被下方 COMAT_CFG_ENABLED / 单元隐式消费, clangd 在 IDE 阶段会误报 unused-includes。 */
#include "config.h" /* IWYU pragma: keep */
#undef COMPAT_HAVE_KCONFIG
#define COMPAT_HAVE_KCONFIG 1
#endif
#endif
#endif

/* -------------------------------------------------------------------------- */
/* 功能开关 */
/* -------------------------------------------------------------------------- */

/**
 * @brief 功能开关宏
 * @param[in] sym 功能开关名称 (不含 CONFIG_ 前缀)
 */
#define COMPAT_CFG_ENABLED(sym) ((!COMPAT_HAVE_KCONFIG) || defined(CONFIG_##sym))

/**
 * @brief GNU 扩展是否可用
 * @details 通过嵌套 #if 计算为字面量 0/1; 受 CONFIG_COMPILER_GNU_EXTENSIONS 控制
 */
#if (defined(__GNUC__) || defined(__clang__))
#if COMPAT_HAVE_KCONFIG
#ifdef CONFIG_COMPILER_GNU_EXTENSIONS
#define MINI_GNU_EXT_OK 1
#else
#define MINI_GNU_EXT_OK 0
#endif
#else
#define MINI_GNU_EXT_OK 1
#endif
#else
#define MINI_GNU_EXT_OK 0
#endif

/**
 * @brief warn_unused_result 属性是否可用
 * @details 通过嵌套 #if 计算为字面量 0/1; 受 CONFIG_COMPILER_WARN_UNUSED_RESULT 控制
 */
#if MINI_GNU_EXT_OK
#if COMPAT_HAVE_KCONFIG
#ifdef CONFIG_COMPILER_WARN_UNUSED_RESULT
#define MINI_WUR_ATTR_OK 1
#else
#define MINI_WUR_ATTR_OK 0
#endif
#else
#define MINI_WUR_ATTR_OK 1
#endif
#else
#define MINI_WUR_ATTR_OK 0
#endif

/* -------------------------------------------------------------------------- */
/* 基础属性 */
/* -------------------------------------------------------------------------- */

/**
 * @brief 对齐属性
 * @param[in] n 对齐字节数
 */
#define MINI_ALIGNED(n) __attribute__((aligned(n)))
/** @brief 弱符号属性 */
#define MINI_WEAK __attribute__((weak))
/** @brief 不返回函数属性 */
#define MINI_NO_RETURN __attribute__((noreturn))
/** @brief 打包属性 */
#define MINI_PACKED __attribute__((packed))
/** @brief 强制内联属性 */
#define MINI_ALWAYS_INLINE __attribute__((always_inline)) inline
/** @brief 禁止内联属性 */
#define MINI_NO_INLINE __attribute__((noinline))
/** @brief 展开调用链所有内联属性 */
#define MINI_FLATTEN __attribute__((flatten))
/** @brief 纯函数属性 */
#define MINI_PURE __attribute__((pure))
/** @brief 常量函数属性 */
#define MINI_CONST_FUNC __attribute__((const))
/** @brief 热路径函数属性 */
#define MINI_HOT __attribute__((hot))
/** @brief 冷路径函数属性 */
#define MINI_COLD __attribute__((cold))
/** @brief 使用属性 (防止链接器剔除) */
#define MINI_USED __attribute__((used))
/** @brief 未使用属性 (抑制警告) */
#define MINI_UNUSED __attribute__((unused))
/** @brief 未使用参数压制 (用于函数体内显式标记参数/局部变量未引用)
 * @note 必须为宏而非内联函数: 内联函数里的 (void) 只作用于函数自身的参数,
 *       无法抑制调用处变量的 unused 警告. */
#define MINI_UNUSED_PARAM(x) ((void)(x))
/** @brief 可能别名属性 */
#define MINI_MAY_ALIAS __attribute__((may_alias))

/* -------------------------------------------------------------------------- */
/* 扩展属性 */
/* -------------------------------------------------------------------------- */

/**
 * @brief 贯穿属性 (switch fallthrough)
 */
#if defined(__cplusplus) && __cplusplus >= 201703L
#define MINI_FALLTHROUGH [[fallthrough]]
#elif MINI_GNU_EXT_OK
#define MINI_FALLTHROUGH __attribute__((fallthrough))
#else
#define MINI_FALLTHROUGH ((void)0)
#endif

/**
 * @brief 静态断言
 * @param[in] cond 断言条件
 * @param[in] msg  断言消息
 */
#if defined(__cplusplus) && __cplusplus >= 201103L
#define MINI_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define MINI_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#else
#define MINI_STATIC_ASSERT(cond, msg) typedef char COMPAT_SA_##__LINE__[(cond) ? 1 : -1]
#endif

/**
 * @brief 编译期错误属性 (触发时直接编译失败)
 * @param[in] msg 编译期错误消息
 */
#if MINI_GNU_EXT_OK
#define MINI_COMPILE_ERROR(msg) __attribute__((error(msg)))
#else
#define MINI_COMPILE_ERROR(msg)
#endif

/* -------------------------------------------------------------------------- */
/* 编译器内建函数 */
/* -------------------------------------------------------------------------- */

#include "status.h"

/**
 * @brief 触发 CPU 陷阱, 用于不可恢复错误
 */
MINI_STATIC_INLINE MINI_NO_RETURN void mini_trap(void)
{
	__builtin_trap();
}

/**
 * @brief 计算 x 的末尾零位 (count trailing zeros)
 * @param[in] x 32 位无符号整数
 * @return 末尾零位个数; x 为 0 时返回 32
 */
#if defined(__CORTEX_M0) || defined(__CORTEX_M0PLUS)
MINI_STATIC_INLINE uint32_t mini_ctz(uint32_t x) /*二分查找*/
{
	if (x == 0)
		return 32; // 0无定义，自定义返回32做异常标记
	uint8_t	 count = 0;
	uint32_t shift;
	for (shift = 16; shift; shift >>= 1) {
		if ((x & ((1U << shift) - 1U)) == 0) {
			count += shift;
			x >>= shift;
		}
	}
	return count;
}
#else
MINI_STATIC_INLINE uint32_t mini_ctz(uint32_t x)
{
	if (x == 0U)
		return 32U;
	return (uint32_t)__builtin_ctz(x);
}
#endif
/**
 * @brief 计算 x 的前导零位 (count leading zeros)
 * @param[in] x 32 位无符号整数
 * @return 前导零位个数; x 为 0 时返回 32
 */

#if defined(__CORTEX_M0) || defined(__CORTEX_M0PLUS)
MINI_STATIC_INLINE MINI_CONST_FUNC uint32_t mini_clz(uint32_t x)
{
	uint32_t count = 31;
	if (x == 0)
		return 32;

	for (uint32_t shift = 16; shift; shift >>= 1) {
		uint32_t val = x >> shift;
		if (val) {
			x = val;
			count -= shift;
		}
	}
	return count;
}
#else
MINI_STATIC_INLINE MINI_CONST_FUNC uint32_t mini_clz(uint32_t x)
{
	if (x == 0U)
		return 32U;
	return (uint32_t)__builtin_clz(x);
}
#endif
/**
 * @brief 计算 x 的置位个数 (population count)
 * @param[in] x 32 位无符号整数
 * @return 置位个数
 */
MINI_STATIC_INLINE MINI_CONST_FUNC uint32_t mini_popcount(uint32_t x)
{
	return (uint32_t)__builtin_popcount(x);
}

/**
 * @brief 返回最低置位的位号 (find first set)
 * @param[in] x 32 位无符号整数
 * @return 最低置位位号 (1-based); x 为 0 时返回 0
 */
MINI_STATIC_INLINE MINI_CONST_FUNC uint32_t mini_ffs(uint32_t x)
{
	return (uint32_t)__builtin_ffs(x);
}

/**
 * @brief 预取内存到缓存
 * @param[in] addr     目标地址
 * @param[in] rw       0=读, 1=写
 * @param[in] locality 时间局部性 0~3
 */
#define MINI_PREFETCH(addr, rw, locality) __builtin_prefetch((addr), (rw), (locality))

/**
 * @brief 假设指针对齐
 * @param[in] ptr 指针
 * @param[in] n   对齐字节数
 */
#if MINI_GNU_EXT_OK
#define MINI_ASSUME_ALIGNED(ptr, n) __builtin_assume_aligned((ptr), (n))
#else
#define MINI_ASSUME_ALIGNED(ptr, n) (ptr)
#endif

/**
 * @brief 编译期判断表达式是否为常量 (用于优化分支选择)
 * @param[in] expr 待判断表达式
 */
#define MINI_CONSTANT_P(expr) __builtin_constant_p(expr)

/* -------------------------------------------------------------------------- */
/* 设备魔法槽 */
/* -------------------------------------------------------------------------- */

/**
 * @brief 注册一个设备魔法槽
 * @param[in] name 注册名/ASCII 魔数来源 (生成 MINI_IOTCAL_MAGIC_<name>)
 * @param[in] group 组内号 (进魔数低字节)
 * @note 具体数值由 tools/gen_magic_defs.py 扫描注册后经 CMake -D 注入;
 *       这里仅用 ## 拼出宏名, 供 clangd/编译器识别。
 */
#define MINI_MAGIC_REGISTER(name, ...) MINI_IOTCAL_MAGIC_##name

/* -------------------------------------------------------------------------- */
/* warn_unused_result / nodiscard */
/* -------------------------------------------------------------------------- */

/**
 * @brief warn_unused_result 属性
 * @details GCC/Clang 下标注函数返回值不可忽略
 */
#if MINI_WUR_ATTR_OK
#define MINI_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define MINI_WARN_UNUSED_RESULT
#endif

/**
 * @brief nodiscard 属性
 * @details C++17 [[nodiscard]] / C 下退化为 MINI_WARN_UNUSED_RESULT
 */
#if defined(__cplusplus) && __cplusplus >= 201703L
#define MINI_NODISCARD [[nodiscard]]
#elif MINI_WUR_ATTR_OK
#define MINI_NODISCARD MINI_WARN_UNUSED_RESULT
#else
#define MINI_NODISCARD
#endif

/* -------------------------------------------------------------------------- */
/* 返回值显式丢弃 */
/* -------------------------------------------------------------------------- */

/**
 * @brief 显式丢弃 warn_unused_result 标注函数的返回值
 * @param[in] expr 表达式
 * @details GCC 14+ 下 (void)expr 对 warn_unused_result 无效, 须用此宏
 */
#if MINI_WUR_ATTR_OK
#define MINI_IGNORE_RESULT(expr)                                                 \
	do {                                                                     \
		MINI_TYPEOF(expr) _compat_ign_ __attribute__((unused)) = (expr); \
	} while (0)
#else
#define MINI_IGNORE_RESULT(expr) ((void)(expr))
#endif

/* -------------------------------------------------------------------------- */
/* printf format 属性 */
/* -------------------------------------------------------------------------- */

/**
 * @brief format 属性, 用 __printf__ 保证跨编译器属性标识符一致
 * @param[in] fmt_arg   格式化字符串参数序号 (从 1 起)
 * @param[in] first_var 第一个可变参数序号
 */
#if defined(__GNUC__)
#define MINI_FMT_PRINTF(fmt_arg, first_var) \
	__attribute__((format(__printf__, (fmt_arg), (first_var))))
#else
#define MINI_FMT_PRINTF(fmt_arg, first_var)
#endif

/* -------------------------------------------------------------------------- */
/* container_of */
/* -------------------------------------------------------------------------- */

/**
 * @brief Linux 风格 container_of — 从成员指针反推结构体指针
 * @param[in] ptr    成员指针
 * @param[in] type   结构体类型
 * @param[in] member 成员名
 * @note 三参用法 C / C++ 完全一致; C++ 分支把 ptr 类型钉死在 member 的声明类型上,
 *       传错指针类型直接编译报错, C 分支则是静默强转.
 * @note C++ 分支借助 offsetof 求偏移, 要求 type 为标准布局类型
 */
#if defined(__cplusplus) && __cplusplus >= 201103L

/**
 * @brief container_of 的 C++ 实现 (非 const 成员指针)
 * @param[in] ptr    成员指针
 * @param[in] offset 成员相对结构体首地址的字节偏移
 * @return 反推得到的外层指针
 */
template <typename Type, typename Member>
MINI_STATIC_INLINE Type *mini_container_of_impl(Member *ptr, size_t offset)
{
	return reinterpret_cast<Type *>(reinterpret_cast<char *>(ptr) - offset);
}

/**
 * @brief container_of 的 C++ 实现 (const 成员指针)
 * @param[in] ptr    成员指针
 * @param[in] offset 成员相对结构体首地址的字节偏移
 * @return 反推得到的外层常量指针
 */
template <typename Type, typename Member>
MINI_STATIC_INLINE const Type *mini_container_of_impl(const Member *ptr, size_t offset)
{
	return reinterpret_cast<const Type *>(reinterpret_cast<const char *>(ptr) - offset);
}

#undef container_of
#define container_of(ptr, type, member)                                 \
	mini_container_of_impl<type, MINI_TYPEOF(((type *)0)->member)>( \
		(ptr), (size_t)offsetof(type, member))

#elif MINI_GNU_EXT_OK
#undef container_of
#define container_of(ptr, type, member)                                      \
	({                                                                   \
		const MINI_TYPEOF(((type *)0)->member) *__mptr = (ptr);      \
		(type *)((char *)__mptr - __builtin_offsetof(type, member)); \
	})
#else
#ifndef container_of
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#endif
#endif

/* -------------------------------------------------------------------------- */
/* likely / unlikely / unreachable */
/* -------------------------------------------------------------------------- */

#if MINI_GNU_EXT_OK

#undef unlikely
#undef likely
#undef unreachable

/**
 * @brief 分支预测: 条件很可能为真
 * @param[in] x 表达式
 */
#define likely(x) __builtin_expect(!!(x), 1)

/**
 * @brief 分支预测: 条件很可能为假
 * @param[in] x 表达式
 */
#define unlikely(x) __builtin_expect(!!(x), 0)

/**
 * @brief 标记不可达分支
 */
#define MINI_UNREACHABLE() __builtin_unreachable()

/* -------------------------------------------------------------------------- */
/* mini_pre_execution 启动优先级 */
/* constructor 实际优先级 = 基数 + 100; 数值越小越先执行。 */
/* 依赖链: 总线/后端资源池(150) → 信号量/队列/事件组池(151/152/153) → 驱动池(160) → 调度器(161) → */
/* 中断下半部池(170)。 */
/* -------------------------------------------------------------------------- */
#define MINI_PRE_EXEC_PRIO_RES_POOL 150	   /* 总线池 / VFS 私有池 / 后端互斥锁池 */
#define MINI_PRE_EXEC_PRIO_SEM_POOL 151	   /* 后端信号量池 / DAC 私有池 */
#define MINI_PRE_EXEC_PRIO_QUEUE_POOL 152  /* 队列池 */
#define MINI_PRE_EXEC_PRIO_DRIVER_POOL 160 /* 驱动静态池 / VFS client 池 / 协调式调度器 */
#define MINI_PRE_EXEC_PRIO_SCHEDULER 161   /* 抢占式调度器早期初始化 */
#define MINI_PRE_EXEC_PRIO_IRQ_BOTTOM 170  /* 中断下半部池 */

/**
 * @brief 静态池在 main 之前自动执行
 * @param[in] x 优先级基数 (建议用 MINI_PRE_EXEC_PRIO_* 常量) — mini_pre_execution(150) 实际为
 * constructor(250)
 * @details 高级用法: 用于 mini_pre_execution 启动钩子
 */
#define mini_pre_execution(x) __attribute__((constructor((x) + 100)))

#ifdef AUTO_FREE_PTR
/**
 * @brief cleanup 回调: 自动释放堆指针
 * @param[in] ptr cleanup 传入的指针地址
 */
MINI_STATIC_INLINE void auto_free_ptr(void *ptr)
{
	void **real_ptr = (void **)ptr;
	if (*real_ptr != NULL) {
		free(*real_ptr);
		*real_ptr = NULL;
	}
}
/** @brief 作用域结束自动 free 的属性 */
#define MINI_AUTO_FREE __attribute__((cleanup(auto_free_ptr)))
#endif
#endif

/* -------------------------------------------------------------------------- */
/* RAM 执行段 */
/* -------------------------------------------------------------------------- */

/**
 * @brief 将函数置于 RAM 执行段
 * @details 解决 Flash Cache Miss 导致的延迟抖动
 */
#define MINI_RAM_EXEC __attribute__((section(".ram_code")))

/* -------------------------------------------------------------------------- */
/* 低功耗等待 */
/* -------------------------------------------------------------------------- */

/**
 * @brief 进入低功耗等待 (Wait For Interrupt)
 * @note  平台无关的 WFI 封装: Cortex-M 用 __WFI, RISCV 用 wfi;
 *        调用方需保证随后确有中断到达, 否则 CPU 睡死.
 */
#if defined(__CORTEX_M0) || defined(__CORTEX_M0PLUS) || defined(__CORTEX_M3) || \
	defined(__CORTEX_M4) || defined(__CORTEX_M4F) || defined(__CORTEX_M7)
#define MINI_WFI() __WFI()
#elif defined(__riscv)
#define MINI_WFI() __asm__ volatile("wfi")
#else
#define MINI_WFI() ((void)0)
#endif

/* -------------------------------------------------------------------------- */
/* 内存操作封装 */
/* -------------------------------------------------------------------------- */

/**
 * @brief 内存设置 (带空指针检查)
 * @param[in] dest 目标内存地址
 * @param[in] src  填充字节值
 * @param[in] size 内存大小
 * @return MINI_OK 成功, MINI_ERR_INVAL 参数无效
 */
MINI_STATIC_INLINE mt_err_t mini_mem_set(void *dest, int src, size_t size)
{
	if (dest == NULL)
		return MINI_ERR_INVAL;
	if (size > 0) {
#if defined(__GNUC__) || defined(__clang__)
		__builtin_memset(dest, src, size);
#else
		memset(dest, src, size);
#endif
	}
	return MINI_OK;
}

/**
 * @brief 内存复制 (带空指针检查)
 * @param[in] dest 目标内存地址
 * @param[in] src  源内存地址
 * @param[in] size 内存大小
 * @return MINI_OK 成功, MINI_ERR_INVAL 参数无效
 */
MINI_STATIC_INLINE mt_err_t mini_mem_copy(void *dest, const void *src, size_t size)
{
	if (dest == NULL || src == NULL)
		return MINI_ERR_INVAL;
	if (size > 0) {
#if defined(__GNUC__) || defined(__clang__)
		__builtin_memcpy(dest, src, size);
#else
		memcpy(dest, src, size);
#endif
	}
	return MINI_OK;
}

/**
 * @brief 内存移动 (带空指针检查, 支持重叠区域)
 * @param[in] dest 目标内存地址
 * @param[in] src  源内存地址
 * @param[in] size 内存大小
 * @return MINI_OK 成功, MINI_ERR_INVAL 参数无效
 */
MINI_STATIC_INLINE mt_err_t mini_mem_move(void *dest, const void *src, size_t size)
{
	if (dest == NULL || src == NULL)
		return MINI_ERR_INVAL;
	if (size > 0) {
#if defined(__GNUC__) || defined(__clang__)
		__builtin_memmove(dest, src, size);
#else
		memmove(dest, src, size);
#endif
	}
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* MMIO 寄存器访问 */
/* -------------------------------------------------------------------------- */

/**
 * @defgroup compat_reg MMIO 寄存器访问
 * @brief 内存映射寄存器 (MMIO) 读写, 全部 static inline, 编译期零开销
 *
 * 设计说明:
 * - 寄存器是独立内存映射地址, 单次 volatile 读/写在 C 语义上已不可分割,
 * - 地址参数统一用 uintptr_t, 平台可直接传裸地址常量或符号地址.
 * @{
 */

/**
 * @brief 按基地址 + 偏移取 32 位寄存器指针
 * @param[in] base 外设基地址
 * @param[in] off  寄存器偏移 (字节)
 * @return 指向该寄存器的 volatile 指针
 * @note 只做地址计算, 不发起访问; 适合位域读改写等需要指针的场景.
 */
MINI_STATIC_INLINE volatile uint32_t *mini_reg_at(uintptr_t base, uint32_t off)
{
	return (volatile uint32_t *)(base + off);
}

/** @brief 读 32 位寄存器 */
MINI_STATIC_INLINE uint32_t mini_reg_read32(uintptr_t addr)
{
	return *(volatile uint32_t *)addr;
}

/** @brief 写 32 位寄存器 */
MINI_STATIC_INLINE void mini_reg_write32(uintptr_t addr, uint32_t val)
{
	*(volatile uint32_t *)addr = val;
}

/**
 * @brief 读 64 位寄存器
 * @note 在 32 位 MCU 上 64 位访问由两次 32 位总线事务组成, 非原子;
 *       如需原子读请用两个 mini_reg_read32 并在临界区内组合.
 */
MINI_STATIC_INLINE uint64_t mini_reg_read64(uintptr_t addr)
{
	return *(volatile uint64_t *)addr;
}

/**
 * @brief 写 64 位寄存器
 * @note 在 32 位 MCU 上 64 位访问由两次 32 位总线事务组成, 非原子;
 *       如需原子写请用两个 mini_reg_write32 并在临界区内组合.
 */
MINI_STATIC_INLINE void mini_reg_write64(uintptr_t addr, uint64_t val)
{
	*(volatile uint64_t *)addr = val;
}

/** @brief 读 16 位寄存器 */
MINI_STATIC_INLINE uint16_t mini_reg_read16(uintptr_t addr)
{
	return *(volatile uint16_t *)addr;
}

/** @brief 写 16 位寄存器 */
MINI_STATIC_INLINE void mini_reg_write16(uintptr_t addr, uint16_t val)
{
	*(volatile uint16_t *)addr = val;
}

/** @brief 读 8 位寄存器 */
MINI_STATIC_INLINE uint8_t mini_reg_read8(uintptr_t addr)
{
	return *(volatile uint8_t *)addr;
}

/** @brief 写 8 位寄存器 */
MINI_STATIC_INLINE void mini_reg_write8(uintptr_t addr, uint8_t val)
{
	*(volatile uint8_t *)addr = val;
}

/**
 * @brief 读-改-写 32 位寄存器 (非原子)
 * @param[in] addr       寄存器地址
 * @param[in] clear_mask 先清零的位掩码 (1 = 清零)
 * @param[in] set_mask   再置位的位掩码 (1 = 置位)
 * @note 同一地址并发 RMW 需要调用方保护临界区 (关中断 / spinlock);
 *       需要原子 RMW 时改用 MINI_ATOMIC_*.
 */
MINI_STATIC_INLINE void mini_reg_modify32(uintptr_t addr, uint32_t clear_mask, uint32_t set_mask)
{
	uint32_t reg_value = mini_reg_read32(addr);
	reg_value	   = (reg_value & ~clear_mask) | set_mask;
	mini_reg_write32(addr, reg_value);
}

/* -------------------------------------------------------------------------- */
/* Bit 操作 */
/* -------------------------------------------------------------------------- */

/**
 * @brief 生成位掩码: MINI_BIT(n) = 1U << n
 * @param[in] n 位序号 (0..31)
 * @return (1U << n)
 * @note 宏 + __typeof__ 编译期类型检查:
 *       - GCC/Clang (C): 用 __builtin_types_compatible_p 断言 n 为整数类型,
 *         类型不符时结果为 void 表达式, 用于值上下文即编译失败;
 *       - 同时保留编译期常量能力 (类型正确时结果是常量表达式,
 *         可用于数组维度 / case 标签);
 *       - C++ / 其他编译器: 退化为普通宏 (C++ 强类型本身有保护).
 */
#if defined(__cplusplus)
#define MINI_BIT(n) (1UL << (n))
#elif defined(__GNUC__) || defined(__clang__)
#define MINI_BIT(n)                                                                    \
	__builtin_choose_expr(                                                         \
		__builtin_types_compatible_p(MINI_TYPEOF(n), unsigned int) ||          \
			__builtin_types_compatible_p(MINI_TYPEOF(n), int) ||           \
			__builtin_types_compatible_p(MINI_TYPEOF(n), unsigned long) || \
			__builtin_types_compatible_p(MINI_TYPEOF(n), long),            \
		(1UL << (n)), ((void)0)) /* 非整数类型: 结果 void, 用于值上下文即编译错误 */
#else
#define MINI_BIT(n) (1UL << (n))
#endif

/**
 * @brief 置位寄存器中的若干位 (read-modify-write, 非原子)
 * @param[in] addr 寄存器地址
 * @param[in] mask 置位掩码 (1 = 置位, 等价 reg |= mask)
 * @note 等价于 `reg |= mask`; 并发 RMW 需调用方保护临界区
 */
MINI_STATIC_INLINE void mini_reg_set_bits(uintptr_t addr, uint32_t mask)
{
	mini_reg_modify32(addr, 0U, mask);
}

/**
 * @brief 清位寄存器中的若干位 (read-modify-write, 非原子)
 * @param[in] addr 寄存器地址
 * @param[in] mask 清位掩码 (1 = 清零, 等价 reg &= ~mask)
 * @note 等价于 `reg &= ~mask`; 并发 RMW 需调用方保护临界区
 */
MINI_STATIC_INLINE void mini_reg_clr_bits(uintptr_t addr, uint32_t mask)
{
	mini_reg_modify32(addr, mask, 0U);
}

/**
 * @brief 翻转寄存器中的若干位 (read-modify-write, 非原子)
 * @param[in] addr 寄存器地址
 * @param[in] mask 翻转掩码 (1 = 取反, 等价 reg ^= mask)
 * @note 等价于 `reg ^= mask`; 并发 RMW 需调用方保护临界区
 */
MINI_STATIC_INLINE void mini_reg_toggle_bits(uintptr_t addr, uint32_t mask)
{
	uint32_t reg_value = mini_reg_read32(addr);
	reg_value ^= mask;
	mini_reg_write32(addr, reg_value);
}

/**
 * @brief 置位寄存器中的单个位
 * @param[in] addr 寄存器地址
 * @param[in] n    位序号 (0..31)
 */
MINI_STATIC_INLINE void mini_reg_set_bit(uintptr_t addr, uint32_t n)
{
	mini_reg_set_bits(addr, MINI_BIT(n));
}

/**
 * @brief 清位寄存器中的单个位
 * @param[in] addr 寄存器地址
 * @param[in] n    位序号 (0..31)
 */
MINI_STATIC_INLINE void mini_reg_clr_bit(uintptr_t addr, uint32_t n)
{
	mini_reg_clr_bits(addr, MINI_BIT(n));
}

/**
 * @brief 翻转寄存器中的单个位
 * @param[in] addr 寄存器地址
 * @param[in] n    位序号 (0..31)
 */
MINI_STATIC_INLINE void mini_reg_toggle_bit(uintptr_t addr, uint32_t n)
{
	mini_reg_toggle_bits(addr, MINI_BIT(n));
}

/**
 * @brief 读取寄存器中若干位 (掩码提取, 不右移)
 * @param[in] addr 寄存器地址
 * @param[in] mask 要提取的位掩码
 * @return reg & mask
 */
MINI_STATIC_INLINE uint32_t mini_reg_get_bits(uintptr_t addr, uint32_t mask)
{
	return mini_reg_read32(addr) & mask;
}

/**
 * @brief 提取寄存器字段并右移对齐到 0 位
 * @param[in] addr  寄存器地址
 * @param[in] mask  字段掩码 (如 0x0F00)
 * @param[in] shift 字段低位偏移 (如 8)
 * @return (reg & mask) >> shift
 */
MINI_STATIC_INLINE uint32_t mini_reg_field_get(uintptr_t addr, uint32_t mask, uint32_t shift)
{
	return (mini_reg_read32(addr) & mask) >> shift;
}

/**
 * @brief 更新寄存器字段 (读-改-写, 非原子)
 * @param[in] addr  寄存器地址
 * @param[in] mask  字段掩码 (如 0x0F00)
 * @param[in] shift 字段低位偏移 (如 8)
 * @param[in] val   字段新值 (未预移位, 函数内自动左移)
 * @note 等价于 reg = (reg & ~mask) | ((val << shift) & mask); 并发 RMW 需临界区
 */
MINI_STATIC_INLINE void mini_reg_field_set(uintptr_t addr, uint32_t mask, uint32_t shift,
					   uint32_t val)
{
	mini_reg_modify32(addr, mask, (val << shift) & mask);
}

/** @} */

/* -------------------------------------------------------------------------- */
/* 原子操作自适应层 */
/* -------------------------------------------------------------------------- */

#if defined(__cplusplus)

/**
 * @defgroup compat_atomic_cpp C++ 原子操作
 * @brief 原子语义由标准库 <atomic> 提供; 类型保持普通标量, 与 C 布局一致,
 *        共享结构体仍可拷贝/移动 (避免 std::atomic 成员删除拷贝赋值)
 * @{
 */

#include <atomic>

#define MINI_ATOMIC_INT int
#define MINI_ATOMIC_UINT uint32_t
#define MINI_ATOMIC_UINT8 uint8_t
#define MINI_ATOMIC_UINT16 uint16_t
#define MINI_ATOMIC_UINT32 uint32_t
#define MINI_ATOMIC_BOOL bool
#define MINI_ATOMIC_INIT(val) (val)

#define MINI_RELAXED std::memory_order_relaxed
#define MINI_ACQUIRE std::memory_order_acquire
#define MINI_RELEASE std::memory_order_release
#define MINI_ACQ_REL std::memory_order_acq_rel
#define MINI_SEQ_CST std::memory_order_seq_cst

/* 普通对象 → std::atomic 视图 (与 C++20 std::atomic_ref 同语义) */
template <typename T>
inline std::atomic<T> *mini_atomic_cast(T *p)
{
	return reinterpret_cast<std::atomic<T> *>(p);
}

template <typename T>
inline const std::atomic<T> *mini_atomic_cast(const T *p)
{
	return reinterpret_cast<const std::atomic<T> *>(p);
}

#define MINI_ATOMIC_GENERIC_STORE(p, v, m) \
	std::atomic_store_explicit(mini_atomic_cast(p), (v), (m))
#define MINI_ATOMIC_GENERIC_LOAD(p, m) \
	std::atomic_load_explicit(mini_atomic_cast(p), (m))
#define MINI_ATOMIC_GENERIC_ADD_FETCH(p, v, m) \
	(std::atomic_fetch_add_explicit(mini_atomic_cast(p), (v), (m)) + (v))
#define MINI_ATOMIC_GENERIC_SUB_FETCH(p, v, m) \
	(std::atomic_fetch_sub_explicit(mini_atomic_cast(p), (v), (m)) - (v))
#define MINI_ATOMIC_GENERIC_FETCH_ADD(p, v, m) \
	std::atomic_fetch_add_explicit(mini_atomic_cast(p), (v), (m))
#define MINI_ATOMIC_GENERIC_FETCH_SUB(p, v, m) \
	std::atomic_fetch_sub_explicit(mini_atomic_cast(p), (v), (m))
#define MINI_ATOMIC_GENERIC_FETCH_OR(p, v, m) \
	std::atomic_fetch_or_explicit(mini_atomic_cast(p), (v), (m))
#define MINI_ATOMIC_GENERIC_FETCH_AND(p, v, m) \
	std::atomic_fetch_and_explicit(mini_atomic_cast(p), (v), (m))
#define MINI_ATOMIC_GENERIC_CAS(p, e, d, ms, mf) \
	std::atomic_compare_exchange_strong_explicit(mini_atomic_cast(p), (e), (d), (ms), (mf))
#define MINI_ATOMIC_GENERIC_EXCHANGE(p, v, m) \
	std::atomic_exchange_explicit(mini_atomic_cast(p), (v), (m))

#define MINI_ATOMIC_RUNTIME_INIT(p, val) MINI_ATOMIC_GENERIC_STORE((p), (val), MINI_RELAXED)

/** @} */

#elif defined(__GNUC__) || defined(__clang__)

/**
 * @defgroup compat_atomic_gcc C (GCC / Clang) 原子操作
 * @brief 嵌入式 C 没有可靠的完整原子库, 这里用内联函数 + 类型选择自实现:
 *        窄类型 (1/2 字节) 与宽类型 (4 字节/指针) 按平台能力分别走
 *        关中断软原子 / __atomic 内建 / 老 GCC 的 __sync
 * @{
 */

/* 内建原子能力: __atomic_* 自 GCC 4.7 起提供; 更老的 GCC (4.1+) 只有 __sync_*。
 * 可用 -DMINI_ATOMIC_HAS_BUILTINS=0 强制验证该分支。 */
#ifndef MINI_ATOMIC_HAS_BUILTINS
#if defined(__clang__)
#define MINI_ATOMIC_HAS_BUILTINS 1
#elif defined(__GNUC__)
#define MINI_ATOMIC_HAS_BUILTINS ((__GNUC__ * 100 + __GNUC_MINOR__) >= 407)
#else
#define MINI_ATOMIC_HAS_BUILTINS 0
#endif
#endif

#define MINI_ATOMIC_INT int
#define MINI_ATOMIC_UINT uint32_t
#define MINI_ATOMIC_UINT16 uint16_t
#define MINI_ATOMIC_UINT8 uint8_t
#define MINI_ATOMIC_UINT32 uint32_t
#define MINI_ATOMIC_BOOL bool
#define MINI_ATOMIC_INIT(val)                                           \
	(val) /* 声明期初值: MINI_ATOMIC_INT x = MINI_ATOMIC_INIT(0); \
	       */

#if MINI_ATOMIC_HAS_BUILTINS
#define MINI_RELAXED __ATOMIC_RELAXED
#define MINI_ACQUIRE __ATOMIC_ACQUIRE
#define MINI_RELEASE __ATOMIC_RELEASE
#define MINI_ACQ_REL __ATOMIC_ACQ_REL
#define MINI_SEQ_CST __ATOMIC_SEQ_CST
#else
/* 老 GCC (<4.7) 无 __ATOMIC_*; __sync 实现本身带全屏障, 这里只需占位值 */
#define MINI_RELAXED 0
#define MINI_ACQUIRE 1
#define MINI_RELEASE 2
#define MINI_ACQ_REL 3
#define MINI_SEQ_CST 4
#endif

/*
 * 宽度能力判定:
 *   - ARMv6 及以下 (Cortex-M0/M0+): 有 32 位 LDREX/STREX, 但无字节 CAS
 *     → 窄类型 (1/2 字节) 走关中断软原子, 宽类型走硬件原子
 *   - RISC-V 无 A 扩展: 完全没有原子指令 → 所有宽度走软原子
 *   - 其余 (ARMv7+ M3/M4/M7、RISC-V 带 A、x86): 全部走硬件原子
 * 可用 -DMINI_ATOMIC_SOFT_NARROW=… / -DMINI_ATOMIC_SOFT_WORD=… 强制覆盖验证。
 */
#ifndef MINI_ATOMIC_SOFT_NARROW
#if (defined(__arm__) || defined(__thumb__)) && defined(__ARM_ARCH) && (__ARM_ARCH < 7)
#define MINI_ATOMIC_SOFT_NARROW 1
#elif defined(__riscv) && !defined(__riscv_a)
#define MINI_ATOMIC_SOFT_NARROW 1
#else
#define MINI_ATOMIC_SOFT_NARROW 0
#endif
#endif

#ifndef MINI_ATOMIC_SOFT_WORD
#if defined(__riscv) && !defined(__riscv_a)
#define MINI_ATOMIC_SOFT_WORD 1
#else
#define MINI_ATOMIC_SOFT_WORD 0
#endif
#endif

#define MINI_ATOMIC_IRQ_SOFT_ATOMIC (MINI_ATOMIC_SOFT_NARROW || MINI_ATOMIC_SOFT_WORD)

#if MINI_ATOMIC_IRQ_SOFT_ATOMIC

/* 软件原子: PRIMASK (ARM) / mstatus.MIE (RISC-V M 模式) 关中断临界区 */
#if defined(__riscv)
#define MINI_ATOMIC_IRQ_SAVE()                           \
	__extension__({                                  \
		unsigned long _mini_at_ms;               \
		__asm__ volatile("csrrc %0, mstatus, %1" \
				 : "=r"(_mini_at_ms)     \
				 : "rK"(0x8)             \
				 : "memory");            \
		_mini_at_ms;                             \
	})
#define MINI_ATOMIC_IRQ_RESTORE(x) __asm__ volatile("csrw mstatus, %0" ::"r"(x) : "memory")
#else
#define MINI_ATOMIC_IRQ_SAVE()                                                              \
	__extension__({                                                                     \
		unsigned long _mini_at_pm;                                                  \
		__asm__ volatile("mrs %0, primask\ncpsid i" : "=r"(_mini_at_pm)::"memory"); \
		_mini_at_pm;                                                                \
	})
#define MINI_ATOMIC_IRQ_RESTORE(x) __asm__ volatile("msr primask, %0" ::"r"(x) : "memory")
#endif

#define MINI_ATOMIC_SOFT_STORE(p, v, m) (*(p) = (v))
#define MINI_ATOMIC_SOFT_LOAD(p, m) (*(p))

#define MINI_ATOMIC_SOFT_ADD_FETCH(p, v, m)                                     \
	__extension__({                                                         \
		uint32_t	 _mini_at_pm  = MINI_ATOMIC_IRQ_SAVE();         \
		__typeof__(*(p)) _mini_at_new = (__typeof__(*(p)))(*(p) + (v)); \
		*(p)			      = _mini_at_new;                   \
		MINI_ATOMIC_IRQ_RESTORE(_mini_at_pm);                           \
		_mini_at_new;                                                   \
	})

#define MINI_ATOMIC_SOFT_SUB_FETCH(p, v, m)                                     \
	__extension__({                                                         \
		uint32_t	 _mini_at_pm  = MINI_ATOMIC_IRQ_SAVE();         \
		__typeof__(*(p)) _mini_at_new = (__typeof__(*(p)))(*(p) - (v)); \
		*(p)			      = _mini_at_new;                   \
		MINI_ATOMIC_IRQ_RESTORE(_mini_at_pm);                           \
		_mini_at_new;                                                   \
	})

#define MINI_ATOMIC_SOFT_FETCH_ADD(p, v, m)                                             \
	__extension__({                                                                 \
		uint32_t	 _mini_at_pm  = MINI_ATOMIC_IRQ_SAVE();                 \
		__typeof__(*(p)) _mini_at_old = *(p);                                   \
		*(p)			      = (__typeof__(*(p)))(_mini_at_old + (v)); \
		MINI_ATOMIC_IRQ_RESTORE(_mini_at_pm);                                   \
		_mini_at_old;                                                           \
	})

#define MINI_ATOMIC_SOFT_FETCH_SUB(p, v, m)                                             \
	__extension__({                                                                 \
		uint32_t	 _mini_at_pm  = MINI_ATOMIC_IRQ_SAVE();                 \
		__typeof__(*(p)) _mini_at_old = *(p);                                   \
		*(p)			      = (__typeof__(*(p)))(_mini_at_old - (v)); \
		MINI_ATOMIC_IRQ_RESTORE(_mini_at_pm);                                   \
		_mini_at_old;                                                           \
	})

#define MINI_ATOMIC_SOFT_CAS(p, e, d, ms, mf)                                \
	__extension__({                                                      \
		uint32_t	 _mini_at_pm  = MINI_ATOMIC_IRQ_SAVE();  \
		__typeof__(*(p)) _mini_at_cur = *(p);                    \
		bool		 _mini_at_ok  = (_mini_at_cur == *(e)); \
		if (_mini_at_ok) {                                       \
			*(p) = (__typeof__(*(p)))(d);                    \
		} else {                                                 \
			*(e) = _mini_at_cur;                             \
		}                                                        \
		MINI_ATOMIC_IRQ_RESTORE(_mini_at_pm);                    \
		_mini_at_ok;                                             \
	})

#define MINI_ATOMIC_SOFT_EXCHANGE(p, v, m)                                \
	__extension__({                                                   \
		uint32_t	 _mini_at_pm  = MINI_ATOMIC_IRQ_SAVE();   \
		__typeof__(*(p)) _mini_at_old = *(p);                     \
		*(p)			      = (__typeof__(*(p)))(v);  \
		MINI_ATOMIC_IRQ_RESTORE(_mini_at_pm);                     \
		_mini_at_old;                                             \
	})

#define MINI_ATOMIC_SOFT_FETCH_OR(p, v, m)                                \
	__extension__({                                                   \
		uint32_t	 _mini_at_pm  = MINI_ATOMIC_IRQ_SAVE();   \
		__typeof__(*(p)) _mini_at_old = *(p);                     \
		*(p) |= (__typeof__(*(p)))(v);                            \
		MINI_ATOMIC_IRQ_RESTORE(_mini_at_pm);                     \
		_mini_at_old;                                             \
	})

#define MINI_ATOMIC_SOFT_FETCH_AND(p, v, m)                               \
	__extension__({                                                   \
		uint32_t	 _mini_at_pm  = MINI_ATOMIC_IRQ_SAVE();   \
		__typeof__(*(p)) _mini_at_old = *(p);                     \
		*(p) &= (__typeof__(*(p)))(v);                            \
		MINI_ATOMIC_IRQ_RESTORE(_mini_at_pm);                     \
		_mini_at_old;                                             \
	})

#endif /* MINI_ATOMIC_IRQ_SOFT_ATOMIC */

/* 硬件原子实现: 新 GCC/Clang 走 __atomic, 老 GCC 走 __sync (全屏障) */
#if MINI_ATOMIC_HAS_BUILTINS

#define MINI_ATOMIC_HW_STORE(p, v, m) __atomic_store_n((p), (v), (m))
#define MINI_ATOMIC_HW_LOAD(p, m) __atomic_load_n((p), (m))
#define MINI_ATOMIC_HW_ADD_FETCH(p, v, m) __atomic_add_fetch((p), (v), (m))
#define MINI_ATOMIC_HW_SUB_FETCH(p, v, m) __atomic_sub_fetch((p), (v), (m))
#define MINI_ATOMIC_HW_FETCH_ADD(p, v, m) __atomic_fetch_add((p), (v), (m))
#define MINI_ATOMIC_HW_FETCH_SUB(p, v, m) __atomic_fetch_sub((p), (v), (m))
#define MINI_ATOMIC_HW_FETCH_OR(p, v, m) __atomic_fetch_or((p), (v), (m))
#define MINI_ATOMIC_HW_FETCH_AND(p, v, m) __atomic_fetch_and((p), (v), (m))
#define MINI_ATOMIC_HW_CAS(p, e, d, ms, mf) __atomic_compare_exchange_n((p), (e), (d), 0, (ms), (mf))
#define MINI_ATOMIC_HW_EXCHANGE(p, v, m) __atomic_exchange_n((p), (v), (m))

#else /* 老 GCC (<4.7): __sync 全屏障原语 */

#define MINI_ATOMIC_HW_STORE(p, v, m) (__sync_synchronize(), *(p) = (v))
#define MINI_ATOMIC_HW_LOAD(p, m) (__sync_synchronize(), *(p))
#define MINI_ATOMIC_HW_ADD_FETCH(p, v, m) __sync_add_and_fetch((p), (v))
#define MINI_ATOMIC_HW_SUB_FETCH(p, v, m) __sync_sub_and_fetch((p), (v))
#define MINI_ATOMIC_HW_FETCH_ADD(p, v, m) __sync_fetch_and_add((p), (v))
#define MINI_ATOMIC_HW_FETCH_SUB(p, v, m) __sync_fetch_and_sub((p), (v))
#define MINI_ATOMIC_HW_FETCH_OR(p, v, m) __sync_fetch_and_or((p), (v))
#define MINI_ATOMIC_HW_FETCH_AND(p, v, m) __sync_fetch_and_and((p), (v))
#define MINI_ATOMIC_HW_EXCHANGE(p, v, m) __sync_lock_test_and_set((p), (v))
#define MINI_ATOMIC_HW_CAS(p, e, d, ms, mf)                                       \
	__extension__({                                                            \
		__typeof__(*(p)) _mini_sync_old = __sync_val_compare_and_swap((p), *(e), (d)); \
		bool		 _mini_sync_ok  = (_mini_sync_old == *(e));       \
		if (!_mini_sync_ok)                                                \
			*(e) = _mini_sync_old;                                     \
		_mini_sync_ok;                                                     \
	})

#endif /* MINI_ATOMIC_HAS_BUILTINS */

/* 按宽度选择: 窄类型 (1/2 字节) 与宽类型 (4 字节/指针) */
#if MINI_ATOMIC_SOFT_NARROW
#define MINI_ATOMIC_NARROW_STORE(p, v, m) MINI_ATOMIC_SOFT_STORE((p), (v), (m))
#define MINI_ATOMIC_NARROW_LOAD(p, m) MINI_ATOMIC_SOFT_LOAD((p), (m))
#define MINI_ATOMIC_NARROW_ADD_FETCH(p, v, m) MINI_ATOMIC_SOFT_ADD_FETCH((p), (v), (m))
#define MINI_ATOMIC_NARROW_SUB_FETCH(p, v, m) MINI_ATOMIC_SOFT_SUB_FETCH((p), (v), (m))
#define MINI_ATOMIC_NARROW_FETCH_ADD(p, v, m) MINI_ATOMIC_SOFT_FETCH_ADD((p), (v), (m))
#define MINI_ATOMIC_NARROW_FETCH_SUB(p, v, m) MINI_ATOMIC_SOFT_FETCH_SUB((p), (v), (m))
#define MINI_ATOMIC_NARROW_FETCH_OR(p, v, m) MINI_ATOMIC_SOFT_FETCH_OR((p), (v), (m))
#define MINI_ATOMIC_NARROW_FETCH_AND(p, v, m) MINI_ATOMIC_SOFT_FETCH_AND((p), (v), (m))
#define MINI_ATOMIC_NARROW_CAS(p, e, d, ms, mf) MINI_ATOMIC_SOFT_CAS((p), (e), (d), (ms), (mf))
#define MINI_ATOMIC_NARROW_EXCHANGE(p, v, m) MINI_ATOMIC_SOFT_EXCHANGE((p), (v), (m))
#else
#define MINI_ATOMIC_NARROW_STORE(p, v, m) MINI_ATOMIC_HW_STORE((p), (v), (m))
#define MINI_ATOMIC_NARROW_LOAD(p, m) MINI_ATOMIC_HW_LOAD((p), (m))
#define MINI_ATOMIC_NARROW_ADD_FETCH(p, v, m) MINI_ATOMIC_HW_ADD_FETCH((p), (v), (m))
#define MINI_ATOMIC_NARROW_SUB_FETCH(p, v, m) MINI_ATOMIC_HW_SUB_FETCH((p), (v), (m))
#define MINI_ATOMIC_NARROW_FETCH_ADD(p, v, m) MINI_ATOMIC_HW_FETCH_ADD((p), (v), (m))
#define MINI_ATOMIC_NARROW_FETCH_SUB(p, v, m) MINI_ATOMIC_HW_FETCH_SUB((p), (v), (m))
#define MINI_ATOMIC_NARROW_FETCH_OR(p, v, m) MINI_ATOMIC_HW_FETCH_OR((p), (v), (m))
#define MINI_ATOMIC_NARROW_FETCH_AND(p, v, m) MINI_ATOMIC_HW_FETCH_AND((p), (v), (m))
#define MINI_ATOMIC_NARROW_CAS(p, e, d, ms, mf) MINI_ATOMIC_HW_CAS((p), (e), (d), (ms), (mf))
#define MINI_ATOMIC_NARROW_EXCHANGE(p, v, m) MINI_ATOMIC_HW_EXCHANGE((p), (v), (m))
#endif

#if MINI_ATOMIC_SOFT_WORD
#define MINI_ATOMIC_WORD_STORE(p, v, m) MINI_ATOMIC_SOFT_STORE((p), (v), (m))
#define MINI_ATOMIC_WORD_LOAD(p, m) MINI_ATOMIC_SOFT_LOAD((p), (m))
#define MINI_ATOMIC_WORD_ADD_FETCH(p, v, m) MINI_ATOMIC_SOFT_ADD_FETCH((p), (v), (m))
#define MINI_ATOMIC_WORD_SUB_FETCH(p, v, m) MINI_ATOMIC_SOFT_SUB_FETCH((p), (v), (m))
#define MINI_ATOMIC_WORD_FETCH_ADD(p, v, m) MINI_ATOMIC_SOFT_FETCH_ADD((p), (v), (m))
#define MINI_ATOMIC_WORD_FETCH_SUB(p, v, m) MINI_ATOMIC_SOFT_FETCH_SUB((p), (v), (m))
#define MINI_ATOMIC_WORD_FETCH_OR(p, v, m) MINI_ATOMIC_SOFT_FETCH_OR((p), (v), (m))
#define MINI_ATOMIC_WORD_FETCH_AND(p, v, m) MINI_ATOMIC_SOFT_FETCH_AND((p), (v), (m))
#define MINI_ATOMIC_WORD_CAS(p, e, d, ms, mf) MINI_ATOMIC_SOFT_CAS((p), (e), (d), (ms), (mf))
#define MINI_ATOMIC_WORD_EXCHANGE(p, v, m) MINI_ATOMIC_SOFT_EXCHANGE((p), (v), (m))
#else
#define MINI_ATOMIC_WORD_STORE(p, v, m) MINI_ATOMIC_HW_STORE((p), (v), (m))
#define MINI_ATOMIC_WORD_LOAD(p, m) MINI_ATOMIC_HW_LOAD((p), (m))
#define MINI_ATOMIC_WORD_ADD_FETCH(p, v, m) MINI_ATOMIC_HW_ADD_FETCH((p), (v), (m))
#define MINI_ATOMIC_WORD_SUB_FETCH(p, v, m) MINI_ATOMIC_HW_SUB_FETCH((p), (v), (m))
#define MINI_ATOMIC_WORD_FETCH_ADD(p, v, m) MINI_ATOMIC_HW_FETCH_ADD((p), (v), (m))
#define MINI_ATOMIC_WORD_FETCH_SUB(p, v, m) MINI_ATOMIC_HW_FETCH_SUB((p), (v), (m))
#define MINI_ATOMIC_WORD_FETCH_OR(p, v, m) MINI_ATOMIC_HW_FETCH_OR((p), (v), (m))
#define MINI_ATOMIC_WORD_FETCH_AND(p, v, m) MINI_ATOMIC_HW_FETCH_AND((p), (v), (m))
#define MINI_ATOMIC_WORD_CAS(p, e, d, ms, mf) MINI_ATOMIC_HW_CAS((p), (e), (d), (ms), (mf))
#define MINI_ATOMIC_WORD_EXCHANGE(p, v, m) MINI_ATOMIC_HW_EXCHANGE((p), (v), (m))
#endif

/* 类型化内联函数: 实现与参数类型检查都在函数里 */
#define MINI_ATOMIC_DEFINE_BASIC_OPS(T, NAME, SIDE)                                   \
	static inline void mini_atomic_##NAME##_store(T *p, T v, int m)                \
	{                                                                          \
		MINI_ATOMIC_##SIDE##_STORE(p, v, m);                                 \
	}                                                                          \
	static inline T mini_atomic_##NAME##_load(const T *p, int m)                   \
	{                                                                          \
		return MINI_ATOMIC_##SIDE##_LOAD(p, m);                              \
	}                                                                          \
	static inline bool mini_atomic_##NAME##_cas(T *p, T *e, T d, int ms, int mf)    \
	{                                                                          \
		return MINI_ATOMIC_##SIDE##_CAS(p, e, d, ms, mf);                    \
	}                                                                          \
	static inline T mini_atomic_##NAME##_exchange(T *p, T v, int m)                \
	{                                                                          \
		return MINI_ATOMIC_##SIDE##_EXCHANGE(p, v, m);                       \
	}

#define MINI_ATOMIC_DEFINE_ARITH_OPS(T, NAME, SIDE)                                   \
	static inline T mini_atomic_##NAME##_add_fetch(T *p, T v, int m)               \
	{                                                                          \
		return MINI_ATOMIC_##SIDE##_ADD_FETCH(p, v, m);                      \
	}                                                                          \
	static inline T mini_atomic_##NAME##_sub_fetch(T *p, T v, int m)               \
	{                                                                          \
		return MINI_ATOMIC_##SIDE##_SUB_FETCH(p, v, m);                      \
	}                                                                          \
	static inline T mini_atomic_##NAME##_fetch_add(T *p, T v, int m)               \
	{                                                                          \
		return MINI_ATOMIC_##SIDE##_FETCH_ADD(p, v, m);                      \
	}                                                                          \
	static inline T mini_atomic_##NAME##_fetch_sub(T *p, T v, int m)               \
	{                                                                          \
		return MINI_ATOMIC_##SIDE##_FETCH_SUB(p, v, m);                      \
	}                                                                          \
	static inline T mini_atomic_##NAME##_fetch_or(T *p, T v, int m)                \
	{                                                                          \
		return MINI_ATOMIC_##SIDE##_FETCH_OR(p, v, m);                       \
	}                                                                          \
	static inline T mini_atomic_##NAME##_fetch_and(T *p, T v, int m)               \
	{                                                                          \
		return MINI_ATOMIC_##SIDE##_FETCH_AND(p, v, m);                      \
	}

MINI_ATOMIC_DEFINE_BASIC_OPS(uint8_t, u8, NARROW)
MINI_ATOMIC_DEFINE_ARITH_OPS(uint8_t, u8, NARROW)
MINI_ATOMIC_DEFINE_BASIC_OPS(uint16_t, u16, NARROW)
MINI_ATOMIC_DEFINE_ARITH_OPS(uint16_t, u16, NARROW)
MINI_ATOMIC_DEFINE_BASIC_OPS(int, int, WORD)
MINI_ATOMIC_DEFINE_ARITH_OPS(int, int, WORD)
MINI_ATOMIC_DEFINE_BASIC_OPS(uint32_t, u32, WORD)
MINI_ATOMIC_DEFINE_ARITH_OPS(uint32_t, u32, WORD)
MINI_ATOMIC_DEFINE_BASIC_OPS(bool, bool, NARROW)

/* bool 无算术/位运算原子语义: 保留原值返回, 仅保证类型可编译 */
#define MINI_ATOMIC_DEFINE_BOOL_STUB(OPS)                                             \
	static inline bool mini_atomic_bool_##OPS(bool *p, bool v, int m)              \
	{                                                                          \
		(void)v;                                                             \
		(void)m;                                                             \
		return *p;                                                           \
	}

MINI_ATOMIC_DEFINE_BOOL_STUB(add_fetch)
MINI_ATOMIC_DEFINE_BOOL_STUB(sub_fetch)
MINI_ATOMIC_DEFINE_BOOL_STUB(fetch_add)
MINI_ATOMIC_DEFINE_BOOL_STUB(fetch_sub)
MINI_ATOMIC_DEFINE_BOOL_STUB(fetch_or)
MINI_ATOMIC_DEFINE_BOOL_STUB(fetch_and)

/* 指针: 统一按 void* 宽度处理 */
static inline void mini_atomic_ptr_store(void *p, void *v, int m)
{
	MINI_ATOMIC_WORD_STORE((void **)p, v, m);
}

static inline void *mini_atomic_ptr_load(const void *p, int m)
{
	return MINI_ATOMIC_WORD_LOAD((void **)(uintptr_t)p, m);
}

static inline void *mini_atomic_ptr_add_fetch(void *p, uintptr_t v, int m)
{
	(void)v;
	(void)m;
	return mini_atomic_ptr_load(p, 0);
}

static inline void *mini_atomic_ptr_sub_fetch(void *p, uintptr_t v, int m)
{
	(void)v;
	(void)m;
	return mini_atomic_ptr_load(p, 0);
}

static inline void *mini_atomic_ptr_fetch_add(void *p, uintptr_t v, int m)
{
	(void)v;
	(void)m;
	return mini_atomic_ptr_load(p, 0);
}

static inline void *mini_atomic_ptr_fetch_sub(void *p, uintptr_t v, int m)
{
	(void)v;
	(void)m;
	return mini_atomic_ptr_load(p, 0);
}

static inline void *mini_atomic_ptr_fetch_or(void *p, uintptr_t v, int m)
{
	(void)v;
	(void)m;
	return mini_atomic_ptr_load(p, 0);
}

static inline void *mini_atomic_ptr_fetch_and(void *p, uintptr_t v, int m)
{
	(void)v;
	(void)m;
	return mini_atomic_ptr_load(p, 0);
}

static inline bool mini_atomic_ptr_cas(void *p, void *e, void *d, int ms, int mf)
{
	return MINI_ATOMIC_WORD_CAS((void **)p, (void **)e, d, ms, mf);
}

static inline void *mini_atomic_ptr_exchange(void *p, void *v, int m)
{
	return MINI_ATOMIC_WORD_EXCHANGE((void **)p, v, m);
}

/* 宏只做类型选择 (内联函数承担实现与类型检查) */
#define MINI_ATOMIC_GENERIC_STORE(p, v, m)                                           \
	_Generic((p),                                                                \
		 uint8_t *: mini_atomic_u8_store,                                    \
		 uint16_t *: mini_atomic_u16_store,                                  \
		 bool *: mini_atomic_bool_store,                                     \
		 int *: mini_atomic_int_store,                                       \
		 uint32_t *: mini_atomic_u32_store,                                  \
		 default: mini_atomic_ptr_store)((p), (v), (m))

#define MINI_ATOMIC_GENERIC_LOAD(p, m)                                               \
	_Generic((p),                                                                \
		 uint8_t *: mini_atomic_u8_load,                                     \
		 const uint8_t *: mini_atomic_u8_load,                               \
		 uint16_t *: mini_atomic_u16_load,                                   \
		 const uint16_t *: mini_atomic_u16_load,                             \
		 bool *: mini_atomic_bool_load,                                      \
		 const bool *: mini_atomic_bool_load,                                \
		 int *: mini_atomic_int_load,                                        \
		 const int *: mini_atomic_int_load,                                  \
		 uint32_t *: mini_atomic_u32_load,                                   \
		 const uint32_t *: mini_atomic_u32_load,                             \
		 default: mini_atomic_ptr_load)((p), (m))

#define MINI_ATOMIC_GENERIC_ADD_FETCH(p, v, m)                                       \
	_Generic((p),                                                                \
		 uint8_t *: mini_atomic_u8_add_fetch,                                \
		 uint16_t *: mini_atomic_u16_add_fetch,                              \
		 bool *: mini_atomic_bool_add_fetch,                                 \
		 int *: mini_atomic_int_add_fetch,                                   \
		 uint32_t *: mini_atomic_u32_add_fetch,                              \
		 default: mini_atomic_ptr_add_fetch)((p), (v), (m))

#define MINI_ATOMIC_GENERIC_SUB_FETCH(p, v, m)                                       \
	_Generic((p),                                                                \
		 uint8_t *: mini_atomic_u8_sub_fetch,                                \
		 uint16_t *: mini_atomic_u16_sub_fetch,                              \
		 bool *: mini_atomic_bool_sub_fetch,                                 \
		 int *: mini_atomic_int_sub_fetch,                                   \
		 uint32_t *: mini_atomic_u32_sub_fetch,                              \
		 default: mini_atomic_ptr_sub_fetch)((p), (v), (m))

#define MINI_ATOMIC_GENERIC_FETCH_ADD(p, v, m)                                       \
	_Generic((p),                                                                \
		 uint8_t *: mini_atomic_u8_fetch_add,                                \
		 uint16_t *: mini_atomic_u16_fetch_add,                              \
		 bool *: mini_atomic_bool_fetch_add,                                 \
		 int *: mini_atomic_int_fetch_add,                                   \
		 uint32_t *: mini_atomic_u32_fetch_add,                              \
		 default: mini_atomic_ptr_fetch_add)((p), (v), (m))

#define MINI_ATOMIC_GENERIC_FETCH_SUB(p, v, m)                                       \
	_Generic((p),                                                                \
		 uint8_t *: mini_atomic_u8_fetch_sub,                                \
		 uint16_t *: mini_atomic_u16_fetch_sub,                              \
		 bool *: mini_atomic_bool_fetch_sub,                                 \
		 int *: mini_atomic_int_fetch_sub,                                   \
		 uint32_t *: mini_atomic_u32_fetch_sub,                              \
		 default: mini_atomic_ptr_fetch_sub)((p), (v), (m))

#define MINI_ATOMIC_GENERIC_FETCH_OR(p, v, m)                                        \
	_Generic((p),                                                                \
		 uint8_t *: mini_atomic_u8_fetch_or,                                 \
		 uint16_t *: mini_atomic_u16_fetch_or,                               \
		 bool *: mini_atomic_bool_fetch_or,                                  \
		 int *: mini_atomic_int_fetch_or,                                    \
		 uint32_t *: mini_atomic_u32_fetch_or,                               \
		 default: mini_atomic_ptr_fetch_or)((p), (v), (m))

#define MINI_ATOMIC_GENERIC_FETCH_AND(p, v, m)                                       \
	_Generic((p),                                                                \
		 uint8_t *: mini_atomic_u8_fetch_and,                                \
		 uint16_t *: mini_atomic_u16_fetch_and,                              \
		 bool *: mini_atomic_bool_fetch_and,                                 \
		 int *: mini_atomic_int_fetch_and,                                   \
		 uint32_t *: mini_atomic_u32_fetch_and,                              \
		 default: mini_atomic_ptr_fetch_and)((p), (v), (m))

#define MINI_ATOMIC_GENERIC_CAS(p, e, d, ms, mf)                                     \
	_Generic((p),                                                                \
		 uint8_t *: mini_atomic_u8_cas,                                      \
		 uint16_t *: mini_atomic_u16_cas,                                    \
		 bool *: mini_atomic_bool_cas,                                       \
		 int *: mini_atomic_int_cas,                                         \
		 uint32_t *: mini_atomic_u32_cas,                                    \
		 default: mini_atomic_ptr_cas)((p), (e), (d), (ms), (mf))

#define MINI_ATOMIC_GENERIC_EXCHANGE(p, v, m)                                        \
	_Generic((p),                                                                \
		 uint8_t *: mini_atomic_u8_exchange,                                 \
		 uint16_t *: mini_atomic_u16_exchange,                               \
		 bool *: mini_atomic_bool_exchange,                                  \
		 int *: mini_atomic_int_exchange,                                    \
		 uint32_t *: mini_atomic_u32_exchange,                               \
		 default: mini_atomic_ptr_exchange)((p), (v), (m))

#define MINI_ATOMIC_RUNTIME_INIT(p, val) \
	MINI_ATOMIC_GENERIC_STORE((p), (val), MINI_RELAXED)

/** @} */

#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L

/**
 * @defgroup compat_atomic_c11 纯 C11 原子操作 (非 GCC/Clang, 兜底)
 * @brief 使用 stdatomic.h
 * @{
 */

#include <stdatomic.h>

#define MINI_ATOMIC_INT _Atomic(int)
#define MINI_ATOMIC_UINT _Atomic(uint32_t)
#define MINI_ATOMIC_UINT8 _Atomic(uint8_t)
#define MINI_ATOMIC_UINT16 _Atomic(uint16_t)
#define MINI_ATOMIC_UINT32 _Atomic(uint32_t)
#define MINI_ATOMIC_BOOL _Atomic(bool)
#define MINI_ATOMIC_INIT(val) ATOMIC_VAR_INIT(val)

#define MINI_RELAXED memory_order_relaxed
#define MINI_ACQUIRE memory_order_acquire
#define MINI_RELEASE memory_order_release
#define MINI_ACQ_REL memory_order_acq_rel
#define MINI_SEQ_CST memory_order_seq_cst

#define MINI_ATOMIC_GENERIC_STORE(p, v, m) atomic_store_explicit((p), (v), (m))
#define MINI_ATOMIC_GENERIC_LOAD(p, m) atomic_load_explicit((p), (m))
#define MINI_ATOMIC_GENERIC_ADD_FETCH(p, v, m) (atomic_fetch_add_explicit((p), (v), (m)) + (v))
#define MINI_ATOMIC_GENERIC_SUB_FETCH(p, v, m) (atomic_fetch_sub_explicit((p), (v), (m)) - (v))
#define MINI_ATOMIC_GENERIC_FETCH_ADD(p, v, m) atomic_fetch_add_explicit((p), (v), (m))
#define MINI_ATOMIC_GENERIC_FETCH_SUB(p, v, m) atomic_fetch_sub_explicit((p), (v), (m))
#define MINI_ATOMIC_GENERIC_FETCH_OR(p, v, m) atomic_fetch_or_explicit((p), (v), (m))
#define MINI_ATOMIC_GENERIC_FETCH_AND(p, v, m) atomic_fetch_and_explicit((p), (v), (m))
#define MINI_ATOMIC_GENERIC_CAS(p, e, d, ms, mf) \
	atomic_compare_exchange_strong_explicit((p), (e), (d), (ms), (mf))
#define MINI_ATOMIC_GENERIC_EXCHANGE(p, v, m) atomic_exchange_explicit((p), (v), (m))

#define MINI_ATOMIC_RUNTIME_INIT(p, val) MINI_ATOMIC_GENERIC_STORE((p), (val), MINI_RELAXED)

/** @} */

#else

/**
 * @defgroup compat_atomic_fallback volatile 原子回退 (仅编译跑通用)
 * @{
 */

#define MINI_ATOMIC_INT volatile int
#define MINI_ATOMIC_UINT volatile uint32_t
#define MINI_ATOMIC_UINT8 volatile uint8_t
#define MINI_ATOMIC_UINT16 volatile uint16_t
#define MINI_ATOMIC_UINT32 volatile uint32_t
#define MINI_ATOMIC_BOOL volatile bool
#define MINI_ATOMIC_INIT(val) (val)

#define MINI_RELAXED 0
#define MINI_ACQUIRE 0
#define MINI_RELEASE 0
#define MINI_ACQ_REL 0
#define MINI_SEQ_CST 0

#define MINI_ATOMIC_GENERIC_STORE(p, v, m) (*(p) = (v))
#define MINI_ATOMIC_GENERIC_LOAD(p, m) (*(p))
#define MINI_ATOMIC_GENERIC_ADD_FETCH(p, v, m) (*(p) += (v), *(p))
#define MINI_ATOMIC_GENERIC_SUB_FETCH(p, v, m) (*(p) -= (v), *(p))
#define MINI_ATOMIC_GENERIC_FETCH_ADD(p, v, m)      \
	__extension__({                             \
		__typeof__(*(p)) _o = *(p);         \
		*(p) += (v);                        \
		_o;                                 \
	})
#define MINI_ATOMIC_GENERIC_FETCH_SUB(p, v, m)      \
	__extension__({                             \
		__typeof__(*(p)) _o = *(p);         \
		*(p) -= (v);                        \
		_o;                                 \
	})
#define MINI_ATOMIC_GENERIC_FETCH_OR(p, v, m)       \
	__extension__({                             \
		__typeof__(*(p)) _o = *(p);         \
		*(p) |= (v);                        \
		_o;                                 \
	})
#define MINI_ATOMIC_GENERIC_FETCH_AND(p, v, m)      \
	__extension__({                             \
		__typeof__(*(p)) _o = *(p);         \
		*(p) &= (v);                        \
		_o;                                 \
	})
#define MINI_ATOMIC_GENERIC_CAS(p, e, d, ms, mf) ((*(p) == *(e)) ? (*(p) = (d), 1) : (*(e) = *(p), 0))
#define MINI_ATOMIC_GENERIC_EXCHANGE(p, v, m)       \
	__extension__({                             \
		__typeof__(*(p)) _o = *(p);         \
		*(p)		    = (v);          \
		_o;                                 \
	})

#define MINI_ATOMIC_RUNTIME_INIT(p, val) MINI_ATOMIC_GENERIC_STORE((p), (val), MINI_RELAXED)

/** @} */

#endif

/* -------------------------------------------------------------------------- */
/* 对外原子接口: 仅做别名转发, 名字/参数/语义保持不变                         */
/* -------------------------------------------------------------------------- */

#define MINI_ATOMIC_STORE(p, v, m) MINI_ATOMIC_GENERIC_STORE((p), (v), (m))
#define MINI_ATOMIC_LOAD(p, m) MINI_ATOMIC_GENERIC_LOAD((p), (m))
#define MINI_ATOMIC_ADD_FETCH(p, v, m) MINI_ATOMIC_GENERIC_ADD_FETCH((p), (v), (m))
#define MINI_ATOMIC_SUB_FETCH(p, v, m) MINI_ATOMIC_GENERIC_SUB_FETCH((p), (v), (m))
#define MINI_ATOMIC_FETCH_ADD(p, v, m) MINI_ATOMIC_GENERIC_FETCH_ADD((p), (v), (m))
#define MINI_ATOMIC_FETCH_SUB(p, v, m) MINI_ATOMIC_GENERIC_FETCH_SUB((p), (v), (m))
#define MINI_ATOMIC_FETCH_OR(p, v, m) MINI_ATOMIC_GENERIC_FETCH_OR((p), (v), (m))
#define MINI_ATOMIC_FETCH_AND(p, v, m) MINI_ATOMIC_GENERIC_FETCH_AND((p), (v), (m))
#define MINI_ATOMIC_CAS(p, e, d, ms, mf) MINI_ATOMIC_GENERIC_CAS((p), (e), (d), (ms), (mf))
#define MINI_ATOMIC_EXCHANGE(p, v, m) MINI_ATOMIC_GENERIC_EXCHANGE((p), (v), (m))

#endif /* COMPILER_COMPAT_H */
