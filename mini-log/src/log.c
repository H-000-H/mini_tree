#include "log.h"

#include "buffer.h"
#include "log_config.h"
#if MINI_LOG_USE_FLASH
#include "crc.h"
#endif
#include "string.h"
#include <stdbool.h>
#include <stdint.h>
#if defined(__linux__) || defined(_WIN32) || defined(__APPLE__) || \
	defined(MINI_LOG_USE_STDIO_FALLBACK)
#include <stdio.h>
#endif

/** @brief 主日志环的底层存储 (静态分配, 容量为 2 的幂) */
static uint8_t ring_buf[MINI_LOG_RING_SIZE];

#if MINI_LOG_USE_FLASH
/** @brief flash 环的底层存储 (建议与 flash 分区或某个 page 同大小, 2 的幂) */
static uint8_t ring_flash_buf[MINI_LOG_FLASH_RING_SIZE];

/**
 * @brief flash 记录帧头 (文件内私有)
 */
typedef struct {
	uint16_t magic; /**< 固定魔数 (MINI_LOG_MAGIC) */
	uint16_t len;	/**< 实际 payload 字符长度 */
	uint32_t tick;	/**< 写入时间戳 */
	uint16_t crc; /**< 帧校验 CRC-16, 覆盖 [magic..tick] + payload (见 MINI_LOG_FRAME_CRC_*) */
} __attribute__((packed)) mini_log_frame_handle_check_t;

/** @brief 单条记录最大长度 = 帧头 + 单行装配上限 (不再按整个 flash 环预留 256~512B) */
#define MINI_LOG_FLASH_FRAME_MAX (sizeof(mini_log_frame_handle_check_t) + MINI_LOG_MAX_LEN)

/** @brief 组帧/读回专用暂存 (独立于 flash_ring 的底层缓冲; 同时兼作整行装配区) */
static uint8_t flash_frame_buf[MINI_LOG_FLASH_FRAME_MAX];
/** @brief 当前已装配的字节数 (写在 flash_frame_buf + sizeof(header) 处) */
static size_t flash_line_len = 0;

/**
 * @brief flash 运行上下文 (文件内私有)
 */
typedef struct {
	mini_log_flash_ops_t  ops;	      /**< 底层操作集合 */
	mini_log_flash_info_t info;	      /**< 分区信息 */
	size_t		      write_offset;   /**< 当前追加写偏移 (相对于 base_addr) */
	int		      is_initialized; /**< 注册成功且字段合法时置 1 */
} mini_log_flash_ctx_t;

/** @brief flash 运行上下文实例 */
static mini_log_flash_ctx_t flash_ctx = { 0 };
#endif /* MINI_LOG_USE_FLASH */

/** @brief 控制台日志环句柄 (SPSC: 单生产者单消费者) */
static struct fifo_uni_spsc ring = {
	.buf	   = ring_buf,
	.size	   = MINI_LOG_RING_SIZE,
	.item_size = 1, /**< 1 = 字节流, 内存利用率最高 */
	.mask	   = MINI_LOG_RING_SIZE - 1,
	.w_ptr	   = 0,
	.r_ptr	   = 0,
};

#if MINI_LOG_USE_FLASH
/** @brief flash 暂存环句柄 (SPSC: 生产 mini_log_flash_output / 消费 mini_log_flash_flush) */
static struct fifo_uni_spsc flash_ring = {
	.buf	   = ring_flash_buf,
	.size	   = MINI_LOG_FLASH_RING_SIZE,
	.item_size = 1, /**< 1 = 字节流, 内存利用率最高 */
	.mask	   = MINI_LOG_FLASH_RING_SIZE - 1,
	.w_ptr	   = 0,
	.r_ptr	   = 0,
};

/**
 * @brief 落盘故障后的 «重同步» 标志
 * @note 置位后 flush 丢弃输入直到下一个 '\n', 把记录边界重新对齐到行边界; 否则底层写失败
 *       留下的半截行尾会被当成一条完整日志落盘 (帧 CRC 只覆盖自身 payload, 事后无法识别)。
 */
