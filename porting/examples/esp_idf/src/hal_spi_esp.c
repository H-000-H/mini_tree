/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SPI HAL — ESP 全系列 实现 (Master + Slave)
 *
 * 设计: 硬件直投, DTSI 厂商宏值零翻译透传给 ESP-IDF spi_master/spi_slave driver。
 * - hal_spi_bus_host 嵌入 bus 层, host->hw_idx 索引 per-host dummy buffer
 * - cfg.spi 承载 spi_host_device_t; mosi/miso/sclk/cs.pin 为 SoC GPIO 编号
 * - dma_tx/dma_rx.dma_enable → SPI_DMA_CH_AUTO / SPI_DMA_DISABLED
 */
#include "hal_spi.h"
#include "status.h"
#include "compiler_compat.h"
#include "dt_config_gen.h"

#include "driver/spi_master.h"
#include "driver/spi_slave.h"
#include "esp_err.h"
/* pdMS_TO_TICKS: 定义在 freertos/projdefs.h（经 FreeRTOS.h 提供）。
 * IDF 6.1 收紧头文件依赖后不再间接包含，需显式引入（同组件其他 hal_*.c 已包含）。*/
#include "freertos/FreeRTOS.h"

#include <stdatomic.h>

#ifndef DTC_GEN_COUNT_MT_SPI_MASTER
#define DTC_GEN_COUNT_MT_SPI_MASTER 1
#endif
#ifndef DTC_GEN_COUNT_MT_SPI_SLAVE
#define DTC_GEN_COUNT_MT_SPI_SLAVE 0
#endif
#ifndef DTC_GEN_COUNT_MT_SPI_MASTER_CLIENT
#define DTC_GEN_COUNT_MT_SPI_MASTER_CLIENT 1
#endif
#ifndef DTC_GEN_COUNT_MT_SPI_SLAVE_CLIENT
#define DTC_GEN_COUNT_MT_SPI_SLAVE_CLIENT 0
#endif
#ifndef DTC_GEN_SPI_MAX_XFER
#define DTC_GEN_SPI_MAX_XFER 512U
#endif
#ifndef DTC_GEN_SPI_QUEUE_SIZE
#define DTC_GEN_SPI_QUEUE_SIZE 4U
#endif

/* 容量按 dtc-lite 生成的设备树真实节点数分配:
 * - host 槽位数 = DTS 中 spi-master + spi-slave 控制器节点数 (hw_idx 池下标上限);
 * - client ctx 槽位数 = master-client + slave-client 节点数 (每个 hal_spi_dev 占 1 槽);
 * - 仅当 DTS 存在 slave 控制器/client 节点时才为 ctx 保留 slave 收发缓冲。
 * 旧实现固定 HOST_MAX=4 / ctx=HOST_MAX*4=16, 只有 1 主 1 从的板子会白占
 * 16 套 ctx (每套 1KB slave 缓冲) + 4 套 dummy (各 512B)。 */
#define ESP_SPI_HOST_COUNT                                              \
    (((DTC_GEN_COUNT_MT_SPI_MASTER) + (DTC_GEN_COUNT_MT_SPI_SLAVE)) > 0   \
         ? ((DTC_GEN_COUNT_MT_SPI_MASTER) + (DTC_GEN_COUNT_MT_SPI_SLAVE)) \
         : 1)
#define ESP_SPI_DEV_CTX_MAX                                                             \
    (((DTC_GEN_COUNT_MT_SPI_MASTER_CLIENT) + (DTC_GEN_COUNT_MT_SPI_SLAVE_CLIENT)) > 0   \
         ? ((DTC_GEN_COUNT_MT_SPI_MASTER_CLIENT) + (DTC_GEN_COUNT_MT_SPI_SLAVE_CLIENT)) \
         : 1)
#define ESP_SPI_HAS_SLAVE \
    (((DTC_GEN_COUNT_MT_SPI_SLAVE) + (DTC_GEN_COUNT_MT_SPI_SLAVE_CLIENT)) > 0)

