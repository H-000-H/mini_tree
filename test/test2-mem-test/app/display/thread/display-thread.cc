#include "display-thread.hh"

namespace app
{

namespace
{
DisplayThread* s_display_instance = nullptr;
} // namespace

DisplayThread::DisplayThread(TelemetryBus* bus)
	: bus_(bus)
{
	(void)display_system_init();
}

DisplayThread::DisplayThread(TelemetryBus* bus, const Config& cfg)
	: bus_(bus), config_(cfg)
{
	(void)display_system_init();
}

bool DisplayThread::display_system_init()
{
	s_display_instance = this;
	return ctrl_.init(config_.ctrl);
}

void DisplayThread::task_entry(x_task* task)
{
	if (s_display_instance != nullptr && task != nullptr)
		s_display_instance->thread(task);
}

void DisplayThread::thread(x_task* task)
{
	static mt_err_t wait_err = MINI_OK;

	PT_BEGIN(task);

	if (bus_ == nullptr) {
		xscheduler_task_remove(task);
		return;
	}

	for (;;) {
		PT_SEM_WAIT(task, &bus_->sem_telemetry, config_.wait_timeout_ms, &wait_err);
		if (wait_err == MINI_OK) {
			const bool relay_on = (bus_->data.temp_c_x100 >= config_.temp_alarm_x100);
			bus_->data.relay_on = relay_on;
			(void)ctrl_.set_relay(relay_on);
			(void)ctrl_.render_bar(bus_->data.temp_c_x100, relay_on);
			(void)x_sem_give(&bus_->sem_log);
		}
	}

	PT_END(task);
}

x_task* DisplayThread::task_tcb() noexcept
{
	return &task_;
}

const char* DisplayThread::task_name() const noexcept
{
	return task_name_;
}

} // namespace app
