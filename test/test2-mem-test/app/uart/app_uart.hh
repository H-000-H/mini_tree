#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "vfs-uart.h"

namespace app
{

class UartConsole
{
    public:
        struct Config
        {
            std::string_view label         = "console";
            std::uint32_t    tx_timeout_ms = 100U;
        };

        UartConsole() = default;
        explicit UartConsole(const Config& cfg);
        ~UartConsole();

        UartConsole(const UartConsole&)            = delete;
        UartConsole& operator=(const UartConsole&) = delete;

        bool init(const Config& cfg);
        bool open();
        bool close();
        bool is_open() const noexcept { return open_; }

        bool write(const void* data, std::size_t len, std::uint32_t timeout_ms = 0U);
        bool write_line(std::string_view line);

    private:
        Config         cfg_{};
        struct device *dev_  = nullptr;
        bool           open_ = false;
};

} // namespace app