#undef HAL_SPI_HOST_MAX
#define HAL_SPI_HOST_MAX ESP_SPI_HOST_COUNT
#undef HAL_SPI_MAX_XFER
#define HAL_SPI_MAX_XFER DTC_GEN_SPI_MAX_XFER

#define ESP_SPI_QUEUE_SIZE DTC_GEN_SPI_QUEUE_SIZE

static uint8_t s_dummy_tx[HAL_SPI_HOST_MAX][HAL_SPI_MAX_XFER] MINI_ALIGNED(32);
static uint8_t s_dummy_rx[HAL_SPI_HOST_MAX][HAL_SPI_MAX_XFER] MINI_ALIGNED(32);

struct esp_spi_async_trans
{
    spi_transaction_t   idf_trans;
    hal_spi_callback_t  cb;
    void*               userdata;
    struct hal_spi_dev* dev;
    uint8_t             in_use;
};

struct esp_spi_dev_ctx
{
    struct hal_spi_dev*        dev;
    uint8_t                    used;
    uint8_t                    is_master;
    spi_device_handle_t        master;
#if ESP_SPI_HAS_SLAVE
    spi_slave_transaction_t    slave_trans;
    atomic_bool                slave_queued;
    uint8_t                    slave_tx[HAL_SPI_MAX_XFER] MINI_ALIGNED(32);
    uint8_t                    slave_dummy_rx[HAL_SPI_MAX_XFER] MINI_ALIGNED(32);
#endif
    struct esp_spi_async_trans async_pool[HAL_SPI_MAX_ASYNC];
};

static struct esp_spi_dev_ctx s_dev_ctx[ESP_SPI_DEV_CTX_MAX];

MINI_STATIC_INLINE spi_host_device_t esp_spi_host_id(const struct hal_spi_bus_host* host)
{
    return (spi_host_device_t)host->cfg.spi;
}

MINI_STATIC_INLINE spi_dma_chan_t esp_spi_dma_chan(const struct hal_spi_bus_config* cfg)
{
    if (cfg && (cfg->dma_tx.dma_enable || cfg->dma_rx.dma_enable))
        return SPI_DMA_CH_AUTO;
    return SPI_DMA_DISABLED;
}

MINI_STATIC_INLINE size_t esp_spi_max_xfer(const struct hal_spi_bus_host* host)
{
    if (!host)
        return (size_t)HAL_SPI_MAX_XFER;
    if (host->cfg.max_transfer_sz <= 0)
        return (size_t)HAL_SPI_MAX_XFER;
    return host->cfg.max_transfer_sz;
}

static struct esp_spi_dev_ctx* esp_spi_ctx_find(const struct hal_spi_dev* dev)
{
    int i;

    if (!dev)
        return NULL;

    for (i = 0; i < ESP_SPI_DEV_CTX_MAX; i++)
    {
        if (s_dev_ctx[i].used && s_dev_ctx[i].dev == dev)
            return &s_dev_ctx[i];
    }
    return NULL;
}

static struct esp_spi_dev_ctx* esp_spi_ctx_claim(struct hal_spi_dev* dev)
{
    int i;

    if (!dev || !dev->ctlr)
        return NULL;

    for (i = 0; i < ESP_SPI_DEV_CTX_MAX; i++)
    {
        if (!s_dev_ctx[i].used)
        {
            MINI_IGNORE_RESULT(mini_mem_set(&s_dev_ctx[i], 0, sizeof(s_dev_ctx[i])));
            s_dev_ctx[i].used      = 1;
            s_dev_ctx[i].dev       = dev;
            s_dev_ctx[i].is_master = (dev->ctlr->cfg.bus_role == HAL_SPI_BUS_ROLE_MASTER) ? 1U : 0U;
#if ESP_SPI_HAS_SLAVE
            atomic_store(&s_dev_ctx[i].slave_queued, false);
#endif
            return &s_dev_ctx[i];
        }
    }
    return NULL;
}

