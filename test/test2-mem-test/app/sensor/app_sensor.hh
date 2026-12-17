#ifndef APP_SENSOR_HH
#define APP_SENSOR_HH

#include <cstdint>

#include "ads1115_drv.h"
#include "at24c02_drv.h"
#include "bh1750_drv.h"
#include "buzzer_drv.h"
#include "device.h"
#include "ina219_drv.h"
#include "mpu6050_drv.h"
#include "pcf8574_drv.h"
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
		const char* lux_label{"lux0"};
		const char* extadc_label{"extadc0"};
		const char* pwr_label{"pwr0"};
		const char* ioext_label{"ioext0"};
		const char* buz_label{"buz0"};
	};

	SensorHub() = default;
	~SensorHub();

	bool init(const Config& cfg);

	bool read_env(sht30_sample& out);
	bool read_imu(mpu6050_sample& out);
	bool read_nor_jedec(w25qxx_jedec& out);
	bool increment_boot_count(std::uint32_t& out_count);
	bool read_lux(std::uint16_t& out_lux);
	bool read_ext_adc(int channel, std::int16_t& out_raw);
	bool read_power(ina219_sample& out);
	bool update_ioext(std::uint8_t val, std::uint8_t& out_readback);
	bool set_buzzer(bool on);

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
	struct device* lux_{nullptr};
	struct device* extadc_{nullptr};
	struct device* pwr_{nullptr};
	struct device* ioext_{nullptr};
	struct device* buz_{nullptr};
	std::uint8_t   nor_cache_[256]{};
	bool           env_open_{false};
	bool           imu_open_{false};
	bool           nor_open_{false};
	bool           eeprom_open_{false};
	bool           lux_open_{false};
	bool           extadc_open_{false};
	bool           pwr_open_{false};
	bool           ioext_open_{false};
	bool           buz_open_{false};
};

} // namespace app

#endif /* APP_SENSOR_HH */
