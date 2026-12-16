/**
 * @file hal_flash.c
 * @brief STM32F407ZGT6 片内 Flash HAL 强实现 (直接 CMSIS FLASH 寄存器, 零 ST HAL 依赖)
 *
 * STM32F407ZGT6 (1 MB) 扇区布局:
 *   Sector 0..3  : 16 KB  (0x08000000 .. 0x0800FFFF)
 *   Sector 4     : 64 KB  (0x08010000 .. 0x0801FFFF)
 *   Sector 5..11 : 128 KB (0x08020000 .. 0x080FFFFF)
 *
 * 严格遵循 mini_tree/hal/flash/hal_flash.c 契约:
 *   - 32 位防溢出越界检查 (offset > size || len > size - offset)
 *   - write 不偷偷整扇区擦除，严格校验 write_align，写完必加锁并刷新 I/D Cache
 *   - erase 严格校验对齐与扇区边界，不得静默扩擦超出 [offset, offset + len) 的区域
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
#include "mini_critical.h"
#include "stm32f4xx.h"

#define F407_FLASH_KEY1 0x45670123UL
#define F407_FLASH_KEY2 0xCDEF89ABUL
#define F407_FLASH_BSY_GUARD 0x01000000UL
#define F407_FLASH_ERR_FLAGS \
	(FLASH_SR_PGSERR | FLASH_SR_PGPERR | FLASH_SR_PGAERR | FLASH_SR_WRPERR | FLASH_SR_SOP)

struct f407_sector_desc
{
	uint32_t addr;
	uint32_t size;
	uint32_t number;
};

static const struct f407_sector_desc s_f407_sectors[12] = {
	{0x08000000UL, 0x04000UL, 0U},	{0x08004000UL, 0x04000UL, 1U},
	{0x08008000UL, 0x04000UL, 2U},	{0x0800C000UL, 0x04000UL, 3U},
	{0x08010000UL, 0x10000UL, 4U},	{0x08020000UL, 0x20000UL, 5U},
	{0x08040000UL, 0x20000UL, 6U},	{0x08060000UL, 0x20000UL, 7U},
	{0x08080000UL, 0x20000UL, 8U},	{0x080A0000UL, 0x20000UL, 9U},
	{0x080C0000UL, 0x20000UL, 10U}, {0x080E0000UL, 0x20000UL, 11U},
};

static bool flash_bounds_ok(const struct hal_flash_dev *pdev, uint32_t offset, size_t len)
{
	if (offset > pdev->cfg.size)
	{
		return false;
	}
	return len <= (size_t)(pdev->cfg.size - offset);
}

static mt_err_t flash_wait_busy(void)
{
	uint32_t guard = F407_FLASH_BSY_GUARD;
	while ((FLASH->SR & FLASH_SR_BSY) != 0U)
	{
		if (--guard == 0U)
		{
			return MINI_ERR_TIMEOUT;
		}
	}
	if ((FLASH->SR & F407_FLASH_ERR_FLAGS) != 0U)
	{
		FLASH->SR = F407_FLASH_ERR_FLAGS | FLASH_SR_EOP;
		return MINI_ERR_IO;
	}
	return MINI_OK;
}

static void flash_unlock(void)
{
	if ((FLASH->CR & FLASH_CR_LOCK) != 0U)
	{
		FLASH->KEYR = F407_FLASH_KEY1;
		FLASH->KEYR = F407_FLASH_KEY2;
	}
}

static void flash_lock(void)
{
	FLASH->CR |= FLASH_CR_LOCK;
}

static void flash_flush_caches(void)
{
	/* STM32F4 ART 加速器: 擦写后必须复位 I/D Cache 防止读到旧缓存 */
	const uint32_t acr = FLASH->ACR;
	if ((acr & FLASH_ACR_ICEN) != 0U)
	{
		FLASH->ACR &= ~FLASH_ACR_ICEN;
		FLASH->ACR |= FLASH_ACR_ICRST;
		FLASH->ACR &= ~FLASH_ACR_ICRST;
		FLASH->ACR |= FLASH_ACR_ICEN;
	}
	if ((acr & FLASH_ACR_DCEN) != 0U)
	{
		FLASH->ACR &= ~FLASH_ACR_DCEN;
		FLASH->ACR |= FLASH_ACR_DCRST;
		FLASH->ACR &= ~FLASH_ACR_DCRST;
		FLASH->ACR |= FLASH_ACR_DCEN;
	}
	__DSB();
	__ISB();
}