static void esp_spi_ctx_release(struct esp_spi_dev_ctx* ctx)
{
    if (!ctx)
        return;
    MINI_IGNORE_RESULT(mini_mem_set(ctx, 0, sizeof(*ctx)));
}

static int esp_spi_master_bus_init(struct hal_spi_bus_host* host)
{
    const struct hal_spi_bus_config* bus_cfg;
    spi_bus_config_t                 idf_bus_cfg;

    if (!host || host->hw_inited)
        return MINI_OK;

    bus_cfg = &host->cfg;
    MINI_IGNORE_RESULT(mini_mem_set(&idf_bus_cfg, 0, sizeof(idf_bus_cfg)));
    idf_bus_cfg.mosi_io_num     = (int)bus_cfg->mosi.pin;
    idf_bus_cfg.miso_io_num     = (int)bus_cfg->miso.pin;
    idf_bus_cfg.sclk_io_num     = (int)bus_cfg->sclk.pin;
    idf_bus_cfg.quadwp_io_num   = -1;
    idf_bus_cfg.quadhd_io_num   = -1;
    idf_bus_cfg.max_transfer_sz = (int)esp_spi_max_xfer(host);

    esp_err_t err = spi_bus_initialize(esp_spi_host_id(host), &idf_bus_cfg, esp_spi_dma_chan(bus_cfg));
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
        return MINI_ERR_IO;

    host->hw_inited = true;
    return MINI_OK;
}

static int esp_spi_master_bus_deinit(struct hal_spi_bus_host* host)
{
    if (!host || !host->hw_inited)
        return MINI_OK;

    if (host->ref_count > 0)
        return MINI_ERR_BUSY;

    if (spi_bus_free(esp_spi_host_id(host)) != ESP_OK)
        return MINI_ERR_IO;

    host->hw_inited = false;
    MINI_IGNORE_RESULT(mini_mem_set(&host->active_cfg, 0, sizeof(host->active_cfg)));
    return MINI_OK;
}

static void esp_spi_master_post_cb(spi_transaction_t* trans)
{
    struct esp_spi_async_trans* wrapper;

    if (!trans)
        return;

    wrapper = (struct esp_spi_async_trans*)trans->user;
    if (!wrapper || !wrapper->cb)
        return;

    wrapper->cb(wrapper->dev, trans, wrapper->userdata);
}

static int esp_spi_master_device_add(struct hal_spi_dev* dev, struct esp_spi_dev_ctx* ctx)
{
    spi_device_interface_config_t devcfg;
    esp_err_t                     err;

    if (!dev || !dev->ctlr || !ctx)
        return MINI_ERR_INVAL;

    if (ctx->master)
        return MINI_OK;

    MINI_IGNORE_RESULT(mini_mem_set(&devcfg, 0, sizeof(devcfg)));
    devcfg.clock_speed_hz = dev->cfg.clock_speed_hz > 0 ? dev->cfg.clock_speed_hz : 1000000;
    devcfg.mode           = (uint8_t)dev->cfg.mode;
    devcfg.spics_io_num   = (int)dev->cfg.cs_pin;
    devcfg.queue_size     = ESP_SPI_QUEUE_SIZE;
    devcfg.post_cb        = esp_spi_master_post_cb;

    err = spi_bus_add_device(esp_spi_host_id(dev->ctlr), &devcfg, &ctx->master);
    if (err != ESP_OK)
        return MINI_ERR_IO;

    dev->ctlr->active_cfg = dev->cfg;
    return MINI_OK;
}

