/**
 * @file hal_can_esp.c
 * @brief ESP 全系列 CAN (TWAI) HAL (基于 ESP-IDF v6.1 esp_twai.h / esp_twai_onchip.h 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - cfg.can = 控制器索引; tx.pin / rx.pin = SoC GPIO 编号
 *        - cfg.prescaler 承载 bitrate (Hz, 默认 500000); mode: 0=normal, 1=loopback, 2=listen-only
 *        - 按最新 hal_can_hw_open / hal_can_hw_close 引用计数契约实现; RX 经 ISR 回调入 FreeRTOS 队列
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
#include "soc/soc_caps.h"
#include "status.h"

#if defined(SOC_TWAI_CONTROLLER_NUM) && (SOC_TWAI_CONTROLLER_NUM > 0)
#include "dt_config_gen.h"
#include "esp_err.h"
#include "esp_twai.h"
#include "esp_twai_onchip.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#ifndef DTC_GEN_CAN_HOST_MAX
#define DTC_GEN_CAN_HOST_MAX SOC_TWAI_CONTROLLER_NUM
#endif

#undef HAL_CAN_HOST_MAX
#define HAL_CAN_HOST_MAX   DTC_GEN_CAN_HOST_MAX
#define ESP_CAN_RX_Q_DEPTH 16

struct esp_can_host_ctx
{
	twai_node_handle_t	 node;
	QueueHandle_t		 rx_q;
	struct hal_can_bus_host *host;
	uint8_t			 used;
};

static struct esp_can_host_ctx s_can_ctx[HAL_CAN_HOST_MAX];

static mt_err_t esp_can_map_err(esp_err_t err)
{
	if (err == ESP_OK)
		return MINI_OK;
	if (err == ESP_ERR_TIMEOUT)
		return MINI_ERR_TIMEOUT;
	if (err == ESP_ERR_INVALID_ARG)
		return MINI_ERR_INVAL;
	if (err == ESP_ERR_INVALID_STATE)
		return MINI_ERR_BUSY;
	return MINI_ERR_IO;
}

static struct esp_can_host_ctx *esp_can_ctx_get(const struct hal_can_bus_host *host)
{
	if ((host == NULL) || (host->hw_idx < 0) || (host->hw_idx >= HAL_CAN_HOST_MAX))
		return NULL;
	return &s_can_ctx[host->hw_idx];
}

static bool esp_can_on_rx_done(twai_node_handle_t handle, const twai_rx_done_event_data_t *edata,
			       void *user_ctx)
{
	struct esp_can_host_ctx *ctx = (struct esp_can_host_ctx *)user_ctx;
	twai_frame_t		 rx;
	uint8_t			 buf[CAN_MAX_DLEN];
	struct can_frame	 frame;
	BaseType_t		 hp = pdFALSE;

	MINI_UNUSED_PARAM(edata);
	if ((ctx == NULL) || (ctx->rx_q == NULL))
		return false;

	MINI_IGNORE_RESULT(mini_mem_set(&rx, 0, sizeof(rx)));
	MINI_IGNORE_RESULT(mini_mem_set(&frame, 0, sizeof(frame)));
	rx.buffer     = buf;
	rx.buffer_len = sizeof(buf);

	if (twai_node_receive_from_isr(handle, &rx) != ESP_OK)
		return false;

	frame.can_dlc = (uint8_t)((rx.header.dlc > CAN_MAX_DLEN) ? CAN_MAX_DLEN : rx.header.dlc);
	frame.can_id  = rx.header.id & (rx.header.ide ? CAN_EFF_MASK : CAN_SFF_MASK);
	if (rx.header.ide)
		frame.can_id |= CAN_EFF_FLAG;
	if (rx.header.rtr)
		frame.can_id |= CAN_RTR_FLAG;
	if (frame.can_dlc > 0U)
		MINI_IGNORE_RESULT(mini_mem_copy(frame.data, buf, frame.can_dlc));

	(void)xQueueSendFromISR(ctx->rx_q, &frame, &hp);
	return hp == pdTRUE;
}

static void esp_can_hw_release(struct esp_can_host_ctx *ctx)
{
	if (ctx == NULL)
		return;
	if (ctx->node != NULL)
	{
		MINI_IGNORE_RESULT(twai_node_disable(ctx->node));
		MINI_IGNORE_RESULT(twai_node_delete(ctx->node));
	}
	if (ctx->rx_q != NULL)
		vQueueDelete(ctx->rx_q);
	MINI_IGNORE_RESULT(mini_mem_set(ctx, 0, sizeof(*ctx)));
}

/* -------------------------------------------------------------------------- */
/* HAL 接口                                                                    */
/* -------------------------------------------------------------------------- */