static int flash_resync = 0;
#endif

/** @brief 终端输出回调; 为 NULL 时走默认 fwrite 到 stdout */
static mini_log_output_fn mini_log_output = NULL;

/** @brief 时间戳回调; 为 NULL 时表示未接入 (时间字段显示 not support check time) */
static mini_log_tick_fn mini_log_tick = NULL;

void mini_log_register_tick(mini_log_tick_fn fn)
{
	mini_log_tick = fn;
}

int mini_log_get_tick(void)
{
	return (mini_log_tick != NULL) ? mini_log_tick() : -1;
}

/**
 * @brief 无符号 32 位整数转十进制 (倒序写入 buf 尾部, 返回起始指针)
 * @note  编译器在 -Os/-O2 下会自动将 /10 转为 0xCCCCCCCD 乘法移位, 无硬件除法器也不拖慢
 */
static char *u32_to_dec(uint32_t u, char *end)
{
	do {
		uint32_t q = u / 10U;
		*--end	   = (char)('0' + (u - q * 10U));
		u	   = q;
	} while (u != 0U);
	return end;
}

const char *mini_log_tick_str(char *buf, size_t n)
{
	int t = mini_log_get_tick();
	if (t < 0)
		return "not support check time";
	if (!buf || n < 4U)
		return "";
	char  tmp[12];
	char *p	   = u32_to_dec((uint32_t)t, tmp + sizeof(tmp));
	size_t pos = 0U;
	buf[pos++] = 't';
	buf[pos++] = '=';
	while (p < tmp + sizeof(tmp) && pos + 1U < n)
		buf[pos++] = *p++;
	buf[pos] = '\0';
	return buf;
}

void mini_log_set_output(mini_log_output_fn fn)
{
	mini_log_output = fn;
}

#define FMT_FLAG_LEFT 0x01U
#define FMT_FLAG_ZERO 0x02U
#define FMT_FLAG_NEG 0x04U

static void log_putc(char *out, size_t cap, size_t *pos, char c)
{
	if (*pos + 1U < cap)
		out[*pos] = c;
	(*pos)++;
}

