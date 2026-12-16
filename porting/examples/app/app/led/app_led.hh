#pragma once
#include <cstdint>
#include <string_view>

#include "vfs-gpio.h"

namespace app
{

/**
 * @brief LED 设备封装: 只负责打开设备 / 读写电平
 */
class Led
{
    public:
        struct Config
        {
            std::string_view lable = "";
            std::uint8_t     value = 0;
        };

        /* 静态/全局实例: 放在 .bss 零初始化, 不访问设备;
         * 必须在 mini_tree_init() 之后调用 init() 才能真正打开 */
        Led() = default;
        /* 便捷构造: 构造即 open() (用于函数内 static / 局部对象) */
        explicit Led(const Config& cfg);
        ~Led();

        Led(const Led&)            = delete;
        Led& operator=(const Led&) = delete;

        /* 配置 + 打开; 已打开时返回 false (先 close() 再 init()) */
        bool init(const Config& cfg);

        bool open();
        bool close();
        bool toggle();
        bool set(bool level);
        bool is_open() const;

    private:
        Config               cfg_{};
        struct device       *dev_  = nullptr;
        struct vfs_gpio_arg  gpio_{};
        bool                 open_ = false;
};

}
