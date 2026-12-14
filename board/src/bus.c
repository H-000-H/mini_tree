/**
 * @file bus.c
 * @author H-000-H
 * @brief 总线公共生命周期实现: O(1) host/client 绑定 + 统一池管理 + ISR 安全 async 桥接
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "bus.h"

#include "compiler_compat.h"
#include "device.h"
#include "mini_critical.h"
#include "status.h"
#include <stddef.h>
#include <stdint.h>

void bus_pool_init(struct bus_pool *pool, void *items, uint8_t *used, size_t stride,
		   size_t capacity)
{
	if (!pool || !items || !used || stride == 0U || capacity == 0U)
		return;
	pool->items    = items;
	pool->stride   = stride;
	pool->capacity = capacity;
	MINI_IGNORE_RESULT(mini_slot_init(&pool->ctrl, used, capacity));
}

struct bus_host_desc *bus_host_from_dev(const struct device *pdev, bus_type_t type)
{
	struct bus_host_desc *desc;

	if (!pdev || !pdev->bus_host || type == 0U)
		return NULL;

	desc = (struct bus_host_desc *)pdev->bus_host;
	return (desc->type == type) ? desc : NULL;
}

struct bus_host_desc *bus_host_of_child(const struct device *pdev, bus_type_t type)
{
	struct device *parent;

	if (!pdev || type == 0U)
		return NULL;

	parent = device_get_parent(pdev);
	if (!parent || IS_ERR(parent))
		return NULL;

	return bus_host_from_dev(parent, type);
}

mt_err_t bus_host_register(struct bus_pool *pool, struct device *pdev, bus_type_t type,
			   bus_host_hal_init_fn hal_init, const void *cfg,
			   struct bus_host_desc **out_host)
{
	struct bus_host_desc *existing;
	struct bus_host_desc *desc;
	uint8_t		     *elem;
	int		      idx;
	mt_err_t	      ret;

	if (out_host)
		*out_host = NULL;
	if (!pool || !pool->items || !pdev || !cfg || type == 0U)
		return MINI_ERR_INVAL;

	if (pdev->bus_host) {
		existing = (struct bus_host_desc *)pdev->bus_host;
		if (existing->type != type)
			return MINI_ERR_BUSY;
		if (out_host)
			*out_host = existing;
		return MINI_OK;
	}

	idx = mini_slot_claim(&pool->ctrl);
	if (idx < 0)
		return MINI_ERR_NOMEM;

	elem = (uint8_t *)pool->items + ((size_t)idx * pool->stride);
	mini_mem_set(elem, 0, pool->stride);

	desc	       = (struct bus_host_desc *)elem;
	desc->type     = type;
	desc->pdev     = pdev;
	desc->slot_idx = idx;
	MINI_ATOMIC_RUNTIME_INIT(&desc->ref_count, 0);
	MINI_ATOMIC_RUNTIME_INIT(&desc->hw_open_count, 0);

	if (hal_init) {
		ret = hal_init(elem, idx, cfg);
		if (ret != MINI_OK) {
			mini_mem_set(elem, 0, pool->stride);
			MINI_IGNORE_RESULT(mini_slot_release(&pool->ctrl, idx));
			return ret;
		}
	}

	pdev->bus_host = desc;
	if (out_host)
		*out_host = desc;
	return MINI_OK;
}

mt_err_t bus_host_unregister(struct bus_pool *pool, struct device *pdev, bus_type_t type,
			     bus_host_hal_deinit_fn hal_deinit)
{
	struct bus_host_desc *desc;
	int		      idx;
	mt_err_t	      ret;

	if (!pool || !pool->items || !pdev || type == 0U)
		return MINI_ERR_INVAL;

	desc = bus_host_from_dev(pdev, type);
	if (!desc)
		return MINI_ERR_NODEV;

	if (MINI_ATOMIC_LOAD(&desc->ref_count, MINI_SEQ_CST) != 0)
		return MINI_ERR_BUSY;

	/* 先让 HAL 反初始化，失败（如 BUSY）时保持控制器绑定 intact */
	if (hal_deinit) {
		ret = hal_deinit(desc);
		if (ret != MINI_OK)
			return ret;
	}

	pdev->bus_host = NULL;
	idx	       = desc->slot_idx;
	mini_mem_set(desc, 0, pool->stride);
	MINI_IGNORE_RESULT(mini_slot_release(&pool->ctrl, idx));
	return MINI_OK;
}

mt_err_t bus_client_register(struct bus_pool *pool, struct device *pdev, bus_type_t type,
			     struct bus_client_desc **out_client)
{
	struct bus_host_desc   *host;
	struct bus_client_desc *cli;
	uint8_t		       *elem;
	int			idx;

	if (!out_client)
		return MINI_ERR_INVAL;
	*out_client = NULL;
	if (!pool || !pool->items || !pdev || type == 0U)
		return MINI_ERR_INVAL;

	host = bus_host_of_child(pdev, type);
	if (!host)
		return MINI_ERR_NODEV;

	for (size_t i = 0; i < pool->capacity; i++) {
		if (!mini_slot_is_used(&pool->ctrl, (int)i))
			continue;
		cli = (struct bus_client_desc *)((uint8_t *)pool->items + (i * pool->stride));
		if (cli->pdev == pdev) {
			*out_client = cli;
			return MINI_OK;
		}
	}

	idx = mini_slot_claim(&pool->ctrl);
	if (idx < 0)
		return MINI_ERR_NOMEM;

	elem = (uint8_t *)pool->items + ((size_t)idx * pool->stride);
	mini_mem_set(elem, 0, pool->stride);

