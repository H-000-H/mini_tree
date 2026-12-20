/**
 * @file device.h
 * @author H-000-H
 * @brief 设备模型: device_node (编译期只读) + device (运行时) + VFS 便捷包装
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef BOARD_DEVICE_H
#define BOARD_DEVICE_H

#include "board_nodes.h"
#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "hal_gpio.h"
#include "mini_backend.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 应用层返回值检查开关 (底层 HAL/bus 不受此影响, 始终由 CONFIG_COMPILER_WARN_UNUSED_RESULT 控制) */
#if defined(CONFIG_DEVICE_WARN_UNUSED_RESULT)
#define DEVICE_WARN_UNUSED_RESULT MINI_WARN_UNUSED_RESULT
#else
#define DEVICE_WARN_UNUSED_RESULT
#endif

/* VFS / 设备层互斥锁裁剪开关: 显式选择空实现分支, 或单核非抢占裸机自动省略 */
#if defined(CONFIG_VFS_LOCK_NONE) || (defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_PREEMPT))
#define BOARD_VFS_LOCK_NONE 1
#else
#define BOARD_VFS_LOCK_NONE 0
#endif

#define MINI_MAX_DEVICES DEV_ID_COUNT

/* 编译期属性类型 */
enum device_prop_type {
	DEVICE_PROP_INT	      = 0, /**< 单个 32 位整型 / 布尔值 */
	DEVICE_PROP_INT_ARRAY = 1, /**< 32 位整型数组 (int_arr + count) */
	DEVICE_PROP_STR	      = 2, /**< 字符串 (str) */
};

/* 编译期属性 (dtc-lite 展开, runtime 只读) */
struct device_property {
	const char *key;   /**< 属性键名 */
	uint8_t	    type;  /**< enum device_prop_type */
	uint8_t	    count; /**< 数组元素个数 (INT_ARRAY 时有效) */
	union {
		int32_t	       int_val; /**< DEVICE_PROP_INT */
		const int32_t *int_arr; /**< DEVICE_PROP_INT_ARRAY */
		const char    *str;	/**< DEVICE_PROP_STR */
	} u;
};

enum device_criticality {
	DEVICE_CRIT_IGNORE = 0, /**< 可无声忽略 */
	DEVICE_CRIT_WARNING,	/**< 失败时记录告警 (默认) */
	DEVICE_CRIT_FATAL,	/**< 失败时触发 MINI_PANIC 安全停机 */
};

enum device_status {
	DEVICE_STATUS_DISABLED = 0, /**< 已禁用 */
	DEVICE_STATUS_UNINIT,	    /**< 未初始化 */
	DEVICE_STATUS_READY,	    /**< 就绪 */
	DEVICE_STATUS_PROBED,	    /**< 已探测 */
	DEVICE_STATUS_RUNNING,	    /**< 运行中 */
	DEVICE_STATUS_SUSPENDED,    /**< 已挂起 */
	DEVICE_STATUS_ERROR,	    /**< 错误 */
	DEVICE_STATUS_REMOVED,	    /**< 已移除 */
};

/* reg 条目 (dtc-lite 按 #address-cells / #size-cells 分组) */
struct device_reg {
	const uint32_t *addr;	    /**< 地址值数组 [#address-cells 个] */
	const uint32_t *size;	    /**< 长度值数组 [#size-cells 个] (NULL 若 size-cells == 0) */
	uint8_t		addr_cells; /**< 地址单元数 */
	uint8_t		size_cells; /**< 长度单元数 */
};

/* interrupt 条目 (dtc-lite 按 #interrupt-cells 分组) */
struct device_irq {
	int irq;   /**< 中断号（供 hal_irq_enable 使用） */
	int type;  /**< 中断类型（GIC SPI=0, PPI=1, 或直接填 flags） */
	int flags; /**< 中断标志（IRQ_TYPE_LEVEL_HIGH 等） */
};

struct device;

