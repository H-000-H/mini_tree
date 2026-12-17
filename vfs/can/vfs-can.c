/**
 * @file vfs-can.c
 * @author H-000-H
 * @brief CAN VFS 实现 (Host + Client, 集成 can_hook 弱钩子与 O(1) bus_cli 直连)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-can.h"

#include "board_define_can.h"
#include "can_bus.h"
#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "driver.h"
#include "dt_config_gen.h"
#include "mini_slot.h"
#include "status.h"
#include "system_log.h"

/* -------------------------------------------------------------------------- */
/* Host VFS ("mt-can-host") */
/* -------------------------------------------------------------------------- */

struct vfs_can_priv {
	struct hal_can_bus_config cfg;
	int			  pool_idx;
};

static struct vfs_can_priv	      can_priv_pool[CAN_VFS_PRIV_COUNT] MINI_ALIGNED(4);
static uint8_t			      can_priv_used[CAN_VFS_PRIV_COUNT] MINI_ALIGNED(4);
static mini_slot_t can_priv_pool_ctrl MINI_ALIGNED(4);
static const char *const	      host_tag = "can_vfs_host";

mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void vfs_can_priv_pool_init(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&can_priv_pool_ctrl, can_priv_used, CAN_VFS_PRIV_COUNT));
}

static mt_err_t vfs_can_priv_parse_dts(struct device *pdev, struct hal_can_bus_config *cfg)
{
	static const struct device_int_prop_desc can_props[] = {
		{ "can-base", offsetof(struct hal_can_bus_config, can),
		  sizeof(((struct hal_can_bus_config *)0)->can), 1U },
		{ "can-clk", offsetof(struct hal_can_bus_config, can_clk_periph),
		  sizeof(((struct hal_can_bus_config *)0)->can_clk_periph), 1U },
		{ "tx-port", offsetof(struct hal_can_bus_config, tx.port),
		  sizeof(((struct hal_can_bus_config *)0)->tx.port), 1U },
		{ "tx-pin", offsetof(struct hal_can_bus_config, tx.pin),
		  sizeof(((struct hal_can_bus_config *)0)->tx.pin), 1U },
		{ "tx-clk", offsetof(struct hal_can_bus_config, tx.clk_bus),
		  sizeof(((struct hal_can_bus_config *)0)->tx.clk_bus), 1U },
		{ "tx-af", offsetof(struct hal_can_bus_config, tx.af),
		  sizeof(((struct hal_can_bus_config *)0)->tx.af), 1U },
		{ "rx-port", offsetof(struct hal_can_bus_config, rx.port),
		  sizeof(((struct hal_can_bus_config *)0)->rx.port), 1U },
		{ "rx-pin", offsetof(struct hal_can_bus_config, rx.pin),
		  sizeof(((struct hal_can_bus_config *)0)->rx.pin), 1U },
		{ "rx-clk", offsetof(struct hal_can_bus_config, rx.clk_bus),
		  sizeof(((struct hal_can_bus_config *)0)->rx.clk_bus), 1U },
		{ "rx-af", offsetof(struct hal_can_bus_config, rx.af),
		  sizeof(((struct hal_can_bus_config *)0)->rx.af), 1U },
		{ "tx-output-type", offsetof(struct hal_can_bus_config, tx.output_type),
		  sizeof(((struct hal_can_bus_config *)0)->tx.output_type), 0U },
		{ "tx-speed", offsetof(struct hal_can_bus_config, tx.speed),
		  sizeof(((struct hal_can_bus_config *)0)->tx.speed), 0U },
		{ "tx-mode", offsetof(struct hal_can_bus_config, tx.mode),
		  sizeof(((struct hal_can_bus_config *)0)->tx.mode), 0U },
		{ "tx-pull", offsetof(struct hal_can_bus_config, tx.pull),
		  sizeof(((struct hal_can_bus_config *)0)->tx.pull), 0U },
		{ "rx-output-type", offsetof(struct hal_can_bus_config, rx.output_type),
		  sizeof(((struct hal_can_bus_config *)0)->rx.output_type), 0U },
		{ "rx-speed", offsetof(struct hal_can_bus_config, rx.speed),
		  sizeof(((struct hal_can_bus_config *)0)->rx.speed), 0U },
		{ "rx-mode", offsetof(struct hal_can_bus_config, rx.mode),
		  sizeof(((struct hal_can_bus_config *)0)->rx.mode), 0U },
		{ "rx-pull", offsetof(struct hal_can_bus_config, rx.pull),
		  sizeof(((struct hal_can_bus_config *)0)->rx.pull), 0U },
		{ "irqn", offsetof(struct hal_can_bus_config, irqn),
		  sizeof(((struct hal_can_bus_config *)0)->irqn), 0U },
		{ "irq-priority", offsetof(struct hal_can_bus_config, irq_priority),
		  sizeof(((struct hal_can_bus_config *)0)->irq_priority), 0U },
		{ "it-enable", offsetof(struct hal_can_bus_config, it_enable),
		  sizeof(((struct hal_can_bus_config *)0)->it_enable), 0U },
		{ "prescaler", offsetof(struct hal_can_bus_config, prescaler),
		  sizeof(((struct hal_can_bus_config *)0)->prescaler), 0U },
		{ "mode", offsetof(struct hal_can_bus_config, mode),
		  sizeof(((struct hal_can_bus_config *)0)->mode), 0U },
		{ "sjw", offsetof(struct hal_can_bus_config, sjw),
		  sizeof(((struct hal_can_bus_config *)0)->sjw), 0U },
		{ "bs1", offsetof(struct hal_can_bus_config, bs1),
		  sizeof(((struct hal_can_bus_config *)0)->bs1), 0U },
		{ "bs2", offsetof(struct hal_can_bus_config, bs2),
		  sizeof(((struct hal_can_bus_config *)0)->bs2), 0U },
		{ "auto-bus-off", offsetof(struct hal_can_bus_config, auto_bus_off),
		  sizeof(((struct hal_can_bus_config *)0)->auto_bus_off), 0U },
		{ "auto-wakeup", offsetof(struct hal_can_bus_config, auto_wakeup),
		  sizeof(((struct hal_can_bus_config *)0)->auto_wakeup), 0U },
		{ "auto-retransmit", offsetof(struct hal_can_bus_config, auto_retransmit),
		  sizeof(((struct hal_can_bus_config *)0)->auto_retransmit), 0U },
		{ "rx-fifo-locked", offsetof(struct hal_can_bus_config, rx_fifo_locked),
		  sizeof(((struct hal_can_bus_config *)0)->rx_fifo_locked), 0U },
		{ "tx-fifo-prio", offsetof(struct hal_can_bus_config, tx_fifo_prio),
		  sizeof(((struct hal_can_bus_config *)0)->tx_fifo_prio), 0U },
		{ "tt-mode", offsetof(struct hal_can_bus_config, tt_mode),
		  sizeof(((struct hal_can_bus_config *)0)->tt_mode), 0U },
	};

	mini_mem_set(cfg, 0, sizeof(*cfg));
	cfg->irqn      = -1;
	cfg->prescaler = 16U;

	return device_read_int_props(pdev, can_props, sizeof(can_props) / sizeof(can_props[0]), cfg);
}