static int esp_spi_slave_hw_init(struct hal_spi_bus_host* host, const struct hal_spi_device_config* dev_cfg)
{
    spi_bus_config_t             idf_bus_cfg;
    spi_slave_interface_config_t slave_cfg;
    esp_err_t                    err;

    if (!host || !dev_cfg)
        return MINI_ERR_INVAL;
    if (host->hw_inited)
        return MINI_OK;

    MINI_IGNORE_RESULT(mini_mem_set(&idf_bus_cfg, 0, sizeof(idf_bus_cfg)));
    idf_bus_cfg.mosi_io_num     = (int)host->cfg.mosi.pin;
    idf_bus_cfg.miso_io_num     = (int)host->cfg.miso.pin;
    idf_bus_cfg.sclk_io_num     = (int)host->cfg.sclk.pin;
    idf_bus_cfg.quadwp_io_num   = -1;
    idf_bus_cfg.quadhd_io_num   = -1;
    idf_bus_cfg.max_transfer_sz = (int)esp_spi_max_xfer(host);

    MINI_IGNORE_RESULT(mini_mem_set(&slave_cfg, 0, sizeof(slave_cfg)));
    slave_cfg.spics_io_num = (int)dev_cfg->cs_pin;
    slave_cfg.mode         = (uint8_t)dev_cfg->mode;
    slave_cfg.queue_size   = ESP_SPI_QUEUE_SIZE;

    err = spi_slave_initialize(esp_spi_host_id(host), &idf_bus_cfg, &slave_cfg,
                               esp_spi_dma_chan(&host->cfg));
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
        return MINI_ERR_IO;

    host->hw_inited  = true;
    host->active_cfg = *dev_cfg;
    return MINI_OK;
}

static int esp_spi_slave_hw_deinit(struct hal_spi_bus_host* host)
{
    spi_host_device_t idf_host;

    if (!host || !host->hw_inited)
        return MINI_OK;

    idf_host = esp_spi_host_id(host);
    MINI_IGNORE_RESULT(spi_slave_disable(idf_host));
    if (spi_slave_free(idf_host) != ESP_OK)
        return MINI_ERR_IO;

    host->hw_inited = false;
    MINI_IGNORE_RESULT(mini_mem_set(&host->active_cfg, 0, sizeof(host->active_cfg)));
    return MINI_OK;
}

static int esp_spi_master_xfer(struct hal_spi_bus_host* host, struct esp_spi_dev_ctx* ctx, const uint8_t* tx, uint8_t* rx, size_t len)
{
    spi_transaction_t trans;
    const uint8_t*    tx_buf;
    uint8_t*          rx_buf;
    int               hw_idx;

    if (!host || !ctx || !ctx->master || len == 0 || len > HAL_SPI_MAX_XFER)
        return MINI_ERR_INVAL;

    hw_idx = host->hw_idx;
    if (hw_idx < 0 || hw_idx >= HAL_SPI_HOST_MAX)
        return MINI_ERR_INVAL;

    tx_buf = tx ? tx : s_dummy_tx[hw_idx];
    rx_buf = rx ? rx : s_dummy_rx[hw_idx];
    if (!tx)
        MINI_IGNORE_RESULT(mini_mem_set(s_dummy_tx[hw_idx], 0xFF, len));

    MINI_IGNORE_RESULT(mini_mem_set(&trans, 0, sizeof(trans)));
    trans.length    = len * 8U;
    trans.tx_buffer = tx_buf;
    trans.rx_buffer = rx_buf;

    if (spi_device_transmit(ctx->master, &trans) != ESP_OK)
        return MINI_ERR_IO;

    return MINI_OK;
}

#if ESP_SPI_HAS_SLAVE
static int esp_spi_slave_setup_trans(struct esp_spi_dev_ctx* ctx, size_t len, const uint8_t* tx, uint8_t* rx_buf)
{
    if (!ctx || len == 0 || len > HAL_SPI_MAX_XFER)
        return MINI_ERR_INVAL;

    if (tx)
        __builtin_memcpy(ctx->slave_tx, tx, len);
    else
        MINI_IGNORE_RESULT(mini_mem_set(ctx->slave_tx, 0, len));

    MINI_IGNORE_RESULT(mini_mem_set(&ctx->slave_trans, 0, sizeof(ctx->slave_trans)));
    ctx->slave_trans.length    = len * 8U;
    ctx->slave_trans.tx_buffer = ctx->slave_tx;
    ctx->slave_trans.rx_buffer = rx_buf;
    return MINI_OK;
}
#endif /* ESP_SPI_HAS_SLAVE */