mt_err_t hal_can_bus_host_init(struct hal_can_bus_host *host, int hw_idx,
			       const struct hal_can_bus_config *cfg)
{
	if ((host == NULL) || (cfg == NULL) || (hw_idx < 0) || (hw_idx >= HAL_CAN_HOST_MAX))
		return MINI_ERR_INVAL;

	/* 若同 hw_idx 此前已打开且未 deinit, 先释放 TWAI 节点与 rx_q 防止泄漏 */
	if (s_can_ctx[hw_idx].used != 0U)
	{
		struct esp_can_host_ctx *ctx = &s_can_ctx[hw_idx];
		if (ctx->node != NULL)
		{
			MINI_IGNORE_RESULT(twai_node_disable(ctx->node));
			MINI_IGNORE_RESULT(twai_node_delete(ctx->node));
		}
		if (ctx->rx_q != NULL)
			vQueueDelete(ctx->rx_q);
		MINI_IGNORE_RESULT(mini_mem_set(ctx, 0, sizeof(*ctx)));
	}

	MINI_IGNORE_RESULT(mini_mem_set(host, 0, sizeof(*host)));
	host->cfg	= *cfg;
	host->can	= cfg->can;
	host->hw_idx	= hw_idx;
	host->bus_ready = true;
	host->hw_inited = false;
	host->ref_count = 0;
	return MINI_OK;
}

mt_err_t hal_can_bus_host_deinit(struct hal_can_bus_host *host)
{
	struct esp_can_host_ctx *ctx;

	if (host == NULL)
		return MINI_ERR_INVAL;

	ctx = esp_can_ctx_get(host);
	if ((ctx != NULL) && (ctx->used != 0U))
		esp_can_hw_release(ctx);

	host->hw_inited = false;
	host->bus_ready = false;
	host->ref_count = 0;
	return MINI_OK;
}

mt_err_t hal_can_hw_open(struct hal_can_bus_host *host)
{
	struct esp_can_host_ctx	 *ctx;
	twai_onchip_node_config_t ncfg;
	twai_event_callbacks_t	  cbs;
	esp_err_t		  err;

	if (host == NULL)
		return MINI_ERR_INVAL;

	ctx = esp_can_ctx_get(host);
	if (ctx == NULL)
		return MINI_ERR_INVAL;

	if (host->hw_inited && (ctx->used != 0U))
	{
		host->ref_count++;
		return MINI_OK;
	}

	MINI_IGNORE_RESULT(mini_mem_set(&ncfg, 0, sizeof(ncfg)));
	ncfg.io_cfg.tx		      = (gpio_num_t)host->cfg.tx.pin;
	ncfg.io_cfg.rx		      = (gpio_num_t)host->cfg.rx.pin;
	ncfg.io_cfg.quanta_clk_out    = GPIO_NUM_NC;
	ncfg.io_cfg.bus_off_indicator = GPIO_NUM_NC;
	ncfg.bit_timing.bitrate	      = (host->cfg.prescaler != 0U) ? host->cfg.prescaler : 500000U;
	ncfg.bit_timing.sp_permill =
		(uint16_t)((host->cfg.bs1 != 0U) ? host->cfg.bs1 : 875U);
	ncfg.tx_queue_depth = 8;
	ncfg.fail_retry_cnt = (host->cfg.auto_retransmit != 0U) ? -1 : 0;

	if (host->cfg.mode == 1U)
		ncfg.flags.enable_loopback = 1;
	else if (host->cfg.mode == 2U)
		ncfg.flags.enable_listen_only = 1;

	ctx->rx_q = xQueueCreate(ESP_CAN_RX_Q_DEPTH, sizeof(struct can_frame));
	if (ctx->rx_q == NULL)
		return MINI_ERR_NOMEM;

	err = twai_new_node_onchip(&ncfg, &ctx->node);
	if (err != ESP_OK)
	{
		vQueueDelete(ctx->rx_q);
		ctx->rx_q = NULL;
		return esp_can_map_err(err);
	}

	MINI_IGNORE_RESULT(mini_mem_set(&cbs, 0, sizeof(cbs)));
	cbs.on_rx_done = esp_can_on_rx_done;
	err	       = twai_node_register_event_callbacks(ctx->node, &cbs, ctx);
	if (err != ESP_OK)
	{
		esp_can_hw_release(ctx);
		return esp_can_map_err(err);
	}

	err = twai_node_enable(ctx->node);
	if (err != ESP_OK)
	{
		esp_can_hw_release(ctx);
		return esp_can_map_err(err);
	}

	ctx->host	= host;
	ctx->used	= 1U;
	host->hw_inited = true;
	host->ref_count = 1;
	return MINI_OK;
}

