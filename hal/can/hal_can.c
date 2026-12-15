/**
 * @file hal_can.c
 * @author H-000-H
 * @brief CAN HAL 弱符号默认桩 — 板级提供强实现覆盖
 * @note  移植时直接复制本文件为板级强实现, 按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +------------------------------------------------------------------------------------------------+
 * | VFS (vfs-can.c) DTS -> HAL 字段映射                                                            |
 * +------+---------------------------------------------+-------------------------------------------+
 * | 级别 | DTS 属性                                    | HAL 配置字段                              |
 * +------+---------------------------------------------+-------------------------------------------+
 * | 必选 | can-base / can-clk                          | cfg.can / cfg.can_clk_periph              |
 * | 必选 | tx-{port,pin,clk,af} / rx-{port,pin,clk,af} | cfg.tx.* / cfg.rx.*                       |
 * | 可选 | tx/rx-{output-type,speed,mode,pull}         | cfg.{tx,rx}.*                             |
 * | 可选 | irqn / irq-priority / it-enable             | cfg.{irqn,irq_priority,it_enable}         |
 * | 可选 | prescaler / mode / sjw / bs1 / bs2          | cfg.{prescaler,mode,sjw,bs1,bs2}          |
 * | 可选 | auto-{bus-off,wakeup,retransmit}            | cfg.auto_*                                |
 * | 可选 | rx-fifo-locked / tx-fifo-prio / tt-mode     | cfg.{rx_fifo_locked,tx_fifo_prio,tt_mode} |
 * +------+---------------------------------------------+-------------------------------------------+
 */

#include "hal_can.h"

#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件提供强实现, 缺失直接链接报错。 */
#else
/**
 * @brief 初始化 CAN 总线主机对象 (can_bus_host_init 调用, 仅绑定与缓存)
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 缓存 host->can 与 cfg 并置 host->bus_ready=false; 支持重复调用恢复配置。
 *        - 不应做: 不得在此退出 INIT 模式上线通信 (硬件上线由 hal_can_hw_open 负责)。
 */
MINI_WEAK mt_err_t hal_can_bus_host_init(struct hal_can_bus_host *host, int hw_idx,
					 const struct hal_can_bus_config *cfg)
{
	(void)host;
	(void)hw_idx;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 反初始化 CAN 总线主机对象
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 清 host->bus_ready=false 并关闭控制器时钟/资源。
 *        - 不应做: 若同控制器族共享消息 RAM 或时钟, 不得破坏其它活跃节点 (如 FDCAN1/FDCAN2)。
 */
MINI_WEAK mt_err_t hal_can_bus_host_deinit(struct hal_can_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 打开 CAN 硬件控制器 (支持引用计数嵌套)
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 首次打开 (ref_count 0->1) 时配置引脚复用、位定时、工作模式 (含回环) 及互不重叠的消息 RAM 分片,
 *          退出 INIT 模式并置 bus_ready=true; 嵌套打开仅递增 ref_count 并返回 MINI_OK。
 *        - 不应做: 嵌套打开时不得重新复位控制器或丢失已配置好的过滤器。
 */
MINI_WEAK mt_err_t hal_can_hw_open(struct hal_can_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 关闭 CAN 硬件控制器 (支持引用计数嵌套)
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 递减 ref_count, 仅当 ref_count 归零时才切回 INIT 模式并清 bus_ready=false。
 *        - 不应做: ref_count>0 时不得提前关闭总线或清除 bus_ready, 且关闭归零后须支持再次 hw_open 上线。
 */
MINI_WEAK mt_err_t hal_can_hw_close(struct hal_can_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 发送一帧 CAN 报文
 * @note  平台内部约定:
 *        - 应做: host==NULL、frame==NULL、非法 DLC (>8) 或携带 CAN_ERR_FLAG 返回 MINI_ERR_INVAL;
 *          支持标准帧与扩展帧 (保留 CAN_EFF_FLAG), 正常模式下发送方不得自收。
 *        - 不应做: 不得修改调用方传入的 const frame 结构体, 也不得在发送超时时卡死硬件邮箱。
 */
MINI_WEAK mt_err_t hal_can_transmit(struct hal_can_bus_host *host, const struct can_frame *frame,
				    uint32_t timeout_ms)
{
	(void)host;
	(void)frame;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 从指定 RX FIFO 接收一帧 CAN 报文
 * @note  平台内部约定:
 *        - 应做: host==NULL、frame==NULL 或非法 fifo 索引返回 MINI_ERR_INVAL;
 *          空 FIFO 时 timeout_ms==0 返回 MINI_ERR_AGAIN, timeout_ms>0 超时返回 MINI_ERR_TIMEOUT; 扩展帧须完整还原 29 位 ID 与 CAN_EFF_FLAG。
 *        - 不应做: 不得混淆 FIFO0 与 FIFO1, 也不得在 timeout_ms==0 时阻塞等待。
 */
MINI_WEAK mt_err_t hal_can_receive(struct hal_can_bus_host *host, struct can_frame *frame,
				   uint32_t fifo, uint32_t timeout_ms)
{
	(void)host;
	(void)frame;
	(void)fifo;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 配置 CAN 接收过滤器与 FIFO 路由
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 filter==NULL 返回 MINI_ERR_INVAL; 按 filter->fifo 将匹配报文路由至 FIFO0 或 FIFO1。
 *        - 不应做: 若需短暂进 INIT/配置模式改写过滤器, 不得在退出时意外丢失回环或原有工作模式。
 */
MINI_WEAK mt_err_t hal_can_filter_config(struct hal_can_bus_host	    *host,
					 const struct hal_can_filter_config *filter)
{
	(void)host;
	(void)filter;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 获取 CAN 控制器错误状态与计数
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 out_state==NULL 返回 MINI_ERR_INVAL; 通过 HAL_CAN_DIAG_* 编码返回总线错误状态与 REC/TEC。
 *        - 不应做: 不得在查询状态时清除控制器错误标志或复位总线。
 */
MINI_WEAK mt_err_t hal_can_get_state(struct hal_can_bus_host *host, uint32_t *out_state)
{
	(void)host;
	(void)out_state;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */

/* -------------------------------------------------------------------------- */
/* 协议超集钩子弱默认实现                                                     */
/* -------------------------------------------------------------------------- */
/* 钩子是 VFS 路径上的可选扩展点, 默认透传即普通 Classic CAN。                */
/* 放在 ESP 条件编译之外: 即使 HAL 主体由板级强实现接管, 钩子仍需默认实现。   */

MINI_WEAK int can_hook_on_open(struct device *pdev)
{
	(void)pdev;
	return MINI_OK;
}

MINI_WEAK int can_hook_on_close(struct device *pdev)
{
	(void)pdev;
	return MINI_OK;
}

MINI_WEAK int can_hook_pre_tx(struct device *pdev, struct can_frame *frame)
{
	(void)pdev;
	(void)frame;
	return MINI_OK;
}

MINI_WEAK int can_hook_post_tx(struct device *pdev, const struct can_frame *frame, int tx_ret)
{
	(void)pdev;
	(void)frame;
	return tx_ret;
}

MINI_WEAK int can_hook_filter_match(struct device *pdev, const struct can_frame *frame)
{
	(void)pdev;
	(void)frame;
	return MINI_OK;
}

MINI_WEAK int can_hook_on_rx(struct device *pdev, struct can_frame *frame)
{
	(void)pdev;
	(void)frame;
	return MINI_OK;
}

MINI_WEAK int can_hook_on_err(struct device *pdev, int err)
{
	(void)pdev;
	(void)err;
	return MINI_OK;
}
