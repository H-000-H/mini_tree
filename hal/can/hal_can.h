/**
 * @file hal_can.h
 * @author H-000-H
 * @brief CAN HAL 硬件直投层 (SocketCAN 风格 can_frame, DTSI 提供厂商宏值)
 * @note  CAN 为对等广播总线, 无 client 级硬件差异; HAL 统一以 hal_can_bus_host 为操作粒度,
 *        零池管理、零 vtable、零冗余句柄块。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAL_CAN_H
#define HAL_CAN_H

#include "compiler_compat.h"
#include "compiler_inline.h"
#include "status.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct device;

#ifdef __cplusplus
extern "C" {
#endif

#ifndef HAL_CAN_HOST_MAX
#define HAL_CAN_HOST_MAX 2U /**< 默认最大 CAN 控制器数量 */
#endif

#ifndef HAL_CAN_FILTER_MAX
#define HAL_CAN_FILTER_MAX 28U /**< 过滤器 bank 上限 (具体由平台实现校验) */
#endif

#define HAL_CAN_FIFO_COUNT 2U /**< 经典 CAN / FDCAN 标准接收 FIFO 数 (FIFO0 / FIFO1) */

/** SocketCAN 帧标志 / 掩码 */
#define CAN_EFF_FLAG 0x80000000U /**< 扩展帧标志 (29-bit ID) */
#define CAN_RTR_FLAG 0x40000000U /**< 远程帧标志 */
#define CAN_ERR_FLAG 0x20000000U /**< 错误帧标志 (发送路径拒绝) */
#define CAN_SFF_MASK 0x000007FFU /**< 标准帧 ID 掩码 (11-bit) */
#define CAN_EFF_MASK 0x1FFFFFFFU /**< 扩展帧 ID 掩码 (29-bit) */
#define CAN_MAX_DLEN 8U		 /**< 经典 CAN 最大数据长度 */

/**
 * @brief SocketCAN 风格经典 CAN 帧 (16 字节对齐布局)
 * @note can_id 高位复用 EFF/RTR/ERR 标志；data 8 字节对齐便于 64-bit 寄存器/消息 RAM 搬运
 */
struct can_frame {
	uint32_t can_id;			     /**< CAN ID + 标志位 (EFF/RTR/ERR) */
	uint8_t	 can_dlc;			     /**< 数据长度 0..CAN_MAX_DLEN */
	uint8_t	 __pad;				     /**< 对齐填充 */
	uint8_t	 __res0;			     /**< 保留 */
	uint8_t	 __res1;			     /**< 保留 */
	uint8_t	 data[CAN_MAX_DLEN] MINI_ALIGNED(8); /**< 载荷 */
};

/** 过滤器模式 / 宽度 */
#define HAL_CAN_FILTER_MODE_MASK 0U   /**< 掩码模式 (id + mask) */
#define HAL_CAN_FILTER_MODE_LIST 1U   /**< 列表模式 (精确 ID) */
#define HAL_CAN_FILTER_SCALE_16BIT 0U /**< 16-bit 过滤器宽度 */
#define HAL_CAN_FILTER_SCALE_32BIT 1U /**< 32-bit 过滤器宽度 */

/** 控制器规范化状态 */
#define HAL_CAN_STATE_ERROR_ACTIVE 0U  /**< error-active (正常收发) */
#define HAL_CAN_STATE_ERROR_PASSIVE 1U /**< error-passive (错误计数 ≥ 128) */
#define HAL_CAN_STATE_BUS_OFF 2U       /**< bus-off (脱离总线) */
#define HAL_CAN_STATE_STOPPED 3U       /**< 已停止 / INIT 模式 */

/**
 * @brief 32 位状态诊断字编解码宏 (供 hal_can_get_state 统一输出)
 * @details bit[7:0]   = HAL_CAN_STATE_*
 *          bit[15:8]  = RX 错误计数 (REC, 0..255)
 *          bit[23:16] = TX 错误计数 (TEC, 0..255)
 *          bit[31:24] = 最近一次错误码 (LEC, 平台寄存器原始值)
 */
#define HAL_CAN_DIAG_PACK(state, rec, tec, lec)                                          \
	(((uint32_t)(state) & 0xFFU) | (((uint32_t)(rec) & 0xFFU) << 8) |                \
	 (((uint32_t)(tec) & 0xFFU) << 16) | (((uint32_t)(lec) & 0xFFU) << 24))
#define HAL_CAN_DIAG_STATE(diag) ((uint32_t)(diag) & 0xFFU)
#define HAL_CAN_DIAG_REC(diag) (((uint32_t)(diag) >> 8) & 0xFFU)
#define HAL_CAN_DIAG_TEC(diag) (((uint32_t)(diag) >> 16) & 0xFFU)
#define HAL_CAN_DIAG_LEC(diag) (((uint32_t)(diag) >> 24) & 0xFFU)

/**
 * @brief 校验待发送 CAN 帧合法性 (非空、非错误帧、DLC ≤ 8)
 */
