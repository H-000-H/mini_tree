/**
 * @file hal_uart_esp.c
 * @brief ESP 全系列 UART HAL (基于 ESP-IDF driver/uart.h 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - cfg.uart 承载 uart_port_t (UART_NUM_0 / UART_NUM_1 / UART_NUM_2, 注意 UART_NUM_0 == 0 合法)
 *        - tx.pin / rx.pin 承载 SoC GPIO 编号; port / clk / af 不使用
 *        - 帧格式 (data_width / stop_bits / parity) 由 DTS 直投 ESP-IDF uart_config_t
 *        - 收发由 ESP-IDF uart_driver_install 内建环形缓冲与中断驱动管理; DMA 独立接口返回 NOTSUPP
 *
 * +----------------------------------------------------------------------------------------------+
 * | VFS (vfs-uart.c) DTS -> HAL 字段映射                                                         |
 * +------+---------------------------------------------+-----------------------------------------+
 * | 级别 | DTS 属性                                    | HAL 配置字段                            |
 * +------+---------------------------------------------+-----------------------------------------+
 * | 必选 | uart-base / uart-clk / uart-baud            | cfg.{uart,uart_clk_periph,baud_rate}    |
 * | 必选 | data-width / parity / stop-bits             | cfg.{data_width,parity,stop_bits}       |
 * | 必选 | tx-{port,pin,clk,af} / rx-{port,pin,clk,af} | cfg.tx.* / cfg.rx.*                     |
 * | 可选 | direction / hw-control / oversampling       | cfg.{direction,hw_control,oversampling} |
 * | 可选 | tx/rx-{output-type,speed,mode,pull}         | cfg.{tx,rx}.*                           |
 * | 可选 | irqn / irq-priority / it-enable             | cfg.{irqn,irq_priority,it_enable}       |
 * | 可选 | dma-cfg[15]                                 | cfg.dma_cfg.*                           |
 * +------+---------------------------------------------+-----------------------------------------+
 */

#include "hal_uart.h"

#include "compiler_compat.h"
#include "driver/uart.h"
#include "dt_config_gen.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "status.h"

#ifndef DTC_GEN_UART_MAX_XFER
#define DTC_GEN_UART_MAX_XFER 512U
#endif
#ifndef DTC_GEN_UART_TIMEOUT_MS
#define DTC_GEN_UART_TIMEOUT_MS 10U
#endif
#ifndef DTC_GEN_UART_EVENT_QUEUE
#define DTC_GEN_UART_EVENT_QUEUE 20U
#endif

#define ESP32_UART_RX_BUF	      ((int)((DTC_GEN_UART_MAX_XFER) > 256U ? (DTC_GEN_UART_MAX_XFER) : 256U))
#define ESP32_UART_TX_BUF	      ((int)((DTC_GEN_UART_MAX_XFER) > 256U ? (DTC_GEN_UART_MAX_XFER) : 256U))
#define ESP32_UART_EVENT_Q	      ((int)(DTC_GEN_UART_EVENT_QUEUE))
#define ESP32_UART_DEFAULT_TIMEOUT_MS ((uint32_t)(DTC_GEN_UART_TIMEOUT_MS))

static bool esp_uart_port_valid(uintptr_t port)
{
	return port < (uintptr_t)UART_NUM_MAX;
}

static uint32_t esp_uart_timeout_ms(uint32_t timeout_ms)
{
	return (timeout_ms != 0U) ? timeout_ms : ESP32_UART_DEFAULT_TIMEOUT_MS;
}

/* -------------------------------------------------------------------------- */
/* 设备生命周期                                                                */
/* -------------------------------------------------------------------------- */

mt_err_t hal_uart_dev_init(struct hal_uart_bus_host *host, const struct hal_uart_config *cfg)
{
	if ((host == NULL) || (cfg == NULL) || (cfg->baud_rate == 0U))
		return MINI_ERR_INVAL;
	if (!esp_uart_port_valid(cfg->uart))
		return MINI_ERR_INVAL;

	if (host->hw_inited && esp_uart_port_valid(host->cfg.uart) &&
	    uart_is_driver_installed((uart_port_t)host->cfg.uart))
		MINI_IGNORE_RESULT(uart_driver_delete((uart_port_t)host->cfg.uart));

	MINI_IGNORE_RESULT(mini_mem_set(host, 0, sizeof(*host)));
	host->cfg	= *cfg;
	host->uart	= cfg->uart;
	host->hw_inited = false;
	host->status	= 0;
	return MINI_OK;
}

