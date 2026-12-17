/**
 * @file vfs-dac.c
 * @author H-000-H
 * @brief DAC VFS 实现 — DAC 子系统 VFS 层实现文件
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-dac.h"

#include "board_config.h"
#include "board_define_dac.h"
#include "buffer.h"
#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "driver.h"
#include "dt_config_gen.h"
#include "mini_slot.h"
#include "status.h"
#include "system_log.h"

/* 池/缓冲/字段宽度宏见 board_define_dac.h (数量由 DTS 节点数自动生成) */
static const char *const tag = "vfs-dac";

struct vfs_dac_priv {
	struct file_operations		   ops;	   /**< VFS 操作表 */
	struct hal_dac_host_cfg		   cfg;	   /**< host 配置 (DTSI 直投) */
	struct hal_dac_platform_unique_cfg unique; /**< 平台特有配置 */
	struct hal_dac_dev		   dac;	   /**< HAL DAC 设备 */
	struct fifo_spsc dma_fifo; /**< DMA 模式 FIFO 句柄 (dma_enable 时由 probe 初始化) */
	/* 标量放在 32B 对齐大数组之前, 正好填满对齐空隙, 去掉结构体尾部 32B 填充 */
	uint32_t resolution_bits; /**< 硬件满量程位宽 (DTS resolution-bits, 缺省 12) */
	int32_t	 offset_q16;	  /**< 软件偏移, 以输入满量程归一化的 Q16.16 定点 */
	int	 pool_idx;	  /**< 池索引 */
	fifo_data_type
		dma_data_buf[DAC_DMA_BUFFER_SIZE] MINI_ALIGNED(32); /**< DMA 波形数据缓冲区 */
};

/* 输入位宽 / 硬件位宽的合法范围 (16 位足够覆盖所有片上 DAC) */
#define DAC_BITS_MIN 1U
#define DAC_BITS_MAX 16U
#define DAC_BITS_DEFAULT 12U

static struct vfs_dac_priv	      dac_priv_pool[DAC_VFS_DEVICE_COUNT] MINI_ALIGNED(4);
static uint8_t			      dac_priv_used[DAC_VFS_DEVICE_COUNT] MINI_ALIGNED(4);
static mini_slot_t dac_priv_pool_ctrl MINI_ALIGNED(4);

/**
 * @brief DAC Ioctl 命令处理函数指针类型
 */
typedef mt_err_t (*dac_cmd_handler_t)(struct vfs_dac_priv *priv, void *arg, size_t arg_len);

typedef struct {
	dac_cmd_handler_t handler;
} dac_ioctl_map_t;

/* -------------------------------------------------------------------------- */
/* ioctl 命令处理函数 — 每个函数封装一个 HAL 调用 */
/* -------------------------------------------------------------------------- */

/**
 * @brief 取本次输入位宽 (0 = 用设备默认)
 * @param[in] priv DAC 私有数据指针
 * @param[in] bits 调用方传入的位宽
 * @return 合法位宽; 非法返回 0
 */
static uint32_t dac_input_bits(const struct vfs_dac_priv *priv, uint32_t bits)
{
	uint32_t out = (bits != 0U) ? bits : priv->resolution_bits;

	return (out >= DAC_BITS_MIN && out <= DAC_BITS_MAX) ? out : 0U;
}

/**
 * @brief 把输入域码值用定点比例缩放到硬件满量程域
 * @param[in] code 输入域码值
 * @param[in] in_bits 输入位宽
 * @param[in] hw_bits 硬件位宽
 * @return 硬件域码值 (四舍五入)
 */
static uint32_t dac_scale_code(uint32_t code, uint32_t in_bits, uint32_t hw_bits)
{
	const uint64_t in_full = (1ULL << in_bits) - 1ULL;
	const uint64_t hw_full = (1ULL << hw_bits) - 1ULL;

	if (in_full == 0ULL)
		return 0U;
	if (code > in_full)
		code = (uint32_t)in_full;

	/* 定点比例: hw = code * hw_full / in_full (64 位中间值 + 四舍五入) */
	return (uint32_t)(((uint64_t)code * hw_full + in_full / 2ULL) / in_full);
}

