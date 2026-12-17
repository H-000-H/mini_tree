#include "app_spi.hh"

namespace app
{

SpiDev::SpiDev(const Config& cfg)
{
	(void)init(cfg);
}

SpiDev::~SpiDev()
{
	(void)close();
}

bool SpiDev::init(const Config& cfg)
{
	if (open_)
		return false;
	cfg_ = cfg;
	return open();
}

bool SpiDev::open()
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

bool SpiDev::close()
{
	if (!open_)
		return true;
	bool ok = (device_close(dev_) == MINI_OK);
	open_   = false;
	dev_    = nullptr;
	return ok;
}

bool SpiDev::transfer(const std::uint8_t* tx, std::uint8_t* rx, std::size_t len)
{
	if (!open_ || len == 0U)
		return false;
	struct spi_transfer_arg arg{};
	arg.tx        = tx;
	arg.rx        = rx;
	arg.len       = len;
	arg.xfer_mode = SPI_XFER_POLL;
	return device_ioctl(dev_, SPI_CMD_TRANSFER, &arg, sizeof(arg), cfg_.timeout_ms) == MINI_OK;
}

} // namespace app