static struct esp_spi_async_trans* esp_spi_async_alloc(struct esp_spi_dev_ctx* ctx)
{
    int i;

    if (!ctx)
        return NULL;

    for (i = 0; i < HAL_SPI_MAX_ASYNC; i++)
    {
        if (!ctx->async_pool[i].in_use)
        {
            ctx->async_pool[i].in_use = 1;
            return &ctx->async_pool[i];
        }
    }
    return NULL;
}

/*============================================================================*/
/*                              Host 管理 API                                 */
/*============================================================================*/

mt_err_t hal_spi_bus_host_init (struct hal_spi_bus_host* host, int hw_idx, const struct hal_spi_bus_config* cfg)
{
    if (!host || !cfg || hw_idx < 0 || hw_idx >= HAL_SPI_HOST_MAX)
        return MINI_ERR_INVAL;
    if (!cfg->spi)
        return MINI_ERR_NODEV;
    if (host->bus_ready)
    {
        if (host->ref_count > 0)
            return MINI_ERR_BUSY;
        MINI_IGNORE_RESULT(hal_spi_bus_host_deinit(host));
    }

    MINI_IGNORE_RESULT(mini_mem_set(host, 0, sizeof(*host)));
    host->cfg = *cfg;

    if (host->cfg.bus_role != HAL_SPI_BUS_ROLE_MASTER &&
        host->cfg.bus_role != HAL_SPI_BUS_ROLE_SLAVE)
    {
        host->cfg.bus_role = HAL_SPI_BUS_ROLE_MASTER;
    }

    if (host->cfg.max_transfer_sz <= 0)
        host->cfg.max_transfer_sz = (size_t)HAL_SPI_MAX_XFER;
    else if (host->cfg.max_transfer_sz > (size_t)HAL_SPI_MAX_XFER)
        host->cfg.max_transfer_sz = (size_t)HAL_SPI_MAX_XFER;

    host->spi       = cfg->spi;
    host->hw_idx    = hw_idx;
    host->bus_ready = true;
    return MINI_OK;
}

mt_err_t hal_spi_bus_host_deinit (struct hal_spi_bus_host* host)
{
    int ret = MINI_OK;

    if (!host)
        return MINI_ERR_INVAL;
    if (!host->bus_ready)
        return MINI_OK;
    if (host->ref_count > 0)
        return MINI_ERR_BUSY;

    if (host->cfg.bus_role == HAL_SPI_BUS_ROLE_MASTER)
        ret = esp_spi_master_bus_deinit(host);
    else
        ret = esp_spi_slave_hw_deinit(host);

    if (ret == MINI_OK)
        host->bus_ready = false;
    return ret;
}

/*============================================================================*/
/*                              Device 管理 API                               */
/*============================================================================*/

mt_err_t hal_spi_dev_init (struct hal_spi_dev* dev, struct hal_spi_bus_host* host, const struct hal_spi_device_config* dev_cfg)
{
    if (!dev || !host || !dev_cfg)
        return MINI_ERR_INVAL;

    if (esp_spi_ctx_find(dev) != NULL)
        MINI_IGNORE_RESULT(hal_spi_dev_hw_close(dev));

    MINI_IGNORE_RESULT(mini_mem_set(dev, 0, sizeof(*dev)));
    dev->ctlr = host;
    dev->cfg  = *dev_cfg;
    return MINI_OK;
}

