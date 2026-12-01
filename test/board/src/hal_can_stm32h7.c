/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 FDCAN 硬件直投实现
 * @note 寄存器：TEST 0x10 / RWD 0x14 / CCCR 0x18 / NBTP 0x1C / ECR 0x40 /
 *       PSR 0x44 / GFC 0x80 / SIDFC 0x84 / XIDFC 0x88 / XIDAM 0x90 /
 *       RXF0C 0xA0 / RXF0S 0xA4 / RXF0A 0xA8 / RXESC 0xBC /
 *       TXBC 0xC0 / TXFQS 0xC4 / TXESC 0xC8 / TXBRP 0xCC / TXBAR 0xD0 /
 *       TXBCR 0xD4 / TXBTO 0xD8
 * @note 消息 RAM 元素（每帧 4 个字）：字0 = ID[28:0] + RTR[29] + XTD[30] +
 *       ESI[31]；字1 = DLC[19:16] + BRS[20] + FDF[21]；字2/3 = 8 字节数据
 * @note 配置顺序：INIT|CCE → 位时序 → 消息 RAM 分区 → 清 INIT。
 *       分区必须在清 INIT 之前完成：元素数为 0 时 Renode 的 MCAN 会在
 *       FIFO 索引上做取模而除零崩溃。
 */
#include "hal_can.h"
#include "status.h"
#include "compiler_compat.h"

#define CAN_TEST  0x10u
#define CAN_CCCR  0x18u
#define CAN_NBTP  0x1Cu
#define CAN_ECR   0x40u
#define CAN_PSR   0x44u
#define CAN_GFC   0x80u
#define CAN_SIDFC 0x84u
#define CAN_XIDFC 0x88u
#define CAN_XIDAM 0x90u
#define CAN_RXF0C 0xA0u
#define CAN_RXF0S 0xA4u
#define CAN_RXF0A 0xA8u
#define CAN_RXESC 0xBCu
#define CAN_TXBC  0xC0u
#define CAN_TXFQS 0xC4u
#define CAN_TXESC 0xC8u
#define CAN_TXBRP 0xCCu
#define CAN_TXBAR 0xD0u
#define CAN_TXBCR 0xD4u
#define CAN_TXBTO 0xD8u

#define CCCR_INIT (1u << 0)
#define CCCR_CCE  (1u << 1)
#define CCCR_TEST (1u << 7)

#define TEST_LBCK (1u << 4)

/* 未匹配帧收进 RX FIFO0（0 = AcceptInRxFIFO0，2/3 = 丢弃） */
#define GFC_ANFS_FIFO0 (0u << 4)
#define GFC_ANFE_FIFO0 (0u << 2)

#define RXF0S_F0FL_MASK  (0x7Fu)   /* 填充数 */
#define RXF0S_F0PI_SHIFT 16u       /* 写指针 */
#define RXF0C_F0S_SHIFT  16u       /* FIFO 元素数（7 位） */
#define RXF0A_F0AI_MASK  0x3Fu

#define PSR_LEC_MASK (7u << 0)
#define PSR_ACT_MASK (3u << 3)

/* 分区：4 个发送缓冲 + 4 个接收元素，每元素 4 字 */
#define CAN_TX_FIFO_COUNT 4u
#define CAN_RX_FIFO_COUNT 4u
#define CAN_ELMT_WORDS    4u
#define CAN_TX_RAM_WORD   0u
#define CAN_RX_RAM_WORD   (CAN_TX_FIFO_COUNT * CAN_ELMT_WORDS)
#define CAN_RX_FIFO_WM    2u

/* H7 的两个 FDCAN 实例共用同一块 10KB 消息 RAM，区段由软件划分。
 * 每个实例占 320 字（1280 字节），够放发送 FIFO 与接收 FIFO 且互不重叠。 */
#define CAN_RAM_AREA_WORDS 320u

#define CAN_SPIN_PER_MS 20000u