	cli	      = (struct bus_client_desc *)elem;
	cli->pdev     = pdev;
	cli->host     = host;
	cli->slot_idx = idx;
	cli->hw_open  = 0U;

	(void)MINI_ATOMIC_FETCH_ADD(&host->ref_count, 1, MINI_SEQ_CST);
	*out_client = cli;
	return MINI_OK;
}

void bus_client_unregister(struct bus_pool *pool, struct bus_client_desc *cli,
			   bus_client_hw_fn close_fn)
{
	struct bus_host_desc *host;
	int		      idx;

	if (!pool || !pool->items || !cli || !cli->pdev)
		return;

	if (cli->hw_open) {
		if (close_fn)
			MINI_IGNORE_RESULT(close_fn(cli));
		cli->hw_open = 0U;
	}

	host = cli->host;
	if (host)
		(void)MINI_ATOMIC_FETCH_SUB(&host->ref_count, 1, MINI_SEQ_CST);

	idx = cli->slot_idx;
	mini_mem_set(cli, 0, pool->stride);
	MINI_IGNORE_RESULT(mini_slot_release(&pool->ctrl, idx));
}

mt_err_t bus_client_open_hw(struct bus_client_desc *cli, bus_client_hw_fn open_fn)
{
	mt_err_t ret;

	if (!cli || !cli->host)
		return MINI_ERR_NODEV;
	if (cli->hw_open)
		return MINI_OK;

	if (open_fn) {
		ret = open_fn(cli);
		if (ret != MINI_OK)
			return ret;
	}

	cli->hw_open = 1U;
	return MINI_OK;
}

mt_err_t bus_client_close_hw(struct bus_client_desc *cli, bus_client_hw_fn close_fn)
{
	mt_err_t ret;

	if (!cli || !cli->host)
		return MINI_ERR_NODEV;
	if (!cli->hw_open)
		return MINI_OK;

	if (close_fn) {
		ret = close_fn(cli);
		if (ret != MINI_OK)
			return ret;
	}

	cli->hw_open = 0U;
	return MINI_OK;
}

mt_err_t bus_client_open_shared_hw(struct bus_client_desc *cli, bus_host_hw_fn host_open_fn)
{
	struct bus_host_desc *host;
	mt_err_t	      ret;

	if (!cli || !cli->host)
		return MINI_ERR_NODEV;
	if (cli->hw_open)
		return MINI_OK;

	host = cli->host;
	if (MINI_ATOMIC_FETCH_ADD(&host->hw_open_count, 1, MINI_SEQ_CST) == 0 && host_open_fn) {
		ret = host_open_fn(host);
		if (ret != MINI_OK) {
			(void)MINI_ATOMIC_FETCH_SUB(&host->hw_open_count, 1, MINI_SEQ_CST);
			return ret;
		}
	}

	cli->hw_open = 1U;
	return MINI_OK;
}

mt_err_t bus_client_close_shared_hw(struct bus_client_desc *cli, bus_host_hw_fn host_close_fn)
{
	struct bus_host_desc *host;
	mt_err_t	      ret = MINI_OK;

	if (!cli || !cli->host)
		return MINI_ERR_NODEV;
	if (!cli->hw_open)
		return MINI_OK;

	host	     = cli->host;
	cli->hw_open = 0U;
	if (MINI_ATOMIC_FETCH_SUB(&host->hw_open_count, 1, MINI_SEQ_CST) == 1 && host_close_fn)
		ret = host_close_fn(host);

	return ret;
}

/* -------------------------------------------------------------------------- */
/* Async callback bridge (临界区保护, 并发与 ISR 安全) */
/* -------------------------------------------------------------------------- */
struct bus_async_bridge *bus_async_bridge_claim(struct bus_async_bridge *slots, size_t slot_count)
{
	mini_irq_state_t irq;

	if (!slots || slot_count == 0U)
		return NULL;

	irq = mini_critical_enter();
	for (size_t index = 0; index < slot_count; index++) {
		if (!slots[index].in_use) {
			slots[index].in_use = 1U;
			mini_critical_exit(irq);
			return &slots[index];
		}
	}
	mini_critical_exit(irq);
	return NULL;
}

void bus_async_bridge_bind(struct bus_async_bridge *bridge, struct device *pdev,
			   bus_async_user_cb_t cb, void *userdata)
{
	if (!bridge)
		return;
	bridge->pdev	 = pdev;
	bridge->cb	 = cb;
	bridge->userdata = userdata;
}

void bus_async_bridge_release(struct bus_async_bridge *bridge)
{
	mini_irq_state_t irq;

	if (!bridge)
		return;

	irq		 = mini_critical_enter();
	bridge->pdev	 = NULL;
	bridge->cb	 = NULL;
	bridge->userdata = NULL;
	bridge->in_use	 = 0U;
	mini_critical_exit(irq);
}

void bus_async_bridge_complete(void *userdata, const void *trans)
{
	struct bus_async_bridge *bridge = (struct bus_async_bridge *)userdata;
	struct device		*pdev;
	bus_async_user_cb_t	 cb;
	void			*user;
	mini_irq_state_t	 irq;

	if (!bridge)
		return;

	irq		 = mini_critical_enter();
	pdev		 = bridge->pdev;
	cb		 = bridge->cb;
	user		 = bridge->userdata;
	bridge->pdev	 = NULL;
	bridge->cb	 = NULL;
	bridge->userdata = NULL;
	bridge->in_use	 = 0U;
	mini_critical_exit(irq);

	if (cb)
		cb(pdev, trans, user);
}