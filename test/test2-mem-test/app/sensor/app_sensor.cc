#include "app_sensor.hh"

namespace app
{

bool SensorHub::open_dev(const char* label, struct device*& dev, bool& open_flag)
{
	if (label == nullptr)
		return false;
	dev = device_find_by_label(label);
	if (IS_ERR_OR_NULL(dev)) {
		dev = nullptr;
		return false;
	}
	if (device_open(dev, 0) != MINI_OK)
		return false;
	open_flag = true;
	return true;
}

void SensorHub::close_dev(struct device*& dev, bool& open_flag)
{
	if (open_flag && dev != nullptr)
		(void)device_close(dev);
	open_flag = false;
	dev       = nullptr;
}

SensorHub::~SensorHub()
{
	close_dev(buz_, buz_open_);
	close_dev(ioext_, ioext_open_);
	close_dev(pwr_, pwr_open_);
	close_dev(extadc_, extadc_open_);
	close_dev(lux_, lux_open_);
	close_dev(eeprom_, eeprom_open_);
	close_dev(nor_, nor_open_);
	close_dev(imu_, imu_open_);
	close_dev(env_, env_open_);
}

bool SensorHub::init(const Config& cfg)
{
	const bool e_ok   = open_dev(cfg.env_label, env_, env_open_);
	const bool i_ok   = open_dev(cfg.imu_label, imu_, imu_open_);
	const bool n_ok   = open_dev(cfg.nor_label, nor_, nor_open_);
	const bool eep_ok = open_dev(cfg.eeprom_label, eeprom_, eeprom_open_);
	const bool l_ok   = open_dev(cfg.lux_label, lux_, lux_open_);
	const bool a_ok   = open_dev(cfg.extadc_label, extadc_, extadc_open_);
	const bool p_ok   = open_dev(cfg.pwr_label, pwr_, pwr_open_);
	const bool io_ok  = open_dev(cfg.ioext_label, ioext_, ioext_open_);
	const bool bz_ok  = open_dev(cfg.buz_label, buz_, buz_open_);
	return e_ok || i_ok || n_ok || eep_ok || l_ok || a_ok || p_ok || io_ok || bz_ok;
}

bool SensorHub::read_env(sht30_sample& out)
{
	if (!env_open_)
		return false;
	return device_ioctl(env_, SHT30_CMD_READ_TEMP_RH, &out, sizeof(out), 0U) == MINI_OK;
}

bool SensorHub::read_imu(mpu6050_sample& out)
{
	if (!imu_open_)
		return false;
	return device_ioctl(imu_, MPU6050_CMD_READ_ACCEL_GYRO, &out, sizeof(out), 0U) == MINI_OK;
}

bool SensorHub::read_nor_jedec(w25qxx_jedec& out)
{
	if (!nor_open_)
		return false;
	if (device_ioctl(nor_, W25QXX_CMD_READ_JEDEC_ID, &out, sizeof(out), 0U) != MINI_OK)
		return false;
	nor_cache_[0] = out.id[0];
	nor_cache_[1] = out.id[1];
	nor_cache_[2] = out.id[2];
	return true;
}

bool SensorHub::increment_boot_count(std::uint32_t& out_count)
{
	if (!eeprom_open_)
		return false;

	std::uint8_t buf[4]{};
	at24c02_io_arg rd_arg{0U, buf, sizeof(buf)};
	if (device_ioctl(eeprom_, AT24C02_CMD_READ, &rd_arg, sizeof(rd_arg), 0U) != MINI_OK)
		return false;

	std::uint32_t cnt = static_cast<std::uint32_t>(buf[0]) |
			    (static_cast<std::uint32_t>(buf[1]) << 8U) |
			    (static_cast<std::uint32_t>(buf[2]) << 16U) |
			    (static_cast<std::uint32_t>(buf[3]) << 24U);
	++cnt;
	buf[0] = static_cast<std::uint8_t>(cnt & 0xFFU);
	buf[1] = static_cast<std::uint8_t>((cnt >> 8U) & 0xFFU);
	buf[2] = static_cast<std::uint8_t>((cnt >> 16U) & 0xFFU);
	buf[3] = static_cast<std::uint8_t>((cnt >> 24U) & 0xFFU);

	at24c02_io_arg wr_arg{0U, buf, sizeof(buf)};
	if (device_ioctl(eeprom_, AT24C02_CMD_WRITE, &wr_arg, sizeof(wr_arg), 0U) != MINI_OK)
		return false;

	out_count = cnt;
	return true;
}

bool SensorHub::read_lux(std::uint16_t& out_lux)
{
	if (!lux_open_)
		return false;
	return device_ioctl(lux_, BH1750_CMD_READ_LUX, &out_lux, sizeof(out_lux), 0U) == MINI_OK;
}

bool SensorHub::read_ext_adc(int channel, std::int16_t& out_raw)
{
	if (!extadc_open_)
		return false;
	ads1115_sample s{channel, 0};
	if (device_ioctl(extadc_, ADS1115_CMD_READ_CHANNEL, &s, sizeof(s), 0U) != MINI_OK)
		return false;
	out_raw = s.raw;
	return true;
}

bool SensorHub::read_power(ina219_sample& out)
{
	if (!pwr_open_)
		return false;
	return device_ioctl(pwr_, INA219_CMD_READ_POWER, &out, sizeof(out), 0U) == MINI_OK;
}

bool SensorHub::update_ioext(std::uint8_t val, std::uint8_t& out_readback)
{
	if (!ioext_open_)
		return false;
	if (device_ioctl(ioext_, PCF8574_CMD_WRITE, &val, sizeof(val), 0U) != MINI_OK)
		return false;
	return device_ioctl(ioext_, PCF8574_CMD_READ, &out_readback, sizeof(out_readback), 0U) == MINI_OK;
}

bool SensorHub::set_buzzer(bool on)
{
	if (!buz_open_)
		return false;
	int arg = on ? 1 : 0;
	return device_ioctl(buz_, BUZZER_CMD_BEEP, &arg, sizeof(arg), 0U) == MINI_OK;
}

} // namespace app
