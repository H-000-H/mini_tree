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

	auto* fb = frame_buf_[active_fb_];
	for (std::size_t i = 0; i < sizeof(frame_buf_[0]); ++i)
		fb[i] = 0U;

	const std::int16_t max_w = (info_.width > 8U) ? static_cast<std::int16_t>(info_.width - 8U) : 120;
	std::int32_t bar_w       = (static_cast<std::int32_t>(temp_c_x100) * max_w) / 5000;
	if (bar_w < 4)
		bar_w = 4;
	if (bar_w > max_w)
		bar_w = max_w;

	for (std::int16_t x = 4; x < 4 + bar_w && x < 128; ++x)
		fb[128U + static_cast<std::size_t>(x)] = 0xFFU;
	if (relay_on) {
		for (std::int16_t x = 4; x < 20; ++x)
			fb[512U + static_cast<std::size_t>(x)] = 0xFFU;
	}

	display_draw_arg draw{0, 0, 128, 64, DISPLAY_FMT_MONO_1BPP, fb};
	(void)device_ioctl(oled_, DISPLAY_CMD_FLUSH, &draw, sizeof(draw), 0U);
	active_fb_ ^= 1U;

	return true;
}

} // namespace app