/* 编译期只读设备树节点 (dtc-lite 生成) */
struct device_node {
	const char		     *name;	  /**< 节点名称 */
	const char		     *label;	  /**< DTS label (如 pwm_backlight) */
	const char		     *compatible; /**< compatible 字符串 */
	const char		     *path;	  /**< DTS 全路径 (如 /soc/spi2@0) */
	const struct device_property *props;	  /**< 属性表 */
	const device_id_t	     *deps;	  /**< 依赖设备 ID 表 */
	const struct device_reg	     *regs;	  /**< reg 条目表（预分组, NULL 表示无 reg） */
	const struct device_irq	     *irqs;   /**< interrupt 表（预分组, NULL 表示无 interrupts） */
	uint8_t			      status; /**< 编译期默认状态 */
	uint8_t			      criticality; /**< DEVICE_CRIT_xxx: probe 失败时的系统行为 */
	uint8_t			      flags;	   /**< DEVICE_FLAG_xxx */
	uint8_t			      prop_count;  /**< 属性数量 */
	uint8_t			      dep_count;   /**< 依赖数量 */
	uint8_t			      reg_count;   /**< reg 条目数 */
	uint8_t			      irq_count;   /**< interrupt 条目数 */
};

/* 各 compatible 属性契约见 docs/cn/device_tree_porting.md */

/* 编译期节点标志 */
#define DEVICE_FLAG_DIRECT 0x01 /* 直接访问 (direct), 无需运行时 struct device 实例 */

/* device_open flags (POSIX 风格; 0 = DEV_O_RDWR | 阻塞) */
#define DEV_O_RDONLY 0x01u			  /**< 只读 */
#define DEV_O_WRONLY 0x02u			  /**< 只写 */
#define DEV_O_RDWR (DEV_O_RDONLY | DEV_O_WRONLY)  /**< 读写 */
#define DEV_O_NONBLOCK 0x04u			  /**< 非阻塞 */
#define DEV_O_ACCMODE (DEV_O_RDONLY | DEV_O_WRONLY) /**< 访问方向掩码 */
#define DEV_O_MASK (DEV_O_ACCMODE | DEV_O_NONBLOCK) /**< 合法位掩码 */

/* VFS 操作表
 * init/open/close/ioctl/suspend/resume 返回 mt_err_t;
 * write/read 返回 int (已传输字节数或负 MINI_ERR_*, 混合契约) */
struct file_operations {
	mt_err_t (*init)(struct device *pdev);		     /**< 设备初始化 (可选; 与 open 均为空时 probe 后自动就绪) */
	mt_err_t (*open)(struct device *pdev, uint32_t flags); /**< 打开设备 (可选, flags 见 DEV_O_*) */
	mt_err_t (*close)(struct device *pdev);		     /**< 关闭设备 (可选, NULL 时仅切换状态) */
	int (*write)(struct device *pdev, const void *buffer, size_t len,
		     uint32_t timeout_ms); /**< 写数据: 已写字节数或负数 MINI_ERR_* (混合契约) */
	int (*read)(struct device *pdev, void *buffer, size_t len,
		    uint32_t timeout_ms); /**< 读数据: 已读字节数或负数 MINI_ERR_* (混合契约) */
	mt_err_t (*ioctl)(struct device *pdev, int cmd, void *arg, size_t arg_len,
			  uint32_t timeout_ms);	  /**< 控制命令 */
	mt_err_t (*suspend)(struct device *pdev); /**< 挂起设备 */
	mt_err_t (*resume)(struct device *pdev);  /**< 恢复设备 */
};

/* 运行时设备实例 */
struct device {
	const struct device_node     *node;	 /**< 指向编译期节点 */
	enum device_status	      status;	 /**< 运行时状态 */
	void			     *priv_data; /**< 驱动私有数据 (VFS 层) */
	const struct file_operations *ops;	 /**< 操作函数表 */
#if !BOARD_VFS_LOCK_NONE
	mini_mutex_t	    *lock; /**< per-device 递归锁 (mini_mutex_create_static_recursive) */
#endif
#if !defined(CONFIG_DEV_LC_NONE)
	struct dev_lifecycle lc;   /**< 驱动 I/O 生命周期 (probe 时 device_lc_bind) */
#endif
	void		    *platform_data; /**< board 层注入的静态数据, probe 前设置 */
	void		    *bus_host;	    /**< 控制器设备挂接的总线 host 描述符 (O(1) 绑定) */
	const char	    *magic;	    /**< 设备魔数 ("<模块名>-mini-tree-device",
					       用于验证设备类型)find_by_label不强制检验提供给上层自检验设备类型*/
};

/* -------------------------------------------------------------------------- */
/* 设备魔数 (字符串 — 各 vfs/驱动自定义名字, 与基础魔数拼接) */
/* -------------------------------------------------------------------------- */