static int mini_vsnprintf(char *out, size_t cap, const char *fmt, va_list ap)
{
	size_t pos = 0U;
	if (!out || cap == 0U || !fmt)
		return 0;

	while (*fmt != '\0') {
		char c = *fmt++;
		if (c != '%') {
			log_putc(out, cap, &pos, c);
			continue;
		}
		c = *fmt++;
		if (c == '\0')
			break;
		if (c == '%') {
			log_putc(out, cap, &pos, '%');
			continue;
		}

		unsigned int flags = 0U;
		int	     width = 0;
		int	     prec  = -1;

		for (;;) {
			if (c == '-')
				flags |= FMT_FLAG_LEFT;
			else if (c == '0')
				flags |= FMT_FLAG_ZERO;
			else if (c != '+' && c != ' ')
				break;
			c = *fmt++;
		}
		while (c >= '0' && c <= '9') {
			width = width * 10 + (c - '0');
			c     = *fmt++;
		}
		if (c == '.') {
			c    = *fmt++;
			prec = 0;
			if (c == '*') {
				prec = va_arg(ap, int);
				if (prec < 0)
					prec = 0;
				c = *fmt++;
			} else {
				while (c >= '0' && c <= '9') {
					prec = prec * 10 + (c - '0');
					c    = *fmt++;
				}
			}
		}
		while (c == 'l' || c == 'z' || c == 'h' || c == 't')
			c = *fmt++;
		if (c == '\0')
			break;

		char	    num[24];
		const char *s	 = num;
		int	    slen = 0;

		if (c == 'c') {
			num[0] = (char)va_arg(ap, int);
			slen   = 1;
		} else if (c == 's') {
			s = va_arg(ap, const char *);
			if (!s)
				s = "(null)";
			while (s[slen] != '\0' && (prec < 0 || slen < prec))
				slen++;
		} else if (c == 'f' || c == 'F') {
#if MINI_LOG_FLOAT_ENABLE
			union {
				double	 d;
				uint64_t u;
			} fv;
			fv.d		 = va_arg(ap, double);
			uint32_t raw_exp = (uint32_t)((fv.u >> 52) & 0x7FFU);
			uint64_t frac52	 = fv.u & ((1ULL << 52) - 1ULL);
			if ((fv.u >> 63) != 0ULL)
				flags |= FMT_FLAG_NEG;

			if (raw_exp == 0x7FFU) {
				if (frac52 != 0ULL) {
					flags &= ~FMT_FLAG_NEG;
					s = (c == 'F') ? "NAN" : "nan";
				} else {
					s = (c == 'F') ? "INF" : "inf";
				}
				slen = 3;
			} else {
				int exp = (raw_exp == 0U) ? -1023 : ((int)raw_exp - 1023);
				if (exp > 31) {
					s    = "ovf";
					slen = 3;
				} else {
					uint64_t mant	  = (raw_exp == 0U) ? 0ULL : (frac52 | (1ULL << 52));
					uint32_t int_part = 0U;
					uint32_t frac32	  = 0U;

					if (exp >= 0) {
						int_part = (uint32_t)(mant >> (52 - exp));
						if (exp <= 20)
							frac32 = (uint32_t)((mant << (12 + exp)) >> 32);
						else
							frac32 = (uint32_t)(mant << (exp - 20));
					} else if (exp >= -32) {
						frac32 = (uint32_t)(mant >> (20 - exp));
					}

					int p = (prec < 0) ? 6 : (prec > 9 ? 9 : prec);
					char fdigits[9];
					for (int i = 0; i < p; i++) {
						uint64_t prod = (uint64_t)frac32 * 10ULL;
						fdigits[i]    = (char)('0' + (uint32_t)(prod >> 32));
						frac32	      = (uint32_t)prod;
					}
					if ((frac32 & 0x80000000U) != 0U) {
						int carry = 1;
						for (int i = p - 1; i >= 0 && carry; i--) {
							if (fdigits[i] < '9') {
								fdigits[i]++;
								carry = 0;
							} else {
								fdigits[i] = '0';
							}
						}
						if (carry)
							int_part++;
					}

					char *end = num + sizeof(num);
					char *dst = end;
					if (p > 0) {
						dst -= p;
						memcpy(dst, fdigits, (size_t)p);
						*--dst = '.';
					}
					dst  = u32_to_dec(int_part, dst);
					s    = dst;
					slen = (int)(end - dst);
				}
			}
#else
			(void)va_arg(ap, double);
			s    = "?";
			slen = 1;
#endif
		} else if (c == 'd' || c == 'i' || c == 'u' || c == 'x' || c == 'X' || c == 'p') {
			uintptr_t uval;
			if (c == 'p') {
				uval = (uintptr_t)va_arg(ap, void *);
			} else if (c == 'd' || c == 'i') {
				int sval = va_arg(ap, int);
				if (sval < 0) {
					flags |= FMT_FLAG_NEG;
					uval = (uintptr_t)(-(sval + 1)) + 1U;
				} else {
					uval = (uintptr_t)sval;
				}
			} else {
				uval = (uintptr_t)va_arg(ap, unsigned int);
			}

			char *end = num + sizeof(num);
			char *p	  = end;
			if (c == 'x' || c == 'X' || c == 'p') {
				char base_ch = (c == 'X') ? 'A' : 'a';
				do {
					unsigned int d = (unsigned int)(uval & 0xFU);
					*--p = (char)((d < 10U) ? ('0' + d) : (base_ch + (d - 10U)));
					uval >>= 4;
				} while (uval != 0U);
				if (c == 'p') {
					*--p = 'x';
					*--p = '0';
				}
			} else {
				p = u32_to_dec((uint32_t)uval, end);
			}
			s    = p;
			slen = (int)(end - p);
		} else {
			continue;
		}

		/* 统一单尾路径: 处理左/右对齐、补空格/补零与负号 */
		int neg = (flags & FMT_FLAG_NEG) ? 1 : 0;
		int pad = width - slen - neg;
		if ((flags & (FMT_FLAG_LEFT | FMT_FLAG_ZERO)) == 0U) {
			while (pad-- > 0)
				log_putc(out, cap, &pos, ' ');
		}
		if (neg)
			log_putc(out, cap, &pos, '-');
		if ((flags & (FMT_FLAG_LEFT | FMT_FLAG_ZERO)) == FMT_FLAG_ZERO) {
			while (pad-- > 0)
				log_putc(out, cap, &pos, '0');
		}
		for (int i = 0; i < slen; i++)
			log_putc(out, cap, &pos, s[i]);
		if ((flags & FMT_FLAG_LEFT) != 0U) {
			while (pad-- > 0)
				log_putc(out, cap, &pos, ' ');
		}
	}

	out[(pos < cap) ? pos : (cap - 1U)] = '\0';
	return (int)pos;
}

