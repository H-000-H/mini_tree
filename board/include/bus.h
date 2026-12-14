/**
 * @file bus.h
 * @author H-000-H
 * @brief 总线公共生命周期层: O(1) host/client 绑定 + 共享池引擎 + async 回调桥接
 * @note  分层: VFS → Bus (本文件) → HAL; 去掉虚表与 strcmp 扫描, 全走句柄 O(1)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef BUS_H
#define BUS_H

#include "compiler_compat.h"
#include "mini_slot.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct device;

/* -------------------------------------------------------------------------- */
/* Bus Type (uint16 bitmap) */
/* -------------------------------------------------------------------------- */
typedef uint16_t bus_type_t;

#define BUS_TYPE_SPI ((bus_type_t)(1U << 0))
#define BUS_TYPE_UART ((bus_type_t)(1U << 1))
#define BUS_TYPE_I2C ((bus_type_t)(1U << 2))
#define BUS_TYPE_I2S ((bus_type_t)(1U << 3))
#define BUS_TYPE_CAN ((bus_type_t)(1U << 4))
#define BUS_TYPE_USB ((bus_type_t)(1U << 5))
#define BUS_TYPE_PCIE ((bus_type_t)(1U << 6))

/* -------------------------------------------------------------------------- */
/* 统一 Host / Client 生命周期基类 (各 xxx_bus_host / xxx_bus_client 嵌入首成员) */
/* -------------------------------------------------------------------------- */
struct bus_host_desc {
	bus_type_t	type;	       /**< 总线类型 (BUS_TYPE_*) */
	struct device  *pdev;	       /**< 关联 controller device */
	int		slot_idx;      /**< 所属 host 池槽下标 */
	MINI_ATOMIC_INT ref_count;     /**< 已注册 client 引用计数 */
	MINI_ATOMIC_INT hw_open_count; /**< 共享硬件打开引用计数 (CAN/UART 等复用) */
};

struct bus_client_desc {
	struct device	     *pdev;	/**< 关联 client device */
	struct bus_host_desc *host;	/**< 所属 host (O(1) 直达) */
	int		      slot_idx; /**< 所属 client 池槽下标 */
	uint8_t		      hw_open;	/**< 当前 client 打开标志 */
};

struct bus_pool {
	void	   *items;    /**< 静态对象数组首地址 */
	size_t	    stride;   /**< 单个对象字节步长 */
	size_t	    capacity; /**< 池最大容量 */
	mini_slot_t ctrl;     /**< 槽位分配控制 */
};

typedef mt_err_t (*bus_host_hal_init_fn)(void *host_obj, int hw_idx, const void *cfg);
typedef mt_err_t (*bus_host_hal_deinit_fn)(void *host_obj);
typedef mt_err_t (*bus_host_hw_fn)(void *host_obj);
typedef mt_err_t (*bus_client_hw_fn)(void *client_obj);

/**
 * @brief 初始化总线静态对象池
 */
void bus_pool_init(struct bus_pool *pool, void *items, uint8_t *used, size_t stride,
		   size_t capacity);

/**
 * @brief 注册并初始化总线 host (嵌入 struct bus_host_desc 作为首成员)
 */
mt_err_t bus_host_register(struct bus_pool *pool, struct device *pdev, bus_type_t type,
			   bus_host_hal_init_fn hal_init, const void *cfg,
			   struct bus_host_desc **out_host) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 反初始化并注销总线 host (先 check ref_count==0, 再 hal_deinit, 成功后再解绑并释池)
 */
mt_err_t bus_host_unregister(struct bus_pool *pool, struct device *pdev, bus_type_t type,
			     bus_host_hal_deinit_fn hal_deinit) MINI_WARN_UNUSED_RESULT;

/**
 * @brief O(1) 读取 controller device 绑定的 host 描述符并校验总线类型
 */
struct bus_host_desc *bus_host_from_dev(const struct device *pdev, bus_type_t type);

/**
 * @brief O(1) 通过 client device 的父节点查找并校验同类型 host 描述符
 */
struct bus_host_desc *bus_host_of_child(const struct device *pdev, bus_type_t type);

/**
 * @brief 注册总线 client 并挂载到父 host (嵌入 struct bus_client_desc 作为首成员)
 */
mt_err_t bus_client_register(struct bus_pool *pool, struct device *pdev, bus_type_t type,
			     struct bus_client_desc **out_client) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 注销总线 client (如已打开则先 close_fn, 递减 host ref_count, 清槽并释放)
 */
void bus_client_unregister(struct bus_pool *pool, struct bus_client_desc *cli,
			   bus_client_hw_fn close_fn);

/**
 * @brief 独立设备硬件打开 (幂等; 维护 cli->hw_open)
 */
mt_err_t bus_client_open_hw(struct bus_client_desc *cli,
			    bus_client_hw_fn	    open_fn) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 独立设备硬件关闭 (幂等; 维护 cli->hw_open)
 */
mt_err_t bus_client_close_hw(struct bus_client_desc *cli,
			     bus_client_hw_fn	     close_fn) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 共享控制器硬件打开 (按 host->hw_open_count 引用计数, 首次 0→1 时调 host_open_fn)
 */
mt_err_t bus_client_open_shared_hw(struct bus_client_desc *cli,
				   bus_host_hw_fn	   host_open_fn) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 共享控制器硬件关闭 (按 host->hw_open_count 引用计数, 末次 1→0 时调 host_close_fn)
 */
mt_err_t bus_client_close_shared_hw(struct bus_client_desc *cli,
				    bus_host_hw_fn	    host_close_fn) MINI_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* Async callback bridge */
/* -------------------------------------------------------------------------- */
typedef void (*bus_async_user_cb_t)(struct device *pdev, const void *trans, void *userdata);

struct bus_async_bridge {
	struct device	   *pdev;     /**< 关联设备 */
	bus_async_user_cb_t cb;	      /**< 用户回调 */
	void		   *userdata; /**< 用户私有数据 */
	uint8_t		    in_use;   /**< 槽位占用标志 */
};

struct bus_async_bridge *bus_async_bridge_claim(struct bus_async_bridge *slots, size_t slot_count);
void bus_async_bridge_bind(struct bus_async_bridge *bridge, struct device *pdev,
			   bus_async_user_cb_t cb, void *userdata);
void bus_async_bridge_release(struct bus_async_bridge *bridge);
void bus_async_bridge_complete(void *userdata, const void *trans);

#ifdef __cplusplus
}
#endif

#endif /* BUS_H */