MINI_WEAK mt_err_t vfs_can_priv_probe(struct device *pdev)
{
	struct vfs_can_priv *priv;
	int		     pool_idx;
	int		     ret;

	priv = (struct vfs_can_priv *)device_pool_claim(pdev, MINI_TREE_DEVICE_MAGIC_OF(can),
						       &can_priv_pool_ctrl, can_priv_pool,
						       sizeof(can_priv_pool[0]), &pool_idx);
	if (!priv)
		return pdev ? MINI_ERR_NOMEM : MINI_ERR_INVAL;
	priv->pool_idx = pool_idx;

	ret = vfs_can_priv_parse_dts(pdev, &priv->cfg);
	if (ret != MINI_OK)
		goto err_pool;

	ret = can_bus_host_init(pdev, &priv->cfg);
	if (ret != MINI_OK)
		goto err_pool;

	if (device_set_priv(pdev, priv) != MINI_OK) {
		ret = MINI_ERR_IO;
		goto err_bus;
	}

	MT_LOG_INFO(host_tag, "probe OK: %s", device_get_name(pdev));
	return MINI_OK;

err_bus:
	MINI_IGNORE_RESULT(can_bus_host_deinit(pdev));
err_pool:
	MINI_IGNORE_RESULT(mini_slot_release(&can_priv_pool_ctrl, pool_idx));
	return ret;
}