/** 设备魔数基名: 与模块自定义名字拼接, 如 "uart-mini-tree-device" */
#define MINI_TREE_DEVICE_MAGIC "mini-tree-device"

/** 模块名与基名之间的分隔符 */
#define MINI_TREE_DEVICE_MAGIC_SEP "-"

#define MINI_TREE_DEVICE_MAGIC_OF(name) MINI_TREE_DEVICE_MAGIC_OF_(name)
#define MINI_TREE_DEVICE_MAGIC_OF_(name) #name MINI_TREE_DEVICE_MAGIC_SEP MINI_TREE_DEVICE_MAGIC

/**
 * @brief 创建设备魔数: 写入 "<name>-mini-tree-device" (vfs/驱动 probe 时各自传自己的名字)
 * @param[in] name 模块自定义名字 (全小写标识符, 如 uart / nrf24l01)
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK; pdev 为 NULL 返回 MINI_ERR_INVAL
 */
#define MINI_TREE_DEVICE_MAGIC_CREATE(name, pdev)                                            \
	__extension__({                                                                      \
		struct device *_dev_ = (pdev);                                               \
		((_dev_ != NULL) ? (_dev_->magic = MINI_TREE_DEVICE_MAGIC_OF(name), MINI_OK) \
				 : MINI_ERR_INVAL);                                          \
	})

/**
 * @brief 校验设备魔数是否匹配 (识别本模块设备实例)
 * @param[in] pdev  设备对象指针
 * @param[in] magic 期望魔数 (MINI_TREE_DEVICE_MAGIC_OF(name) 的展开结果)
 * @return 匹配返回 MINI_OK; pdev 为 NULL 返回 MINI_ERR_INVAL;
 *         magic 未设置返回 MINI_ERR_NOTINIT; 魔数不匹配返回 MINI_ERR_INVAL
 */
static inline mt_err_t device_magic_check(const struct device *pdev, const char *magic)
{
	if (pdev == NULL) {
		return MINI_ERR_INVAL;
	}
	if (pdev->magic == NULL) {
		return MINI_ERR_NOTINIT;
	}
	return (strcmp(pdev->magic, magic) == 0) ? MINI_OK : MINI_ERR_INVAL;
}

/** 按模块自定义名字校验魔数 (name 须与 MINI_TREE_DEVICE_MAGIC_CREATE 一致) */
#define MINI_TREE_DEVICE_MAGIC_CHECK(name, pdev) \
	device_magic_check((pdev), MINI_TREE_DEVICE_MAGIC_OF(name))

/* -------------------------------------------------------------------------- */
/* 查找设备 */
/* -------------------------------------------------------------------------- */
/**
 * @brief 按名称查找设备
 * @param[in] name 设备名称
 * @return 设备实例指针; 未找到返回 NULL
 */
struct device *device_find(const char *name);
/**
 * @brief 按 DTS label 查找设备
 * @param[in] label DTS label (如 pwm_backlight)
 * @return 设备实例指针; 未找到返回 NULL
 */
struct device *device_find_by_label(const char *label);
/**
 * @brief 按 compatible 字符串查找设备
 * @param[in] compatible compatible 字符串
 * @return 设备实例指针; 未找到返回 NULL
 */
struct device *device_find_by_compatible(const char *compatible);
/**
 * @brief 按设备 ID 查找设备
 * @param[in] id 设备 ID (device_id_t)
 * @return 设备实例指针; 未找到返回 NULL
 */
struct device *device_find_by_id(device_id_t id);
/**
 * @brief 按 DTS 全路径查找设备
 * @param[in] path DTS 全路径 (如 /soc/spi2@0)
 * @return 设备实例指针; 未找到返回 NULL
 */
struct device *device_find_by_path(const char *path) DEVICE_WARN_UNUSED_RESULT;
/**
 * @brief 获取设备父节点
 * @param[in] pdev 设备对象指针
 * @return 父设备实例指针; 无父节点返回 NULL
 */
struct device *device_get_parent(const struct device *pdev);

/* -------------------------------------------------------------------------- */
/* 从属性中解析 phandle 引用并返回目标设备 */
/* -------------------------------------------------------------------------- */
/**
 * @brief 解析属性中的 phandle 引用并返回目标设备
 * @param[in] pdev 设备对象指针
 * @param[in] key 属性键名 (含 phandle 引用)
 * @return 目标设备实例指针; 解析失败返回 NULL
 */
