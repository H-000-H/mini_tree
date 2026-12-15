/**
 * @file hal_flash.c
 * @author H-000-H
 * @brief hal flash 实现
 * @note Weak empty HAL stub — board overrides.
 *       移植时直接复制本文件为板级强实现, 按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +------------------------------------------------------------------------------+
 * | VFS (vfs-flash.c) DTS -> HAL 字段映射                                        |
 * +------+----------------------------------+------------------------------------+
 * | 级别 | DTS 属性                         | HAL 配置字段                       |
 * +------+----------------------------------+------------------------------------+
 * | 必选 | base-addr / size                 | cfg.base_addr / cfg.size           |
 * | 可选 | erase-size / write-align / flags | cfg.{erase_size,write_align,flags} |
 * +------+----------------------------------+------------------------------------+
 */

#include "hal_flash.h"

#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else
/**
 * @brief 初始化 Flash 对象 (probe 阶段调用, 仅校验与缓存)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、cfg==NULL 或 size/erase_size/write_align 为 0 返回 MINI_ERR_INVAL;
 *          缓存 cfg 到 pdev->cfg 并置 pdev->is_open=false。
 *        - 不应做: 不得在 init 内解锁控制器或执行任何擦除/写入操作。
 */
MINI_WEAK mt_err_t hal_flash_init(struct hal_flash_dev *pdev, const struct hal_flash_config *cfg)
{
	(void)pdev;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 反初始化 Flash 对象
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 确保 Flash 控制器已加锁并置 pdev->is_open=false。
 *        - 不应做: 不得擦除任何分区数据。
 */
MINI_WEAK mt_err_t hal_flash_deinit(struct hal_flash_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 打开 Flash 分区 (vfs_flash 首次 open 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 准备片内 Flash 访问时钟/状态并置 pdev->is_open=true。
 *        - 不应做: 不得在 open 时长期保持 Flash 解锁状态 (解锁仅应在 write/erase 窗口内进行)。
 */
MINI_WEAK mt_err_t hal_flash_open(struct hal_flash_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 关闭 Flash 分区 (vfs_flash 末次 close 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 确保控制器处于加锁安全态并置 pdev->is_open=false。
 *        - 不应做: 不得破坏 pdev->cfg 配置快照 (后续重开需复用)。
 */
MINI_WEAK mt_err_t hal_flash_close(struct hal_flash_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 读取 Flash 数据
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、!pdev->is_open、buf==NULL 或越界 (offset + len > cfg.size) 返回 MINI_ERR_INVAL;
 *          len==0 直接返回 MINI_OK; 从 base_addr + offset 拷贝 len 字节。
 *        - 不应做: 不得使用 32 位加法不防溢出直接判断越界。
 */
MINI_WEAK mt_err_t hal_flash_read(struct hal_flash_dev *pdev, uint32_t offset, void *buf,
				  size_t len)
{
	(void)pdev;
	(void)offset;
	(void)buf;
	(void)len;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 写入 Flash 数据 (须先擦后写)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、!pdev->is_open、buf==NULL、越界或 offset/len 未按 write_align 对齐返回 MINI_ERR_INVAL;
 *          解锁 → 清除历史错误标志 → 按芯片字宽编程 → 加锁, 若有数据缓存需失效/同步。
 *        - 不应做: 不得在 write 内偷偷整页擦除 (避免误擦同页其它有效数据), 也不得在退出时遗留解锁状态。
 */
MINI_WEAK mt_err_t hal_flash_write(struct hal_flash_dev *pdev, uint32_t offset, const void *buf,
				   size_t len)
{
	(void)pdev;
	(void)offset;
	(void)buf;
	(void)len;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 擦除 Flash 区域
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、!pdev->is_open、len==0、越界或 offset/len 未按 erase_size 对齐返回 MINI_ERR_INVAL;
 *          解锁 → 清除历史标志 → 逐扇区/页擦除 → 加锁, 若有数据缓存需失效/同步。
 *        - 不应做: 不得向上静默扩擦超出 [offset, offset + len) 之外的扇区 (未对齐直接报错)。
 */
MINI_WEAK mt_err_t hal_flash_erase(struct hal_flash_dev *pdev, uint32_t offset, size_t len)
{
	(void)pdev;
	(void)offset;
	(void)len;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 获取 Flash 分区几何信息
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 info==NULL 返回 MINI_ERR_INVAL; 回传 pdev->cfg。
 *        - 不应做: 不得修改硬件状态。
 */
MINI_WEAK mt_err_t hal_flash_get_info(const struct hal_flash_dev *pdev,
				      struct hal_flash_config	 *info)
{
	(void)pdev;
	(void)info;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */
