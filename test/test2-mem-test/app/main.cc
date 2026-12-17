#include <cstdint>

#include "app_led.hh"
#include "app_spi.hh"
#include "app_uart.hh"

#include "vfs-iwdg.h"
#include "vfs-tim.h"
#include "at24c02_drv.h"
#include "mpu6050_drv.h"
#include "relay_drv.h"
#include "sht30_drv.h"
#include "w25qxx_drv.h"

extern "C" {
#include "mini_time.h"
#include "system_init.h"
#include "system_log.h"
#include "work_queue.h"
#include "xtask.h"
}

namespace
{
struct BhCtx {
	int seq[2]{};
	int idx = 0;
};

void bh_low_fn(void* arg)
{
	auto* ctx = static_cast<BhCtx*>(arg);
	if (ctx->idx < 2)
		ctx->seq[ctx->idx++] = 1;
}

void bh_high_fn(void* arg)
{
	auto* ctx = static_cast<BhCtx*>(arg);
	if (ctx->idx < 2)
		ctx->seq[ctx->idx++] = 2;
}
} // namespace

int main(void)
{
	mini_tree_init();
	(void)xscheduler_start();
	__asm volatile("cpsie i");

	static app::UartConsole s_uart;
	static app::Led         s_led;
	static app::SpiDev      s_spi;

	bool uart_ok = s_uart.init({.label = "console", .tx_timeout_ms = 100U});
	bool led_ok  = s_led.init({.label = "led0", .value = 1U});
	bool spi_ok  = s_spi.init({.label = "spi_dev0", .timeout_ms = 100U});

	s_uart.write_line("[F103_APP] init done");

	bool toggle_ok = s_led.toggle() && s_led.set(false) && s_led.set(true);

	static constexpr std::uint8_t kTx[4] = {0x9Fu, 0x01u, 0x02u, 0x03u};
	std::uint8_t rx[4]{};
	bool spi_xfer_ok = s_spi.transfer(kTx, rx, sizeof(kTx));

	std::uint32_t t0 = mini_time_ms();
	mini_delay_ms(5U);
	std::uint32_t t1 = mini_time_ms();
	bool tick_ok = (t1 > t0);

	BhCtx bh_ctx{};
	static bh_work_queue_node_t s_bh_low{};
	static bh_work_queue_node_t s_bh_high{};
	bool bh_inited = bh_work_queue_inited();
	bool bh_started = (bh_work_queue_start() == MINI_OK);
	auto h_low  = bh_work_queue_bind(&s_bh_low, bh_low_fn, &bh_ctx, 0U);
	auto h_high = bh_work_queue_bind(&s_bh_high, bh_high_fn, &bh_ctx, 2U);
	bool bh_sub = (h_low != nullptr && h_high != nullptr &&
		       bh_work_queue_submit(h_low) == MINI_OK &&
		       bh_work_queue_submit(h_high) == MINI_OK);
	bh_work_queue_poll();
	bool bh_ok = bh_inited && bh_started && bh_sub &&
		     (bh_ctx.idx == 2) && (bh_ctx.seq[0] == 2) && (bh_ctx.seq[1] == 1);

	struct device* eeprom = device_find_by_label("eeprom0");
	bool eeprom_ok = (!IS_ERR_OR_NULL(eeprom) && device_open(eeprom, 0) == MINI_OK);
	if (eeprom_ok)
		(void)device_close(eeprom);

	struct device* nor = device_find_by_label("nor0");
	bool nor_ok = (!IS_ERR_OR_NULL(nor) && device_open(nor, 0) == MINI_OK);
	if (nor_ok)
		(void)device_close(nor);

	struct device* relay = device_find_by_label("relay0");
	bool relay_ok = (!IS_ERR_OR_NULL(relay) && device_open(relay, 0) == MINI_OK);
	if (relay_ok)
		(void)device_close(relay);

	struct device* tim = device_find_by_label("tim2");
	bool tim_ok = (!IS_ERR_OR_NULL(tim) && device_open(tim, 0) == MINI_OK);
	if (tim_ok)
		(void)device_close(tim);

	struct device* iwdg = device_find_by_label("iwdg0");
	bool iwdg_ok = (!IS_ERR_OR_NULL(iwdg) && device_open(iwdg, 0) == MINI_OK);
	if (iwdg_ok) {
		(void)device_ioctl(iwdg, IWDG_CMD_FEED, nullptr, 0, 0);
		(void)device_close(iwdg);
	}

	struct device* imu = device_find_by_label("imu0");
	bool imu_ok = (!IS_ERR_OR_NULL(imu) && device_open(imu, 0) == MINI_OK);
	if (imu_ok)
		(void)device_close(imu);

	struct device* env = device_find_by_label("env0");
	bool env_ok = (!IS_ERR_OR_NULL(env) && device_open(env, 0) == MINI_OK);
	if (env_ok)
		(void)device_close(env);

	struct device* oled = device_find_by_label("oled0");
	bool oled_ok = (!IS_ERR_OR_NULL(oled) && device_open(oled, 0) == MINI_OK);
	if (oled_ok)
		(void)device_close(oled);

	char msg[128]{};
	auto hex = [](std::uint8_t v, char* p) {
		static constexpr char kHex[] = "0123456789ABCDEF";
		p[0] = kHex[(v >> 4) & 0xFu];
		p[1] = kHex[v & 0xFu];
	};
	int pos = 0;
	msg[pos++] = ' ';
	msg[pos++] = 'u'; msg[pos++] = '='; msg[pos++] = uart_ok ? '1' : '0';
	msg[pos++] = ' ';
	msg[pos++] = 'l'; msg[pos++] = '='; msg[pos++] = led_ok ? '1' : '0';
	msg[pos++] = '/'; msg[pos++] = toggle_ok ? '1' : '0';
	msg[pos++] = ' ';
	msg[pos++] = 's'; msg[pos++] = '='; msg[pos++] = spi_ok ? '1' : '0';
	msg[pos++] = '/'; msg[pos++] = spi_xfer_ok ? '1' : '0';
	msg[pos++] = ' ';
	msg[pos++] = 't'; msg[pos++] = '='; msg[pos++] = tick_ok ? '1' : '0';
	msg[pos++] = ' ';
	msg[pos++] = 'b'; msg[pos++] = '='; msg[pos++] = bh_ok ? '1' : '0';
	msg[pos++] = ' ';
	msg[pos++] = 'e'; msg[pos++] = '='; msg[pos++] = eeprom_ok ? '1' : '0';
	msg[pos++] = ' ';
	msg[pos++] = 'n'; msg[pos++] = '='; msg[pos++] = nor_ok ? '1' : '0';
	msg[pos++] = ' ';
	msg[pos++] = 'r'; msg[pos++] = '='; msg[pos++] = relay_ok ? '1' : '0';
	msg[pos++] = ' ';
	msg[pos++] = 'm'; msg[pos++] = '='; msg[pos++] = tim_ok ? '1' : '0';
	msg[pos++] = ' ';
	msg[pos++] = 'w'; msg[pos++] = '='; msg[pos++] = iwdg_ok ? '1' : '0';
	msg[pos++] = ' ';
	msg[pos++] = 'r'; msg[pos++] = 'x'; msg[pos++] = '=';
	for (int i = 0; i < 4; ++i) {
		hex(rx[i], &msg[pos]);
		pos += 2;
		msg[pos++] = ' ';
	}
	msg[pos] = '\0';
	s_uart.write_line(msg);

	if (uart_ok && led_ok && toggle_ok && spi_ok && spi_xfer_ok && tick_ok && bh_ok &&
	    eeprom_ok && nor_ok && relay_ok && tim_ok && iwdg_ok &&
	    imu_ok && env_ok && oled_ok &&
	    rx[0] == 0xAAu && rx[1] == 0x55u && rx[2] == 0x12u && rx[3] == 0x34u) {
		s_uart.write_line("[F103_APP] PASS");
	} else {
		s_uart.write_line("[F103_APP] FAIL");
	}

	for (;;) {
		__asm volatile("wfi");
	}
}