/* 消息 RAM 的字节基址，与平台描述保持一致 */
#ifndef HAL_CAN_MESSAGE_RAM
#define HAL_CAN_MESSAGE_RAM 0x4000AC00u
#endif

static inline volatile uint32_t* can_reg (uintptr_t base, uint32_t off)
{
    return (volatile uint32_t*)(base + off);
}

static inline volatile uint32_t* can_ram (uint32_t word_off)
{
    return (volatile uint32_t*)(HAL_CAN_MESSAGE_RAM + (word_off * 4u));
}

/* 实例在消息 RAM 里的区段起点 */
static inline uint32_t can_area_word (const struct hal_can_bus_host* host)
{
    return (host->hw_idx > 0) ? ((uint32_t)host->hw_idx * CAN_RAM_AREA_WORDS) : 0u;
}

static uint32_t can_spin_budget (uint32_t timeout_ms)
{
    return (timeout_ms == 0u) ? 0u : (timeout_ms * CAN_SPIN_PER_MS);
}

static mt_err_t can_wait_bits (uintptr_t can, uint32_t off, uint32_t mask, int want_set,
                               uint32_t timeout_ms)
{
    const uint32_t budget = can_spin_budget(timeout_ms);
    uint32_t       guard  = 0u;

    for (;;)
    {
        const int is_set = ((*can_reg(can, off) & mask) != 0u) ? 1 : 0;

        if (is_set == want_set)
            return MINI_OK;
        if (++guard > budget)
            return MINI_ERR_TIMEOUT;
    }
}

/* 位时序：NTSEG1/NTSEG2/NSJW/NBRP 在寄存器里都存"减一"的值 */
static uint32_t can_nbtp (const struct hal_can_bus_config* cfg)
{
    const uint32_t brp   = (cfg->prescaler > 0u) ? (cfg->prescaler - 1u) : 0u;
    const uint32_t tseg1 = (cfg->bs1 > 0u) ? (cfg->bs1 - 1u) : 0u;
    const uint32_t tseg2 = (cfg->bs2 > 0u) ? (cfg->bs2 - 1u) : 0u;
    const uint32_t sjw   = (cfg->sjw > 0u) ? (cfg->sjw - 1u) : 0u;

    return ((sjw & 0x7Fu) << 25) | ((brp & 0x1FFu) << 16) | ((tseg1 & 0xFFu) << 8) |
           (tseg2 & 0x7Fu);
}

/* 元素：字0 = ID/RTR/XTD，字1 = DLC/标志，字2/3 = 数据 */
static void can_write_element (volatile uint32_t* elmt, const struct can_frame* frame)
{
    /* 标准帧的 11 位 ID 在元素里位于 ID[28:18]，扩展帧才放整个 29 位 */
    uint32_t t0  = (frame->can_id & CAN_EFF_FLAG) ? (frame->can_id & 0x1FFFFFFFu)
                                                 : ((frame->can_id & 0x7FFu) << 18);
    uint32_t t1  = ((uint32_t)frame->can_dlc & 0xFu) << 16;
    uint32_t db0 = 0u;
    uint32_t db1 = 0u;

    if (frame->can_id & CAN_EFF_FLAG)
        t0 |= (1u << 30);
    if (frame->can_id & CAN_RTR_FLAG)
        t0 |= (1u << 29);

    for (uint32_t i = 0; i < 4u; i++)
        db0 |= ((uint32_t)frame->data[i]) << (i * 8u);
    for (uint32_t i = 4u; i < 8u; i++)
        db1 |= ((uint32_t)frame->data[i]) << ((i - 4u) * 8u);

    elmt[0] = t0;
    elmt[1] = t1;
    elmt[2] = db0;
    elmt[3] = db1;
}