/**
 * @brief 应用一次写值: 输入位宽缩放 + Q16 偏移 + 硬件满量程钳位
 * @param[in] priv DAC 私有数据指针
 * @param[in] dac_arg 参数 (value / bits)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t dac_apply_value(struct vfs_dac_priv *priv, const vfs_dac_arg *dac_arg)
{
	uint32_t in_bits;
	uint32_t hw_full;
	uint32_t hw_code;
	int32_t	 out;

	in_bits = dac_input_bits(priv, dac_arg->bits);
	if (in_bits == 0U)
		return MINI_ERR_INVAL;

	hw_full = (uint32_t)((1ULL << priv->resolution_bits) - 1ULL);
	hw_code = dac_scale_code(dac_arg->value, in_bits, priv->resolution_bits);

	/* 偏移按输入满量程归一化保存, 这里换算到硬件域并叠加 */
	out = (int32_t)hw_code +
	      (int32_t)(((int64_t)priv->offset_q16 * (int32_t)hw_full + 32768) / 65536);
	if (out < 0)
		out = 0;
	else if ((uint32_t)out > hw_full)
		out = (int32_t)hw_full;

	return hal_dac_set_value(&priv->dac, (uint32_t)out);
}

/**
 * @brief DAC 命令: 写入 DAC 输出值 (按 bits 缩放 + 叠加 Q16 偏移)
 * @param[in] priv DAC 私有数据指针
 * @param[in] arg vfs_dac_arg 参数指针
 * @param[in] arg_len 参数长度
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t dac_cmd_write_value(struct vfs_dac_priv *priv, void *arg, size_t arg_len)
{
	if (!arg || arg_len < sizeof(vfs_dac_arg))
		return MINI_ERR_INVAL;

	return dac_apply_value(priv, (const vfs_dac_arg *)arg);
}

/**
 * @brief DAC 命令: 读取 DAC 当前输出值
 * @param[in] priv DAC 私有数据指针
 * @param[in] arg vfs_dac_arg 输出参数指针
 * @param[in] arg_len 参数长度
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t dac_cmd_get_value(struct vfs_dac_priv *priv, void *arg, size_t arg_len)
{
	if (!arg || arg_len < sizeof(vfs_dac_arg))
		return MINI_ERR_INVAL;
	return hal_dac_get_value(&priv->dac, &((vfs_dac_arg *)arg)->value);
}

/**
 * @brief DAC 命令: 软件偏移校准 (value 为有符号偏移, 按 bits 输入位宽归一化为 Q16)
 * @param[in] priv DAC 私有数据指针
 * @param[in] arg vfs_dac_arg 参数指针 (value = 偏移量, bits = 输入位宽)
 * @param[in] arg_len 参数长度
 * @return 成功返回 MINI_OK, 参数非法返回 MINI_ERR_INVAL
 */
static mt_err_t dac_cmd_calibrate_offset(struct vfs_dac_priv *priv, void *arg, size_t arg_len)
{
	const vfs_dac_arg *dac_arg;
	uint32_t	   in_bits;
	uint64_t	   in_full;

	if (!arg || arg_len < sizeof(vfs_dac_arg))
		return MINI_ERR_INVAL;

	dac_arg = (const vfs_dac_arg *)arg;
	in_bits = dac_input_bits(priv, dac_arg->bits);
	if (in_bits == 0U)
		return MINI_ERR_INVAL;

	in_full = (1ULL << in_bits) - 1ULL;
	/* 归一化到输入满量程的 Q16.16, 换输入位数后偏移比例保持不变 */
	priv->offset_q16 = (int32_t)(((int64_t)(int32_t)dac_arg->value * 65536) / (int64_t)in_full);

	MT_LOG_INFO(tag, "offset calibrated: code=%d bits=%u q16=%d", (int)(int32_t)dac_arg->value,
		    (unsigned)in_bits, (int)priv->offset_q16);
	return MINI_OK;
}

