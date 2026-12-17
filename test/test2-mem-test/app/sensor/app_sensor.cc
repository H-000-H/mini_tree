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
	return e_ok || i_ok || n_ok || eep_ok;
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

} // namespace app