void mini_log_flush(void)
{
	uint8_t	 chunk[64];
	uint16_t n;

	for (;;) {
		uint16_t got = 0;
		(void)fifo_uni_read_block(&ring, chunk, (uint16_t)sizeof(chunk), &got);
		n = got;
		if (n == 0)
			break;

		if (mini_log_output) {
			mini_log_output((const char *)chunk, n);
		}
#if defined(__linux__) || defined(_WIN32) || defined(__APPLE__) || \
	defined(MINI_LOG_USE_STDIO_FALLBACK)
		else {
			fwrite(chunk, 1, n, stdout);
			fflush(stdout);
		}
#endif
	}
}

void mini_log_default_output(const char *str, ...)
{
	if (!str)
		return;

	char fmt[MINI_LOG_MAX_LEN];

	va_list args;
	va_start(args, str);
	int n = mini_vsnprintf(fmt, sizeof(fmt), str, args);
	va_end(args);

	if (n <= 0)
		return;

	uint16_t len = (n < (int)sizeof(fmt)) ? (uint16_t)n : (uint16_t)(sizeof(fmt) - 1);

	uint16_t used = 0;
	(void)fifo_uni_get_count(&ring, &used);

#if MINI_LOG_AUTO_FLUSH
	if (mini_log_output != NULL && used == 0U) {
		mini_log_output(fmt, len);
		return;
	}
#endif

	if ((uint16_t)(MINI_LOG_RING_SIZE - used) < len)
		return;

	uint16_t wrote = 0;
	(void)fifo_uni_write_block(&ring, fmt, len, &wrote);

#if MINI_LOG_AUTO_FLUSH
	mini_log_flush();
#endif
}

#if MINI_LOG_USE_FLASH
void mini_log_flash_output(const char *str, ...)
{
	if (!str)
		return;

	char fmt[MINI_LOG_MAX_LEN];

	va_list args;
	va_start(args, str);
	int n = mini_vsnprintf(fmt, sizeof(fmt), str, args);
	va_end(args);

	if (n <= 0)
		return;

	uint16_t len = (n < (int)sizeof(fmt)) ? (uint16_t)n : (uint16_t)(sizeof(fmt) - 1);

	/*
	 * flash 侧按行组帧, 必须保证入环的块以 '\n' 收尾。
	 */
	if (fmt[len - 1] != '\n')
		fmt[len - 1] = '\n';

	uint16_t used = 0;
	(void)fifo_uni_get_count(&flash_ring, &used);
	if ((uint16_t)(MINI_LOG_FLASH_RING_SIZE - used) < len)
		return;

	uint16_t wrote = 0;
	(void)fifo_uni_write_block(&flash_ring, fmt, len, &wrote);

#if MINI_LOG_FLASH_AUTO_FLUSH
	(void)mini_log_flash_flush();
#endif
}