MINI_WEAK mt_err_t vfs_can_priv_remove(struct device *pdev)
{
	struct vfs_can_priv  *priv;
	struct dev_lifecycle *lc;
	int		      pool_idx;
	int		      ret;

	if (!pdev)
		return MINI_ERR_INVAL;

	priv = (struct vfs_can_priv *)device_get_priv(pdev);
	if (IS_ERR(priv))
		return PTR_ERR(priv);

	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	pool_idx = priv->pool_idx;
	dev_lc_remove_start(lc);
	device_ops_unregister(pdev);

	if (dev_lc_remove_drain(lc, MINI_WAIT_FOREVER) != MINI_OK) {
		dev_lc_remove_finish(lc);
		return MINI_ERR_IO;
	}

	ret = can_bus_host_deinit(pdev);
	if (ret != MINI_OK) {
		MT_LOG_ERROR(host_tag, "host remove busy: %s (ret=%d)", device_get_name(pdev), ret);
		dev_lc_remove_finish(lc);
		return ret;
	}

	mini_mem_set(priv, 0, sizeof(*priv));
	MINI_IGNORE_RESULT(mini_slot_release(&can_priv_pool_ctrl, pool_idx));
	dev_lc_remove_finish(lc);
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* Client VFS ("mt-can-client") */
/* -------------------------------------------------------------------------- */

struct can_vfs_client {
	struct file_operations ops;	 /**< VFS 操作表 */
	struct can_bus_client *bus_cli;	 /**< 直连 bus 层客户端句柄 (O(1) 快路径) */
	int		       pool_idx; /**< 池索引 */
};

static struct can_vfs_client	    client_pool[CAN_VFS_CLIENT_COUNT] MINI_ALIGNED(4);
static uint8_t			    client_used[CAN_VFS_CLIENT_COUNT] MINI_ALIGNED(4);
static mini_slot_t client_pool_ctrl MINI_ALIGNED(4);
static const char *const	    client_tag = "can_vfs_client";

mini_pre_execution(MINI_PRE_EXEC_PRIO_DRIVER_POOL) static void can_vfs_client_pool_init(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&client_pool_ctrl, client_used, CAN_VFS_CLIENT_COUNT));
}

static inline struct can_vfs_client *can_vfs_client_of(struct device *pdev)
{
	return container_of(pdev->ops, struct can_vfs_client, ops);
}

static mt_err_t can_vfs_open(struct device *pdev, uint32_t flags)
{
	struct can_vfs_client *priv;
	struct dev_lifecycle  *lc;
	int		       first;
	int		       ret;

	MINI_IGNORE_RESULT(flags);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = can_vfs_client_of(pdev);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	first = dev_lc_open_begin(lc);
	if (first < 0)
		return first;

	ret = MINI_OK;
	if (first == 1) {
		ret = can_bus_open(priv->bus_cli);
		if (ret != MINI_OK) {
			MINI_IGNORE_RESULT(can_hook_on_err(pdev, ret));
			dev_lc_open_abort(lc);
		} else {
			ret = can_hook_on_open(pdev);
			if (ret != MINI_OK) {
				MINI_IGNORE_RESULT(can_bus_close(priv->bus_cli));
				MINI_IGNORE_RESULT(can_hook_on_err(pdev, ret));
				dev_lc_open_abort(lc);
			}
		}
	}
	if (ret == MINI_OK)
		dev_lc_open_end(lc);
	return ret;
}

static mt_err_t can_vfs_close(struct device *pdev)
{
	struct can_vfs_client *priv;
	struct dev_lifecycle  *lc;
	int		       last;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = can_vfs_client_of(pdev);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	last = dev_lc_close_begin(lc);
	if (last < 0)
		return last;

	if (last) {
		int fn_ret = can_hook_on_close(pdev);
		if (fn_ret != MINI_OK)
			MINI_IGNORE_RESULT(can_hook_on_err(pdev, fn_ret));
		MINI_IGNORE_RESULT(can_bus_close(priv->bus_cli));
	}
	dev_lc_close_end(lc);
	return MINI_OK;
}

static mt_err_t can_vfs_apply_rx_hooks(struct device *pdev, struct can_frame *frame)
{
	int ret = can_hook_filter_match(pdev, frame);
	if (ret != MINI_OK)
		return MINI_ERR_AGAIN;

	return can_hook_on_rx(pdev, frame);
}

static int can_vfs_do_tx(struct device *pdev, struct can_bus_client *bus_cli,
			 struct can_frame *frame, uint32_t timeout_ms)
{
	int ret = can_hook_pre_tx(pdev, frame);
	if (ret != MINI_OK) {
		MINI_IGNORE_RESULT(can_hook_on_err(pdev, ret));
		return ret;
	}

	ret = can_bus_transmit(bus_cli, frame, timeout_ms);
	if (ret != MINI_OK)
		MINI_IGNORE_RESULT(can_hook_on_err(pdev, ret));

	return can_hook_post_tx(pdev, frame, ret);
}

