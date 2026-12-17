#ifndef APP_DISPLAY_HH
#define APP_DISPLAY_HH

#include <cstdint>

#include "device.h"
#include "display_drv.h"
#include "relay_drv.h"

namespace app
{

class DisplayController
{
public:
	struct Config {
		const char*  oled_label{"oled0"};
		const char*  relay_label{"relay0"};
		std::uint8_t brightness{128U};
	};

	DisplayController() = default;
	~DisplayController();

	bool init(const Config& cfg);
	bool set_relay(bool on);
	bool render_bar(std::int16_t temp_c_x100, bool relay_on);

	bool has_oled() const noexcept { return oled_open_; }
	bool has_relay() const noexcept { return relay_open_; }

private:
	struct device*    oled_{nullptr};
	struct device*    relay_{nullptr};
	display_info_arg  info_{};
	std::uint8_t      frame_buf_[2][1024]{};
	std::uint8_t      active_fb_{0U};
	bool              oled_open_{false};
	bool              relay_open_{false};
};

} // namespace app

#endif /* APP_DISPLAY_HH */