mt_err_t hal_spi_dev_hw_open (struct hal_spi_dev* dev)
{
    struct hal_spi_bus_host* host;
    struct esp_spi_dev_ctx*  ctx;
    int                      ret;

    if (!dev || !dev->ctlr)
        return MINI_ERR_INVAL;
    if (dev->hw_open)
        return MINI_OK;

    host = dev->ctlr;
    if (!host->bus_ready)
        return MINI_ERR_INVAL;

    ctx = esp_spi_ctx_claim(dev);
    if (!ctx)
        return MINI_ERR_NOMEM;

    if (host->cfg.bus_role == HAL_SPI_BUS_ROLE_MASTER)
    {
        ret = esp_spi_master_bus_init(host);
        if (ret != MINI_OK)
            goto fail;

        ret = esp_spi_master_device_add(dev, ctx);
        if (ret != MINI_OK)
            goto fail;
    }
    else
    {
        if (host->hw_inited &&
            (host->active_cfg.cs_pin != dev->cfg.cs_pin ||
             host->active_cfg.mode != dev->cfg.mode))
        {
            ret = MINI_ERR_BUSY;
            goto fail;
        }

        ret = esp_spi_slave_hw_init(host, &dev->cfg);
        if (ret != MINI_OK)
            goto fail;
    }

    dev->hw_open = 1;
    host->ref_count++;
    return MINI_OK;

fail:
    esp_spi_ctx_release(ctx);
    return ret;
}

mt_err_t hal_spi_dev_hw_close (struct hal_spi_dev* dev)
{
    struct hal_spi_bus_host* host;
    struct esp_spi_dev_ctx*  ctx;

    if (!dev || !dev->ctlr)
        return MINI_ERR_INVAL;
    if (!dev->hw_open)
        return MINI_OK;

    host = dev->ctlr;
    ctx  = esp_spi_ctx_find(dev);
    if (!host->bus_ready || host->ref_count <= 0 || !ctx)
        return MINI_ERR_INVAL;

    if (host->cfg.bus_role == HAL_SPI_BUS_ROLE_MASTER && ctx->master)
    {
        MINI_IGNORE_RESULT(spi_bus_remove_device(ctx->master));
        ctx->master = NULL;
    }

    host->ref_count--;
    esp_spi_ctx_release(ctx);
    dev->hw_open = 0;
    return MINI_OK;
}

/*============================================================================*/
/*                              Master 同步 / 异步                             */
/*============================================================================*/

mt_err_t hal_spi_sync (struct hal_spi_dev* dev, const uint8_t* tx, uint8_t* rx, size_t len, uint32_t timeout_ms, uint32_t xfer_mode)
{
    struct hal_spi_bus_host* host;
    struct esp_spi_dev_ctx*  ctx;
    int                      ret;

    MINI_IGNORE_RESULT(timeout_ms);
    if (!dev || !dev->ctlr || !dev->hw_open || len == 0)
        return MINI_ERR_INVAL;
    if (dev->ctlr->cfg.bus_role != HAL_SPI_BUS_ROLE_MASTER)
        return MINI_ERR_INVAL;
    if (len > esp_spi_max_xfer(dev->ctlr))
        return MINI_ERR_INVAL;
    if (xfer_mode > HAL_SPI_XFER_DMA)
        return MINI_ERR_INVAL;

    host = dev->ctlr;
    ctx  = esp_spi_ctx_find(dev);
    if (!ctx || !ctx->master)
        return MINI_ERR_IO;

    if (xfer_mode == HAL_SPI_XFER_DMA &&
        !host->cfg.dma_tx.dma_enable && !host->cfg.dma_rx.dma_enable)
    {
        return MINI_ERR_NOTSUPP;
    }

    if (__builtin_memcmp(&host->active_cfg, &dev->cfg, sizeof(dev->cfg)) != 0)
    {
        MINI_IGNORE_RESULT(spi_bus_remove_device(ctx->master));
        ctx->master = NULL;
        ret         = esp_spi_master_device_add(dev, ctx);
        if (ret != MINI_OK)
            return ret;
    }

    return esp_spi_master_xfer(host, ctx, tx, rx, len);
}

