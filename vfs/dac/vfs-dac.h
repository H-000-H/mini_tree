/**
 * @file vfs-dac.h
 * @author H-000-H
 * @brief vfs-dac 头文件
 * @note DAC VFS — DAC 子系统 VFS 层
 * @note 架构位置: [VFS Layer (本文件)] → HAL Layer
 * @note 职责: file_operations 挂载 + dev_lifecycle (互斥/引用计数) + DTS 解析; I/O 全走 HAL 层。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef VFS_DAC_H
#define VFS_DAC_H

#include "compiler_compat.h"
#include "hal_dac.h"
#include "status.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct vfs_dac_arg_t {
	uint32_t	value;	   /**< DAC 输出值 / 校准偏移量 (按 bits 指定的输入位宽) */
	uint32_t	remaining; /**< DMA 剩余未发送数据个数 */
	uint32_t	len;	   /**< DMA 写入长度 */
	const uint16_t *data;	   /**< DMA 波形数据指针 */
	uint32_t pause; /**< 0 = 恢复, 非 0 = 暂停 (DAC_CMD_DMA_PAUSE / DAC_CMD_BASE_PAUSE) */
	uint32_t bits;	/**< 本次输入位宽 (0 = 用设备 DTS resolution-bits, 缺省 12) */
};
typedef struct vfs_dac_arg_t vfs_dac_arg;

/**
 * @brief Fast Path: 单点写入 DAC 输出值
 * @param[in] pdev DAC 设备指针
 * @param[in] value 目标输出值 (0..4095 对应 12 位分辨率)
 * @return 成功返回 MINI_OK, pdev 为空返回 MINI_ERR_INVAL
 */
MINI_STATIC_INLINE mt_err_t vfs_write_dac_value(hal_dac_device *pdev, uint32_t value)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	return hal_dac_set_value(pdev, value);
}

/**
 * @brief Fast Path: 读取当前 DAC 寄存器锁存值
 * @param[in] pdev DAC 设备指针
 * @param[out] out_val 回传当前输出值
 * @return 成功返回 MINI_OK, pdev 或 out_val 为空返回 MINI_ERR_INVAL
 */
MINI_STATIC_INLINE mt_err_t vfs_read_dac_value(hal_dac_device *pdev, uint32_t *out_val)
{
	if (!pdev || !out_val)
		return MINI_ERR_INVAL;
	return hal_dac_get_value(pdev, out_val);
}

/* -------------------------------------------------------------------------- */
/* IOCTL 命令控制字定义 */
/* -------------------------------------------------------------------------- */
#define DAC_CMD_BASE MINI_MAGIC_REGISTER(DAC)
#define DAC_CMD_WRITE_VALUE (DAC_CMD_BASE + 1)	    /**< 单点写入并立即同步触发输出 (按 bits 缩放) */
#define DAC_CMD_GET_VALUE (DAC_CMD_BASE + 2)	    /**< 读取当前寄存器锁存的值 (硬件满量程域) */
#define DAC_CMD_CALIBRATE_OFFSET (DAC_CMD_BASE + 3) /**< 软件偏移校准 (value 为有符号偏移, bits 为输入位宽) */
#define DAC_CMD_DMA_PAUSE (DAC_CMD_BASE + 4)	    /**< DMA 模式暂停/恢复 */
#define DAC_CMD_START (DAC_CMD_BASE + 5)	    /**< 启动 DAC 输出 */
#define DAC_CMD_FORCE_STOP (DAC_CMD_BASE + 6)	    /**< 强制停止 DAC 输出 */
#define DAC_CMD_DMA_WRITE_BUFFER (DAC_CMD_BASE + 7) /**< DMA 写入波形数据 */
#define DAC_CMD_BASE_PAUSE (DAC_CMD_BASE + 8)	    /**< 非 DMA 暂停/恢复 */
#define DAC_CMD_SET_DMA_CB (DAC_CMD_BASE + 9)	    /**< 注册 DMA 通知回调 (vfs_dac_dma_cb_arg) */
#define DAC_CMD_COUNT 9

struct vfs_dac_dma_cb_arg {
	hal_dac_dma_cb_t cb;   /**< DMA 中断通知回调 (ISR 上下文) */
	void		*user; /**< 回调用户数据 */
};

struct device;
hal_dac_device *vfs_dac_get_hal_dev(struct device *pdev);
mt_err_t	vfs_dac_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_dac_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* VFS_DAC_H */
