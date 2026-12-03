#ifndef TEST_COMMON_CASE_HH
#define TEST_COMMON_CASE_HH
/**
 * @file test-case.hh
 * @brief 测试用例抽象基类与元数据描述
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "test-assert.hh"
#include <cstdint>

namespace test
{
    /**
     * @brief 测试用例所属分层组别 (支持按模块批量选择执行)
     */
    enum class CaseGroup : std::uint8_t
    {
        Hal,
        Vfs,
        Runtime,
    };

    /**
     * @brief 单个测试阶段抽象基类
     */
    class TestCase
    {
    public:
        TestCase() noexcept          = default;
        virtual ~TestCase() noexcept = default;

        TestCase(const TestCase&)            = delete;
        TestCase& operator=(const TestCase&) = delete;

        /** @brief 两位阶段编号 (00..15) */
        virtual std::uint8_t id() const noexcept = 0;

        /** @brief 短标签名 (如 "gpio", "event-bus", 供命令行按名字筛选) */
        virtual const char* tag() const noexcept = 0;

        /** @brief 人类可读标题 */
        virtual const char* title() const noexcept = 0;

        /** @brief 所属模块分层 */
        virtual CaseGroup group() const noexcept = 0;

        /** @brief 是否仅在显式点名时运行 (例如触发硬件复位的破坏性用例) */
        virtual bool explicit_only() const noexcept
        {
            return false;
        }

        /** @brief 执行本阶段全部断言 */
        virtual void run() = 0;
    };
} // namespace test

#endif /* TEST_COMMON_CASE_HH */