MINI_STATIC_INLINE bool hal_can_frame_is_valid(const struct can_frame *frame)
{
	return (frame != NULL) && ((frame->can_id & CAN_ERR_FLAG) == 0U) &&
	       (frame->can_dlc <= CAN_MAX_DLEN);
}

/**
 * @brief CAN TX/RX 引脚配置 (硬件直投)
 */
struct hal_can_pin_cfg {
	uintptr_t port;	       /**< GPIOx_BASE */
	uint16_t  pin;	       /**< GPIO_PIN_x */
	uint32_t  clk_bus;     /**< LL_AHBx_GRPy_PERIPH_GPIOx */
	uint32_t  af;	       /**< GPIO_AFx_CANy */
	uint32_t  output_type; /**< LL_GPIO_OUTPUT_* */
	uint32_t  speed;       /**< LL_GPIO_SPEED_* */
	uint32_t  mode;	       /**< LL_GPIO_MODE_* */
	uint32_t  pull;	       /**< LL_GPIO_PULL_* */
};

/**
 * @brief CAN 总线控制器配置 (DTSI 直投)
 */
struct hal_can_bus_config {
	uintptr_t	       can;		/**< CANx / FDCANx 寄存器基址 */
	uint32_t	       can_clk_periph;	/**< 外设时钟掩码 */
	uint32_t	       prescaler;	/**< 位时序分频 */
	uint32_t	       mode;		/**< 工作模式 (0=normal, bit0=loopback 等) */
	uint32_t	       sjw;		/**< 同步跳转宽度 */
	uint32_t	       bs1;		/**< 时间段 1 */
	uint32_t	       bs2;		/**< 时间段 2 */
	uint32_t	       auto_bus_off;	/**< 自动 bus-off 恢复: 0/1 */
	uint32_t	       auto_wakeup;	/**< 自动唤醒: 0/1 */
	uint32_t	       auto_retransmit; /**< 自动重传: 0/1 */
	uint32_t	       rx_fifo_locked;	/**< RX FIFO 锁定: 0/1 */
	uint32_t	       tx_fifo_prio;	/**< TX 优先级按请求顺序: 0/1 */
	uint32_t	       tt_mode;		/**< 时间触发模式: 0/1 */
	int32_t		       irqn;		/**< NVIC 中断号; -1=无中断 */
	uint32_t	       irq_priority;	/**< NVIC 抢占优先级 */
	uint32_t	       it_enable;	/**< 中断使能: 0=禁用, 1=启用 */
	struct hal_can_pin_cfg tx;		/**< TX 引脚配置 */
	struct hal_can_pin_cfg rx;		/**< RX 引脚配置 */
};

/**
 * @brief CAN 硬件过滤器配置
 */
struct hal_can_filter_config {
	uint32_t bank;	/**< 过滤器 bank 编号 */
	uint32_t mode;	/**< HAL_CAN_FILTER_MODE_* */
	uint32_t scale; /**< HAL_CAN_FILTER_SCALE_* */
	uint32_t fifo;	/**< 分配到的 RX FIFO (0 / 1) */
	uint32_t id;	/**< 过滤器 ID (或列表项) */
	uint32_t mask;	/**< 掩码 (list 模式时为第二 ID) */
	uint32_t ide;	/**< IDE 匹配位 (平台语义) */
	uint32_t rtr;	/**< RTR 匹配位 (平台语义) */
};

struct hal_can_bus_host;

/**
 * @brief RX 中断帧到达回调 (it_enable=1 时由平台 ISR 调用)
 */
typedef void (*hal_can_rx_isr_cb_t)(struct hal_can_bus_host *host, const struct can_frame *frame,
				    uint32_t fifo, void *user);

/**
 * @brief CAN 控制器运行时上下文 (由 bus 层静态嵌入)
 */
struct hal_can_bus_host {
	struct hal_can_bus_config cfg;	     /**< 总线配置 (DTSI 直投) */
	uintptr_t		  can;	     /**< 缓存 cfg.can 基址 (热路径免间接寻址) */
	void			 *priv;	     /**< 平台私有上下文指针 (替代旧版 64B 固定字节块) */
	hal_can_rx_isr_cb_t	  rx_cb;     /**< 可选 ISR 接收回调 */
	void			 *rx_user;   /**< ISR 接收回调用户参数 */
	int			  hw_idx;    /**< 控制器实例序号 (用于共享 Message RAM 切片) */
	int			  ref_count; /**< 打开引用计数 */
	bool			  bus_ready; /**< 控制器已退出 INIT 可正常收发 */
	bool			  hw_inited; /**< 硬件寄存器已完成配置 */
};

/**
 * @brief 注册/清除 ISR 接收回调
 */
MINI_STATIC_INLINE void hal_can_set_rx_callback(struct hal_can_bus_host *host,
						hal_can_rx_isr_cb_t cb, void *user)
{
	if (host) {
		host->rx_user = user;
		host->rx_cb   = cb;
	}
}