struct device *device_get_phandle_dev(const struct device *pdev,
				      const char	  *key) DEVICE_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* 读取属性（从 pdev->node 读取） */
/* -------------------------------------------------------------------------- */
/**
 * @brief 读取 int 属性
 * @param[in] pdev 设备对象指针
 * @param[in] key 属性键名
 * @param[out] val 回传属性值
 * @return 成功返回 MINI_OK, 属性缺失返回 MINI_ERR_NODEV
 */
mt_err_t device_get_prop_int(const struct device *pdev, const char *key,
			     int *val) DEVICE_WARN_UNUSED_RESULT;
/**
 * @brief 读取 int 数组属性
 * @param[in] pdev 设备对象指针
 * @param[in] key 属性键名
 * @param[out] out_arr 回传数组
 * @param[in] max_len 数组容量
 * @return 成功返回 MINI_OK, 属性缺失或超长返回 MINI_ERR_NODEV
 */
mt_err_t device_get_prop_int_array(const struct device *pdev, const char *key, int *out_arr,
				   int max_len) DEVICE_WARN_UNUSED_RESULT;
/**
 * @brief 读取字符串属性
 * @param[in] pdev 设备对象指针
 * @param[in] key 属性键名
 * @param[out] val 回传字符串指针 (指向节点只读内存)
 * @return 成功返回 MINI_OK, 属性缺失返回 MINI_ERR_NODEV
 */
mt_err_t device_get_prop_str(const struct device *pdev, const char *key,
			     const char **val) DEVICE_WARN_UNUSED_RESULT;
/**
 * @brief 读取 bool 属性
 * @param[in] pdev 设备对象指针
 * @param[in] key 属性键名
 * @param[out] val 回传布尔值 (0/1)
 * @return 成功返回 MINI_OK, 属性缺失返回 MINI_ERR_NODEV
 */
mt_err_t device_get_prop_bool(const struct device *pdev, const char *key,
			      int *val) DEVICE_WARN_UNUSED_RESULT;

/** @brief 批量整型 DTS 属性描述符 (用于表驱动解析, 缩减 VFS probe 代码体积) */
struct device_int_prop_desc {
	const char *name;     /**< DTS 属性键名 */
	uint16_t    offset;   /**< 目标结构体字段偏移 (offsetof) */
	uint8_t	    size;     /**< 字段字节宽度 (1 / 2 / 4) */
	uint8_t	    required; /**< 1 = 缺失返回 MINI_ERR_INVAL; 0 = 缺失保持原值 */
};

/**
 * @brief 按描述符表批量读取整型 DTS 属性到目标结构体
 * @param[in]  pdev       设备对象指针
 * @param[in]  descs      属性描述符数组
 * @param[in]  count      描述符个数
 * @param[out] dst_struct 目标配置结构体指针
 * @return 成功返回 MINI_OK; 参数非法或必填属性缺失返回 MINI_ERR_INVAL
 */
struct mini_slot;

/**
 * @brief VFS/驱动通用池槽位申请: 校验 pdev、写入设备魔数、申请槽位并清零对象内存
 * @param[in,out] pdev      设备对象指针
 * @param[in]     magic     设备魔数字符串 (可为 NULL)
 * @param[in,out] ctrl      mini_slot 池控制器
 * @param[in,out] pool_base 静态对象池首地址
 * @param[in]     elem_size 单个对象字节数
 * @param[out]    out_idx   可选输出已申请到的槽位下标
 * @return 成功返回清零后的对象指针; pdev 非法或池满返回 NULL
 */
void *device_pool_claim(struct device *pdev, const char *magic, struct mini_slot *ctrl,
			void *pool_base, size_t elem_size, int *out_idx);

/**
 * @brief VFS/驱动通用设备移除: remove_start -> ops_unregister -> drain -> hw_deinit -> 归还池槽 -> finish
 * @param[in,out] pdev      设备对象指针
 * @param[in,out] ctrl      mini_slot 池控制器
 * @param[in,out] pool_base 静态对象池首地址
 * @param[in]     elem_size 单个对象字节数
 * @param[in]     pool_idx  池槽位下标
 * @param[in]     hw_deinit 可选硬件反初始化回调 (返回非 MINI_OK 时中止并 finish 生命周期)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_pool_remove(struct device *pdev, struct mini_slot *ctrl, void *pool_base,
			    size_t elem_size, int pool_idx,
			    mt_err_t (*hw_deinit)(struct device *pdev, void *priv));

mt_err_t device_read_int_props(const struct device		 *pdev,
			       const struct device_int_prop_desc *descs, size_t count,
			       void *dst_struct);

/**
 * @brief 获取设备名称
 * @param[in] pdev 设备对象指针
 * @return 设备名称字符串
 */
