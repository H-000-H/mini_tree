/**
 * @file hal_flash.c
 * @brief STM32F103C8T6 片内 Flash HAL (纯 CMSIS 寄存器直写，零 ST HAL 依赖)
 * @note  STM32F103C8T6 (中容量) 规格:
 *        - 地址空间: 0x08000000 .. 0x08010000 (64 KB)
 *        - 页擦除粒度: 1024 字节 (1 KB, 支持按 1 KB 整数倍配置 erase_size)
 *        - 最小编程粒度: 2 字节 HalfWord (兼容 write_align == 2 或 4)
 *        - 严禁在 write 中私自擦页；所有擦写结束均立即加锁 FLASH->CR.LOCK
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

#include "mini_time.h"
#include "status.h"
#include "stm32f1xx.h"
#include <string.h>

#define F103_FLASH_START 0x08000000U
#define F103_FLASH_END 0x08010000U
#define F103_FLASH_PAGE_SIZE 1024U
#define F103_FLASH_KEY1 0x45670123U
#define F103_FLASH_KEY2 0xCDEF89ABU
#define F103_FLASH_TIMEOUT_MS 100U

static bool flash_range_ok(const struct hal_flash_config *cfg, uint32_t offset, size_t len)
{
	if (offset > cfg->size)
		return false;
	return len <= (size_t)(cfg->size - offset);
}

static void flash_unlock(void)
{
	if ((FLASH->CR & FLASH_CR_LOCK) != 0U)
	{
		FLASH->KEYR = F103_FLASH_KEY1;
		FLASH->KEYR = F103_FLASH_KEY2;
	}
}

static void flash_lock(void)
{
	SET_BIT(FLASH->CR, FLASH_CR_LOCK);
}

static mt_err_t flash_wait_busy(void)
{
	uint32_t start = mini_time_ms();

	while ((FLASH->SR & FLASH_SR_BSY) != 0U)
	{
		if ((uint32_t)(mini_time_ms() - start) >= F103_FLASH_TIMEOUT_MS)
			return MINI_ERR_TIMEOUT;
	}

	if ((FLASH->SR & (FLASH_SR_PGERR | FLASH_SR_WRPRTERR)) != 0U)
	{
		FLASH->SR = FLASH_SR_PGERR | FLASH_SR_WRPRTERR;
		return MINI_ERR_IO;
	}
	if ((FLASH->SR & FLASH_SR_EOP) != 0U)
		FLASH->SR = FLASH_SR_EOP;

	return MINI_OK;
}

static mt_err_t flash_program_halfword(uint32_t addr, uint16_t data)
{
	mt_err_t ret;

	ret = flash_wait_busy();
	if (ret != MINI_OK)
		return ret;

	SET_BIT(FLASH->CR, FLASH_CR_PG);
	*(__IO uint16_t *)addr = data;
	ret		       = flash_wait_busy();
	CLEAR_BIT(FLASH->CR, FLASH_CR_PG);
	return ret;
}

static mt_err_t flash_erase_page(uint32_t page_addr)
{
	mt_err_t ret;

	ret = flash_wait_busy();
	if (ret != MINI_OK)
		return ret;

	SET_BIT(FLASH->CR, FLASH_CR_PER);
	FLASH->AR = page_addr;
	SET_BIT(FLASH->CR, FLASH_CR_STRT);
	ret = flash_wait_busy();
	CLEAR_BIT(FLASH->CR, FLASH_CR_PER);
	return ret;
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

	if ((cfg->base_addr < F103_FLASH_START) || (cfg->size == 0U) ||
	    (cfg->base_addr > F103_FLASH_END) || (cfg->size > (F103_FLASH_END - cfg->base_addr)))
		return MINI_ERR_INVAL;

	if ((cfg->erase_size == 0U) || ((cfg->erase_size % F103_FLASH_PAGE_SIZE) != 0U) ||
	    ((cfg->base_addr % cfg->erase_size) != 0U) || ((cfg->size % cfg->erase_size) != 0U))
		return MINI_ERR_INVAL;

	if ((cfg->write_align != 2U) && (cfg->write_align != 4U))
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

	flash_lock();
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

	flash_lock();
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

	flash_unlock();
	FLASH->SR = FLASH_SR_EOP | FLASH_SR_PGERR | FLASH_SR_WRPRTERR;

	for (size_t done = 0U; done < len; done += 2U)
	{
		uint16_t half = 0U;

		(void)memcpy(&half, src + done, sizeof(half));
		ret = flash_program_halfword(addr + (uint32_t)done, half);
		if (ret != MINI_OK)
			break;
	}

	flash_lock();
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
	mt_err_t ret = MINI_OK;

	if ((pdev == NULL) || !pdev->is_open || (len == 0U))
		return MINI_ERR_INVAL;
	if (!flash_range_ok(&pdev->cfg, offset, len))
		return MINI_ERR_INVAL;

	if (((offset % pdev->cfg.erase_size) != 0U) || ((len % pdev->cfg.erase_size) != 0U))
		return MINI_ERR_INVAL;

	addr = (uint32_t)(pdev->cfg.base_addr + offset);

	flash_unlock();
	FLASH->SR = FLASH_SR_EOP | FLASH_SR_PGERR | FLASH_SR_WRPRTERR;

	for (size_t done = 0U; done < len; done += F103_FLASH_PAGE_SIZE)
	{
		ret = flash_erase_page(addr + (uint32_t)done);
		if (ret != MINI_OK)
			break;
	}

	flash_lock();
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