static void can_read_element (const volatile uint32_t* elmt, struct can_frame* frame)
{
    const uint32_t t0  = elmt[0];
    const uint32_t t1  = elmt[1];
    const uint32_t db0 = elmt[2];
    const uint32_t db1 = elmt[3];

    frame->can_id = (t0 & (1u << 30)) ? (t0 & 0x1FFFFFFFu) : ((t0 >> 18) & 0x7FFu);
    if (t0 & (1u << 30))
        frame->can_id |= CAN_EFF_FLAG;
    if (t0 & (1u << 29))
        frame->can_id |= CAN_RTR_FLAG;

    frame->can_dlc = (uint8_t)((t1 >> 16) & 0xFu);

    for (uint32_t i = 0; i < 4u; i++)
        frame->data[i] = (uint8_t)(db0 >> (i * 8u));
    for (uint32_t i = 4u; i < 8u; i++)
        frame->data[i] = (uint8_t)(db1 >> ((i - 4u) * 8u));
}

/*============================================================================*/
/* 总线                                                                       */
/*============================================================================*/

mt_err_t hal_can_bus_host_init (struct hal_can_bus_host* host, int hw_idx,
                                const struct hal_can_bus_config* cfg)
{
    if (!host || !cfg || !cfg->can)
        return MINI_ERR_INVAL;

    host->cfg       = *cfg;
    host->can       = cfg->can;
    host->hw_idx    = hw_idx;
    host->ref_count = 0;
    host->bus_ready = false;
    host->hw_inited = false;

    return MINI_OK;
}

mt_err_t hal_can_bus_host_deinit (struct hal_can_bus_host* host)
{
    if (!host || !host->can)
        return MINI_ERR_INVAL;

    *can_reg(host->can, CAN_CCCR) |= CCCR_INIT;

    host->bus_ready = false;
    host->hw_inited = false;
    host->ref_count = 0;

    return MINI_OK;
}

mt_err_t hal_can_dev_init (struct hal_can_dev* pdev, struct hal_can_bus_host* host)
{
    if (!pdev || !host || !host->can)
        return MINI_ERR_INVAL;

    pdev->ctlr    = host;
    pdev->hw_open = 0;

    return MINI_OK;
}

mt_err_t hal_can_dev_deinit (struct hal_can_dev* pdev)
{
    if (!pdev)
        return MINI_ERR_INVAL;

    pdev->ctlr    = NULL;
    pdev->hw_open = 0;

    return MINI_OK;
}

mt_err_t hal_can_dev_hw_open (struct hal_can_dev* pdev)
{
    struct hal_can_bus_host*         host;
    const struct hal_can_bus_config* cfg;

    if (!pdev || !pdev->ctlr)
        return MINI_ERR_INVAL;

    host = pdev->ctlr;
    cfg  = &host->cfg;

    if (host->hw_inited)
    {
        pdev->hw_open = 1;
        host->ref_count++;
        return MINI_OK;
    }

    /* 配置期间必须停留在初始化模式 */
    *can_reg(host->can, CAN_CCCR) |= (CCCR_INIT | CCCR_CCE);
    if (can_wait_bits(host->can, CAN_CCCR, CCCR_INIT, 1, 10u) != MINI_OK)
        return MINI_ERR_TIMEOUT;

    *can_reg(host->can, CAN_NBTP) = can_nbtp(cfg);

    /* 消息 RAM 分区：先划分再退出初始化，元素数为 0 会触发取模除零 */
    *can_reg(host->can, CAN_TXESC) = 0u; /* 每元素 8 字节数据 */
    /* 4 个 TX FIFO 元素 + 队列模式（NDTB=0, TFQM=1）：
     * 这是 M_CAN 驱动常见的用法，模型对这条路径的实现最完整 */
    *can_reg(host->can, CAN_TXBC) = (1u << 30) | ((uint32_t)CAN_TX_FIFO_COUNT << 24) |
                                    ((can_area_word(host) + CAN_TX_RAM_WORD) << 2);

    *can_reg(host->can, CAN_RXESC) = 0u;
    *can_reg(host->can, CAN_RXF0C) = ((uint32_t)CAN_RX_FIFO_WM << 24) |
                                     ((uint32_t)CAN_RX_FIFO_COUNT << 16) |
                                     ((can_area_word(host) + CAN_RX_RAM_WORD) << 2);

    /* 过滤器：不落过滤表，未匹配帧按 GFC 全部收进 FIFO0 */
    *can_reg(host->can, CAN_SIDFC) = 0u;
    *can_reg(host->can, CAN_XIDFC) = 0u;
    *can_reg(host->can, CAN_XIDAM) = 0x1FFFFFFFu;
    *can_reg(host->can, CAN_GFC)   = GFC_ANFS_FIFO0 | GFC_ANFE_FIFO0;

    /* 回环位必须每次都明确写：切换模式时不清掉，上一次的回环会留到这次 */
    *can_reg(host->can, CAN_CCCR) |= CCCR_TEST;
    *can_reg(host->can, CAN_TEST) = ((cfg->mode & 1u) != 0u) ? TEST_LBCK : 0u;

    /* INIT 和 CCE 要一起清：CCE 留着时写 TXBAR 会被当成配置期请求而忽略 */
    *can_reg(host->can, CAN_CCCR) &= ~(CCCR_INIT | CCCR_CCE);
    if (can_wait_bits(host->can, CAN_CCCR, CCCR_INIT, 0, 10u) != MINI_OK)
        return MINI_ERR_TIMEOUT;

    host->hw_inited = true;
    host->bus_ready = true;
    pdev->hw_open   = 1;
    host->ref_count++;

    return MINI_OK;
}

