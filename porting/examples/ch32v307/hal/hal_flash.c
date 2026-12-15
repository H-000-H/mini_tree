/**
 * @file hal_flash.c
 * @brief CH32V307 片内 Flash HAL (基于 WCH SPL ch32v30x_flash)
 * @note  CH32V307 移植要点:
 *        - 标准擦除页 4 KB (FLASH_ErasePage), 写入仅支持 2B HalfWord 或 4B Word 对齐编程
 *        - 写/擦前解锁并清标志, 结束/关闭/反初始化均立即 FLASH_Lock()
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

#include "ch32v30x_flash.h"
#include "status.h"
#include <string.h>

#define CH32_FLASH_STD_PAGE_SIZE 4096U
#define CH32_FLASH_WRITE_HALFWORD 2U
#define CH32_FLASH_WRITE_WORD 4U

/* 校验 [offset, offset+len) 是否落在分区容量范围内 */
static bool flash_range_ok(const struct hal_flash_config *cfg, uint32_t offset, size_t len)
{
	if (offset > cfg->size)
		return false;
	return len <= (size_t)(cfg->size - offset);
}

/* 将 WCH FLASH_Status 映射为 mini-tree 错误码 */
static mt_err_t flash_status_to_err(FLASH_Status st)
{
	switch (st)
	{
	case FLASH_COMPLETE:
		return MINI_OK;
	case FLASH_TIMEOUT:
		return MINI_ERR_TIMEOUT;
	case FLASH_OP_RANGE_ERROR:
	case FLASH_ALIGN_ERROR:
	case FLASH_ADR_RANGE_ERROR:
		return MINI_ERR_INVAL;
	default:
		return MINI_ERR_IO;
	}
}

/**
 * @brief 初始化 Flash 对象 (probe 阶段调用, 仅校验与缓存)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、cfg==NULL 或 size/erase_size/write_align 为 0 返回 MINI_ERR_INVAL;
 *          缓存 cfg 到 pdev->cfg 并置 pdev->is_open=false。
 *        - 不应做: 不得在 init 内解锁控制器或执行任何擦除/写入操作。
 */
mt_err_t hal_flash_init(struct hal_flash_dev *pdev, const struct hal_flash_config *cfg)
{
	if ((pdev == NULL) || (cfg == NULL))
		return MINI_ERR_INVAL;

	if ((cfg->base_addr == 0U) || (cfg->size == 0U) || (cfg->erase_size == 0U))
		return MINI_ERR_INVAL;

	if ((cfg->write_align != CH32_FLASH_WRITE_HALFWORD) &&
	    (cfg->write_align != CH32_FLASH_WRITE_WORD))
		return MINI_ERR_INVAL;

	if ((cfg->erase_size != CH32_FLASH_STD_PAGE_SIZE) ||
	    ((cfg->base_addr % cfg->erase_size) != 0U) || ((cfg->size % cfg->erase_size) != 0U))
		return MINI_ERR_INVAL;

	pdev->cfg     = *cfg;
	pdev->is_open = false;
	return MINI_OK;
}

/**
 * @brief 反初始化 Flash 对象
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 确保 Flash 控制器已加锁并置 pdev->is_open=false。
 *        - 不应做: 不得擦除任何分区数据。
 */
mt_err_t hal_flash_deinit(struct hal_flash_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	FLASH_Lock();
	pdev->is_open = false;
	return MINI_OK;
}

/**
 * @brief 打开 Flash 分区 (vfs_flash 首次 open 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 准备片内 Flash 访问时钟/状态并置 pdev->is_open=true。
 *        - 不应做: 不得在 open 时长期保持 Flash 解锁状态 (解锁仅应在 write/erase 窗口内进行)。
 */
mt_err_t hal_flash_open(struct hal_flash_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	pdev->is_open = true;
	return MINI_OK;
}

/**
 * @brief 关闭 Flash 分区 (vfs_flash 末次 close 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 确保控制器处于加锁安全态并置 pdev->is_open=false。
 *        - 不应做: 不得破坏 pdev->cfg 配置快照 (后续重开需复用)。
 */
mt_err_t hal_flash_close(struct hal_flash_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	FLASH_Lock();
	pdev->is_open = false;
	return MINI_OK;
}

/**
 * @brief 读取 Flash 数据
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、!pdev->is_open、buf==NULL 或越界 (offset + len > cfg.size) 返回 MINI_ERR_INVAL;
 *          len==0 直接返回 MINI_OK; 从 base_addr + offset 拷贝 len 字节。
 *        - 不应做: 不得使用 32 位加法不防溢出直接判断越界。
 */