mt_err_t hal_can_hw_close(struct hal_can_bus_host *host)
{
	struct esp_can_host_ctx *ctx;

	if (host == NULL)
		return MINI_ERR_INVAL;
	if (!host->hw_inited || (host->ref_count <= 0))
		return MINI_OK;

	host->ref_count--;
	if (host->ref_count > 0)
		return MINI_OK;

	ctx = esp_can_ctx_get(host);
	if (ctx != NULL)
		esp_can_hw_release(ctx);

	host->hw_inited = false;
	return MINI_OK;
}

mt_err_t hal_can_transmit(struct hal_can_bus_host *host, const struct can_frame *frame,
			  uint32_t timeout_ms)
{
	struct esp_can_host_ctx *ctx;
	twai_frame_t		 tx;
	twai_frame_header_t	 hdr;
	uint8_t			 buf[CAN_MAX_DLEN];
	esp_err_t		 err;

	if ((host == NULL) || (frame == NULL))
		return MINI_ERR_INVAL;
	if ((frame->can_id & CAN_ERR_FLAG) != 0U)
		return MINI_ERR_INVAL;
	if (frame->can_dlc > CAN_MAX_DLEN)
		return MINI_ERR_INVAL;

	ctx = esp_can_ctx_get(host);
	if ((ctx == NULL) || (ctx->node == NULL) || !host->hw_inited)
		return MINI_ERR_NODEV;

	MINI_IGNORE_RESULT(mini_mem_set(&hdr, 0, sizeof(hdr)));
	hdr.id	= frame->can_id & (((frame->can_id & CAN_EFF_FLAG) != 0U) ? CAN_EFF_MASK : CAN_SFF_MASK);
	hdr.ide = ((frame->can_id & CAN_EFF_FLAG) != 0U) ? 1U : 0U;
	hdr.rtr = ((frame->can_id & CAN_RTR_FLAG) != 0U) ? 1U : 0U;
	hdr.dlc = frame->can_dlc;
	if (frame->can_dlc > 0U)
		MINI_IGNORE_RESULT(mini_mem_copy(buf, frame->data, frame->can_dlc));

	MINI_IGNORE_RESULT(mini_mem_set(&tx, 0, sizeof(tx)));
	tx.header     = hdr;
	tx.buffer     = buf;
	tx.buffer_len = frame->can_dlc;

	err = twai_node_transmit(ctx->node, &tx, (timeout_ms != 0U) ? (int)timeout_ms : 100);
	return esp_can_map_err(err);
}

mt_err_t hal_can_receive(struct hal_can_bus_host *host, struct can_frame *frame, uint32_t fifo,
			 uint32_t timeout_ms)
{
	struct esp_can_host_ctx *ctx;
	TickType_t		 ticks;

	MINI_UNUSED_PARAM(fifo);
	if ((host == NULL) || (frame == NULL))
		return MINI_ERR_INVAL;

	ctx = esp_can_ctx_get(host);
	if ((ctx == NULL) || (ctx->rx_q == NULL) || !host->hw_inited)
		return MINI_ERR_NODEV;

	ticks = (timeout_ms != 0U) ? pdMS_TO_TICKS(timeout_ms) : 0;
	if (xQueueReceive(ctx->rx_q, frame, ticks) != pdTRUE)
		return MINI_ERR_TIMEOUT;

	return MINI_OK;
}