/**
 * @brief DAC 命令: DMA 模式暂停或恢复输出
 * @param[in] priv DAC 私有数据指针
 * @param[in] arg vfs_dac_arg 参数指针 (pause 非 0 暂停)
 * @param[in] arg_len 参数长度
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t dac_cmd_dma_pause(struct vfs_dac_priv *priv, void *arg, size_t arg_len)
{
	if (!arg || arg_len < sizeof(vfs_dac_arg))
		return MINI_ERR_INVAL;
	const vfs_dac_arg *arg_data = (const vfs_dac_arg *)arg;
	if (arg_data->pause)
		return hal_dac_dma_pause(&priv->dac);
	return hal_dac_resume(&priv->dac);
}

/**
 * @brief DAC 命令: 启动 DAC 输出
 * @param[in] priv DAC 私有数据指针
 * @param[in] arg 未使用
 * @param[in] arg_len 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t dac_cmd_start(struct vfs_dac_priv *priv, void *arg, size_t arg_len)
{
	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(arg_len);
	return hal_dac_start(&priv->dac);
}

/**
 * @brief DAC 命令: 强制停止 DAC 输出
 * @param[in] priv DAC 私有数据指针
 * @param[in] arg 未使用
 * @param[in] arg_len 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t dac_cmd_force_stop(struct vfs_dac_priv *priv, void *arg, size_t arg_len)
{
	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(arg_len);
	return hal_dac_force_stop(&priv->dac);
}

/**
 * @brief DAC 命令: 向 DMA 环形缓冲区写入波形数据
 * @param[in] priv DAC 私有数据指针
 * @param[in] arg vfs_dac_arg 参数指针 (data/len)
 * @param[in] arg_len 参数长度
 * @return 成功返回写入采样数 (int)len, 失败返回负数错误码
 */
static mt_err_t dac_cmd_dma_write_buffer(struct vfs_dac_priv *priv, void *arg, size_t arg_len)
{
	if (!arg || arg_len < sizeof(vfs_dac_arg))
		return MINI_ERR_INVAL;
	const vfs_dac_arg *arg_data = (const vfs_dac_arg *)arg;
	if (!arg_data->data || !arg_data->len)
		return MINI_ERR_INVAL;
	return hal_dac_write_dma_buffer(&priv->dac, arg_data->data, arg_data->len);
}

/**
 * @brief DAC 命令: 普通模式暂停或恢复输出
 * @param[in] priv DAC 私有数据指针
 * @param[in] arg vfs_dac_arg 参数指针 (pause 非 0 暂停)
 * @param[in] arg_len 参数长度
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t dac_cmd_base_pause(struct vfs_dac_priv *priv, void *arg, size_t arg_len)
{
	if (!arg || arg_len < sizeof(vfs_dac_arg))
		return MINI_ERR_INVAL;
	const vfs_dac_arg *arg_data = (const vfs_dac_arg *)arg;
	if (arg_data->pause)
		return hal_dac_base_pause(&priv->dac);
	return hal_dac_resume(&priv->dac);
}

static mt_err_t dac_cmd_set_dma_cb(struct vfs_dac_priv *priv, void *arg, size_t arg_len)
{
	const struct vfs_dac_dma_cb_arg *cb_arg = (const struct vfs_dac_dma_cb_arg *)arg;
	if (!priv || !cb_arg || arg_len < sizeof(*cb_arg))
		return MINI_ERR_INVAL;
	return hal_dac_set_dma_callback(&priv->dac, cb_arg->cb, cb_arg->user);
}

hal_dac_device *vfs_dac_get_hal_dev(struct device *pdev)
{
	if (!pdev || !pdev->ops)
		return NULL;
	return &container_of(pdev->ops, struct vfs_dac_priv, ops)->dac;
}

/* -------------------------------------------------------------------------- */
/* ioctl 命令映射表 — index = (cmd - DAC_CMD_BASE - 1), 与 DAC_CMD_* 编号一一对应 */
/* -------------------------------------------------------------------------- */