mt_err_t hal_can_dev_hw_close (struct hal_can_dev* pdev)
{
    if (!pdev || !pdev->ctlr)
        return MINI_ERR_INVAL;

    *can_reg(pdev->ctlr->can, CAN_CCCR) |= CCCR_INIT;
    pdev->hw_open = 0;

    if (pdev->ctlr->ref_count > 0)
        pdev->ctlr->ref_count--;

    return MINI_OK;
}

/*============================================================================*/
/* 过滤器与状态                                                               */
/*============================================================================*/

mt_err_t hal_can_filter_config (struct hal_can_bus_host* host,
                                const struct hal_can_filter_config* filter)
{
    uint32_t gfc;

    if (!host || !host->can || !filter)
        return MINI_ERR_INVAL;

    /* 扩展 ID 掩码全 1：不屏蔽任何位 */
    *can_reg(host->can, CAN_XIDAM) = 0x1FFFFFFFu;

    /* 只做"全部接收进指定 FIFO"；具体过滤表需要消息 RAM 里的过滤器段 */
    gfc  = *can_reg(host->can, CAN_GFC);
    gfc &= ~((3u << 4) | (3u << 2));
    gfc |= (filter->fifo == 0u) ? (GFC_ANFS_FIFO0 | GFC_ANFE_FIFO0) : ((1u << 4) | (1u << 2));

    *can_reg(host->can, CAN_GFC) = gfc;
    return MINI_OK;
}

mt_err_t hal_can_get_state (struct hal_can_bus_host* host, uint32_t* out_state)
{
    uint32_t psr;
    uint32_t ecr;

    if (!host || !host->can || !out_state)
        return MINI_ERR_INVAL;

    psr = *can_reg(host->can, CAN_PSR);
    ecr = *can_reg(host->can, CAN_ECR);

    /* 低 5 位是 LEC/ACT，随后是接收、发送错误计数 */
    *out_state = (psr & (PSR_LEC_MASK | PSR_ACT_MASK)) | ((ecr & 0xFFu) << 8) |
                 (((ecr >> 16) & 0xFFu) << 16);

    return MINI_OK;
}

/*============================================================================*/
/* 收发                                                                       */
/*============================================================================*/

/* 元素在消息 RAM 里的位置：起始地址字段在 bit[15:2]，存的是字地址
 * （寄存器里左移了 2 位，所以读回后要右移） */
static volatile uint32_t* can_element (uintptr_t can, uint32_t cfg_off, uint32_t index)
{
    const uint32_t start_word = (*can_reg(can, cfg_off) >> 2) & 0x3FFFu;

    return can_ram(start_word + (index * CAN_ELMT_WORDS));
}