const char *device_get_name(const struct device *pdev);
/**
 * @brief 获取设备 compatible 字符串
 * @param[in] pdev 设备对象指针
 * @return compatible 字符串
 */
const char *device_get_compatible(const struct device *pdev);
/**
 * @brief 获取设备运行时状态
 * @param[in] pdev 设备对象指针
 * @return device_status 状态
 */
enum device_status device_get_status(const struct device *pdev);
/**
 * @brief 获取设备关键性等级
 * @param[in] pdev 设备对象指针
 * @return device_criticality 等级
 */
enum device_criticality device_get_criticality(const struct device *pdev);

/* -------------------------------------------------------------------------- */
/* 读取第 idx 条 reg 条目（按 #address-cells / #size-cells 分组） */
/* -------------------------------------------------------------------------- */
/**
 * @brief 读取第 idx 条 reg 条目
 * @param[in] pdev 设备对象指针
 * @param[in] idx reg 条目索引
 * @param[out] out 回传 reg 条目指针
 * @return 成功返回 MINI_OK, 索引越界返回 MINI_ERR_INVAL
 */
mt_err_t device_get_reg(const struct device *pdev, int idx,
			const struct device_reg **out) DEVICE_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* 读取第 idx 条 interrupt 条目（按 #interrupt-cells 分组） */
/* -------------------------------------------------------------------------- */
/**
 * @brief 读取第 idx 条 interrupt 条目
 * @param[in] pdev 设备对象指针
 * @param[in] idx interrupt 条目索引
 * @param[out] out 回传 interrupt 条目指针
 * @return 成功返回 MINI_OK, 索引越界返回 MINI_ERR_INVAL
 */
mt_err_t device_get_irq(const struct device *pdev, int idx,
			const struct device_irq **out) DEVICE_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* 运行时状态管理 */
/* -------------------------------------------------------------------------- */
/**
 * @brief 设置设备状态
 * @param[in] pdev 设备对象指针
 * @param[in] status 设备状态
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_INVAL
 */
mt_err_t device_set_status(struct device     *pdev,
			   enum device_status status) DEVICE_WARN_UNUSED_RESULT;

/**
 * @brief 设置设备私有数据
 * @param[in] pdev 设备对象指针
 * @param[in] priv 私有数据指针
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_INVAL
 */
mt_err_t device_set_priv(struct device *pdev, void *priv) DEVICE_WARN_UNUSED_RESULT;

/**
 * @brief 获取设备私有数据
 * @param[in] pdev 设备对象指针
 * @return 私有数据指针
 */
void *device_get_priv(const struct device *pdev);

/* -------------------------------------------------------------------------- */
/* 设备遍历 */
/* -------------------------------------------------------------------------- */
/**
 * @brief 获取首个设备 (遍历起点)
 * @return 首个设备指针; 无设备返回 NULL
 */
struct device *device_get_first(void);
/**
 * @brief 获取下一个设备
 * @param[in] prev 当前设备指针
 * @return 下一设备指针; 遍历结束返回 NULL
 */
struct device *device_get_next(const struct device *prev);
/**
 * @brief 查询设备总数
 * @return 设备数量
 */
int device_get_count(void);