static const dac_ioctl_map_t dac_ioctl_map[DAC_CMD_COUNT] = {
	[DAC_CMD_WRITE_VALUE - DAC_CMD_BASE - 1]      = { dac_cmd_write_value },
	[DAC_CMD_GET_VALUE - DAC_CMD_BASE - 1]	      = { dac_cmd_get_value },
	[DAC_CMD_CALIBRATE_OFFSET - DAC_CMD_BASE - 1] = { dac_cmd_calibrate_offset },
	[DAC_CMD_DMA_PAUSE - DAC_CMD_BASE - 1]	      = { dac_cmd_dma_pause },
	[DAC_CMD_START - DAC_CMD_BASE - 1]	      = { dac_cmd_start },
	[DAC_CMD_FORCE_STOP - DAC_CMD_BASE - 1]	      = { dac_cmd_force_stop },
	[DAC_CMD_DMA_WRITE_BUFFER - DAC_CMD_BASE - 1] = { dac_cmd_dma_write_buffer },
	[DAC_CMD_BASE_PAUSE - DAC_CMD_BASE - 1]	      = { dac_cmd_base_pause },
	[DAC_CMD_SET_DMA_CB - DAC_CMD_BASE - 1]	      = { dac_cmd_set_dma_cb },
};

/**
 * @brief DAC Host VFS 私有数据池启动初始化
 */
mini_pre_execution(MINI_PRE_EXEC_PRIO_SEM_POOL) static void vfs_dac_priv_pool_init(void)
{
	MINI_IGNORE_RESULT(
		mini_slot_init(&dac_priv_pool_ctrl, dac_priv_used, DAC_VFS_DEVICE_COUNT));
}