static int can_vfs_do_rx(struct device *pdev, struct can_bus_client *bus_cli,
			 struct can_frame *frame, uint32_t fifo, uint32_t timeout_ms)
{
	int ret = can_bus_receive(bus_cli, frame, fifo, timeout_ms);
	if (ret != MINI_OK) {
		MINI_IGNORE_RESULT(can_hook_on_err(pdev, ret));
		return ret;
	}

	ret = can_vfs_apply_rx_hooks(pdev, frame);
	if (ret != MINI_OK && ret != MINI_ERR_AGAIN)
		MINI_IGNORE_RESULT(can_hook_on_err(pdev, ret));
	return ret;
}

static int can_vfs_write(struct device *pdev, const void *buffer, size_t len, uint32_t timeout_ms)
{
	struct can_vfs_client *priv;
	struct dev_lifecycle  *lc;
	struct can_frame       local;
	int		       ret;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = can_vfs_client_of(pdev);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	if (len < sizeof(struct can_frame) || !buffer) {
		dev_lc_io_end(lc);
		return MINI_ERR_INVAL;
	}

	local = *(const struct can_frame *)buffer;
	ret   = can_vfs_do_tx(pdev, priv->bus_cli, &local, timeout_ms);

	dev_lc_io_end(lc);
	return ret;
}

static int can_vfs_read(struct device *pdev, void *buffer, size_t len, uint32_t timeout_ms)
{
	struct can_vfs_client *priv;
	struct dev_lifecycle  *lc;
	int		       ret;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = can_vfs_client_of(pdev);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	if (len < sizeof(struct can_frame) || !buffer) {
		dev_lc_io_end(lc);
		return MINI_ERR_INVAL;
	}

	ret = can_vfs_do_rx(pdev, priv->bus_cli, (struct can_frame *)buffer, 0U, timeout_ms);

	dev_lc_io_end(lc);
	return ret;
}

typedef mt_err_t (*can_ioctl_fn_t)(struct device *pdev, struct can_vfs_client *priv, void *arg,
				   size_t arg_len, uint32_t timeout_ms);

static mt_err_t can_cmd_transfer(struct device *pdev, struct can_vfs_client *priv, void *arg,
				 size_t arg_len, uint32_t timeout_ms)
{
	struct can_transfer_arg *ta = (struct can_transfer_arg *)arg;
	int			 ret;

	if (!ta || arg_len < sizeof(*ta))
		return MINI_ERR_INVAL;

	ret = can_vfs_do_tx(pdev, priv->bus_cli, &ta->tx, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	if (ta->do_rx)
		ret = can_vfs_do_rx(pdev, priv->bus_cli, &ta->rx, ta->rx_fifo, timeout_ms);

	return ret;
}

static mt_err_t can_cmd_set_filter(struct device *pdev, struct can_vfs_client *priv, void *arg,
				   size_t arg_len, uint32_t timeout_ms)
{
	struct can_filter_arg *fa = (struct can_filter_arg *)arg;

	MINI_IGNORE_RESULT(pdev);
	MINI_IGNORE_RESULT(timeout_ms);
	if (!fa || arg_len < sizeof(*fa))
		return MINI_ERR_INVAL;

	return can_bus_filter_config(priv->bus_cli, &fa->filter);
}

static mt_err_t can_cmd_get_state(struct device *pdev, struct can_vfs_client *priv, void *arg,
				  size_t arg_len, uint32_t timeout_ms)
{
	struct can_state_arg *sa = (struct can_state_arg *)arg;

	MINI_IGNORE_RESULT(pdev);
	MINI_IGNORE_RESULT(timeout_ms);
	if (!sa || arg_len < sizeof(*sa))
		return MINI_ERR_INVAL;

	return can_bus_get_state(priv->bus_cli, &sa->state);
}

static mt_err_t can_cmd_receive(struct device *pdev, struct can_vfs_client *priv, void *arg,
				size_t arg_len, uint32_t timeout_ms)
{
	struct can_rx_arg *ra = (struct can_rx_arg *)arg;

	if (!ra || arg_len < sizeof(*ra))
		return MINI_ERR_INVAL;

	return can_vfs_do_rx(pdev, priv->bus_cli, &ra->frame, ra->fifo, timeout_ms);
}

static mt_err_t can_cmd_set_rx_cb(struct device *pdev, struct can_vfs_client *priv, void *arg,
				  size_t arg_len, uint32_t timeout_ms)
{
	const struct can_rx_cb_arg *ca = (const struct can_rx_cb_arg *)arg;
	struct hal_can_bus_host	   *host;

	MINI_IGNORE_RESULT(pdev);
	MINI_IGNORE_RESULT(timeout_ms);
	if (!ca || arg_len < sizeof(*ca))
		return MINI_ERR_INVAL;

	host = can_bus_get_hal_host(priv->bus_cli);
	if (!host)
		return MINI_ERR_NODEV;
	hal_can_set_rx_callback(host, ca->cb, ca->user);
	return MINI_OK;
}

struct hal_can_bus_host *vfs_can_get_hal_host(struct device *pdev)
{
	struct can_vfs_client *priv;
	if (!pdev || !pdev->ops)
		return NULL;
	priv = can_vfs_client_of(pdev);
	return can_bus_get_hal_host(priv->bus_cli);
}

static const can_ioctl_fn_t can_ioctl_handlers[CAN_CMD_COUNT] = {
	[CAN_CMD_TRANSFER - CAN_CMD_BASE - 1]	= can_cmd_transfer,
	[CAN_CMD_SET_FILTER - CAN_CMD_BASE - 1] = can_cmd_set_filter,
	[CAN_CMD_GET_STATE - CAN_CMD_BASE - 1]	= can_cmd_get_state,
	[CAN_CMD_RECEIVE - CAN_CMD_BASE - 1]	= can_cmd_receive,
	[CAN_CMD_SET_RX_CB - CAN_CMD_BASE - 1]	= can_cmd_set_rx_cb,
};

static mt_err_t can_vfs_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len,
			      uint32_t timeout_ms)
{
	struct can_vfs_client *priv;
	struct dev_lifecycle  *lc;
	int32_t		       offset;
	int		       ret;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = can_vfs_client_of(pdev);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	offset = (int32_t)cmd - (int32_t)CAN_CMD_BASE;
	if (offset < 1 || offset > CAN_CMD_COUNT || !can_ioctl_handlers[offset - 1])
		ret = MINI_ERR_INVAL;
	else
		ret = can_ioctl_handlers[offset - 1](pdev, priv, arg, arg_len, timeout_ms);

	dev_lc_io_end(lc);
	return ret;
}

