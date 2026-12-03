/**
 * @file runtime-bottom-half-case.cc
 * @brief Phase 17: 中断下半部无界同级 FIFO / 全级 CLZ 寻优 / 跨级抢占与补跑
 * @note  本用例专测 ``interrupt.c`` 里那套"优先级桶 + 同级无锁链表"的边界语义,
 *        和 Phase 12 里顺带跑的 burst 场景互补:
 *        - 同级节点数**超过优先级级数**(40 个 > 8/32) 仍严格 FIFO, 证明链表不封顶;
 *        - 遍历全部 ``BOTTOM_HALF_PRIO_LEVELS`` 级, 验证 CLZ 从高到低 + 同级保序;
 *        - 越界优先级钳位到最高级;
 *        - 重复 submit 去重 (coalesce), null / 未绑定句柄拒绝;
 *        - 回调执行期间再次 submit -> RERUN 补跑, 且更高优节点立即插队。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "runtime-bottom-half-case.hh"

#include "config.h"
#include "interrupt.h"
#include "mini_critical.h"
#include "status.h"

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
#include "xtask.h"
#elif defined(CONFIG_OS_FREERTOS)
#include "FreeRTOS.h"
#include "task.h"
#elif defined(CONFIG_OS_RTTHREAD)
#include "rtthread.h"
#elif defined(CONFIG_OS_MINI_OS)
#include "thread.h"
#endif

#include <cstdint>

#if defined(CONFIG_BOTTOM_HALF) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))

namespace
{
/* 必须大于任何合法级数 (上限 32), 才能证明"同级节点数不受级数限制" */
constexpr std::uint32_t kManyNodes = 40u;
constexpr std::uint32_t kLogMax	   = 256u;
constexpr std::uint32_t kPollMs	   = 5u;
constexpr std::uint32_t kWaitMs	   = 1000u;
constexpr std::uint32_t kBarePolls = 8u;

volatile std::uint32_t g_log[kLogMax]{};
volatile std::uint32_t g_log_len = 0u;

/**
 * @brief 批量提交保护: 关中断期间调度器无法切换到 worker 线程
 * @note  等价于 ISR 里连续 submit 的不可抢占环境。必须用它包住"批量入队",
 *        否则 RTOS 下每次 submit 都会被高优 worker 立即抢占消费, 攒不成批,
 *        优先级/同级 FIFO 语义无从体现。
 */
class BhBatchGuard
{
      public:
	BhBatchGuard() noexcept : state_(mini_critical_enter())
	{
	}
	~BhBatchGuard() noexcept
	{
		mini_critical_exit(state_);
	}

	BhBatchGuard(const BhBatchGuard &)	      = delete;
	BhBatchGuard &operator=(const BhBatchGuard &) = delete;

      private:
	mini_irq_state_t state_;
};

bottom_half_node_t     g_many[kManyNodes]{};
bottom_half_node_t     g_lvl_a[BOTTOM_HALF_PRIO_LEVELS]{};
bottom_half_node_t     g_lvl_b[BOTTOM_HALF_PRIO_LEVELS]{};
bottom_half_node_t     g_self{};
bottom_half_node_t     g_peer{};
bottom_half_node_t     g_urgent{};
bottom_half_node_t     g_clamp{};
bottom_half_node_t     g_reject{};
bottom_half_handle_t   g_self_h	     = nullptr;
bottom_half_handle_t   g_peer_h	     = nullptr;
bottom_half_handle_t   g_urgent_h    = nullptr;
bottom_half_handle_t   g_clamp_h     = nullptr;
volatile std::uint32_t g_rerun_fired = 0u;

/* 多级交错压测: 4 级 × 8 个, 模拟中断里连发不同优先级的活 */
constexpr std::uint32_t kMixedLevels = 4u;
constexpr std::uint32_t kMixedPerLvl = 8u;

