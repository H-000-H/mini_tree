#include "sensor-thread.hh"

namespace app
{

namespace
{
SensorThread* s_sensor_instance = nullptr;
} // namespace

SensorThread::SensorThread(TelemetryBus* bus)
	: bus_(bus)
{
	(void)sensor_system_init();
}

SensorThread::SensorThread(TelemetryBus* bus, const Config& cfg)
	: bus_(bus), config_(cfg)
{
	(void)sensor_system_init();
}

bool SensorThread::sensor_system_init()
{
	s_sensor_instance = this;
	const bool ok     = hub_.init(config_.hub);
	if (bus_ != nullptr) {
		bus_->data.env_ok    = hub_.has_env();
		bus_->data.imu_ok    = hub_.has_imu();
		bus_->data.nor_ok    = hub_.has_nor();
		bus_->data.eeprom_ok = hub_.has_eeprom();
	}
	return ok;
}

void SensorThread::bh_boot_persist_fn(void* arg)
{
	auto* self = static_cast<SensorThread*>(arg);
	if (self == nullptr || self->bus_ == nullptr)
		return;

	std::uint32_t boot_cnt = 0U;
	(void)self->hub_.increment_boot_count(boot_cnt);

	w25qxx_jedec jedec{};
	if (self->hub_.read_nor_jedec(jedec)) {
		for (int i = 0; i < 3; ++i)
			self->bus_->data.nor_jedec[i] = jedec.id[i];
	}
}

void SensorThread::task_entry(x_task* task)
{
	if (s_sensor_instance != nullptr && task != nullptr)
		s_sensor_instance->thread(task);
}

void SensorThread::thread(x_task* task)
{
	PT_BEGIN(task);

	if (bus_ == nullptr) {
		xscheduler_task_remove(task);
		return;
	}

	if (bh_work_queue_inited()) {
		auto h = bh_work_queue_bind(&bh_node_, bh_boot_persist_fn, this, 1U);
		if (h != nullptr)
			(void)bh_work_queue_submit(h);
	}

	for (;;) {
		{
			sht30_sample env{};
			if (hub_.read_env(env)) {
				bus_->data.temp_c_x100 = env.temp_c_x100;
				bus_->data.rh_x100     = env.rh_x100;
			}

			mpu6050_sample imu{};
			if (hub_.read_imu(imu)) {
				bus_->data.ax = imu.ax;
				bus_->data.ay = imu.ay;
				bus_->data.az = imu.az;
			}

			std::uint16_t lux{};
			if (hub_.read_lux(lux))
				bus_->data.lux = lux;

			std::int16_t adc_raw{};
			if (hub_.read_ext_adc(0, adc_raw))
				bus_->data.ext_adc_raw = adc_raw;

			ina219_sample pwr{};
			if (hub_.read_power(pwr)) {
				bus_->data.bus_mv     = pwr.bus_mV;
				bus_->data.current_ma = pwr.current_mA;
			}

			std::uint8_t io_rb{};
			if (hub_.update_ioext(static_cast<std::uint8_t>(bus_->data.sample_seq & 0xFFU), io_rb))
				bus_->data.io_state = io_rb;

			(void)hub_.set_buzzer((bus_->data.sample_seq & 1U) != 0U);

			auto& slot        = bus_->history[bus_->history_head];
			slot.temp_c_x100  = bus_->data.temp_c_x100;
			slot.rh_x100      = bus_->data.rh_x100;
			slot.ax           = bus_->data.ax;
			slot.ay           = bus_->data.ay;
			slot.az           = bus_->data.az;
			slot.seq          = ++bus_->data.sample_seq;
			bus_->history_head = (bus_->history_head + 1U) % kTelemetryHistoryCap;
			if (bus_->history_count < kTelemetryHistoryCap)
				++bus_->history_count;

			std::int32_t sum = 0;
			for (std::size_t i = 0; i < bus_->history_count; ++i)
				sum += bus_->history[i].temp_c_x100;
			bus_->data.avg_temp_c_x100 =
				static_cast<std::int16_t>(sum / static_cast<std::int32_t>(bus_->history_count));

			(void)x_sem_give(&bus_->sem_telemetry);
		}

		PT_DELAY(task, config_.period_ms);
	}

	PT_END(task);
}

x_task* SensorThread::task_tcb() noexcept
{
	return &task_;
}

const char* SensorThread::task_name() const noexcept
{
	return task_name_;
}

} // namespace app