/* 可用的发送槽位：专用缓冲 + 发送 FIFO 的总数 */
static uint32_t can_tx_slots (uintptr_t can)
{
    const uint32_t txbc = *can_reg(can, CAN_TXBC);
    const uint32_t ndtb = (txbc >> 16) & 0x3Fu;
    const uint32_t tfqs = (txbc >> 24) & 0x3Fu;

    return ndtb + tfqs;
}

mt_err_t hal_can_transmit (struct hal_can_dev* pdev, const struct can_frame* frame,
                           uint32_t timeout_ms)
{
    uintptr_t          can;
    uint32_t           slots;
    uint32_t           pending;
    uint32_t           index = 0xFFFFFFFFu;
    volatile uint32_t* elmt;

    if (!pdev || !pdev->ctlr || !frame)
        return MINI_ERR_INVAL;
    if (frame->can_dlc > 8u)
        return MINI_ERR_INVAL;

    can   = pdev->ctlr->can;
    slots = can_tx_slots(can);
    if ((slots == 0u) || (slots > 32u))
        return MINI_ERR_NOTSUPP;

    /* 找一个请求位为 0 的槽位：置位的表示上一帧还没发完 */
    pending = *can_reg(can, CAN_TXBRP);
    for (uint32_t i = 0; i < slots; i++)
    {
        if ((pending & (1u << i)) == 0u)
        {
            index = i;
            break;
        }
    }
    if (index == 0xFFFFFFFFu)
        return MINI_ERR_AGAIN;

    elmt = can_element(can, CAN_TXBC, index);
    can_write_element(elmt, frame);

    *can_reg(can, CAN_TXBAR) = (1u << index);

    /* 完成判据：该槽位的请求位被硬件清掉（发送成功或被取消） */
    if (can_wait_bits(can, CAN_TXBRP, (1u << index), 0, timeout_ms) != MINI_OK)
        return MINI_ERR_TIMEOUT;

    return MINI_OK;
}

mt_err_t hal_can_receive (struct hal_can_dev* pdev, struct can_frame* frame, uint32_t fifo,
                          uint32_t timeout_ms)
{
    uintptr_t          can;
    uint32_t           budget;
    uint32_t           guard = 0u;
    uint32_t           f0s;
    uint32_t           fill;
    uint32_t           put_index;
    uint32_t           fifo_size;
    uint32_t           get_index;
    volatile uint32_t* elmt;

    if (!pdev || !pdev->ctlr || !frame || (fifo > 1u))
        return MINI_ERR_INVAL;
    if (fifo != 0u)
        return MINI_ERR_NOTSUPP; /* 只实现了 RX FIFO0 */

    can    = pdev->ctlr->can;
    budget = can_spin_budget(timeout_ms);

    for (;;)
    {
        f0s = *can_reg(can, CAN_RXF0S);
        if ((f0s & RXF0S_F0FL_MASK) != 0u)
            break;
        if (++guard > budget)
            return (timeout_ms == 0u) ? MINI_ERR_AGAIN : MINI_ERR_TIMEOUT;
    }

    /* 读指针 = 写指针 - 填充数（模 FIFO 长度）。
     * 不直接用 F0GI：这版模型里该镜像字段在入队后会被写指针带偏，取到空槽；
     * 而按填充数反推在真机与模型上语义一致（满 FIFO 时 put == get 也成立）。 */
    fill      = f0s & RXF0S_F0FL_MASK;
    put_index = (f0s >> RXF0S_F0PI_SHIFT) & 0x3Fu;
    fifo_size = (*can_reg(can, CAN_RXF0C) >> RXF0C_F0S_SHIFT) & 0x7Fu;
    if (fifo_size == 0u)
        return MINI_ERR_NOTSUPP;

    get_index = (put_index + fifo_size - fill) % fifo_size;
    elmt      = can_element(can, CAN_RXF0C, get_index);
    can_read_element(elmt, frame);

    /* 应答这一格，硬件才会把 GetIndex 往后推 */
    *can_reg(can, CAN_RXF0A) = get_index;

    return MINI_OK;
}