bottom_half_node_t   g_mixed[kMixedLevels][kMixedPerLvl]{};
bottom_half_node_t   g_chain_a{};
bottom_half_node_t   g_chain_b{};
bottom_half_node_t   g_chain_c{};
bottom_half_handle_t g_chain_a_h = nullptr;
bottom_half_handle_t g_chain_b_h = nullptr;
bottom_half_handle_t g_chain_c_h = nullptr;
bottom_half_node_t   g_storm{};
bottom_half_handle_t g_storm_h	      = nullptr;
volatile std::uint32_t g_storm_count = 0u;

/**
 * @brief 取 base[i] (禁止内联)
 * @note  防御性写法: submit 在 RTOS 后端可能触发 worker 抢占/上下文切换,
 *        避免编译器把 &base[i] 缓存成靠指针递增维护的寄存器, 每轮重新算地址。
 */
MINI_NO_INLINE bottom_half_node_t *bh_node_at(bottom_half_node_t *base, std::uint32_t i) noexcept
{
	return base + i;
}

void log_push(std::uint32_t tag) noexcept
{
	if (g_log_len < kLogMax)
		g_log[g_log_len] = tag;
	++g_log_len;
}

void record_cb(void *arg) noexcept
{
	log_push(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(arg)));
}

/* 自身 (prio 2) 首跑期间: 同级 peer 先到、自身补跑、最高优 urgent 插队 */
void rerun_cb(void *arg) noexcept
{
	(void)arg;
	log_push(100u);

	if (g_rerun_fired == 0u) {
		g_rerun_fired = 1u;
		MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_peer_h));
		MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_self_h));
		MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_urgent_h));
	}
}

/* 链式触发: A(最低) 里提交 B(最高), B 里再提交 C(中) */
void chain_a_cb(void *arg) noexcept
{
	(void)arg;
	log_push(1u);
	MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_chain_b_h));
}

void chain_b_cb(void *arg) noexcept
{
	(void)arg;
	log_push(2u);
	MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_chain_c_h));
}

/* 首跑回调里连续提交自己 4 次, 后 3 次应被 RERUN 合并, 只补跑一次 */
void storm_cb(void *arg) noexcept
{
	(void)arg;
	log_push(9u);

	if (g_storm_count == 0u) {
		g_storm_count = 1u;
		for (std::uint32_t i = 0u; i < 4u; ++i)
			MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_storm_h));
	}
}

void bh_delay_ms(std::uint32_t ms) noexcept
{
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
	(void)ms;
	MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));
#elif defined(CONFIG_OS_FREERTOS)
	vTaskDelay(pdMS_TO_TICKS(ms));
#elif defined(CONFIG_OS_RTTHREAD)
	(void)rt_thread_mdelay(static_cast<rt_int32_t>(ms));
#elif defined(CONFIG_OS_MINI_OS)
	(void)mini_os_thread_delay_ms(ms);
#else
	(void)ms;
#endif
}

/* 等到 worker 把队列排空: 裸机推进调度器, RTOS 轮询计数 */
void bh_wait_for(std::uint32_t expect) noexcept
{
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
	for (std::uint32_t i = 0u; (i < kBarePolls) && (g_log_len < expect); ++i)
		x_scheduler_poll();
#else
	for (std::uint32_t waited = 0u; (g_log_len < expect) && (waited < kWaitMs);
	     waited += kPollMs)
		bh_delay_ms(kPollMs);
#endif
}

bool bh_log_is_fifo_from(std::uint32_t base) noexcept
{
	for (std::uint32_t i = 0u; (i < kManyNodes) && (i < g_log_len); ++i) {
		if (g_log[i] != base + i)
			return false;
	}
	return true;
}
} // namespace

namespace test
{
class RuntimeBottomHalfCase final : public TestCase
{
      public:
	// clang-format off
	std::uint8_t id() const noexcept override { return 17u; }
	const char *tag() const noexcept override { return "bottom-half"; }
	const char *title() const noexcept override { return "Bottom Half (unbounded FIFO / CLZ / rerun)"; }
	CaseGroup group() const noexcept override { return CaseGroup::Runtime; }
	// clang-format on

	void run() override
	{
		reject_invalid();
		many_same_prio();
		all_levels();
		clamp_prio();
		rerun_and_preempt();
		mixed_priority_burst();
		chain_trigger();
		rerun_storm();
		poll_no_duplicate();
	}

