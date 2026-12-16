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

	if (cfg_.lable.empty())
		return false;

	dev_ = device_find_by_label(cfg_.lable.data());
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

	bool ok = (device_close(dev_) == MINI_OK);

	/* fast 路径不检查 is_used, 关闭后必须让缓存失效 */
	open_     = false;
	gpio_.obj = nullptr;

	return ok;
}

bool Led::toggle()
{
	if (!is_open())
		return false;

	if (vfs_gpio_toggle(&gpio_) != MINI_OK)
		return false;

	/* toggle 不回写 level */
	(void)vfs_gpio_get_level(&gpio_);
	return true;
}

bool Led::set(bool level)
{
	if (!is_open())
		return false;

	gpio_.level = level ? HAL_GPIO_HIGH_LEVEL : HAL_GPIO_LOW_LEVEL;
	return vfs_gpio_set_level(&gpio_) == MINI_OK;
}

bool Led::is_open() const
{
	return open_ && (gpio_.obj != nullptr);
}
}