static const struct file_operations can_vfs_fops = {
	.open  = can_vfs_open,
	.close = can_vfs_close,
	.write = can_vfs_write,
	.read  = can_vfs_read,
	.ioctl = can_vfs_ioctl,
};

MINI_WEAK mt_err_t can_vfs_probe(struct device *pdev)
{
	struct can_vfs_client *priv;
	struct can_bus_client *bus_cli = NULL;
	int		       pool_idx;
	int		       ret;

	priv = (struct can_vfs_client *)device_pool_claim(pdev, MINI_TREE_DEVICE_MAGIC_OF(can),
							   &client_pool_ctrl, client_pool,
							   sizeof(client_pool[0]), &pool_idx);
	if (!priv)
		return pdev ? MINI_ERR_NOMEM : MINI_ERR_INVAL;
	priv->pool_idx = pool_idx;

	ret = can_bus_client_register(pdev, &bus_cli);
	if (ret != MINI_OK)
		goto err_pool;

	priv->bus_cli = bus_cli;
	priv->ops     = can_vfs_fops;
	pdev->ops     = &priv->ops;

	if (device_set_priv(pdev, priv) != MINI_OK) {
		can_bus_client_unregister(bus_cli);
		ret = MINI_ERR_IO;
		goto err_pool;
	}

	MT_LOG_INFO(client_tag, "probe OK: %s", device_get_name(pdev));
	return MINI_OK;

err_pool:
	pdev->ops = NULL;
	dev_lc_reset(device_lc(pdev));
	MINI_IGNORE_RESULT(mini_slot_release(&client_pool_ctrl, pool_idx));
	return ret;
}

static mt_err_t can_vfs_deinit_cb(struct device *pdev, void *ctx)
{
	struct can_vfs_client *priv = (struct can_vfs_client *)ctx;
	(void)pdev;

	can_bus_client_unregister(priv->bus_cli);
	return MINI_OK;
}

MINI_WEAK mt_err_t can_vfs_remove(struct device *pdev)
{
	struct can_vfs_client *priv;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = can_vfs_client_of(pdev);
	return device_pool_remove(pdev, &client_pool_ctrl, client_pool,
				  sizeof(struct can_vfs_client), priv->pool_idx,
				  can_vfs_deinit_cb);
}

DRIVER_REGISTER_WEAK(can_host, "mt-can-host", vfs_can_priv_probe, vfs_can_priv_remove)
DRIVER_REGISTER_WEAK(can_vfs_client, "mt-can-client", can_vfs_probe, can_vfs_remove)