/* -------------------------------------------------------------------------- */
/* 设备树加载 */
/* -------------------------------------------------------------------------- */
/**
 * @brief 加载设备树并全量静态分配设备实例
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_tree_init(void) DEVICE_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* 设备锁（device_tree_init 中已完成全量静态分配; 空实现分支下内联为空操作） */
/* -------------------------------------------------------------------------- */
#if BOARD_VFS_LOCK_NONE
static inline DEVICE_WARN_UNUSED_RESULT mt_err_t device_lock_bind(struct device *pdev)
{
	return pdev ? MINI_OK : MINI_ERR_INVAL;
}
static inline DEVICE_WARN_UNUSED_RESULT mt_err_t device_lock(struct device *pdev)
{
	return pdev ? MINI_OK : MINI_ERR_INVAL;
}
static inline DEVICE_WARN_UNUSED_RESULT mt_err_t device_unlock(struct device *pdev)
{
	return pdev ? MINI_OK : MINI_ERR_INVAL;
}
#else
/**
 * @brief 加锁设备 (per-device 递归锁)
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_lock_bind(struct device *pdev) DEVICE_WARN_UNUSED_RESULT;
mt_err_t device_lock(struct device *pdev) DEVICE_WARN_UNUSED_RESULT;
/**
 * @brief 解锁设备
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_unlock(struct device *pdev) DEVICE_WARN_UNUSED_RESULT;
#endif

/* -------------------------------------------------------------------------- */
/* 驱动卸载清理 */
/* 清除 pdev->priv_data + pdev->ops, 切断幽灵指针链. */
/* 由 driver remove 函数在最后调用, 替代手写 device_set_priv(pdev,NULL)+pdev->ops=NULL. */
/* -------------------------------------------------------------------------- */
/**
 * @brief 注销设备操作: 清除 priv_data 与 ops, 切断幽灵指针链
 * @param[in] pdev 设备对象指针
 */
void device_ops_unregister(struct device *pdev);

/* -------------------------------------------------------------------------- */
/* 驱动 I/O 生命周期 (dev_lifecycle 绑定在 struct device 上) */
/* -------------------------------------------------------------------------- */
/**
 * @brief 获取设备生命周期状态机指针
 * @param[in] pdev 设备对象指针
 * @return 生命周期状态机指针
 */
struct dev_lifecycle *device_lc(struct device *pdev);
/**
 * @brief 绑定设备生命周期状态机 (probe 时调用)
 * @param[in] pdev 设备对象指针
 */
void device_lc_bind(struct device *pdev);

/* -------------------------------------------------------------------------- */
/* VFS 便捷包装（框架层自动持锁） */
/* device_open/close/suspend/resume + device_write/read/ioctl 均在持锁状态下 */
/* 完成状态检查与 ops 调用, 确保 check-then-act 的原子性. */
/* -------------------------------------------------------------------------- */
/**
 * @brief 打开设备 (持锁)
 * @param[in] pdev 设备对象指针
 * @param[in] flags 打开标志 (DEV_O_RDONLY / DEV_O_WRONLY / DEV_O_RDWR / DEV_O_NONBLOCK;
 *            0 等价 DEV_O_RDWR, 未知位返回 MINI_ERR_INVAL)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_open(struct device *pdev, uint32_t flags) DEVICE_WARN_UNUSED_RESULT;
/**
 * @brief 关闭设备 (持锁)
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_close(struct device *pdev) DEVICE_WARN_UNUSED_RESULT;
/**
 * @brief 写数据 (持锁)
 * @param[in] pdev 设备对象指针
 * @param[in] buf 发送缓冲区
 * @param[in] len 发送长度
 * @param[in] timeout_ms 超时毫秒数
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_write(struct device *pdev, const void *buf, size_t len,
		      uint32_t timeout_ms) DEVICE_WARN_UNUSED_RESULT;
/**
 * @brief 读数据 (持锁)
 * @param[in] pdev 设备对象指针
 * @param[out] buf 接收缓冲区
 * @param[in] len 接收长度
 * @param[in] timeout_ms 超时毫秒数
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_read(struct device *pdev, void *buf, size_t len,
		     uint32_t timeout_ms) DEVICE_WARN_UNUSED_RESULT;
/**
 * @brief 执行控制命令 (持锁)
 * @param[in] pdev 设备对象指针
 * @param[in] cmd 控制命令
 * @param[in] arg 命令参数
 * @param[in] arg_len 参数实际长度 (通常 sizeof(结构体)); 驱动以
 *            `arg_len < sizeof(期望类型)` 拒绝过小参数, 允许更大结构体以向前兼容
 * @param[in] timeout_ms 超时毫秒数
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len,
		      uint32_t timeout_ms) DEVICE_WARN_UNUSED_RESULT;
/**
 * @brief 挂起设备 (持锁)
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_suspend(struct device *pdev) DEVICE_WARN_UNUSED_RESULT;
/**
 * @brief 恢复设备 (持锁)
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_resume(struct device *pdev) DEVICE_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* BOARD_DEVICE_H */