      private:
	void reject_invalid()
	{
		check("bh17: null handle rejected",
		      interrupt_bottom_half_submit(nullptr) == MINI_ERR_INVAL);
		check("bh17: unbound handle rejected",
		      interrupt_bottom_half_submit(&g_reject.tok) == MINI_ERR_INVAL);
		check("bh17: bind null node returns NULL",
		      interrupt_bottom_half_bind(nullptr, record_cb, nullptr, 0u) == nullptr);
		check("bh17: bind null fn returns NULL",
		      interrupt_bottom_half_bind(&g_reject, nullptr, nullptr, 0u) == nullptr);
	}

	/* 40 个节点压在同一优先级: 超出任何级数, 仍须严格 FIFO 且重复提交只执行一次 */
	void many_same_prio()
	{
		g_log_len = 0u;

		bool bind_ok   = true;
		bool submit_ok = true;

		auto run_batch = [&](bool duplicate) {
			for (std::uint32_t i = 0u; i < kManyNodes; ++i) {
				bottom_half_node_t  *node = bh_node_at(g_many, i);
				bottom_half_handle_t h	  = interrupt_bottom_half_bind(
					node, record_cb,
					reinterpret_cast<void *>(
						static_cast<std::uintptr_t>(1000u + i)),
					0u);

				if (h == nullptr) {
					bind_ok = false;
					return;
				}
				if (interrupt_bottom_half_submit(h) != MINI_OK) {
					submit_ok = false;
					return;
				}
				/* 攒批模型下再提一次, 验证队列内去重; 立即消费模型下已回到 IDLE,
				 * 不提 */
				if (duplicate && interrupt_bottom_half_submit(h) != MINI_OK) {
					submit_ok = false;
					return;
				}
			}
		};

		{
			/* 关中断攒批, 模拟 ISR 连续提交 */
			BhBatchGuard guard;
			run_batch(true);
		}

		check("bh17: bind 40 nodes", bind_ok);
		check("bh17: submit 40 nodes", submit_ok);

		bh_wait_for(kManyNodes);

		check_eq("bh17: all 40 ran exactly once", g_log_len, kManyNodes);
		check("bh17: 40 same-prio strictly FIFO", bh_log_is_fifo_from(1000u));
	}

	/* 遍历全部优先级级数, 每级 2 个节点: 高优先跑, 同级保序 */
	void all_levels()
	{
		g_log_len = 0u;

		bool all_submitted = true;
		{
			BhBatchGuard guard;

			for (std::uint32_t p = 0u; p < BOTTOM_HALF_PRIO_LEVELS; ++p) {
				bottom_half_handle_t ha = interrupt_bottom_half_bind(
					bh_node_at(g_lvl_a, p), record_cb,
					reinterpret_cast<void *>(
						static_cast<std::uintptr_t>(p * 10u + 1u)),
					static_cast<std::uint8_t>(p));
				bottom_half_handle_t hb = interrupt_bottom_half_bind(
					bh_node_at(g_lvl_b, p), record_cb,
					reinterpret_cast<void *>(
						static_cast<std::uintptr_t>(p * 10u + 2u)),
					static_cast<std::uint8_t>(p));

				if (ha == nullptr || hb == nullptr ||
				    interrupt_bottom_half_submit(ha) != MINI_OK ||
				    interrupt_bottom_half_submit(hb) != MINI_OK) {
					all_submitted = false;
					break;
				}
			}
		}

		check("bh17: bind+submit every prio level", all_submitted);

		const std::uint32_t expect = BOTTOM_HALF_PRIO_LEVELS * 2u;
		bh_wait_for(expect);
		check_eq("bh17: all levels total", g_log_len, expect);

		bool order_ok = true;
		for (std::uint32_t i = 0u; i < BOTTOM_HALF_PRIO_LEVELS; ++i) {
			/* 攒批后按 CLZ 从最高级往下跑 */
			const std::uint32_t p = BOTTOM_HALF_PRIO_LEVELS - 1u - i;
			if ((i * 2u + 1u) >= g_log_len || (i * 2u) >= g_log_len) {
				order_ok = false;
				break;
			}
			if (g_log[i * 2u] != p * 10u + 1u || g_log[i * 2u + 1u] != p * 10u + 2u)
				order_ok = false;
		}

		check("bh17: CLZ descends + same-level FIFO", order_ok);
	}