/**
 * @brief 解析 DAC Host DTS 属性 (硬件直投值), 填入 hal_dac_host_cfg
 * @param[in] pdev 设备对象指针
 * @param[in] cfg 输出的 HAL 主机配置指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_dac_priv_parse_dts(struct device *pdev, struct hal_dac_host_cfg *cfg)
{
	int pin_arr[VFS_DAC_PIN_FIELD_COUNT];
	int dma_arr[VFS_DAC_DMA_FIELD_COUNT];

	static const struct device_int_prop_desc dac_props[] = {
		{ "dac-base", offsetof(struct hal_dac_host_cfg, dac_handle),
		  sizeof(((struct hal_dac_host_cfg *)0)->dac_handle), 1U },
		{ "dac-clk", offsetof(struct hal_dac_host_cfg, config.dac_clk_periph),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.dac_clk_periph), 1U },
		{ "channel", offsetof(struct hal_dac_host_cfg, config.channel),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.channel), 1U },
		{ "trigger-source", offsetof(struct hal_dac_host_cfg, config.trigger_source),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.trigger_source), 1U },
		{ "data-align", offsetof(struct hal_dac_host_cfg, config.data_align),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.data_align), 0U },
		{ "output-buf", offsetof(struct hal_dac_host_cfg, config.output_buf),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.output_buf), 0U },
		{ "dma-enable", offsetof(struct hal_dac_host_cfg, config.dma_enable),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.dma_enable), 0U },
		{ "it-enable", offsetof(struct hal_dac_host_cfg, config.it_enable),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.it_enable), 0U },
		{ "wave-auto-generation-mode",
		  offsetof(struct hal_dac_host_cfg, config.wave_auto_generation_mode),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.wave_auto_generation_mode), 0U },
		{ "wave-auto-generation-config",
		  offsetof(struct hal_dac_host_cfg, config.wave_auto_generation_config),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.wave_auto_generation_config), 0U },
		{ "sw-trigger", offsetof(struct hal_dac_host_cfg, config.dac_sw_trigger),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.dac_sw_trigger), 0U },
		{ "dma-data-align", offsetof(struct hal_dac_host_cfg, config.dma_data_align),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.dma_data_align), 0U },
		{ "irqn", offsetof(struct hal_dac_host_cfg, config.irqn),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.irqn), 0U },
		{ "irq-priority", offsetof(struct hal_dac_host_cfg, config.irq_priority),
		  sizeof(((struct hal_dac_host_cfg *)0)->config.irq_priority), 0U },
		{ "dma-irqn", offsetof(struct hal_dac_host_cfg, dma_cfg.dma_irqn),
		  sizeof(((struct hal_dac_host_cfg *)0)->dma_cfg.dma_irqn), 0U },
		{ "dma-irq-priority", offsetof(struct hal_dac_host_cfg, dma_cfg.dma_irq_priority),
		  sizeof(((struct hal_dac_host_cfg *)0)->dma_cfg.dma_irq_priority), 0U },
	};

	if (!pdev || !cfg)
		return MINI_ERR_INVAL;

	cfg->config.irqn      = -1;
	cfg->dma_cfg.dma_irqn = -1;
	if (device_read_int_props(pdev, dac_props, sizeof(dac_props) / sizeof(dac_props[0]), cfg) !=
	    MINI_OK)
		return MINI_ERR_INVAL;

	if (device_get_prop_int_array(pdev, "gpio-pin", pin_arr, VFS_DAC_PIN_FIELD_COUNT) ==
	    VFS_DAC_PIN_FIELD_COUNT) {
		cfg->gpio_cfg.port	  = (uintptr_t)pin_arr[0];
		cfg->gpio_cfg.pin	  = (uint16_t)pin_arr[1];
		cfg->gpio_cfg.clk_bus	  = (uint32_t)pin_arr[2];
		cfg->gpio_cfg.af	  = (uint32_t)pin_arr[3];
		cfg->gpio_cfg.output_type = (uint32_t)pin_arr[4];
		cfg->gpio_cfg.speed	  = (uint32_t)pin_arr[5];
		cfg->gpio_cfg.mode	  = (uint32_t)pin_arr[6];
		cfg->gpio_cfg.pull	  = (uint32_t)pin_arr[7];
	} else
		return MINI_ERR_INVAL;

#if !defined(DTC_GEN_DAC_DMA_USED) || DTC_GEN_DAC_DMA_USED
	if (cfg->config.dma_enable) {
		static const struct device_int_prop_desc dac_dma_props[] = {
			{ "dma-mode", offsetof(struct hal_dac_host_cfg, dma_cfg.dma_mode),
			  sizeof(((struct hal_dac_host_cfg *)0)->dma_cfg.dma_mode), 0U },
			{ "dma-fifo-mode",
			  offsetof(struct hal_dac_host_cfg, dma_cfg.dma_fifo_mode),
			  sizeof(((struct hal_dac_host_cfg *)0)->dma_cfg.dma_fifo_mode), 0U },
			{ "dma-mem-burst",
			  offsetof(struct hal_dac_host_cfg, dma_cfg.dma_mem_burst),
			  sizeof(((struct hal_dac_host_cfg *)0)->dma_cfg.dma_mem_burst), 0U },
			{ "dma-periph-burst",
			  offsetof(struct hal_dac_host_cfg, dma_cfg.dma_periph_burst),
			  sizeof(((struct hal_dac_host_cfg *)0)->dma_cfg.dma_periph_burst), 0U },
			{ "dma-direction",
			  offsetof(struct hal_dac_host_cfg, dma_cfg.dma_direction),
			  sizeof(((struct hal_dac_host_cfg *)0)->dma_cfg.dma_direction), 0U },
			{ "dma-periph-inc",
			  offsetof(struct hal_dac_host_cfg, dma_cfg.dma_periph_inc),
			  sizeof(((struct hal_dac_host_cfg *)0)->dma_cfg.dma_periph_inc), 0U },
			{ "dma-mem-inc", offsetof(struct hal_dac_host_cfg, dma_cfg.dma_mem_inc),
			  sizeof(((struct hal_dac_host_cfg *)0)->dma_cfg.dma_mem_inc), 0U },
			{ "dma-periph-data-size",
			  offsetof(struct hal_dac_host_cfg, dma_cfg.dma_periph_data_size),
			  sizeof(((struct hal_dac_host_cfg *)0)->dma_cfg.dma_periph_data_size),
			  0U },
			{ "dma-fifo-threshold",
			  offsetof(struct hal_dac_host_cfg, dma_cfg.dma_fifo_threshold),
			  sizeof(((struct hal_dac_host_cfg *)0)->dma_cfg.dma_fifo_threshold), 0U },
		};
		if (device_get_prop_int_array(pdev, "dma-cfg", dma_arr, VFS_DAC_DMA_FIELD_COUNT) !=
		    VFS_DAC_DMA_FIELD_COUNT)
			return MINI_ERR_INVAL;

		cfg->dma_cfg.dma_handle		= (uintptr_t)dma_arr[0];
		cfg->dma_cfg.dma_stream		= (uint32_t)dma_arr[1];
		cfg->dma_cfg.dma_channel	= (uint32_t)dma_arr[2];
		cfg->dma_cfg.dma_priority	= (uint32_t)dma_arr[3];
		cfg->dma_cfg.dma_buffer_size	= (uint32_t)dma_arr[4];
		cfg->dma_cfg.dma_data_size	= (uint32_t)dma_arr[5];
		cfg->dma_cfg.dma_fifo_is_enable = (uint32_t)dma_arr[6];

		MINI_IGNORE_RESULT(device_read_int_props(
			pdev, dac_dma_props, sizeof(dac_dma_props) / sizeof(dac_dma_props[0]),
			cfg));
	}
#endif

	return MINI_OK;
}

/**
 * @brief DAC 打开: 引用计数, 首次打开时 hal_dac_start
 * @param[in] pdev 设备对象指针
 * @param[in] arg 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_dac_open(struct device *pdev, uint32_t flags)
{
	struct vfs_dac_priv  *priv;
	struct dev_lifecycle *lc;
	int		      first;

	MINI_IGNORE_RESULT(flags);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct vfs_dac_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	first = dev_lc_open_begin(lc);
	if (first < 0)
		return first;

	if (first == 1) {
		if (hal_dac_start(&priv->dac) != MINI_OK) {
			dev_lc_open_abort(lc);
			return MINI_ERR_IO;
		}
	}

	dev_lc_open_end(lc);
	return MINI_OK;
}

/**
 * @brief DAC 关闭: 引用计数, 末次关闭时 hal_dac_force_stop 停止硬件
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_dac_close(struct device *pdev)
{
	struct vfs_dac_priv  *priv;
	struct dev_lifecycle *lc;
	int		      last;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct vfs_dac_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	last = dev_lc_close_begin(lc);
	if (last < 0)
		return last;

	if (last)
		MINI_IGNORE_RESULT(hal_dac_force_stop(&priv->dac));

	dev_lc_close_end(lc);
	return MINI_OK;
}

/**
 * @brief DAC 写: 通过 vfs_dac_arg.value 设置输出
 * @param[in] pdev 设备对象指针
 * @param[in] buf vfs_dac_arg 参数指针
 * @param[in] len 未使用
 * @param[in] timeout_ms 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static int vfs_dac_write(struct device *pdev, const void *buf, size_t len, uint32_t timeout_ms)
{
	struct vfs_dac_priv  *priv;
	struct dev_lifecycle *lc;
	int		      ret;
	const vfs_dac_arg    *dac_arg;

	MINI_IGNORE_RESULT(len);
	MINI_IGNORE_RESULT(timeout_ms);
	if (!pdev || !pdev->ops || !buf)
		return MINI_ERR_INVAL;

	dac_arg = (const vfs_dac_arg *)buf;
	lc	= device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	priv = container_of(pdev->ops, struct vfs_dac_priv, ops);
	ret  = dac_apply_value(priv, dac_arg);

	dev_lc_io_end(lc);
	return ret;
}

/**
 * @brief DAC 读: 通过 vfs_dac_arg.value 读取当前输出
 * @param[in] pdev 设备对象指针
 * @param[in] buf vfs_dac_arg 输出参数指针
 * @param[in] len 未使用
 * @param[in] timeout_ms 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static int vfs_dac_read(struct device *pdev, void *buf, size_t len, uint32_t timeout_ms)
{
	struct vfs_dac_priv  *priv;
	struct dev_lifecycle *lc;
	int		      ret;
	vfs_dac_arg	     *dac_arg;

	MINI_IGNORE_RESULT(len);
	MINI_IGNORE_RESULT(timeout_ms);
	if (!pdev || !pdev->ops || !buf)
		return MINI_ERR_INVAL;

	dac_arg = (vfs_dac_arg *)buf;
	lc	= device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	priv = container_of(pdev->ops, struct vfs_dac_priv, ops);
	ret  = hal_dac_get_value(&priv->dac, &dac_arg->value);

	dev_lc_io_end(lc);
	return ret;
}

/**
 * @brief DAC ioctl 派发入口
 * @param[in] pdev 设备对象指针
 * @param[in] cmd 控制命令
 * @param[in] arg 命令参数指针
 * @param[in] arg_len 参数长度
 * @param[in] timeout_ms 未使用
 * @return 成功返回 MINI_OK 或写入采样数, 未知命令返回 MINI_ERR_INVAL, 失败返回负数错误码
 */