int mini_log_flash_register_cxt(const mini_log_flash_ops_t *ops, const mini_log_flash_info_t *info)
{
	flash_ctx.is_initialized = 0;
	flash_resync		 = 0;

	if (ops == NULL || info == NULL)
		return MINI_LOG_ERR_PARAM;
	if (ops->open == NULL || ops->close == NULL || ops->erase == NULL || ops->write == NULL ||
	    ops->read == NULL)
		return MINI_LOG_ERR_PARAM;

	if (info->total_size == 0 || info->sector_size == 0)
		return MINI_LOG_ERR_PARAM;
	if ((info->total_size % info->sector_size) != 0)
		return MINI_LOG_ERR_PARAM;
	if (info->write_gran != 0 && (info->write_gran & (info->write_gran - 1)) != 0)
		return MINI_LOG_ERR_PARAM;

	flash_ctx.ops		 = *ops;
	flash_ctx.info		 = *info;
	flash_ctx.write_offset	 = 0;
	flash_ctx.is_initialized = 1;

	return MINI_LOG_OK;
}

int mini_log_flash_clean_all(void)
{
	if (!flash_ctx.is_initialized)
		return MINI_LOG_ERR_NOT_INIT;

	if (flash_ctx.ops.open(
		    flash_ctx.info.base_addr, flash_ctx.info.sector_size,
		    (uint16_t)(flash_ctx.info.total_size / flash_ctx.info.sector_size)) != 0)
		return MINI_LOG_ERR_FLASH_OPEN;

	int ret = flash_ctx.ops.erase(0, flash_ctx.info.total_size);

	flash_ctx.ops.close();

	if (ret != 0)
		return MINI_LOG_ERR_FLASH_ERASE;

	flash_ctx.write_offset = 0;
	flash_resync	       = 0; /* 整片已擦除, 记录边界重新对齐 */

	return MINI_LOG_OK;
}

int mini_log_flash_write_record(const char *data, size_t len)
{
	if (!flash_ctx.is_initialized)
		return MINI_LOG_ERR_NOT_INIT;
	if (data == NULL || len == 0)
		return MINI_LOG_ERR_PARAM;

	size_t total_len = sizeof(mini_log_frame_handle_check_t) + len;
	size_t aligned_len =
		flash_ctx.info.write_gran > 0 ? flash_ctx.info.write_gran : MINI_LOG_DEFAULT_ALIGIN;
	size_t write_len = (total_len + (aligned_len - 1)) & ~(aligned_len - 1);

	if (total_len > sizeof(flash_frame_buf) || write_len > flash_ctx.info.total_size)
		return MINI_LOG_ERR_TOO_LONG;

	if (flash_ctx.write_offset + write_len > flash_ctx.info.total_size)
		flash_ctx.write_offset = 0;

	mini_log_frame_handle_check_t handle = {
		.len = (uint16_t)len, .magic = MINI_LOG_MAGIC, .tick = MINI_LOG_GET_TICK(), .crc = 0
	};

	crc_stream_t cs;
	crc_stream_start(&cs, MINI_LOG_FRAME_CRC_INIT, MINI_LOG_FRAME_CRC_REFIN,
			 MINI_LOG_FRAME_CRC_REFOUT, MINI_LOG_FRAME_CRC_XOR_OUT,
			 MINI_LOG_FRAME_CRC_POLY, MINI_LOG_FRAME_CRC_WIDTH);
	crc_stream_feed(&cs, (const uint8_t *)&handle,
			offsetof(mini_log_frame_handle_check_t, crc));
	crc_stream_feed(&cs, (const uint8_t *)data, len);
	handle.crc = (uint16_t)crc_stream_finish(&cs);

	char *payload_dst = (char *)(flash_frame_buf + sizeof(handle));
	if (data != payload_dst)
		memcpy(payload_dst, data, len);
	if (sizeof(flash_frame_buf) > total_len)
		memset(flash_frame_buf + total_len, 0xFF, sizeof(flash_frame_buf) - total_len);
	memcpy(flash_frame_buf, &handle, sizeof(handle));

	size_t sector_size = flash_ctx.info.sector_size;
	size_t frame_end   = flash_ctx.write_offset + write_len;
	size_t erase_start = ((flash_ctx.write_offset % sector_size) == 0)
				     ? flash_ctx.write_offset
				     : ((flash_ctx.write_offset / sector_size) + 1) * sector_size;
	size_t erase_end   = ((frame_end + sector_size - 1) / sector_size) * sector_size;

	if (flash_ctx.ops.open(flash_ctx.info.base_addr, sector_size,
			       (uint16_t)(flash_ctx.info.total_size / sector_size)) != 0)
		return MINI_LOG_ERR_FLASH_OPEN;

	if (erase_end > erase_start &&
	    flash_ctx.ops.erase(erase_start, erase_end - erase_start) != 0) {
		flash_ctx.ops.close();
		return MINI_LOG_ERR_FLASH_ERASE;
	}

	if (flash_ctx.ops.write(flash_ctx.write_offset, flash_frame_buf, write_len) != 0) {
		flash_ctx.ops.close();
		return MINI_LOG_ERR_FLASH_WRITE;
	}

	flash_ctx.write_offset += write_len;
	if (flash_ctx.write_offset < flash_ctx.info.total_size &&
	    (flash_ctx.write_offset % sector_size) == 0)
		flash_ctx.ops.erase(flash_ctx.write_offset, sector_size);

	flash_ctx.ops.close();

	return MINI_LOG_OK;
}