mt_err_t hal_uart_dev_hw_open(struct hal_uart_bus_host *host)
{
	uart_config_t idf_cfg;
	QueueHandle_t queue = NULL;
	uart_port_t   port;
	esp_err_t     err;

	if ((host == NULL) || !esp_uart_port_valid(host->cfg.uart))
		return MINI_ERR_INVAL;
	if (host->hw_inited)
		return MINI_OK;

	port = (uart_port_t)host->cfg.uart;

	MINI_IGNORE_RESULT(mini_mem_set(&idf_cfg, 0, sizeof(idf_cfg)));
	idf_cfg.baud_rate = (int)host->cfg.baud_rate;
	idf_cfg.data_bits = (uart_word_length_t)host->cfg.data_width;
	idf_cfg.stop_bits = (uart_stop_bits_t)host->cfg.stop_bits;
	idf_cfg.parity	  = (uart_parity_t)host->cfg.parity;
	idf_cfg.flow_ctrl = (host->cfg.hw_control != 0U)
				    ? (uart_hw_flowcontrol_t)host->cfg.hw_control
				    : UART_HW_FLOWCTRL_DISABLE;
	idf_cfg.source_clk = UART_SCLK_DEFAULT;

	err = uart_param_config(port, &idf_cfg);
	if (err != ESP_OK)
		return MINI_ERR_IO;

	err = uart_set_pin(port, (int)host->cfg.tx.pin, (int)host->cfg.rx.pin, UART_PIN_NO_CHANGE,
			   UART_PIN_NO_CHANGE);
	if (err != ESP_OK)
		return MINI_ERR_IO;

	if (uart_is_driver_installed(port))
		MINI_IGNORE_RESULT(uart_driver_delete(port));

	err = uart_driver_install(port, ESP32_UART_RX_BUF, ESP32_UART_TX_BUF, ESP32_UART_EVENT_Q,
				  &queue, 0);
	if (err != ESP_OK)
		return MINI_ERR_IO;

	host->uart	 = host->cfg.uart;
	host->uart_queue = queue;
	host->hw_inited	 = true;
	host->status	 = 1;
	return MINI_OK;
}

mt_err_t hal_uart_dev_hw_close(struct hal_uart_bus_host *host)
{
	if ((host == NULL) || !esp_uart_port_valid(host->cfg.uart))
		return MINI_ERR_INVAL;
	if (!host->hw_inited)
		return MINI_OK;

	if (uart_driver_delete((uart_port_t)host->cfg.uart) != ESP_OK)
		return MINI_ERR_IO;

	host->hw_inited	 = false;
	host->uart_queue = NULL;
	host->status	 = 0;
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* 同步收发                                                                    */
/* -------------------------------------------------------------------------- */

mt_err_t hal_uart_write(struct hal_uart_dev *pdev, const uint8_t *data, size_t len,
			uint32_t timeout_ms)
{
	struct hal_uart_bus_host *host;
	uart_port_t		  port;
	int			  ret;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (data == NULL) || (len == 0U))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	if (!host->hw_inited || !esp_uart_port_valid(host->uart))
		return MINI_ERR_IO;

	port	     = (uart_port_t)host->uart;
	host->status = 2;
	ret	     = uart_write_bytes(port, (const char *)data, len);
	if ((ret < 0) || ((size_t)ret != len))
	{
		host->status = 3;
		return MINI_ERR_IO;
	}

	if (timeout_ms != 0U)
	{
		esp_err_t werr = uart_wait_tx_done(port, pdMS_TO_TICKS(timeout_ms));
		if (werr == ESP_ERR_TIMEOUT)
		{
			host->status = 3;
			return MINI_ERR_TIMEOUT;
		}
	}

	host->status = 1;
	return MINI_OK;
}

mt_err_t hal_uart_read(struct hal_uart_dev *pdev, uint8_t *data, size_t len, uint32_t timeout_ms)
{
	struct hal_uart_bus_host *host;
	int			  read_len;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (data == NULL) || (len == 0U))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	if (!host->hw_inited || !esp_uart_port_valid(host->uart))
		return MINI_ERR_IO;

	host->status = 2;
	read_len     = uart_read_bytes((uart_port_t)host->uart, data, (uint32_t)len,
				       pdMS_TO_TICKS(esp_uart_timeout_ms(timeout_ms)));
	if (read_len < 0)
	{
		host->status = 3;
		return MINI_ERR_IO;
	}
	if (read_len == 0)
	{
		host->status = 3;
		return MINI_ERR_TIMEOUT;
	}

	host->status = 1;
	return (mt_err_t)read_len;
}

/* -------------------------------------------------------------------------- */
/* DMA 传输 (ESP-IDF UART 无独立用户态 DMA 句柄接口)                           */
/* -------------------------------------------------------------------------- */

mt_err_t hal_uart_write_dma(struct hal_uart_dev *pdev, const uint8_t *data, size_t len,
			    uint32_t timeout_ms)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(data);
	MINI_UNUSED_PARAM(len);
	MINI_UNUSED_PARAM(timeout_ms);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_uart_dma_abort(struct hal_uart_dev *pdev)
{
	MINI_UNUSED_PARAM(pdev);
	return MINI_ERR_NOTSUPP;
}