static mt_err_t vfs_dac_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len,
			      uint32_t timeout_ms)
{
	struct vfs_dac_priv  *priv;
	struct dev_lifecycle *lc;
	int		      ret;
	dac_cmd_handler_t     handler = NULL;

	MINI_IGNORE_RESULT(timeout_ms);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	priv = container_of(pdev->ops, struct vfs_dac_priv, ops);

	int32_t offset = (int32_t)cmd - (int32_t)DAC_CMD_BASE;
	if (offset < 1 || offset > DAC_CMD_COUNT) {
		dev_lc_io_end(lc);
		return MINI_ERR_INVAL;
	}
	uint8_t index = (uint8_t)(offset - 1);

	handler = dac_ioctl_map[index].handler;
	if (handler != NULL)
		ret = handler(priv, arg, arg_len);
	else
		ret = MINI_ERR_INVAL;

	dev_lc_io_end(lc);
	return ret;
}

/**
 * @brief DAC 挂起: hal_dac_pause
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_dac_suspend(struct device *pdev)
{
	struct vfs_dac_priv  *priv;
	struct dev_lifecycle *lc;
	int		      ret;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	priv = container_of(pdev->ops, struct vfs_dac_priv, ops);
	ret  = hal_dac_pause(&priv->dac);

	dev_lc_io_end(lc);
	return ret;
}

/**
 * @brief DAC 恢复: hal_dac_resume
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_dac_resume(struct device *pdev)
{
	struct vfs_dac_priv  *priv;
	struct dev_lifecycle *lc;
	int		      ret;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	priv = container_of(pdev->ops, struct vfs_dac_priv, ops);
	ret  = hal_dac_resume(&priv->dac);

	dev_lc_io_end(lc);
	return ret;
}

/**
 * @brief DAC Host VFS 文件操作
 */
