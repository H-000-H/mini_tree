#ifndef APP_TELEMETRY_BUS_HH
#define APP_TELEMETRY_BUS_HH

#include <cstdint>

#include "xtask.h"

namespace app
{

struct TelemetrySnapshot {
	std::int16_t  temp_c_x100{0};
	std::uint16_t rh_x100{0};
	std::int16_t  ax{0};
	std::int16_t  ay{0};
	std::int16_t  az{0};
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
	x_sem_t           sem_telemetry{};
	x_sem_t           sem_log{};
};

} // namespace app

#endif /* APP_TELEMETRY_BUS_HH */
