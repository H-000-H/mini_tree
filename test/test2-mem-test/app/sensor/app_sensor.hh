#ifndef APP_SENSOR_HH
#define APP_SENSOR_HH

#include <cstdint>

#include "at24c02_drv.h"
#include "device.h"
#include "mpu6050_drv.h"
#include "sht30_drv.h"
#include "w25qxx_drv.h"

namespace app
{

class SensorHub
{
public:
	struct Config {
		const char* env_label{"env0"};
		const char* imu_label{"imu0"};
		const char* nor_label{"nor0"};
		const char* eeprom_label{"eeprom0"};
	};

	SensorHub() = default;
	~SensorHub();

	bool init(const Config& cfg);

	bool read_env(sht30_sample& out);
	bool read_imu(mpu6050_sample& out);
	bool read_nor_jedec(w25qxx_jedec& out);
	bool increment_boot_count(std::uint32_t& out_count);

	bool has_env() const noexcept { return env_open_; }
	bool has_imu() const noexcept { return imu_open_; }
	bool has_nor() const noexcept { return nor_open_; }
	bool has_eeprom() const noexcept { return eeprom_open_; }

private:
	static bool open_dev(const char* label, struct device*& dev, bool& open_flag);
	static void close_dev(struct device*& dev, bool& open_flag);

	struct device* env_{nullptr};
	struct device* imu_{nullptr};
	struct device* nor_{nullptr};
	struct device* eeprom_{nullptr};
	std::uint8_t   nor_cache_[1024]{};
	bool           env_open_{false};
	bool           imu_open_{false};
	bool           nor_open_{false};
	bool           eeprom_open_{false};
};

} // namespace app

#endif /* APP_SENSOR_HH */
