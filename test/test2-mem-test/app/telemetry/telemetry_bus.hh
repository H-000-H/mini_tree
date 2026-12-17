#ifndef APP_TELEMETRY_BUS_HH
#define APP_TELEMETRY_BUS_HH

#include <cstddef>
#include <cstdint>

#include "xtask.h"

namespace app
{

inline constexpr std::size_t kTelemetryHistoryCap = 256U;

struct TelemetrySample {
	std::int16_t  temp_c_x100{0};
	std::uint16_t rh_x100{0};
	std::int16_t  ax{0};
	std::int16_t  ay{0};
	std::int16_t  az{0};
	std::uint32_t seq{0};
};

struct TelemetrySnapshot {
	std::int16_t  temp_c_x100{0};
	std::uint16_t rh_x100{0};
	std::int16_t  ax{0};
	std::int16_t  ay{0};
	std::int16_t  az{0};
	std::int16_t  avg_temp_c_x100{0};
	std::uint16_t lux{0};
	std::int16_t  ext_adc_raw{0};
	std::int16_t  bus_mv{0};
	std::int16_t  current_ma{0};
	std::uint8_t  io_state{0};
	std::uint8_t  nor_jedec[3]{};
	std::uint32_t sample_seq{0};
	bool          relay_on{false};
	bool          env_ok{false};
	bool          imu_ok{false};
	bool          nor_ok{false};
	bool          eeprom_ok{false};
};

struct TelemetryBus {
	TelemetrySnapshot data{};
	TelemetrySample   history[kTelemetryHistoryCap]{};
	std::size_t       history_head{0U};
	std::size_t       history_count{0U};
	x_sem_t           sem_telemetry{};
	x_sem_t           sem_log{};
};

} // namespace app

#endif /* APP_TELEMETRY_BUS_HH */
