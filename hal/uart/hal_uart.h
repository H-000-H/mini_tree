/**
 * @file hal_uart.h
 * @author H-000-H
 * @brief UART HAL 硬件直投层 (DTSI 提供厂商宏值, HAL 零翻译透传)
 * @note  HAL 无池管理/无 vtable; 不分配数据缓冲区, tx/rx 由调用者提供
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAL_UART_H
#define HAL_UART_H

#include "buffer.h" /* 项目统一 SPSC 无锁环形缓冲 (自带 acquire/release 内存序) */
#include "compiler_compat.h"
#include "status.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
struct hal_uart_dma_config {
	uint32_t  dma_enable;		/**< DMA 使能: 0=禁用, 1=启用 */
	uintptr_t dma_handle;		/**< DMA 控制器寄存器基址 */
	uint32_t  dma_stream;		/**< DMA 流编号 */
	uint32_t  dma_channel;		/**< DMA 通道编号 */
	uint32_t  dma_priority;		/**< DMA 优先级 */
	uint32_t  dma_memory_size;	/**< DMA 内存数据宽度 */
	uint32_t  dma_direction;	/**< DMA 传输方向 (LL_DMA_DIRECTION_MEMORY_TO_PERIPH) */
	uint32_t  dma_mode;		/**< DMA 模式 (LL_DMA_MODE_NORMAL/CIRCULAR) */
	uint32_t  dma_periph_inc;	/**< DMA 外设地址递增 */
	uint32_t  dma_mem_inc;		/**< DMA 内存地址递增 */
	uint32_t  dma_periph_data_size; /**< DMA 外设数据宽度 */
	uint32_t  dma_fifo_mode;	/**< DMA FIFO 模式 */
	uint32_t  dma_fifo_threshold;	/**< DMA FIFO 阈值 */
	uint32_t  dma_mem_burst;	/**< DMA 内存突发 */
	uint32_t  dma_periph_burst;	/**< DMA 外设突发 */
};
struct hal_uart_pin_cfg {
	uintptr_t port;	       /**< GPIOx_BASE */
	uint16_t  pin;	       /**< GPIO_PIN_x */
	uint32_t  clk_bus;     /**< LL_AHBx_GRPy_PERIPH_GPIOx */
	uint32_t  af;	       /**< GPIO_AFx_UARTy */
	uint32_t  output_type; /**< LL_GPIO_OUTPUT_* */
	uint32_t  speed;       /**< LL_GPIO_SPEED_* */
	uint32_t  mode;	       /**< LL_GPIO_MODE_* */
	uint32_t  pull;	       /**< LL_GPIO_PULL_* */
};
struct hal_uart_config {
	uintptr_t uart;		       /**< STM32/WCH: 基地址; ESP32: (uintptr_t)uart_host */
	uint32_t  uart_clk_periph;     /**< LL_APBx_GRPy_PERIPH_UARTy */
	int32_t	  irqn;		       /**< NVIC 中断号 (DTS irqn, -1 = 无中断) */
	uint32_t  irq_priority;	       /**< NVIC 中断优先级 (DTS irq-priority, 0=最高) */
	uint32_t  it_enable;	       /**< 中断模式使能: 0=禁用, 1=启用 DMA TC/NVIC 中断 */
	uint32_t  baud_rate;	       /**< 波特率 (如 115200) */
	uint32_t  data_width;	       /**< 数据位宽 (LL_USART_DATAWIDTH_*) */
	uint32_t  parity;	       /**< 校验位 (LL_USART_PARITY_*) */
	uint32_t  stop_bits;	       /**< 停止位 (LL_USART_STOPBITS_*) */
	uint32_t  direction;	       /**< 传输方向 (LL_USART_DIRECTION_TX_RX/RX/TX) */
	uint32_t  hw_control;	       /**< 硬件流控 (LL_USART_HWCONTROL_NONE/RTS/CTS/RTS_CTS) */
	uint32_t  oversampling;	       /**< 过采样 (LL_USART_OVERSAMPLING_16/8) */
	struct hal_uart_pin_cfg	   tx; /**< TX 引脚配置 */
	struct hal_uart_pin_cfg	   rx; /**< RX 引脚配置 */
	struct hal_uart_dma_config dma_cfg; /**< DMA 配置 (dma_enable=0 时不使用 DMA) */
};

