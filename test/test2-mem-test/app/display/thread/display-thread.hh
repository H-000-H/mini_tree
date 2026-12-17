#ifndef APP_DISPLAY_THREAD_HH
#define APP_DISPLAY_THREAD_HH

#include <cstdint>

#include "app_display.hh"
#include "telemetry_bus.hh"

#include "xtask.h"

namespace app
{

inline constexpr std::int16_t  kDisplayTempAlarmX100 = 2800;
inline constexpr std::uint32_t kDisplayWaitTimeoutMs = 2000U;

class DisplayThread
{
public:
	struct Config {
		DisplayController::Config ctrl{};
		std::int16_t              temp_alarm_x100 = kDisplayTempAlarmX100;
		std::uint32_t             wait_timeout_ms = kDisplayWaitTimeoutMs;
	};

	explicit DisplayThread(TelemetryBus* bus);
	DisplayThread(TelemetryBus* bus, const Config& cfg);
	~DisplayThread() = default;

	static void task_entry(x_task* task);
	void        thread(x_task* task);

	x_task*     task_tcb() noexcept;
	const char* task_name() const noexcept;

private:
	bool display_system_init();

	TelemetryBus*     bus_{nullptr};
	DisplayController ctrl_;
	Config            config_{};
	x_task            task_{};
	const char*       task_name_{"disp-ctrl"};
};

} // namespace app

#endif /* APP_DISPLAY_THREAD_HH */
