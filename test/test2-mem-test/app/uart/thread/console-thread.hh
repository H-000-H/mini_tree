#ifndef APP_CONSOLE_THREAD_HH
#define APP_CONSOLE_THREAD_HH

#include <cstdint>
#include <string_view>

#include "app_spi.hh"
#include "app_uart.hh"
#include "telemetry_bus.hh"

#include "xtask.h"

namespace app
{

inline constexpr std::string_view kConsoleDefaultLabel  = "console";
inline constexpr std::string_view kSpiDefaultLabel      = "spi_dev0";
inline constexpr std::uint32_t    kConsoleWaitTimeoutMs = 2000U;

class ConsoleThread
{
public:
	struct Config {
		std::string_view label           = kConsoleDefaultLabel;
		std::string_view spi_label       = kSpiDefaultLabel;
		std::uint32_t    tx_timeout_ms   = 100U;
		std::uint32_t    wait_timeout_ms = kConsoleWaitTimeoutMs;
	};

	explicit ConsoleThread(TelemetryBus* bus);
	ConsoleThread(TelemetryBus* bus, const Config& cfg);
	~ConsoleThread() = default;

	static void task_entry(x_task* task);
	void        thread(x_task* task);

	x_task*     task_tcb() noexcept;
	const char* task_name() const noexcept;

private:
	bool console_system_init();
	void log_telemetry();

	TelemetryBus* bus_{nullptr};
	UartConsole   console_;
	SpiDev        spi_;
	std::uint8_t  rx_frame_[512]{};
	bool          spi_ok_{false};
	Config        config_{};
	x_task        task_{};
	const char*   task_name_{"console-log"};
};

} // namespace app

#endif /* APP_CONSOLE_THREAD_HH */