static const struct file_operations fops = {
	.close	 = vfs_dac_close,
	.open	 = vfs_dac_open,
	.ioctl	 = vfs_dac_ioctl,
	.read	 = vfs_dac_read,
	.write	 = vfs_dac_write,
	.suspend = vfs_dac_suspend,
	.resume	 = vfs_dac_resume,
};

/**
 * @brief DAC 探测: 解析 DTS, hal 初始化, 注册 fops
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
MINI_WEAK mt_err_t vfs_dac_probe(struct device *pdev)
{
	struct vfs_dac_priv *priv;
	int		     pool_idx;
	int		     ret;
	int		     private_cfg = 0;

	priv = (struct vfs_dac_priv *)device_pool_claim(pdev, MINI_TREE_DEVICE_MAGIC_OF(dac),
						       &dac_priv_pool_ctrl, dac_priv_pool,
						       sizeof(dac_priv_pool[0]), &pool_idx);
	if (!priv)
		return pdev ? MINI_ERR_NOMEM : MINI_ERR_INVAL;
	priv->pool_idx = pool_idx;

	if (vfs_dac_priv_parse_dts(pdev, &priv->cfg) != MINI_OK) {
		MT_LOG_ERROR(tag, "dts parse failed: %s", device_get_name(pdev));
		ret = MINI_ERR_INVAL;
		goto err_pool;
	}

	/* 硬件满量程位宽: DTS resolution-bits, 缺省 12; 越界回退默认值 */
	{
		int resolution = (int)DAC_BITS_DEFAULT;

		MINI_IGNORE_RESULT(device_get_prop_int(pdev, "resolution-bits", &resolution));
		if (resolution < (int)DAC_BITS_MIN || resolution > (int)DAC_BITS_MAX)
			resolution = (int)DAC_BITS_DEFAULT;
		priv->resolution_bits = (uint32_t)resolution;
	}

	MINI_IGNORE_RESULT(device_get_prop_int(pdev, "private-cfg", &private_cfg));
	priv->unique.private_cfg = (uintptr_t)private_cfg;

	if (priv->cfg.config.dma_enable) {
		if (fifo_init(&priv->dma_fifo, priv->dma_data_buf, DAC_DMA_BUFFER_SIZE) !=
		    BUFF_OK) {
			ret = MINI_ERR_INVAL;
			goto err_pool;
		}
		priv->cfg.dma_cfg.dma_fifo = &priv->dma_fifo;
	}

	ret = hal_dac_device_init(&priv->dac, &priv->cfg, &priv->unique);
	if (ret != MINI_OK) {
		MT_LOG_ERROR(tag, "hal_dac_device_init failed: %s", device_get_name(pdev));
		goto err_pool;
	}

	ret = hal_dac_init(&priv->dac);
	if (ret != MINI_OK) {
		MT_LOG_ERROR(tag, "hal_dac_init failed: %s", device_get_name(pdev));
		goto err_deinit;
	}

	priv->ops = fops;
	pdev->ops = &priv->ops;

	if (device_set_priv(pdev, priv) != MINI_OK) {
		ret = MINI_ERR_IO;
		goto err_deinit;
	}

	MT_LOG_INFO(tag, "probe OK %s", device_get_name(pdev));
	return MINI_OK;