/**
 * @brief 供平台 CAN RX ISR 投递接收帧的内联辅助函数
 */
MINI_STATIC_INLINE void hal_can_notify_rx_isr(struct hal_can_bus_host *host,
					      const struct can_frame *frame, uint32_t fifo)
{
	if (host && host->rx_cb && frame)
		host->rx_cb(host, frame, fifo, host->rx_user);
}

/**
 * @brief 绑定 CAN 控制器配置并复位运行时状态 (不触碰硬件启动)
 */
mt_err_t hal_can_bus_host_init(struct hal_can_bus_host *host, int hw_idx,
			       const struct hal_can_bus_config *cfg) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 反初始化 CAN 控制器并强制回到停止态
 */
mt_err_t hal_can_bus_host_deinit(struct hal_can_bus_host *host) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 打开 CAN 控制器硬件 (内部按 ref_count 引用计数, 0→1 时配置位时序并退出 INIT)
 */
mt_err_t hal_can_hw_open(struct hal_can_bus_host *host) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 关闭 CAN 控制器硬件 (ref_count 递减, 1→0 时回到 INIT 并清 bus_ready/hw_inited)
 */
mt_err_t hal_can_hw_close(struct hal_can_bus_host *host) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 发送一帧经典 CAN
 * @param[in] host CAN 控制器指针
 * @param[in] frame 待发送帧 (拒绝 CAN_ERR_FLAG 及 DLC > 8)
 * @param[in] timeout_ms 等待空闲邮箱与发送完成的超时毫秒数 (0=不等待, 满时返回 MINI_ERR_AGAIN)
 */
mt_err_t hal_can_transmit(struct hal_can_bus_host *host, const struct can_frame *frame,
			  uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 从指定 RX FIFO (0 / 1) 接收一帧经典 CAN
 * @param[in] host CAN 控制器指针
 * @param[out] frame 回传接收到的帧
 * @param[in] fifo 目标 RX FIFO 编号 (0 或 1)
 * @param[in] timeout_ms 超时毫秒数 (0=非阻塞轮询, 空时返回 MINI_ERR_AGAIN)
 */
mt_err_t hal_can_receive(struct hal_can_bus_host *host, struct can_frame *frame, uint32_t fifo,
			 uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 配置硬件接收过滤器
 */
mt_err_t hal_can_filter_config(struct hal_can_bus_host		  *host,
			       const struct hal_can_filter_config *filter) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 查询控制器诊断状态字 (编码格式见 HAL_CAN_DIAG_*)
 */
mt_err_t hal_can_get_state(struct hal_can_bus_host *host,
			   uint32_t		   *out_state) MINI_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* 协议超集钩子 (弱符号, 平台工程提供同名强符号即可覆盖)                       */
/* -------------------------------------------------------------------------- */
/* VFS 开闭读写一律经过这些钩子; 无强符号时弱默认实现为透传 = 普通 Classic CAN。 */

/**
 * @brief 打开设备钩子 (VFS open 路径触发)
 * @param[in] pdev CAN 设备对象指针
 * @return 成功返回 MINI_OK, 拦截失败返回负数错误码
 */
int can_hook_on_open(struct device *pdev) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 关闭设备钩子 (VFS close 路径触发)
 * @param[in] pdev CAN 设备对象指针
 * @return 成功返回 MINI_OK, 拦截失败返回负数错误码
 */
int can_hook_on_close(struct device *pdev) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 发送前置钩子 (帧可被改写/拦截)
 * @param[in] pdev CAN 设备对象指针
 * @param[in,out] frame 待发送帧 (钩子可修改)
 * @return 成功返回 MINI_OK, 拦截丢弃返回负数错误码
 */
int can_hook_pre_tx(struct device *pdev, struct can_frame *frame) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 发送后置钩子 (发送结果通知)
 * @param[in] pdev CAN 设备对象指针
 * @param[in] frame 已发送帧
 * @param[in] tx_ret 底层发送返回值
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
int can_hook_post_tx(struct device *pdev, const struct can_frame *frame,
		     int tx_ret) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 接收过滤钩子 (决定帧是否接受)
 * @param[in] pdev CAN 设备对象指针
 * @param[in] frame 接收帧
 * @return 匹配返回 MINI_OK, 过滤丢弃返回负数错误码
 */
int can_hook_filter_match(struct device		 *pdev,
			  const struct can_frame *frame) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 接收钩子 (帧可被改写)
 * @param[in] pdev CAN 设备对象指针
 * @param[in,out] frame 接收帧 (钩子可修改)
 * @return 成功返回 MINI_OK, 丢弃返回负数错误码
 */
int can_hook_on_rx(struct device *pdev, struct can_frame *frame) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 错误钩子 (总线错误/收发失败通知)
 * @param[in] pdev CAN 设备对象指针
 * @param[in] err 错误码
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
int can_hook_on_err(struct device *pdev, int err) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* HAL_CAN_H */
