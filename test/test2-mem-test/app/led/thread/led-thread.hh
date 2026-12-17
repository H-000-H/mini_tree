#ifndef APP_LED_THREAD_HH
#define APP_LED_THREAD_HH

#include <cstdint>
#include <string_view>

#include "app_led.hh"

#include "vfs-iwdg.h"
#include "xtask.h"

namespace app
{

inline constexpr std::string_view kLedDefaultLabel   = "led0";
inline constexpr std::string_view kIwdgDefaultLabel  = "iwdg0";
inline constexpr std::uint32_t    kLedDefaultDelayMs = 500U;
inline constexpr std::uint8_t     kLedDefaultValue   = 1U;

class LedThread
{
public:
	struct Config {
		std::string_view label      = kLedDefaultLabel;
		std::string_view iwdg_label = kIwdgDefaultLabel;
		std::uint32_t    delay_ms   = kLedDefaultDelayMs;
		std::uint8_t     value      = kLedDefaultValue;
	};

	LedThread();
	explicit LedThread(const Config& cfg);
	~LedThread() = default;

	static void task_entry(x_task* task);
	void        thread(x_task* task);

	x_task*     task_tcb() noexcept;
	const char* task_name() const noexcept;

private:
	bool led_system_init();

	Led            led_;
	struct device* iwdg_{nullptr};
	bool           iwdg_open_{false};
	Config         config_{};
	x_task         task_{};
	const char*    task_name_{"led-wdt"};
};

} // namespace app

#endif /* APP_LED_THREAD_HH */