/*============================================================================*/
/*                          RX 中断环形缓冲                                   */
/*============================================================================*/
/* STM32F4 的 UART 没有硬件 FIFO (只有 1 字节 DR)。纯轮询读时, 上位机连续发出的
 * 字节会在两次轮询之间被硬件覆盖丢弃 —— 实测 12 字节的命令行一次送达, 读侧只拿到
 * 1 个字节, 连帧尾 '\n' 都没活下来。故改为 RXNE 中断逐字节收集到环形缓冲,
 * hal_uart_read 再按调用方节奏从缓冲取, 读写两侧彻底解耦。
 * */
/* 默认 512 B/主机 (约 44 ms @115200); 每个 UART host 静态内嵌此数组,
 * 高吞吐可 -DHAL_UART_RX_RING_SIZE=2048 加宽 (须为 2 的幂)。 */
#ifndef HAL_UART_RX_RING_SIZE
#define HAL_UART_RX_RING_SIZE 512U /**< 元素(字节)个数, 必须是 2 的幂 */
#endif

struct hal_uart_bus_host;

/** @brief UART RX 中断逐字节通知回调 (ISR 上下文) */
typedef void (*hal_uart_rx_isr_cb_t)(struct hal_uart_bus_host *host, uint8_t byte, void *user);

struct hal_uart_bus_host {
	struct hal_uart_config cfg;	   /**< UART 配置 (DTSI 直投) */
	uintptr_t	       uart;	   /**< 缓存 cfg.uart, fast path */
	void		      *uart_queue; /**< ESP32 FreeRTOS QueueHandle_t; 其他 NULL */
	struct fifo_uni_spsc   rx_fifo;	   /**< RX 环形缓冲句柄 (ISR 生产 / 读线程消费) */
	uint8_t		       rx_buf[HAL_UART_RX_RING_SIZE]; /**< rx_fifo 的数据区 */
	volatile uint32_t      rx_dropped;		      /**< 缓冲满而丢弃的字节数 (诊断) */
	volatile uint8_t       status;			      /**< 运行状态 */
	bool		       hw_inited;		      /**< 硬件已初始化 */
	hal_uart_rx_isr_cb_t   rx_cb;			      /**< 可选 ISR 接收通知回调 */
	void		      *rx_user;			      /**< 回调用户数据 */
};

/**
 * @brief HAL UART 设备句柄 (轻量: bus_host 指针 + hw_open)
 */
struct hal_uart_dev {
	struct hal_uart_bus_host *ctlr;	   /**< 所属 host */
	int			  hw_open; /**< 硬件打开计数 */
};

/**
 * @brief 绑定 UART 主机并应用 DTSI 配置 (零计算直投)
 * @param[in] host UART 主机对象指针 (非 NULL)
 * @param[in] cfg UART 配置指针 (DTSI 直投, 生命周期由调用方持有)
 * @return 成功返回 MINI_OK, host 或 cfg 为空返回 MINI_ERR_INVAL
 */
mt_err_t hal_uart_dev_init(struct hal_uart_bus_host	*host,
			   const struct hal_uart_config *cfg) MINI_WARN_UNUSED_RESULT;
/**
 * @brief 打开 UART 硬件 (引用计数 +1, 首次触发底层 init)
 * @param[in] host UART 主机对象指针
 * @return 成功返回 MINI_OK, host 为空返回 MINI_ERR_INVAL
 */
