/**
 * @file runtime-syscmd-case.cc
 * @brief Phase 15: SystemCmd 命令路由 (C++ 单例, 零堆分配)
 * @note  验注册/重名/超长名/容量上限、强类型分发、类型不匹配、回调返回 false、
 *        注销与未注册分发
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "runtime-syscmd-case.hh"
#include "config.h"
#include "system_cmd.hpp"

#include <cstdint>
#include <cstdio>

namespace
{
    struct SumArgs
    {
        std::uint32_t a;
        std::uint32_t b;
    };

    struct OtherArgs
    {
        std::uint32_t x;
    };

    constexpr const char* kPingName = "t_ping";
    constexpr const char* kSumName  = "t_sum";
    constexpr const char* kFailName = "t_fail";
    constexpr const char* kLongName = "this_name_is_way_too_long_for_cmd";

    /* 容量用例注册的临时命令名统一 tNN, 清场时按同一规则回收 */
    constexpr std::uint32_t kScratchBase  = 0u;
    constexpr std::uint32_t kScratchCount = CONFIG_SYS_CMD_MAX_COUNT + 2u;

    volatile std::uint32_t g_sum  = 0u;
    volatile std::uint32_t g_ping = 0u;

    void scratch_name(char (&buf)[8], std::uint32_t index) noexcept
    {
        std::snprintf(buf, sizeof(buf), "t%02u", static_cast<unsigned>(index));
    }
} // namespace

namespace test
{
    class RuntimeSysCmdCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 15u; }
        const char*  tag() const noexcept override { return "syscmd"; }
        const char*  title() const noexcept override { return "Command Router (SystemCmd)"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Runtime; }

        void run() override
        {
            SystemCmd& cmd = SystemCmd::get_instance();

            clear_table(cmd);
            register_commands(cmd);
            dispatch_commands(cmd);
            type_mismatch(cmd);
            callback_failure(cmd);
            name_guards(cmd);
            capacity(cmd);
            unregister(cmd);
            cleanup(cmd);
        }

    private:
        void clear_table(SystemCmd& cmd)
        {
            /* 静态表: 先清干净, 避免受别处注册影响 */
            for (std::uint32_t i = kScratchBase; i < kScratchCount; ++i)
            {
                char name[8] = {};
                scratch_name(name, i);
                (void)cmd.unregister_cmd(name);
            }

            check("cmd: table starts empty", cmd.count() == 0u);
        }

        void register_commands(SystemCmd& cmd)
        {
            check("cmd: register no-arg command",
                  cmd.register_cmd<void>(kPingName, []() {
                      ++g_ping;
                      return true;
                  }) == MINI_OK);

            check("cmd: register command with args",
                  cmd.register_cmd<SumArgs>(kSumName, [](const SumArgs& args, void*) {
                      g_sum = args.a + args.b;
                      return true;
                  }) == MINI_OK);

            check("cmd: two commands in table", cmd.count() == 2u);
        }

        void dispatch_commands(SystemCmd& cmd)
        {
            check("cmd: dispatch no-arg", cmd.dispatch_secure<void>(kPingName) == MINI_OK);
            check_eq("cmd: no-arg callback ran", g_ping, 1u);

            SumArgs args{ 3u, 4u };
            check("cmd: dispatch with args", cmd.dispatch_secure<SumArgs>(kSumName, args) == MINI_OK);
            check_eq("cmd: args passed to callback", g_sum, 7u);

            check("cmd: unknown command returns NODEV",
                  cmd.dispatch_secure<void>("no_such_cmd") == MINI_ERR_NODEV);
        }

        void type_mismatch(SystemCmd& cmd)
        {
            /* 类型令牌不匹配: 拿另一个结构体去调, 必须拒绝而不是按字节强转 */
            OtherArgs other{ 9u };
            check("cmd: type mismatch rejected",
                  cmd.dispatch_secure<OtherArgs>(kSumName, other) == MINI_ERR_NOTSUPP);
        }

        void callback_failure(SystemCmd& cmd)
        {
            check("cmd: register always-failing command",
                  cmd.register_cmd<void>(kFailName, []() { return false; }) == MINI_OK);
            check("cmd: callback false reported as failure",
                  cmd.dispatch_secure<void>(kFailName) == MINI_ERR_INVAL);
        }

        void name_guards(SystemCmd& cmd)
        {
            check("cmd: duplicate name rejected",
                  cmd.register_cmd<void>(kPingName, []() { return true; }) == MINI_ERR_BUSY);
            check("cmd: oversized name rejected",
                  cmd.register_cmd<void>(kLongName, []() { return true; }) == MINI_ERR_INVAL);
            check("cmd: null name rejected",
                  cmd.register_cmd<void>(nullptr, []() { return true; }) == MINI_ERR_INVAL);

            check("cmd: has_cmd hit", cmd.has_cmd(kPingName));
            check("cmd: has_cmd miss", !cmd.has_cmd("no_such_cmd"));
        }

        void capacity(SystemCmd& cmd)
        {
            /* 容量: CONFIG_SYS_CMD_MAX_COUNT 条之后必须 NOSPC */
            std::uint32_t registered = 0u;
            int           overflow   = MINI_OK;

            for (std::uint32_t i = kScratchBase; i < kScratchCount; ++i)
            {
                char name[8] = {};
                scratch_name(name, i);

                const int ret = cmd.register_cmd<void>(name, []() { return true; });
                if (ret == MINI_OK)
                {
                    ++registered;
                }
                else
                {
                    overflow = ret;
                    break;
                }
            }

            check_eq("cmd: table filled to capacity", static_cast<std::uint32_t>(cmd.count()),
                     CONFIG_SYS_CMD_MAX_COUNT);
            check("cmd: overflow returns NOSPC", overflow == MINI_ERR_NOSPC);

            std::printf("  cmd: registered %lu scratch commands, limit %lu\n",
                        static_cast<unsigned long>(registered),
                        static_cast<unsigned long>(CONFIG_SYS_CMD_MAX_COUNT));
        }

        void unregister(SystemCmd& cmd)
        {
            SumArgs args{ 1u, 1u };

            check("cmd: unregister existing command", cmd.unregister_cmd(kSumName) == MINI_OK);
            check("cmd: dispatch after unregister misses",
                  cmd.dispatch_secure<SumArgs>(kSumName, args) == MINI_ERR_NODEV);
            check("cmd: unregister again rejected", cmd.unregister_cmd(kSumName) == MINI_ERR_NODEV);
        }

        void cleanup(SystemCmd& cmd)
        {
            /* 清场, 避免影响后续阶段 */
            for (std::uint32_t i = kScratchBase; i < kScratchCount; ++i)
            {
                char name[8] = {};
                scratch_name(name, i);
                (void)cmd.unregister_cmd(name);
            }
            (void)cmd.unregister_cmd(kPingName);
            (void)cmd.unregister_cmd(kFailName);

            check("cmd: table empty after cleanup", cmd.count() == 0u);
        }
    };

    TestCase& runtime_syscmd_case() noexcept
    {
        static RuntimeSysCmdCase s_case;
        return s_case;
    }
} // namespace test