	/* prio 超过 LEVELS-1 必须钳到最高级, 且与合法最高级同队 FIFO */
	void clamp_prio()
	{
		g_log_len = 0u;

		bottom_half_handle_t legal = interrupt_bottom_half_bind(
			&g_reject, record_cb,
			reinterpret_cast<void *>(static_cast<std::uintptr_t>(7u)),
			static_cast<std::uint8_t>(BOTTOM_HALF_PRIO_HIGHEST));
		g_clamp_h = interrupt_bottom_half_bind(
			&g_clamp, record_cb,
			reinterpret_cast<void *>(static_cast<std::uintptr_t>(8u)),
			static_cast<std::uint8_t>(200u)); /* 远超上限 */

		check("bh17: clamp handle valid", legal != nullptr && g_clamp_h != nullptr);
		if (legal != nullptr && g_clamp_h != nullptr) {
			BhBatchGuard guard;
			MINI_IGNORE_RESULT(interrupt_bottom_half_submit(legal));
			MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_clamp_h));
		}

		bh_wait_for(2u);
		check_eq("bh17: clamped node ran", g_log_len, 2u);
		bool pair = false;
		if (g_log_len >= 2u)
			pair = (g_log[0] == 7u && g_log[1] == 8u);
		check("bh17: clamped = highest prio, FIFO with peer", pair);
	}

	/* 回调内再次提交自身 (RERUN) + 同级 peer + 最高优插队 */
	void rerun_and_preempt()
	{
		g_log_len     = 0u;
		g_rerun_fired = 0u;

		g_self_h = interrupt_bottom_half_bind(&g_self, rerun_cb, nullptr, 2u);
		g_peer_h = interrupt_bottom_half_bind(
			&g_peer, record_cb,
			reinterpret_cast<void *>(static_cast<std::uintptr_t>(202u)), 2u);
		g_urgent_h = interrupt_bottom_half_bind(
			&g_urgent, record_cb,
			reinterpret_cast<void *>(static_cast<std::uintptr_t>(999u)),
			static_cast<std::uint8_t>(BOTTOM_HALF_PRIO_HIGHEST));

		check("bh17: rerun handles valid",
		      g_self_h != nullptr && g_peer_h != nullptr && g_urgent_h != nullptr);

		MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_self_h));
		bh_wait_for(4u);

		check_eq("bh17: rerun total 4 runs", g_log_len, 4u);
		if (g_log_len >= 4u) {
			check_eq("bh17: self first run", g_log[0], 100u);
			check_eq("bh17: urgent preempted", g_log[1], 999u);
			check_eq("bh17: same-prio peer before rerun", g_log[2], 202u);
			check_eq("bh17: self rerun last", g_log[3], 100u);
		}
	}

	/* 4 级 × 8 个交错提交: 全局严格降序, 同级按提交顺序 FIFO */
	void mixed_priority_burst()
	{
		g_log_len = 0u;

		bool ok = true;
		{
			BhBatchGuard guard;

			for (std::uint32_t round = 0u; (round < kMixedPerLvl) && ok; ++round) {
				for (std::uint32_t p = 0u; p < kMixedLevels; ++p) {
					bottom_half_node_t *node = bh_node_at(&g_mixed[p][0], round);
					bottom_half_handle_t h	 = interrupt_bottom_half_bind(
						node, record_cb,
						reinterpret_cast<void *>(static_cast<std::uintptr_t>(
							p * 100u + round)),
						static_cast<std::uint8_t>(p));

					if ((h == nullptr) ||
					    (interrupt_bottom_half_submit(h) != MINI_OK)) {
						ok = false;
						break;
					}
				}
			}
		}

		check("bh17: mixed bind+submit", ok);

		const std::uint32_t expect = kMixedLevels * kMixedPerLvl;
		bh_wait_for(expect);
		check_eq("bh17: mixed total", g_log_len, expect);

		bool		 order = true;
		std::uint32_t idx   = 0u;

		for (std::uint32_t i = 0u; (i < kMixedLevels) && order; ++i) {
			const std::uint32_t p = kMixedLevels - 1u - i;

			for (std::uint32_t r = 0u; r < kMixedPerLvl; ++r, ++idx) {
				if ((idx >= g_log_len) || (g_log[idx] != p * 100u + r)) {
					order = false;
					break;
				}
			}
		}
		check("bh17: mixed desc + per-level FIFO", order);
	}

	/* 链式: A(最低) 提交 B(最高), B 提交 C(中), 预期严格 A -> B -> C */
	void chain_trigger()
	{
		g_log_len   = 0u;
		g_chain_a_h = interrupt_bottom_half_bind(&g_chain_a, chain_a_cb, nullptr, 0u);
		g_chain_b_h = interrupt_bottom_half_bind(
			&g_chain_b, chain_b_cb, nullptr,
			static_cast<std::uint8_t>(BOTTOM_HALF_PRIO_HIGHEST));
		g_chain_c_h = interrupt_bottom_half_bind(
			&g_chain_c, record_cb,
			reinterpret_cast<void *>(static_cast<std::uintptr_t>(3u)), 1u);

		check("bh17: chain handles",
		      (g_chain_a_h != nullptr) && (g_chain_b_h != nullptr) &&
			  (g_chain_c_h != nullptr));
		if ((g_chain_a_h == nullptr) || (g_chain_b_h == nullptr) || (g_chain_c_h == nullptr))
			return;

		MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_chain_a_h));
		bh_wait_for(3u);

		check_eq("bh17: chain total", g_log_len, 3u);
		bool seq = false;
		if (g_log_len >= 3u)
			seq = (g_log[0] == 1u) && (g_log[1] == 2u) && (g_log[2] == 3u);
		check("bh17: chain A -> B -> C", seq);
	}

	/* 回调内连提自己 4 次: RERUN 合并, 只补跑一次 */
	void rerun_storm()
	{
		g_log_len     = 0u;
		g_storm_count = 0u;
		g_storm_h     = interrupt_bottom_half_bind(&g_storm, storm_cb, nullptr, 5u);

		check("bh17: storm handle", g_storm_h != nullptr);
		if (g_storm_h == nullptr)
			return;

		MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_storm_h));
		bh_wait_for(2u);

		check_eq("bh17: rerun storm coalesced to 2", g_log_len, 2u);
	}

	/* submit 后连续手动 poll: 与 worker 协同, 节点只执行一次 */
	void poll_no_duplicate()
	{
		g_log_len = 0u;

		bottom_half_handle_t h = interrupt_bottom_half_bind(
			bh_node_at(g_many, 0u), record_cb,
			reinterpret_cast<void *>(static_cast<std::uintptr_t>(55u)), 0u);

		check("bh17: poll handle", h != nullptr);
		if (h == nullptr)
			return;

		MINI_IGNORE_RESULT(interrupt_bottom_half_submit(h));
		interrupt_bottom_half_poll();
		interrupt_bottom_half_poll();

		bh_wait_for(1u);
		check_eq("bh17: poll executes once", g_log_len, 1u);
	}
};

TestCase &runtime_bottom_half_case() noexcept
{
	static RuntimeBottomHalfCase s_case;
	return s_case;
}
} // namespace test

#else /* 未启用 BOTTOM_HALF, 或裸机且无 xtask: 本阶段无可用 worker */

namespace test
{
class RuntimeBottomHalfCase final : public TestCase
{
      public:
	// clang-format off
	std::uint8_t id() const noexcept override { return 17u; }
	const char *tag() const noexcept override { return "bottom-half"; }
	const char *title() const noexcept override { return "Bottom Half (unbounded FIFO / CLZ / rerun)"; }
	CaseGroup group() const noexcept override { return CaseGroup::Runtime; }
	// clang-format on

	void run() override
	{
		check("bh17: bottom half disabled in this config, skipped", true);
	}
};

TestCase &runtime_bottom_half_case() noexcept
{
	static RuntimeBottomHalfCase s_case;
	return s_case;
}
} // namespace test

#endif
