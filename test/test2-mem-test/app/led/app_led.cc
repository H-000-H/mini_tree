#include "app_led.hh"

namespace app
{

Led::Led(const Config& cfg)
{
	(void)init(cfg);
}

Led::~Led()
{
	(void)close();
}

bool Led::init(const Config& cfg)
{
	if (open_)
		return false;
	cfg_ = cfg;
	return open();
}

bool Led::open()
{
	if (open_)
		return true;
	if (cfg_.label.empty())
		return false;

	dev_ = device_find_by_label(cfg_.label.data());
	if (IS_ERR_OR_NULL(dev_)) {
		dev_ = nullptr;
		return false;
	}
	if (device_open(dev_, 0) != MINI_OK) {
		dev_ = nullptr;
		return false;
	}

	gpio_       = vfs_gpio_arg{};
	gpio_.level = cfg_.value;
	if (device_ioctl(dev_, GPIO_CMD_SET_LEVEL, &gpio_, sizeof(gpio_), 0) != MINI_OK) {
		(void)device_close(dev_);
		dev_ = nullptr;
		return false;
	}

	open_ = true;
	return true;
}

bool Led::close()
{
	if (!open_)
		return true;
	bool ok   = (device_close(dev_) == MINI_OK);
	open_     = false;
	gpio_.obj = nullptr;
	return ok;
}

bool Led::toggle()
{
	if (!is_open())
		return false;
	return vfs_gpio_toggle(&gpio_) == MINI_OK;
}

bool Led::set(bool level)
{
	if (!is_open())
		return false;
	gpio_.level = level ? 1 : 0;
	return vfs_gpio_set_level(&gpio_) == MINI_OK;
}

} // namespace app
