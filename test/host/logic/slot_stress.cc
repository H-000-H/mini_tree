/**
 * @file slot_stress.cc
 * @brief core/mini_slot 本机强压：定长槽位分配器生命周期
 * @note  编译真实 core/src/mini_slot.c。host 上 mini_critical 是空实现，
 *        因此多线程压测用外部 mutex 模拟“临界区”，重点压分配/释放逻辑。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "mini_slot.h"
#include "check.hh"

#include <atomic>
#include <cstring>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

using hosttest::check;
using hosttest::check_val;

namespace
{
constexpr int kSlots = 64;

void test_api_boundaries()
{
	volatile std::uint8_t bitmap[kSlots];
	mini_slot_t	      pool;

	std::memset((void*)bitmap, 0xA5, sizeof(bitmap));
	std::memset(&pool, 0, sizeof(pool));

	check_val("init(NULL pool)", mini_slot_init(nullptr, bitmap, kSlots), MINI_ERR_INVAL);
	check_val("init(NULL bitmap)", mini_slot_init(&pool, nullptr, kSlots), MINI_ERR_INVAL);
	check_val("init(count 0)", mini_slot_init(&pool, bitmap, 0), MINI_ERR_INVAL);

	check_val("init ok", mini_slot_init(&pool, bitmap, kSlots), MINI_OK);
	for (int i = 0; i < kSlots; ++i)
		if (bitmap[i] != 0)
			check("init clears bitmap", false);
	check("init clears bitmap", true);

	check("is_used(-1) false", !mini_slot_is_used(&pool, -1));
	check("is_used(count) false", !mini_slot_is_used(&pool, kSlots));
	check("is_used(NULL) false", !mini_slot_is_used(nullptr, 0));
	check_val("release(-1)", mini_slot_release(&pool, -1), MINI_ERR_INVAL);
	check_val("release(count)", mini_slot_release(&pool, kSlots), MINI_ERR_INVAL);
	check_val("release(NULL)", mini_slot_release(nullptr, 0), MINI_ERR_INVAL);
}

void test_exhaust_and_reuse()
{
	volatile std::uint8_t bitmap[kSlots];
	mini_slot_t	      pool;
	bool		      seen[kSlots] = {};

	check_val("pool init", mini_slot_init(&pool, bitmap, kSlots), MINI_OK);

	for (int i = 0; i < kSlots; ++i) {
		int slot = mini_slot_claim(&pool);
		if (slot < 0 || slot >= kSlots || seen[slot]) {
			check("claim unique in range", false);
			return;
		}
		seen[slot] = true;
		if (slot != i)
			check("claim first-fit order", false);
	}
	check("claim all unique", true);
	check_val("claim when full", mini_slot_claim(&pool), -1);

	check_val("release middle", mini_slot_release(&pool, 17), MINI_OK);
	check("is_used after release", !mini_slot_is_used(&pool, 17));
	check_val("reclaim first free", mini_slot_claim(&pool), 17);

	check_val("release all", mini_slot_release(&pool, 17), MINI_OK);
	for (int i = 0; i < kSlots; ++i)
		if (mini_slot_release(&pool, i) != MINI_OK)
			check("release all ok", false);
	check("release all ok", true);
	check_val("double release ok (idempotent)", mini_slot_release(&pool, 5), MINI_OK);

	check_val("re-init resets", mini_slot_init(&pool, bitmap, kSlots), MINI_OK);
	for (int i = 0; i < kSlots; ++i)
		if (bitmap[i] != 0)
			check("re-init clears", false);
	check("re-init clears", true);
}

void test_random_lifecycle()
{
	volatile std::uint8_t bitmap[kSlots];
	mini_slot_t	      pool;
	bool		      shadow[kSlots] = {};
	std::mt19937	      rng(0xC0FFEEu);

	check_val("random init", mini_slot_init(&pool, bitmap, kSlots), MINI_OK);

	for (int step = 0; step < 200000; ++step) {
		bool all_used = true;
		for (int i = 0; i < kSlots; ++i)
			if (!shadow[i]) {
				all_used = false;
				break;
			}

		if (!all_used && (rng() & 1u)) {
			int expect = -1;
			for (int i = 0; i < kSlots; ++i)
				if (!shadow[i]) {
					expect = i;
					break;
				}
			int got = mini_slot_claim(&pool);
			if (got != expect) {
				check("random claim first-fit", false);
				return;
			}
			shadow[got] = true;
		} else {
			int idx = (int)(rng() % (unsigned)kSlots);
			if (mini_slot_release(&pool, idx) != MINI_OK) {
				check("random release ok", false);
				return;
			}
			shadow[idx] = false;
		}
	}

	for (int i = 0; i < kSlots; ++i) {
		const bool raw_bit =
			((bitmap[i >> 3] >> (i & 7)) & 1u) != 0u;
		if (mini_slot_is_used(&pool, i) != shadow[i] || raw_bit != shadow[i]) {
			check("random shadow consistency", false);
			return;
		}
	}
	check("random 200k ops consistent", true);
}

void test_concurrent_lifecycle()
{
	volatile std::uint8_t bitmap[kSlots];
	mini_slot_t	      pool;
	std::mutex	      mtx;
	std::atomic<int>      errors{ 0 };
	std::vector<int>      owner(kSlots, 0);
	std::vector<std::thread> threads;

	check_val("concurrent init", mini_slot_init(&pool, bitmap, kSlots), MINI_OK);

	for (int t = 0; t < 8; ++t) {
		threads.emplace_back([&] {
			for (int iter = 0; iter < 100000; ++iter) {
				int slot;

				mtx.lock(); /* host 上 mini_critical 为空，用外部锁模拟临界区 */
				slot = mini_slot_claim(&pool);
				if (slot >= 0) {
					if (slot >= kSlots || owner[(size_t)slot] != 0)
						errors.fetch_add(1);
					else
						owner[(size_t)slot] = 1;
				}
				mtx.unlock();

				if (slot < 0)
					continue;

				mtx.lock();
				if (mini_slot_release(&pool, slot) != MINI_OK)
					errors.fetch_add(1);
				owner[(size_t)slot] = 0;
				mtx.unlock();
			}
		});
	}

	for (auto& th : threads)
		th.join();

	check_val("concurrent no duplicate/release error", errors.load(), 0);

	/* 恢复一致性：所有槽位应可再次全部申请到 */
	int n = 0;
	for (int i = 0; i < kSlots; ++i)
		if (mini_slot_claim(&pool) >= 0)
			++n;
	check_val("concurrent final all free", n, kSlots);
}
} // namespace

int run_slot_tests()
{
	std::printf("== core/mini_slot host stress ==\n");
	test_api_boundaries();
	test_exhaust_and_reuse();
	test_random_lifecycle();
	test_concurrent_lifecycle();
	return 0;
}