static mt_err_t flash_program_unit(uint32_t addr, uint32_t psize_bits, uint32_t val, uint8_t width)
{
	mt_err_t ret = flash_wait_busy();
	if (ret != MINI_OK)
	{
		return ret;
	}

	FLASH->SR = F407_FLASH_ERR_FLAGS | FLASH_SR_EOP;
	FLASH->CR = (FLASH->CR & ~(FLASH_CR_PSIZE_Msk | FLASH_CR_SER | FLASH_CR_MER)) | psize_bits |
		    FLASH_CR_PG;

	if (width == 4U)
	{
		*(volatile uint32_t *)(uintptr_t)addr = val;
	}
	else if (width == 2U)
	{
		*(volatile uint16_t *)(uintptr_t)addr = (uint16_t)val;
	}
	else
	{
		*(volatile uint8_t *)(uintptr_t)addr = (uint8_t)val;
	}
	__DSB();

	ret = flash_wait_busy();
	FLASH->CR &= ~FLASH_CR_PG;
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
	if (!pdev || !cfg || cfg->base_addr == 0U || cfg->size == 0U || cfg->erase_size == 0U ||
	    cfg->write_align == 0U)
	{
		return MINI_ERR_INVAL;
	}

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
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}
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
	if (!pdev || pdev->cfg.size == 0U)
	{
		return MINI_ERR_INVAL;
	}
	/* open 时保持加锁安全态，仅在 write/erase 窗口内临时解锁 */
	flash_lock();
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
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}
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
	if (!pdev || !pdev->is_open || !buf || !flash_bounds_ok(pdev, offset, len))
	{
		return MINI_ERR_INVAL;
	}
	if (len == 0U)
	{
		return MINI_OK;
	}

	const uint8_t *src = (const uint8_t *)(uintptr_t)(pdev->cfg.base_addr + offset);
	uint8_t	      *dst = (uint8_t *)buf;
	for (size_t i = 0U; i < len; i++)
	{
		dst[i] = src[i];
	}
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
	if (!pdev || !pdev->is_open || !buf || !flash_bounds_ok(pdev, offset, len))
	{
		return MINI_ERR_INVAL;
	}
	if (len == 0U)
	{
		return MINI_OK;
	}
	if ((offset % pdev->cfg.write_align) != 0U || (len % pdev->cfg.write_align) != 0U)
	{
		return MINI_ERR_INVAL;
	}

	uint32_t       addr = (uint32_t)(pdev->cfg.base_addr + offset);
	const uint8_t *src  = (const uint8_t *)buf;
	size_t	       rem  = len;
	mt_err_t       ret  = MINI_OK;

	mini_irq_state_t st = mini_critical_enter();
	flash_unlock();
	FLASH->SR = F407_FLASH_ERR_FLAGS | FLASH_SR_EOP;

	/* 头部非 4 字节对齐段按字节编程 (VDD 2.7..3.6V 支持 x8/x16/x32) */
	while ((addr & 3U) != 0U && rem > 0U)
	{
		ret = flash_program_unit(addr, 0U, src[0], 1U);
		if (ret != MINI_OK)
		{
			goto out;
		}
		addr += 1U;
		src += 1U;
		rem -= 1U;
	}

	/* 中间 4 字节对齐段按字 (x32, PSIZE=10) 编程 */
	while (rem >= 4U)
	{
		uint32_t word = ((uint32_t)src[0]) | ((uint32_t)src[1] << 8U) |
				((uint32_t)src[2] << 16U) | ((uint32_t)src[3] << 24U);
		ret	      = flash_program_unit(addr, FLASH_CR_PSIZE_1, word, 4U);
		if (ret != MINI_OK)
		{
			goto out;
		}
		addr += 4U;
		src += 4U;
		rem -= 4U;
	}

	/* 尾部不足 4 字节段按字节编程 */
	while (rem > 0U)
	{
		ret = flash_program_unit(addr, 0U, src[0], 1U);
		if (ret != MINI_OK)
		{
			goto out;
		}
		addr += 1U;
		src += 1U;
		rem -= 1U;
	}

out:
	flash_lock();
	flash_flush_caches();
	mini_critical_exit(st);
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
	if (!pdev || !pdev->is_open || len == 0U || !flash_bounds_ok(pdev, offset, len))
	{
		return MINI_ERR_INVAL;
	}
	if ((offset % pdev->cfg.erase_size) != 0U || (len % pdev->cfg.erase_size) != 0U)
	{
		return MINI_ERR_INVAL;
	}

	const uint32_t start = (uint32_t)(pdev->cfg.base_addr + offset);
	const uint32_t end   = start + (uint32_t)len;

	/* 严格校验 [start, end) 恰好对齐 STM32F4 物理扇区边界，防止静默扩擦 */
	int first = -1;
	int last  = -1;
	for (int i = 0; i < 12; i++)
	{
		if (s_f407_sectors[i].addr == start)
		{
			first = i;
		}
		if ((s_f407_sectors[i].addr + s_f407_sectors[i].size) == end)
		{
			last = i;
		}
	}
	if (first < 0 || last < first)
	{
		return MINI_ERR_INVAL;
	}

	mt_err_t	 ret = MINI_OK;
	mini_irq_state_t st  = mini_critical_enter();
	flash_unlock();
	FLASH->SR = F407_FLASH_ERR_FLAGS | FLASH_SR_EOP;

	for (int i = first; i <= last; i++)
	{
		ret = flash_wait_busy();
		if (ret != MINI_OK)
		{
			break;
		}

		FLASH->CR = (FLASH->CR & ~(FLASH_CR_SNB_Msk | FLASH_CR_PSIZE_Msk | FLASH_CR_PG |
					   FLASH_CR_MER)) |
			    FLASH_CR_PSIZE_1 | FLASH_CR_SER |
			    ((s_f407_sectors[i].number << FLASH_CR_SNB_Pos) & FLASH_CR_SNB_Msk);
		FLASH->CR |= FLASH_CR_STRT;
		__DSB();

		ret = flash_wait_busy();
		FLASH->CR &= ~FLASH_CR_SER;
		if (ret != MINI_OK)
		{
			break;
		}
	}

	flash_lock();
	flash_flush_caches();
	mini_critical_exit(st);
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
	if (!pdev || !info)
	{
		return MINI_ERR_INVAL;
	}
	*info = pdev->cfg;
	return MINI_OK;
}
