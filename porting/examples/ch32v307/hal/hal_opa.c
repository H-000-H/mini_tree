/**
 * @file hal_opa.c
 * @brief CH32V307 片内运放 OPA HAL (基于 WCH SPL ch32v30x_opa)
 * @note  CH32V307 移植要点:
 *        - 片内 4 组运放 (OPA1~OPA4), deinit 只清本实例 4bit 不调全局 OPA_DeInit
 *        - 片内无 PGA 寄存器, 仅接受 pga_gain==1, 其余档位返回 MINI_ERR_NOTSUPP
 *
 * +--------------------------------------------------------------------------+
 * | VFS (vfs-opa.c) DTS -> HAL 字段映射                                      |
 * +------+-------------------------------+-----------------------------------+
 * | 级别 | DTS 属性                      | HAL 配置字段                      |
 * +------+-------------------------------+-----------------------------------+
 * | 必选 | instance                      | cfg.instance (0..3 -> OPA1..OPA4) |
 * | 可选 | mode / pga-gain               | cfg.mode / cfg.pga_gain           |
 * | 可选 | pos-input / neg-input / flags | cfg.{pos_input,neg_input,flags}   |
 * +------+-------------------------------+-----------------------------------+
 */

#include "hal_opa.h"

#include "ch32v30x_opa.h"
#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else

/* CH32V307 片内 4 组运放, CR 中每个实例占 4 bit (EN / MODE / NSEL / PSEL) */
#define OPA_CH32_INSTANCE_NUM 4U

/**
 * @brief 初始化 OPA (写入通道与模式配置, 保持未使能)
 * @param[in] pdev OPA 设备对象
 * @param[in] cfg  DTS 直投配置
 * @return MINI_OK 成功; MINI_ERR_INVAL 参数非法或实例号越界
 * @note 平台内部约定:
 *       - instance 选 OPA1~OPA4, pos_input/neg_input 选 PSEL/NSEL, mode 直投 MODE 位
 *         (CH32V307 只有 0/1: 0=输出仅内部, 非 0=输出接 IO 引脚);
 *       - pga_gain 与 flags 在 CH32V307 没有对应寄存器位 (片内无 PGA, 增益由外部
 *         反馈网络决定), 仅缓存到 cfg 快照;
 *       - 不在此启动运放输出, 使能推迟到 hal_opa_enable(..., true)。
 */
MINI_WEAK mt_err_t hal_opa_init(struct hal_opa_dev *pdev, const struct hal_opa_config *cfg)
{
	OPA_InitTypeDef init;

	if (!pdev || !cfg)
		return MINI_ERR_INVAL;
	if (cfg->instance >= OPA_CH32_INSTANCE_NUM)
		return MINI_ERR_INVAL;

	pdev->cfg     = *cfg;
	pdev->enabled = false;

	OPA_StructInit(&init);
	init.OPA_NUM = (OPA_Num_TypeDef)cfg->instance;
	init.PSEL    = (OPA_PSEL_TypeDef)(cfg->pos_input != 0U);
	init.NSEL    = (OPA_NSEL_TypeDef)(cfg->neg_input != 0U);
	init.Mode    = (OPA_Mode_TypeDef)(cfg->mode != 0U);
	OPA_Init(&init);

	return MINI_OK;
}

/**
 * @brief 关闭并复位本实例的 OPA 配置
 * @param[in] pdev OPA 设备对象
 * @return MINI_OK 成功; MINI_ERR_INVAL 参数非法或实例号越界
 * @note 平台内部约定:
 *       - 不能调用 OPA_DeInit (它会把 4 组运放一起清零), 这里只清本实例的
 *         EN/MODE/NSEL/PSEL 4 bit, 不影响其他实例;
 *       - 未使能时调用不报错。
 */
MINI_WEAK mt_err_t hal_opa_deinit(struct hal_opa_dev *pdev)
{
	OPA_InitTypeDef init;

	if (!pdev)
		return MINI_ERR_INVAL;
	if (pdev->cfg.instance >= OPA_CH32_INSTANCE_NUM)
		return MINI_ERR_INVAL;

	OPA_StructInit(&init);
	init.OPA_NUM = (OPA_Num_TypeDef)pdev->cfg.instance;
	init.Mode    = OUT_IO_OUT0;
	OPA_Init(&init);

	pdev->enabled = false;
	return MINI_OK;
}

/**
 * @brief 使能或关闭 OPA 输出
 * @param[in] pdev   OPA 设备对象
 * @param[in] enable true 使能, false 关闭
 * @return MINI_OK 成功; MINI_ERR_INVAL 参数非法或实例号越界
 * @note 平台内部约定: 只置位/清除本实例的 EN bit 并同步 pdev->enabled,
 *       不改已配置好的通道与模式。
 */
MINI_WEAK mt_err_t hal_opa_enable(struct hal_opa_dev *pdev, bool enable)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	if (pdev->cfg.instance >= OPA_CH32_INSTANCE_NUM)
		return MINI_ERR_INVAL;

	OPA_Cmd((OPA_Num_TypeDef)pdev->cfg.instance, enable ? ENABLE : DISABLE);
	pdev->enabled = enable;
	return MINI_OK;
}

/**
 * @brief 设置 PGA 增益
 * @param[in] pdev     OPA 设备对象
 * @param[in] pga_gain 增益倍数 (只支持 1 倍直通)
 * @return MINI_OK 成功; MINI_ERR_INVAL 参数非法; MINI_ERR_NOTSUPP 片内无该档位
 * @note 平台内部约定: CH32V307 片内运放没有可编程增益寄存器, 增益由外部反馈
 *       电阻决定, 只有 1 倍 (无放大) 可接受, 其余档位返回 MINI_ERR_NOTSUPP。
 */
MINI_WEAK mt_err_t hal_opa_set_gain(struct hal_opa_dev *pdev, uint8_t pga_gain)
{
	if (!pdev || pga_gain == 0U)
		return MINI_ERR_INVAL;
	if (pga_gain != 1U)
		return MINI_ERR_NOTSUPP;

	pdev->cfg.pga_gain = pga_gain;
	return MINI_OK;
}

#endif /* ESP_PLATFORM */
