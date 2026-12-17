#include "app_display.hh"

namespace app
{

DisplayController::~DisplayController()
{
	if (relay_open_ && relay_ != nullptr)
		(void)device_close(relay_);
	if (oled_open_ && oled_ != nullptr)
		(void)device_close(oled_);
	relay_open_ = false;
	oled_open_  = false;
	relay_      = nullptr;
	oled_       = nullptr;
}

bool DisplayController::init(const Config& cfg)
{
	if (cfg.oled_label != nullptr) {
		oled_ = device_find_by_label(cfg.oled_label);
		if (!IS_ERR_OR_NULL(oled_) && device_open(oled_, 0) == MINI_OK) {
			oled_open_ = true;
			(void)device_ioctl(oled_, DISPLAY_CMD_GET_INFO, &info_, sizeof(info_), 0U);
			display_bright_arg bright{cfg.brightness};
			(void)device_ioctl(oled_, DISPLAY_CMD_SET_BRIGHTNESS, &bright,
					   sizeof(bright), 0U);
			display_clear_arg clr{0U};
			(void)device_ioctl(oled_, DISPLAY_CMD_CLEAR, &clr, sizeof(clr), 0U);
		}
	}

	if (cfg.relay_label != nullptr) {
		relay_ = device_find_by_label(cfg.relay_label);
		if (!IS_ERR_OR_NULL(relay_) && device_open(relay_, 0) == MINI_OK)
			relay_open_ = true;
	}

	return oled_open_ || relay_open_;
}

bool DisplayController::set_relay(bool on)
{
	if (!relay_open_)
		return false;
	int state = on ? 1 : 0;
	return device_ioctl(relay_, RELAY_CMD_SET, &state, sizeof(state), 0U) == MINI_OK;
}

bool DisplayController::render_bar(std::int16_t temp_c_x100, bool relay_on)
{
	if (!oled_open_)
		return false;

	const std::int16_t max_w = (info_.width > 8U) ? static_cast<std::int16_t>(info_.width - 8U) : 120;
	std::int32_t bar_w       = (static_cast<std::int32_t>(temp_c_x100) * max_w) / 5000;
	if (bar_w < 4)
		bar_w = 4;
	if (bar_w > max_w)
		bar_w = max_w;

	display_clear_arg clr{0U};
	(void)device_ioctl(oled_, DISPLAY_CMD_CLEAR, &clr, sizeof(clr), 0U);

	display_rect_arg bar{4, 12, static_cast<std::int16_t>(bar_w), 12, 1U};
	(void)device_ioctl(oled_, DISPLAY_CMD_FILL_RECT, &bar, sizeof(bar), 0U);

	if (relay_on) {
		display_rect_arg ind{4, 32, 16, 16, 1U};
		(void)device_ioctl(oled_, DISPLAY_CMD_FILL_RECT, &ind, sizeof(ind), 0U);
	}

	return true;
}

} // namespace app
