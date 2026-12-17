#include "app-thread.hh"

#include "console-thread.hh"
#include "display-thread.hh"
#include "led-thread.hh"
#include "sensor-thread.hh"
#include "telemetry_bus.hh"

#include "work_queue.h"
#include "xtask.h"

namespace app
{

void register_thread()
{
	static TelemetryBus  s_bus{};
	(void)x_sem_init_binary(&s_bus.sem_telemetry);
	(void)x_sem_init_binary(&s_bus.sem_log);
	(void)bh_work_queue_start();

	static LedThread     s_led_thread;
	static SensorThread  s_sensor_thread(&s_bus);
	static DisplayThread s_display_thread(&s_bus);
	static ConsoleThread s_console_thread(&s_bus);

	(void)xscheduler_task_create(s_led_thread.task_tcb(), s_led_thread.task_name(),
				     LedThread::task_entry, 0U);
	(void)xscheduler_task_create(s_sensor_thread.task_tcb(), s_sensor_thread.task_name(),
				     SensorThread::task_entry, 0U);
	(void)xscheduler_task_create(s_display_thread.task_tcb(), s_display_thread.task_name(),
				     DisplayThread::task_entry, 0U);
	(void)xscheduler_task_create(s_console_thread.task_tcb(), s_console_thread.task_name(),
				     ConsoleThread::task_entry, 0U);
}

} // namespace app

extern "C" void app_thread_register(void)
{
	app::register_thread();
}