mt_err_t hal_can_filter_config(struct hal_can_bus_host		  *host,
			       const struct hal_can_filter_config *filter)
{
	struct esp_can_host_ctx	 *ctx;
	twai_mask_filter_config_t mcfg;
	esp_err_t		  err;

	if ((host == NULL) || (filter == NULL))
		return MINI_ERR_INVAL;

	ctx = esp_can_ctx_get(host);
	if ((ctx == NULL) || (ctx->node == NULL) || !host->hw_inited)
		return MINI_ERR_NODEV;

	MINI_IGNORE_RESULT(mini_mem_set(&mcfg, 0, sizeof(mcfg)));
	mcfg.id	    = filter->id;
	mcfg.mask   = filter->mask;
	mcfg.is_ext = (filter->ide != 0U);

	MINI_IGNORE_RESULT(twai_node_disable(ctx->node));
	err = twai_node_config_mask_filter(ctx->node, (uint8_t)filter->bank, &mcfg);
	MINI_IGNORE_RESULT(twai_node_enable(ctx->node));
	return esp_can_map_err(err);
}

mt_err_t hal_can_get_state(struct hal_can_bus_host *host, uint32_t *out_state)
{
	struct esp_can_host_ctx *ctx;
	twai_node_status_t	 st;

	if ((host == NULL) || (out_state == NULL))
		return MINI_ERR_INVAL;

	ctx = esp_can_ctx_get(host);
	if ((ctx == NULL) || (ctx->node == NULL) || !host->hw_inited)
	{
		*out_state = HAL_CAN_STATE_STOPPED;
		return MINI_OK;
	}

	if (twai_node_get_info(ctx->node, &st, NULL) != ESP_OK)
		return MINI_ERR_IO;

	switch (st.state)
	{
	case TWAI_ERROR_ACTIVE:
		*out_state = HAL_CAN_STATE_ERROR_ACTIVE;
		break;
	case TWAI_ERROR_PASSIVE:
		*out_state = HAL_CAN_STATE_ERROR_PASSIVE;
		break;
	case TWAI_ERROR_BUS_OFF:
		*out_state = HAL_CAN_STATE_BUS_OFF;
		break;
	default:
		*out_state = HAL_CAN_STATE_STOPPED;
		break;
	}
	return MINI_OK;
}

#else /* !SOC_TWAI_CONTROLLER_NUM */

mt_err_t hal_can_bus_host_init(struct hal_can_bus_host *h, int i, const struct hal_can_bus_config *c) { MINI_UNUSED_PARAM(h); MINI_UNUSED_PARAM(i); MINI_UNUSED_PARAM(c); return MINI_ERR_NOTSUPP; }
mt_err_t hal_can_bus_host_deinit(struct hal_can_bus_host *h) { MINI_UNUSED_PARAM(h); return MINI_ERR_NOTSUPP; }
mt_err_t hal_can_hw_open(struct hal_can_bus_host *h) { MINI_UNUSED_PARAM(h); return MINI_ERR_NOTSUPP; }
mt_err_t hal_can_hw_close(struct hal_can_bus_host *h) { MINI_UNUSED_PARAM(h); return MINI_ERR_NOTSUPP; }
mt_err_t hal_can_transmit(struct hal_can_bus_host *h, const struct can_frame *f, uint32_t t) { MINI_UNUSED_PARAM(h); MINI_UNUSED_PARAM(f); MINI_UNUSED_PARAM(t); return MINI_ERR_NOTSUPP; }
mt_err_t hal_can_receive(struct hal_can_bus_host *h, struct can_frame *f, uint32_t fi, uint32_t t) { MINI_UNUSED_PARAM(h); MINI_UNUSED_PARAM(f); MINI_UNUSED_PARAM(fi); MINI_UNUSED_PARAM(t); return MINI_ERR_NOTSUPP; }
mt_err_t hal_can_filter_config(struct hal_can_bus_host *h, const struct hal_can_filter_config *fl) { MINI_UNUSED_PARAM(h); MINI_UNUSED_PARAM(fl); return MINI_ERR_NOTSUPP; }
mt_err_t hal_can_get_state(struct hal_can_bus_host *h, uint32_t *s) { MINI_UNUSED_PARAM(h); MINI_UNUSED_PARAM(s); return MINI_ERR_NOTSUPP; }

#endif /* SOC_TWAI_CONTROLLER_NUM */
