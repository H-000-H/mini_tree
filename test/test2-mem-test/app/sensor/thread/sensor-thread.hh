#ifndef APP_SENSOR_THREAD_HH
#define APP_SENSOR_THREAD_HH

#include <cstdint>

#include "app_sensor.hh"
#include "telemetry_bus.hh"

#include "work_queue.h"
#include "xtask.h"

namespace app
{

inline constexpr std::uint32_t kSensorDefaultPeriodMs = 1000U;

class SensorThread
{
public:
	struct Config {
		SensorHub::Config hub{};
		std::uint32_t     period_ms = kSensorDefaultPeriodMs;
	};

	explicit SensorThread(TelemetryBus* bus);
	SensorThread(TelemetryBus* bus, const Config& cfg);
	~SensorThread() = default;

	static void task_entry(x_task* task);
	void        thread(x_task* task);

	x_task*     task_tcb() noexcept;
	const char* task_name() const noexcept;

private:
	bool        sensor_system_init();
	static void bh_boot_persist_fn(void* arg);

	TelemetryBus*          bus_{nullptr};
	SensorHub              hub_;
	Config                 config_{};
	x_task                 task_{};
	bh_work_queue_node_t   bh_node_{};
	const char*            task_name_{"sensor-poll"};
};

} // namespace app

#endif /* APP_SENSOR_THREAD_HH */