mt_err_t hal_spi_transfer_async (struct hal_spi_dev* dev, const uint8_t* tx, uint8_t* rx, size_t len, hal_spi_callback_t cb, void* userdata)
{
    struct esp_spi_dev_ctx*     ctx;
    struct esp_spi_async_trans* wrapper;

    if (!dev || !dev->ctlr || !dev->hw_open || len == 0)
        return MINI_ERR_INVAL;
    if (dev->ctlr->cfg.bus_role != HAL_SPI_BUS_ROLE_MASTER)
        return MINI_ERR_INVAL;
    if (len > esp_spi_max_xfer(dev->ctlr))
        return MINI_ERR_INVAL;

    ctx = esp_spi_ctx_find(dev);
    if (!ctx || !ctx->master)
        return MINI_ERR_IO;

    wrapper = esp_spi_async_alloc(ctx);
    if (!wrapper)
        return MINI_ERR_BUSY;

    MINI_IGNORE_RESULT(mini_mem_set(&wrapper->idf_trans, 0, sizeof(wrapper->idf_trans)));
    wrapper->idf_trans.length    = len * 8U;
    wrapper->idf_trans.tx_buffer = tx;
    wrapper->idf_trans.rx_buffer = rx;
    wrapper->idf_trans.user      = wrapper;
    wrapper->cb                  = cb;
    wrapper->userdata            = userdata;
    wrapper->dev                 = dev;

    if (spi_device_queue_trans(ctx->master,
                               &wrapper->idf_trans,
                               pdMS_TO_TICKS(0)) != ESP_OK)
    {
        wrapper->in_use = 0;
        return MINI_ERR_IO;
    }

    return MINI_OK;
}

mt_err_t hal_spi_transfer_poll (struct hal_spi_dev* dev, uint32_t timeout_ms)
{
    struct esp_spi_dev_ctx*     ctx;
    spi_transaction_t*          done = NULL;
    struct esp_spi_async_trans* wrapper;
    esp_err_t                   err;

    if (!dev || !dev->ctlr || !dev->hw_open)
        return MINI_ERR_INVAL;
    if (dev->ctlr->cfg.bus_role != HAL_SPI_BUS_ROLE_MASTER)
        return MINI_ERR_INVAL;

    ctx = esp_spi_ctx_find(dev);
    if (!ctx || !ctx->master)
        return MINI_ERR_IO;

    err = spi_device_get_trans_result(ctx->master, &done, pdMS_TO_TICKS(timeout_ms));
    if (err == ESP_ERR_TIMEOUT)
        return MINI_ERR_BUSY;
    if (err != ESP_OK || !done)
        return MINI_ERR_IO;

    wrapper = (struct esp_spi_async_trans*)done->user;
    if (wrapper)
        wrapper->in_use = 0;

    return MINI_OK;
}

/*============================================================================*/
/*                              Slave 传输                                    */
/*============================================================================*/

mt_err_t hal_spi_slave_sync (struct hal_spi_dev* dev, const uint8_t* tx, uint8_t* rx, size_t len, uint32_t timeout_ms)
{
#if !ESP_SPI_HAS_SLAVE
    (void)0;
    (void)dev; (void)tx; (void)rx; (void)len; (void)timeout_ms;
    return MINI_ERR_NOTSUPP;
#else
    struct esp_spi_dev_ctx* ctx;
    uint8_t*                rx_work;
    int                     ret;

    if (!dev || !dev->ctlr || !dev->hw_open || len == 0)
        return MINI_ERR_INVAL;
    if (dev->ctlr->cfg.bus_role != HAL_SPI_BUS_ROLE_SLAVE)
        return MINI_ERR_INVAL;
    if (!tx && !rx)
        return MINI_ERR_INVAL;
    if (len > esp_spi_max_xfer(dev->ctlr))
        return MINI_ERR_INVAL;

    ctx = esp_spi_ctx_find(dev);
    if (!ctx || !dev->ctlr->hw_inited)
        return MINI_ERR_IO;

    if (atomic_load_explicit(&ctx->slave_queued, memory_order_acquire))
        return MINI_ERR_BUSY;

    rx_work = rx ? rx : ctx->slave_dummy_rx;
    ret     = esp_spi_slave_setup_trans(ctx, len, tx, rx_work);
    if (ret != MINI_OK)
        return ret;

    if (spi_slave_transmit(esp_spi_host_id(dev->ctlr), &ctx->slave_trans,
                           pdMS_TO_TICKS(timeout_ms)) != ESP_OK)
    {
        return MINI_ERR_IO;
    }

    return MINI_OK;
#endif
}