int mini_log_flash_flush(void)
{
	uint8_t	 chunk[64];
	uint16_t n;
	int	 ret = MINI_LOG_OK;

	if (!flash_ctx.is_initialized)
		return MINI_LOG_ERR_NOT_INIT;

	char *line_buf = (char *)(flash_frame_buf + sizeof(mini_log_frame_handle_check_t));

	for (;;) {
		uint16_t got = 0;
		(void)fifo_uni_read_block(&flash_ring, chunk, (uint16_t)sizeof(chunk), &got);
		n = got;
		if (n == 0)
			break;

		for (uint16_t i = 0; i < n; i++) {
			if (flash_resync) {
				/* 丢弃残留半截数据, 直到下一个行尾为止, 记录边界重新对齐 */
				if (chunk[i] == '\n')
					flash_resync = 0;
				continue;
			}

			line_buf[flash_line_len++] = (char)chunk[i];

			if (chunk[i] == '\n' || flash_line_len == MINI_LOG_MAX_LEN) {
				ret = mini_log_flash_write_record(line_buf, flash_line_len);
				flash_line_len = 0;

				if (ret != MINI_LOG_OK) {
					/* 只有底层故障才需要重同步; 参数/尺寸类失败说明该条本就不该
					 */
					if (ret == MINI_LOG_ERR_FLASH_OPEN ||
					    ret == MINI_LOG_ERR_FLASH_ERASE ||
					    ret == MINI_LOG_ERR_FLASH_WRITE)
						flash_resync = 1;
					return ret;
				}
			}
		}
	}

	return ret;
}

int mini_log_read_from_flash(size_t offset, size_t len)
{
	if (!flash_ctx.is_initialized)
		return MINI_LOG_ERR_NOT_INIT;
	if (len == 0 || offset >= flash_ctx.info.total_size)
		return MINI_LOG_ERR_PARAM;

	if (len > flash_ctx.info.total_size - offset)
		len = flash_ctx.info.total_size - offset;
	if (len > sizeof(flash_frame_buf))
		len = sizeof(flash_frame_buf);

	size_t	 sector_size = flash_ctx.info.sector_size;
	uint16_t seg	     = (uint16_t)((offset + len + sector_size - 1) / sector_size);

	if (flash_ctx.ops.open(flash_ctx.info.base_addr, sector_size, seg) != 0)
		return MINI_LOG_ERR_FLASH_OPEN;

	int ret = flash_ctx.ops.read(offset, flash_frame_buf, len);

	flash_ctx.ops.close();

	return (ret == 0) ? MINI_LOG_OK : MINI_LOG_ERR_FLASH_READ;
}

/**
 * @brief 校验已落在 flash_frame_buf 中的一帧 (帧头 + payload) 的 CRC
 * @param payload_len payload 长度
 * @return 1 通过, 0 失败
 */
