#include "console-thread.hh"

#include <cstdio>

namespace app
{

namespace
{
ConsoleThread* s_console_instance = nullptr;
} // namespace

ConsoleThread::ConsoleThread(TelemetryBus* bus)
	: bus_(bus)
{
	(void)console_system_init();
}

ConsoleThread::ConsoleThread(TelemetryBus* bus, const Config& cfg)
	: bus_(bus), config_(cfg)
{
	(void)console_system_init();
}

bool ConsoleThread::console_system_init()
{
	s_console_instance = this;
	bool ok            = false;
	if (!config_.label.empty())
		ok = console_.init({.label = config_.label, .tx_timeout_ms = config_.tx_timeout_ms});
	if (!config_.spi_label.empty())
		spi_ok_ = spi_.init({.label = config_.spi_label, .timeout_ms = config_.tx_timeout_ms});
	return ok;
}

void ConsoleThread::log_telemetry()
{
	if (bus_ == nullptr || !console_.is_open())
		return;

	char line[128]{};
	const auto& d = bus_->data;
	std::snprintf(line, sizeof(line),
		      "[telemetry] seq=%lu T=%d.%02dC avg=%d.%02dC RH=%u.%02u%% lux=%u adc=%d V=%dmV io=0x%02x relay=%d",
		      static_cast<unsigned long>(d.sample_seq),
		      static_cast<int>(d.temp_c_x100 / 100),
		      static_cast<int>((d.temp_c_x100 < 0 ? -d.temp_c_x100 : d.temp_c_x100) % 100),
		      static_cast<int>(d.avg_temp_c_x100 / 100),
		      static_cast<int>((d.avg_temp_c_x100 < 0 ? -d.avg_temp_c_x100 : d.avg_temp_c_x100) % 100),
		      static_cast<unsigned>(d.rh_x100 / 100U),
		      static_cast<unsigned>(d.rh_x100 % 100U),
		      static_cast<unsigned>(d.lux),
		      static_cast<int>(d.ext_adc_raw),
		      static_cast<int>(d.bus_mv),
		      static_cast<unsigned>(d.io_state),
		      d.relay_on ? 1 : 0);
	rx_frame_[0] = static_cast<std::uint8_t>(d.sample_seq & 0xFFU);
	(void)console_.write_line(line);
}

void ConsoleThread::task_entry(x_task* task)
{
	if (s_console_instance != nullptr && task != nullptr)
		s_console_instance->thread(task);
}

void ConsoleThread::thread(x_task* task)
{
	static mt_err_t wait_err = MINI_OK;

	PT_BEGIN(task);

	if (!console_.is_open() || bus_ == nullptr) {
		xscheduler_task_remove(task);
		return;
	}

	if (spi_ok_) {
		static constexpr std::uint8_t kJedecCmd[4] = {0x9Fu, 0x00u, 0x00u, 0x00u};
		std::uint8_t rx[4]{};
		(void)spi_.transfer(kJedecCmd, rx, sizeof(kJedecCmd));
	}

	(void)console_.write_line("[app] services started");

	for (;;) {
		PT_SEM_WAIT(task, &bus_->sem_log, config_.wait_timeout_ms, &wait_err);
		if (wait_err == MINI_OK)
			log_telemetry();
	}

	PT_END(task);
}

x_task* ConsoleThread::task_tcb() noexcept
{
	return &task_;
}

const char* ConsoleThread::task_name() const noexcept
{
	return task_name_;
}

} // namespace app