mt_err_t hal_spi_slave_queue_tx (struct hal_spi_dev* dev, const uint8_t* data, size_t len, uint32_t timeout_ms)
{
#if !ESP_SPI_HAS_SLAVE
    (void)0;
    (void)dev; (void)data; (void)len; (void)timeout_ms;
    return MINI_ERR_NOTSUPP;
#else
    struct esp_spi_dev_ctx* ctx;
    int                     ret;

    if (!dev || !dev->ctlr || !dev->hw_open || !data || len == 0)
        return MINI_ERR_INVAL;
    if (dev->ctlr->cfg.bus_role != HAL_SPI_BUS_ROLE_SLAVE)
        return MINI_ERR_INVAL;
    if (len > esp_spi_max_xfer(dev->ctlr))
        return MINI_ERR_INVAL;

    ctx = esp_spi_ctx_find(dev);
    if (!ctx || !dev->ctlr->hw_inited)
        return MINI_ERR_IO;

    if (atomic_load_explicit(&ctx->slave_queued, memory_order_acquire))
        return MINI_ERR_BUSY;

    ret = esp_spi_slave_setup_trans(ctx, len, data, ctx->slave_dummy_rx);
    if (ret != MINI_OK)
        return ret;

    if (spi_slave_queue_trans(esp_spi_host_id(dev->ctlr), &ctx->slave_trans,
                              pdMS_TO_TICKS(timeout_ms)) != ESP_OK)
    {
        return MINI_ERR_IO;
    }

    atomic_store_explicit(&ctx->slave_queued, true, memory_order_release);
    return MINI_OK;
#endif
}

mt_err_t hal_spi_get_trans_result (struct hal_spi_dev* dev, uint8_t* rx_data, size_t rx_cap, size_t* trans_len, uint32_t timeout_ms)
{
#if !ESP_SPI_HAS_SLAVE
    (void)0;
    (void)dev; (void)rx_data; (void)rx_cap; (void)trans_len; (void)timeout_ms;
    return MINI_ERR_NOTSUPP;
#else
    struct esp_spi_dev_ctx*  ctx;
    spi_slave_transaction_t* done = NULL;
    size_t                   rx_bytes;
    esp_err_t                err;

    ctx = esp_spi_ctx_find(dev);
    if (!dev || !dev->ctlr || !ctx || !dev->ctlr->hw_inited ||
        dev->ctlr->cfg.bus_role == HAL_SPI_BUS_ROLE_MASTER ||
        !atomic_load_explicit(&ctx->slave_queued, memory_order_acquire))
    {
        return MINI_ERR_INVAL;
    }

    err = spi_slave_get_trans_result(esp_spi_host_id(dev->ctlr), &done,
                                     pdMS_TO_TICKS(timeout_ms));
    if (err == ESP_ERR_TIMEOUT)
        return MINI_ERR_BUSY;
    if (err != ESP_OK || !done)
        return MINI_ERR_IO;

    atomic_store_explicit(&ctx->slave_queued, false, memory_order_release);

    rx_bytes = (done->trans_len + 7U) / 8U;
    if (trans_len)
        *trans_len = rx_bytes;

    if (rx_data && rx_cap > 0U && rx_bytes > 0U)
    {
        if (rx_bytes > rx_cap)
            return MINI_ERR_NOMEM;
        __builtin_memcpy(rx_data, ctx->slave_dummy_rx, rx_bytes < rx_cap ? rx_bytes : rx_cap);
    }

    return MINI_OK;
#endif
}