static int mini_log_frame_crc_ok(size_t payload_len)
{
	mini_log_frame_handle_check_t h;
	crc_stream_t		      cs;

	memcpy(&h, flash_frame_buf, sizeof(h));

	crc_stream_start(&cs, MINI_LOG_FRAME_CRC_INIT, MINI_LOG_FRAME_CRC_REFIN,
			 MINI_LOG_FRAME_CRC_REFOUT, MINI_LOG_FRAME_CRC_XOR_OUT,
			 MINI_LOG_FRAME_CRC_POLY, MINI_LOG_FRAME_CRC_WIDTH);
	crc_stream_feed(&cs, flash_frame_buf, offsetof(mini_log_frame_handle_check_t, crc));
	crc_stream_feed(&cs, flash_frame_buf + sizeof(h), payload_len);

	return ((uint16_t)crc_stream_finish(&cs) == h.crc) ? 1 : 0;
}

int mini_log_flash_recover(uint32_t *out_frames)
{
	size_t	 total_size;
	size_t	 sector_size;
	size_t	 aligned_len;
	size_t	 offset	       = 0;
	uint32_t frames	       = 0;
	int	 stopped_dirty = 0; /**< 停下处是「脏帧」(残留字节, 非 0xFF ) */

	int err = MINI_LOG_OK;

	if (!flash_ctx.is_initialized)
		return MINI_LOG_ERR_NOT_INIT;

	total_size  = flash_ctx.info.total_size;
	sector_size = flash_ctx.info.sector_size;
	aligned_len =
		flash_ctx.info.write_gran > 0 ? flash_ctx.info.write_gran : MINI_LOG_DEFAULT_ALIGIN;

	if (flash_ctx.ops.open(flash_ctx.info.base_addr, sector_size,
			       (uint16_t)(total_size / sector_size)) != 0)
		return MINI_LOG_ERR_FLASH_OPEN;

	while (offset + sizeof(mini_log_frame_handle_check_t) <= total_size) {
		mini_log_frame_handle_check_t h;
		size_t			      total;

		if (flash_ctx.ops.read(offset, flash_frame_buf,
				       sizeof(mini_log_frame_handle_check_t)) != 0) {
			err = MINI_LOG_ERR_FLASH_READ;
			break;
		}

		memcpy(&h, flash_frame_buf, sizeof(h));

		if (h.magic != MINI_LOG_MAGIC) {
			/* 帧头全 0xFF = 可续写; 否则是残留脏数据 */
			size_t i;
			for (i = 0; i < sizeof(h); i++)
				if (flash_frame_buf[i] != 0xFF) {
					stopped_dirty = 1;
					break;
				}
			break;
		}

		if (h.len == 0) {
			stopped_dirty = 1;
			break;
		}

		total = sizeof(h) + h.len;
		if (total > sizeof(flash_frame_buf) || offset + total > total_size) {
			stopped_dirty = 1;
			break;
		}

		if (flash_ctx.ops.read(offset + sizeof(h), flash_frame_buf + sizeof(h), h.len) !=
		    0) {
			err = MINI_LOG_ERR_FLASH_READ;
			break;
		}

		if (!mini_log_frame_crc_ok(h.len)) {
			stopped_dirty = 1;
			break;
		}

		offset += (total + (aligned_len - 1)) & ~(aligned_len - 1);
		frames++;
	}

	flash_ctx.ops.close();

	if (err == MINI_LOG_OK) {
		/*
		 * 停在脏帧处时, 那里的旧字节没被擦除, 直接续写会违反 flash 的 1->0 约束;
		 * 把游标对齐到下一个扇区边界 (续写时整扇区被擦除), 废弃本扇区剩余空间。
		 * 停在 0xFF 空洞则保持原位, 本扇区剩余空间仍可用。
		 */
		if (stopped_dirty)
			offset = ((offset + sector_size - 1) / sector_size) * sector_size;

		flash_ctx.write_offset = (offset > total_size) ? 0 : offset;
	}

	if (out_frames != NULL)
		*out_frames = frames;

	return err;
}
#endif /* MINI_LOG_USE_FLASH */