mt_err_t hal_uart_dev_hw_open(struct hal_uart_bus_host *host) MINI_WARN_UNUSED_RESULT;
/**
 * @brief 关闭 UART 硬件 (引用计数 -1, 归零触发底层 deinit)
 * @param[in] host UART 主机对象指针
 * @return 成功返回 MINI_OK, host 为空返回 MINI_ERR_INVAL
 */
mt_err_t hal_uart_dev_hw_close(struct hal_uart_bus_host *host) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 同步阻塞发送 (polling/中断, 按 it_enable 决定)
 * @param[in] pdev UART 设备对象指针
 * @param[in] data 发送缓冲区
 * @param[in] len 发送字节数
 * @param[in] timeout_ms 超时毫秒数 (0=不等待)
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_* (超时 MINI_ERR_TIMEOUT)
 */
mt_err_t hal_uart_write(struct hal_uart_dev *pdev, const uint8_t *data, size_t len,
			uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
/**
 * @brief 同步阻塞接收 (polling/中断, 按 it_enable 决定)
 * @param[in] pdev UART 设备对象指针
 * @param[out] data 接收缓冲区
 * @param[in] len 接收字节数
 * @param[in] timeout_ms 超时毫秒数 (0=不等待)
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_* (超时 MINI_ERR_TIMEOUT)
 */
mt_err_t hal_uart_read(struct hal_uart_dev *pdev, uint8_t *data, size_t len,
		       uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;

/* DMA 配置由 host->cfg.dma_cfg 提供 (硬件直投, 仿 ADC), 无需外部传入通道句柄。
 * dma_enable=0 时返回 MINI_ERR_NOTSUPP。 */
/**
 * @brief DMA 异步发送 (无 OS 等待, 依赖 DMA TC 中断)
 * @param[in] pdev UART 设备对象指针
 * @param[in] data 发送缓冲区 (DMA 期间须保持有效)
 * @param[in] len 发送字节数
 * @param[in] timeout_ms 超时毫秒数 (0=不等待)
 * @return 成功返回 MINI_OK, DMA 不可用返回 MINI_ERR_NOTSUPP, 失败返回 MINI_ERR_*
 */
mt_err_t hal_uart_write_dma(struct hal_uart_dev *pdev, const uint8_t *data, size_t len,
			    uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
/**
 * @brief 终止正在进行的 UART DMA 传输
 * @param[in] pdev UART 设备对象指针
 * @return 成功返回 MINI_OK, 无进行中传输返回 MINI_ERR_INVAL
 */
mt_err_t hal_uart_dma_abort(struct hal_uart_dev *pdev) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 注册 UART RX 中断通知回调 (运行期)
 * @param[in] host UART 主机对象指针
 * @param[in] cb   回调函数 (ISR 上下文, NULL 表示清除)
 * @param[in] user 回调用户数据
 * @return 成功返回 MINI_OK, host 为空返回 MINI_ERR_INVAL
 */
MINI_STATIC_INLINE mt_err_t hal_uart_set_rx_callback(struct hal_uart_bus_host *host,
						     hal_uart_rx_isr_cb_t cb, void *user)
{
	if (!host)
		return MINI_ERR_INVAL;
	host->rx_cb   = cb;
	host->rx_user = user;
	return MINI_OK;
}

/**
 * @brief 供板级 USARTx_IRQHandler 在清标志读出字节后调用: 写入 rx_fifo 并触发可选回调
 * @param[in] host UART 主机对象指针
 * @param[in] byte 硬件接收到的单字节
 */
MINI_STATIC_INLINE void hal_uart_rx_put_isr(struct hal_uart_bus_host *host, uint8_t byte)
{
	if (!host)
		return;
	if (fifo_uni_write_block(&host->rx_fifo, &byte, 1U, NULL) != 0)
		host->rx_dropped++;
	if (host->rx_cb)
		host->rx_cb(host, byte, host->rx_user);
}

#ifdef __cplusplus
}
#endif

#endif /* HAL_UART_H */
