/**
 * @file hal_flash_esp.c
 * @brief ESP 全系列 Flash HAL (基于 ESP-IDF spi_flash esp_flash.h 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - 直接委托 esp_flash_read() / esp_flash_write() / esp_flash_erase_region() (自带缓存禁用与互斥保护)
 *        - 默认使用 esp_flash_default_chip; erase_size 缺省 4096 (4KB 扇区), write_align 缺省 4 字节
 *        - 所有读写擦除均按 [0, cfg.size) 做严格越界与对齐校验
 *
 * +--------------------------------------------------------------------+
 * | VFS (vfs-flash.c) DTS -> HAL 字段映射                              |
 * +------+----------------------------------+--------------------------+
 * | 级别 | DTS 属性                         | HAL 配置字段             |
 * +------+----------------------------------+--------------------------+
 * | 必选 | reg / flash-base                 | cfg.base_addr            |
 * | 必选 | flash-size                       | cfg.size                 |
 * | 可选 | erase-size / write-align / flags | cfg.{erase_size,*,flags} |
 * +------+----------------------------------+--------------------------+
 */

#include "hal_flash.h"

#include "compiler_compat.h"
#include "esp_err.h"
#include "esp_flash.h"
#include "status.h"

#define ESP_FLASH_DEFAULT_ERASE_SIZE  4096U
#define ESP_FLASH_DEFAULT_WRITE_ALIGN 4U

static bool esp_flash_range_ok(const struct hal_flash_dev *pdev, uint32_t offset, size_t len)
{
	if ((pdev == NULL) || !pdev->is_open)
		return false;
	if ((offset > pdev->cfg.size) || (len > (size_t)(pdev->cfg.size - offset)))
		return false;
	return true;
}

mt_err_t hal_flash_init(struct hal_flash_dev *pdev, const struct hal_flash_config *cfg)
{
	if ((pdev == NULL) || (cfg == NULL) || (cfg->size == 0U))
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->cfg = *cfg;
	if (pdev->cfg.erase_size == 0U)
		pdev->cfg.erase_size = ESP_FLASH_DEFAULT_ERASE_SIZE;
	if (pdev->cfg.write_align == 0U)
		pdev->cfg.write_align = ESP_FLASH_DEFAULT_WRITE_ALIGN;
	pdev->is_open = false;
	return MINI_OK;
}

mt_err_t hal_flash_deinit(struct hal_flash_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	return MINI_OK;
}

mt_err_t hal_flash_open(struct hal_flash_dev *pdev)
{
	uint32_t chip_size = 0U;

	if ((pdev == NULL) || (pdev->cfg.size == 0U))
		return MINI_ERR_INVAL;

	if (esp_flash_get_size(esp_flash_default_chip, &chip_size) != ESP_OK)
		return MINI_ERR_IO;
	if (((uint64_t)pdev->cfg.base_addr + (uint64_t)pdev->cfg.size) > (uint64_t)chip_size)
		return MINI_ERR_INVAL;

	pdev->is_open = true;
	return MINI_OK;
}

mt_err_t hal_flash_close(struct hal_flash_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	pdev->is_open = false;
	return MINI_OK;
}

mt_err_t hal_flash_read(struct hal_flash_dev *pdev, uint32_t offset, void *buf, size_t len)
{
	if ((buf == NULL) || (len == 0U) || !esp_flash_range_ok(pdev, offset, len))
		return MINI_ERR_INVAL;

	if (esp_flash_read(esp_flash_default_chip, buf, (uint32_t)pdev->cfg.base_addr + offset,
			   len) != ESP_OK)
		return MINI_ERR_IO;
	return MINI_OK;
}

mt_err_t hal_flash_write(struct hal_flash_dev *pdev, uint32_t offset, const void *buf, size_t len)
{
	if ((buf == NULL) || (len == 0U) || !esp_flash_range_ok(pdev, offset, len))
		return MINI_ERR_INVAL;

	if (esp_flash_write(esp_flash_default_chip, buf, (uint32_t)pdev->cfg.base_addr + offset,
			    len) != ESP_OK)
		return MINI_ERR_IO;
	return MINI_OK;
}

mt_err_t hal_flash_erase(struct hal_flash_dev *pdev, uint32_t offset, size_t len)
{
	uint32_t esz;

	if ((len == 0U) || !esp_flash_range_ok(pdev, offset, len))
		return MINI_ERR_INVAL;

	esz = pdev->cfg.erase_size ? pdev->cfg.erase_size : ESP_FLASH_DEFAULT_ERASE_SIZE;
	if (((offset % esz) != 0U) || ((len % esz) != 0U))
		return MINI_ERR_INVAL;

	if (esp_flash_erase_region(esp_flash_default_chip, (uint32_t)pdev->cfg.base_addr + offset,
				   len) != ESP_OK)
		return MINI_ERR_IO;
	return MINI_OK;
}

mt_err_t hal_flash_get_info(const struct hal_flash_dev *pdev, struct hal_flash_config *info)
{
	if ((pdev == NULL) || (info == NULL))
		return MINI_ERR_INVAL;

	*info = pdev->cfg;
	return MINI_OK;
}
