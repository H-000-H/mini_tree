/**
 * @file work_queue_stress.cc
 * @brief bh/work_queue 本机强压：优先级桶 + CAS 状态机 + 去重/补跑
 * @note  以 bare + 无 xtask 方式编译真实 bh/work_queue.c：
 *        init/bind/submit/poll 全逻辑可测，start() 预期 NOTSUPP。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "work_queue.h"
#include "check.hh"

#include <atomic>
#include <cstring>
#include <thread>
#include <vector>

using hosttest::check;
using hosttest::check_val;

namespace
{
struct cb_ctx {
	int		 id;
	std::atomic<int> count;
};

std::vector<int> g_order;

void cb_record(void* arg)
{
	cb_ctx* c = static_cast<cb_ctx*>(arg);

	g_order.push_back(c->id);
	c->count.fetch_add(1);
}

void test_bind_basic()
{
	bh_work_queue_node_t node;
	cb_ctx		     ctx{ 1, 0 };

	check("inited by constructor", bh_work_queue_inited());
	check("bind(NULL node)", bh_work_queue_bind(nullptr, cb_record, &ctx, 0) == nullptr);
	check("bind(NULL fn)", bh_work_queue_bind(&node, nullptr, &ctx, 0) == nullptr);

	bh_work_queue_handle_t h = bh_work_queue_bind_default(&node, cb_record, &ctx);
	check("bind default ok", h != nullptr);
	check_val("submit(NULL)", bh_work_queue_submit(nullptr), MINI_ERR_INVAL);
	check_val("start under bare is NOTSUPP", bh_work_queue_start(), MINI_ERR_NOTSUPP);

	check_val("submit once", bh_work_queue_submit(h), MINI_OK);
	check_val("submit twice dedup", bh_work_queue_submit(h), MINI_OK);
	bh_work_queue_poll();
	check_val("executed once after dedup", ctx.count.load(), 1);
	bh_work_queue_poll();
	check_val("no rerun without submit", ctx.count.load(), 1);

	check_val("resubmit ok", bh_work_queue_submit(h), MINI_OK);
	bh_work_queue_poll();
	check_val("executed again", ctx.count.load(), 2);

	check_val("inited query", bh_work_queue_inited() ? 1 : 0, 1);
}

void test_priority_fifo()
{
	bh_work_queue_node_t n00, n01, n02, n10, n11, n7;
	cb_ctx c00{ 0, 0 }, c01{ 1, 0 }, c02{ 2, 0 }, c10{ 10, 0 }, c11{ 11, 0 }, c7{ 7, 0 };
	bh_work_queue_handle_t h00 = bh_work_queue_bind(&n00, cb_record, &c00, 0);
	bh_work_queue_handle_t h01 = bh_work_queue_bind(&n01, cb_record, &c01, 0);
	bh_work_queue_handle_t h02 = bh_work_queue_bind(&n02, cb_record, &c02, 0);
	bh_work_queue_handle_t h10 = bh_work_queue_bind(&n10, cb_record, &c10, 5);
	bh_work_queue_handle_t h11 = bh_work_queue_bind(&n11, cb_record, &c11, 5);
	bh_work_queue_handle_t h7	= bh_work_queue_bind(&n7, cb_record, &c7, 7);

	g_order.clear();
	check_val("submit n00", bh_work_queue_submit(h00), MINI_OK);
	check_val("submit n10", bh_work_queue_submit(h10), MINI_OK);
	check_val("submit n01", bh_work_queue_submit(h01), MINI_OK);
	check_val("submit n7", bh_work_queue_submit(h7), MINI_OK);
	check_val("submit n02", bh_work_queue_submit(h02), MINI_OK);
	check_val("submit n11", bh_work_queue_submit(h11), MINI_OK);

	bh_work_queue_poll();
	check("priority drain count", g_order.size() == 6);
	if (g_order.size() == 6) {
		check("highest priority first", g_order[0] == 7);
		check("priority 5 FIFO", g_order[1] == 10 && g_order[2] == 11);
		check("priority 0 FIFO", g_order[3] == 0 && g_order[4] == 1 && g_order[5] == 2);
	}
}

bh_work_queue_handle_t g_self;
std::atomic<int>	g_rerun_count{ 0 };

void cb_rerun(void* arg)
{
	(void)arg;
	if (g_rerun_count.fetch_add(1) == 0)
		check_val("submit self while executing", bh_work_queue_submit(g_self), MINI_OK);
}

void test_rerun()
{
	bh_work_queue_node_t node;

	g_rerun_count.store(0);
	g_self = bh_work_queue_bind_default(&node, cb_rerun, nullptr);
	check("rerun bind", g_self != nullptr);
	check_val("rerun submit", bh_work_queue_submit(g_self), MINI_OK);
	bh_work_queue_poll();
	check_val("rerun executed twice", g_rerun_count.load(), 2);
	bh_work_queue_poll();
	check_val("rerun stops after second", g_rerun_count.load(), 2);
}

void test_priority_clamp()
{
	bh_work_queue_node_t lo, hi;
	cb_ctx		     clo{ 0, 0 }, chi{ 1, 0 };
	bh_work_queue_handle_t hlo = bh_work_queue_bind(&lo, cb_record, &clo, 0);
	bh_work_queue_handle_t hhi = bh_work_queue_bind(&hi, cb_record, &chi, 255);

	check_val("low prio", lo.prio, 0);
	check_val("high prio clamped", hi.prio, (long long)BH_WORK_QUEUE_PRIO_HIGHEST);

	g_order.clear();
	check_val("clamp submit lo", bh_work_queue_submit(hlo), MINI_OK);
	check_val("clamp submit hi", bh_work_queue_submit(hhi), MINI_OK);
	bh_work_queue_poll();
	check("clamped highest runs first", g_order.size() == 2 && g_order[0] == 1 &&
						 g_order[1] == 0);
}

void test_concurrent_mpsc()
{
	constexpr int		     kWorkers = 8;
	constexpr int		     kSubmits = 50000;
	bh_work_queue_node_t	     nodes[kWorkers];
	cb_ctx			     ctxs[kWorkers];
	bh_work_queue_handle_t	     handles[kWorkers];
	std::atomic<bool>	     done{ false };
	std::vector<std::thread>     producers;
	std::thread		     consumer;

	for (int i = 0; i < kWorkers; ++i) {
		ctxs[i].id = i;
		ctxs[i].count.store(0);
		handles[i] = bh_work_queue_bind(&nodes[i], cb_record, &ctxs[i], (uint8_t)(i % 3));
		if (handles[i] == nullptr)
			check("mpsc bind", false);
	}

	consumer = std::thread([&] {
		while (!done.load(std::memory_order_relaxed))
			bh_work_queue_poll();
		bh_work_queue_poll();
		bh_work_queue_poll();
	});

	for (int i = 0; i < kWorkers; ++i) {
		producers.emplace_back([&, i] {
			for (int k = 0; k < kSubmits; ++k) {
				if (bh_work_queue_submit(handles[i]) != MINI_OK)
					std::_Exit(4);
			}
		});
	}

	for (auto& t : producers)
		t.join();
	done.store(true);
	consumer.join();

	int ran = 0;
	for (int i = 0; i < kWorkers; ++i)
		if (ctxs[i].count.load() > 0)
			++ran;
	check_val("mpsc every node eventually ran", ran, kWorkers);
	check("mpsc exercised concurrency", g_order.size() >= (size_t)kWorkers);
}
} // namespace

int run_work_queue_tests()
{
	std::printf("== bh/work_queue host stress ==\n");
	test_bind_basic();
	test_priority_fifo();
	test_rerun();
	test_priority_clamp();
	test_concurrent_mpsc();
	return 0;
}
