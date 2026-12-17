#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "vfs-spi.h"

namespace app
{

class SpiDev
{
    public:
        struct Config
        {
            std::string_view label      = "spi_dev0";
            std::uint32_t    timeout_ms = 100U;
        };

        SpiDev() = default;
        explicit SpiDev(const Config& cfg);
        ~SpiDev();

        SpiDev(const SpiDev&)            = delete;
        SpiDev& operator=(const SpiDev&) = delete;

        bool init(const Config& cfg);
        bool open();
        bool close();
        bool is_open() const noexcept { return open_; }

        bool transfer(const std::uint8_t* tx, std::uint8_t* rx, std::size_t len);

    private:
        Config         cfg_{};
        struct device *dev_  = nullptr;
        bool           open_ = false;
};

} // namespace app