mt_err_t hal_flash_read(struct hal_flash_dev *pdev, uint32_t offset, void *buf, size_t len)
{
	if ((pdev == NULL) || !pdev->is_open || (buf == NULL))
		return MINI_ERR_INVAL;

	if (!flash_range_ok(&pdev->cfg, offset, len))
		return MINI_ERR_INVAL;

	if (len == 0U)
		return MINI_OK;

	(void)memcpy(buf, (const void *)(pdev->cfg.base_addr + offset), len);
	return MINI_OK;
}

/**
 * @brief 写入 Flash 数据 (须先擦后写)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、!pdev->is_open、buf==NULL、越界或 offset/len 未按 write_align 对齐返回 MINI_ERR_INVAL;
 *          解锁 → 清除历史错误标志 → 按芯片字宽编程 → 加锁, 若有数据缓存需失效/同步。
 *        - 不应做: 不得在 write 内偷偷整页擦除 (避免误擦同页其它有效数据), 也不得在退出时遗留解锁状态。
 */
mt_err_t hal_flash_write(struct hal_flash_dev *pdev, uint32_t offset, const void *buf, size_t len)
{
	const uint8_t *src;
	uint32_t       addr;
	uint32_t       align;
	mt_err_t       ret = MINI_OK;

	if ((pdev == NULL) || !pdev->is_open || (buf == NULL))
		return MINI_ERR_INVAL;

	if (!flash_range_ok(&pdev->cfg, offset, len))
		return MINI_ERR_INVAL;

	if (len == 0U)
		return MINI_OK;

	align = pdev->cfg.write_align;
	if (((offset % align) != 0U) || ((len % align) != 0U))
		return MINI_ERR_INVAL;

	src  = (const uint8_t *)buf;
	addr = (uint32_t)(pdev->cfg.base_addr + offset);

	FLASH_Unlock();
	FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR);

	for (size_t done = 0U; done < len; done += align)
	{
		FLASH_Status st;

		if (align == CH32_FLASH_WRITE_WORD)
		{
			/* 用 memcpy 规避调用方 buf 未按 4/2 字节对齐导致 RISC-V 非对齐访存异常 */
			uint32_t word = 0U;
			(void)memcpy(&word, src + done, sizeof(word));
			st = FLASH_ProgramWord(addr + (uint32_t)done, word);
		}
		else
		{
			uint16_t half = 0U;
			(void)memcpy(&half, src + done, sizeof(half));
			st = FLASH_ProgramHalfWord(addr + (uint32_t)done, half);
		}

		ret = flash_status_to_err(st);
		if (ret != MINI_OK)
			break;
	}

	FLASH_Lock();
	return ret;
}

/**
 * @brief 擦除 Flash 区域
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、!pdev->is_open、len==0、越界或 offset/len 未按 erase_size 对齐返回 MINI_ERR_INVAL;
 *          解锁 → 清除历史标志 → 逐扇区/页擦除 → 加锁, 若有数据缓存需失效/同步。
 *        - 不应做: 不得向上静默扩擦超出 [offset, offset + len) 之外的扇区 (未对齐直接报错)。
 */
mt_err_t hal_flash_erase(struct hal_flash_dev *pdev, uint32_t offset, size_t len)
{
	uint32_t addr;
	uint32_t page_sz;
	mt_err_t ret = MINI_OK;

	if ((pdev == NULL) || !pdev->is_open || (len == 0U))
		return MINI_ERR_INVAL;

	if (!flash_range_ok(&pdev->cfg, offset, len))
		return MINI_ERR_INVAL;

	page_sz = pdev->cfg.erase_size;
	if (((offset % page_sz) != 0U) || ((len % page_sz) != 0U))
		return MINI_ERR_INVAL;

	addr = (uint32_t)(pdev->cfg.base_addr + offset);

	FLASH_Unlock();
	FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR);

	for (size_t done = 0U; done < len; done += page_sz)
	{
		FLASH_Status st = FLASH_ErasePage(addr + (uint32_t)done);
		ret		= flash_status_to_err(st);
		if (ret != MINI_OK)
			break;
	}

	FLASH_Lock();
	return ret;
}

/**
 * @brief 获取 Flash 分区几何信息
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 info==NULL 返回 MINI_ERR_INVAL; 回传 pdev->cfg。
 *        - 不应做: 不得修改硬件状态。
 */
mt_err_t hal_flash_get_info(const struct hal_flash_dev *pdev, struct hal_flash_config *info)
{
	if ((pdev == NULL) || (info == NULL))
		return MINI_ERR_INVAL;

	*info = pdev->cfg;
	return MINI_OK;
}
