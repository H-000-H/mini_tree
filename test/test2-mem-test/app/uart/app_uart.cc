#include "app_uart.hh"

namespace app
{

UartConsole::UartConsole(const Config& cfg)
{
	(void)init(cfg);
}

UartConsole::~UartConsole()
{
	(void)close();
}

bool UartConsole::init(const Config& cfg)
{
	if (open_)
		return false;
	cfg_ = cfg;
	return open();
}

bool UartConsole::open()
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

	open_ = true;
	return true;
}

bool UartConsole::close()
{
	if (!open_)
		return true;
	bool ok = (device_close(dev_) == MINI_OK);
	open_   = false;
	dev_    = nullptr;
	return ok;
}

bool UartConsole::write(const void* data, std::size_t len, std::uint32_t timeout_ms)
{
	if (!open_ || data == nullptr || len == 0U)
		return false;
	std::uint32_t t = (timeout_ms != 0U) ? timeout_ms : cfg_.tx_timeout_ms;
	return device_write(dev_, data, len, t) == static_cast<int>(len);
}

bool UartConsole::write_line(std::string_view line)
{
	if (!line.empty() && !write(line.data(), line.size()))
		return false;
	static constexpr char kNl = '\n';
	return write(&kNl, 1U);
}

} // namespace app