err_deinit:
	pdev->ops = NULL;
	MINI_IGNORE_RESULT(hal_dac_close(&priv->dac));
err_pool:
	mini_mem_set(priv, 0, sizeof(*priv));
	MINI_IGNORE_RESULT(mini_slot_release(&dac_priv_pool_ctrl, pool_idx));
	return ret;
}

/**
 * @brief DAC 移除: remove_start → 排空 IO → force_stop/close → 归还私有池
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_dac_deinit_cb(struct device *pdev, void *ctx)
{
	struct vfs_dac_priv *priv = (struct vfs_dac_priv *)ctx;
	(void)pdev;

	MINI_IGNORE_RESULT(hal_dac_force_stop(&priv->dac));
	MINI_IGNORE_RESULT(hal_dac_close(&priv->dac));
	return MINI_OK;
}

MINI_WEAK mt_err_t vfs_dac_remove(struct device *pdev)
{
	struct vfs_dac_priv *priv;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct vfs_dac_priv, ops);
	return device_pool_remove(pdev, &dac_priv_pool_ctrl, dac_priv_pool,
				  sizeof(struct vfs_dac_priv), priv->pool_idx,
				  vfs_dac_deinit_cb);
}

DRIVER_REGISTER_WEAK(vfs_dac_priv, "mt-dac", vfs_dac_probe, vfs_dac_remove)
