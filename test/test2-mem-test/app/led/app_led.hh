#pragma once
#include <cstdint>
#include <string_view>

#include "vfs-gpio.h"

namespace app
{

class Led
{
    public:
        struct Config
        {
            std::string_view label = "";
            std::uint8_t     value = 0;
        };

        Led() = default;
        explicit Led(const Config& cfg);
        ~Led();

        Led(const Led&)            = delete;
        Led& operator=(const Led&) = delete;

        bool init(const Config& cfg);
        bool open();
        bool close();
        bool toggle();
        bool set(bool level);
        bool is_open() const noexcept { return open_; }

    private:
        Config              cfg_{};
        struct device      *dev_  = nullptr;
        struct vfs_gpio_arg gpio_{};
        bool                open_ = false;
};

} // namespace app
