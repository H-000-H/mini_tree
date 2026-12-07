/**
 * @file lifecycle_stress.cc
 * @brief dev_lifecycle 本机（Linux host）强压测试
 * @note  直接编译真实的 board/src/dev_lifecycle.c，在本机多线程狂打
 *        引用计数 / teardown 排空 / 超时重试 / 并发 open-io-close。
 *        不进入固件测试套件，不依赖 Renode / QEMU。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "dev_lifecycle.h"
#include "mini_backend.h"

#include "check.hh"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <thread>
#include <vector>

using hosttest::check;
using hosttest::check_val;

namespace
{
int raw(const MINI_ATOMIC_INT* field)
{
	return MINI_ATOMIC_LOAD(field, MINI_RELAXED);
}

/* -------------------------------------------------------------------------- */
/* 1. 空指针与未初始化状态                                                     */
/* -------------------------------------------------------------------------- */
void test_null_and_uninit()
{
	struct dev_lifecycle lc;

	std::memset(&lc, 0, sizeof(lc));
	dev_lc_reset(&lc);

	check("state(NULL) -> UNINITIALIZED", dev_lc_state(nullptr) == DEV_LC_UNINITIALIZED);
	check_val("opens(NULL) -> 0", dev_lc_opens(nullptr), 0);
	check_val("io_count(NULL) -> 0", dev_lc_io_active_count(nullptr), 0);
	check_val("open_begin(NULL) -> INVAL", dev_lc_open_begin(nullptr), MINI_ERR_INVAL);
	check_val("close_begin(NULL) -> INVAL", dev_lc_close_begin(nullptr), MINI_ERR_INVAL);
	check_val("io_begin(NULL) -> INVAL", dev_lc_io_begin(nullptr), MINI_ERR_INVAL);
	check_val("drain(NULL) -> INVAL", dev_lc_remove_drain(nullptr, 0), MINI_ERR_INVAL);

	dev_lc_init(nullptr);
	dev_lc_reset(nullptr);
	dev_lc_open_end(nullptr);
	dev_lc_close_end(nullptr);
	dev_lc_open_abort(nullptr);
	dev_lc_io_end(nullptr);
	dev_lc_remove_start(nullptr);
	dev_lc_remove_finish(nullptr);
	check("NULL APIs do not crash", true);

	check("reset -> UNINITIALIZED", dev_lc_state(&lc) == DEV_LC_UNINITIALIZED);
	check_val("uninit opens -> 0", dev_lc_opens(&lc), 0);
	check_val("uninit io -> 0", dev_lc_io_active_count(&lc), 0);
	check_val("uninit open_begin -> NODEV", dev_lc_open_begin(&lc), MINI_ERR_NODEV);
	check_val("uninit io_begin -> NODEV", dev_lc_io_begin(&lc), MINI_ERR_NODEV);
	check_val("uninit close_begin -> IO", dev_lc_close_begin(&lc), MINI_ERR_IO);
	check_val("uninit drain -> BUSY", dev_lc_remove_drain(&lc, 0), MINI_ERR_BUSY);
}

/* -------------------------------------------------------------------------- */
/* 2. 顺序引用计数 / 状态门控                                                  */
/* -------------------------------------------------------------------------- */
void test_sequential_refcount()
{
	struct dev_lifecycle lc;

	dev_lc_init(&lc);
	check("init -> LIVE", dev_lc_state(&lc) == DEV_LC_LIVE);

	check_val("first open -> 1", dev_lc_open_begin(&lc), 1);
	check_val("second open -> 0", dev_lc_open_begin(&lc), 0);
	check_val("opens == 2", dev_lc_opens(&lc), 2);
	dev_lc_open_end(&lc);

	check_val("non-last close -> 0", dev_lc_close_begin(&lc), 0);
	check_val("opens == 1", dev_lc_opens(&lc), 1);
	check_val("last close -> 1", dev_lc_close_begin(&lc), 1);
	check_val("opens == 0", dev_lc_opens(&lc), 0);
	check_val("extra close -> IO", dev_lc_close_begin(&lc), MINI_ERR_IO);
	dev_lc_close_end(&lc);

	check_val("open for abort", dev_lc_open_begin(&lc), 1);
	dev_lc_open_abort(&lc);
	check_val("opens == 0 after abort", dev_lc_opens(&lc), 0);

	check_val("io_begin #1", dev_lc_io_begin(&lc), MINI_OK);
	check_val("io_begin #2", dev_lc_io_begin(&lc), MINI_OK);
	check_val("io == 2", dev_lc_io_active_count(&lc), 2);
	dev_lc_io_end(&lc);
	dev_lc_io_end(&lc);
	check_val("io == 0", dev_lc_io_active_count(&lc), 0);

	dev_lc_remove_start(&lc);
	check("remove_start -> REMOVING", dev_lc_state(&lc) == DEV_LC_REMOVING);
	check_val("open after remove_start -> NODEV", dev_lc_open_begin(&lc), MINI_ERR_NODEV);
	check_val("io after remove_start -> NODEV", dev_lc_io_begin(&lc), MINI_ERR_NODEV);

	check_val("drain when empty -> OK", dev_lc_remove_drain(&lc, 100), MINI_OK);
	check_val("opens locked == -1", raw(&lc.opens), -1);
	check_val("io locked == -1", raw(&lc.io_active), -1);
	check_val("open after drain -> NODEV", dev_lc_open_begin(&lc), MINI_ERR_NODEV);
	check_val("io after drain -> NODEV", dev_lc_io_begin(&lc), MINI_ERR_NODEV);

	dev_lc_remove_finish(&lc);
	check("finish -> UNINITIALIZED", dev_lc_state(&lc) == DEV_LC_UNINITIALIZED);
	check_val("finish opens == 0", dev_lc_opens(&lc), 0);
	check_val("finish io == 0", dev_lc_io_active_count(&lc), 0);

	dev_lc_init(&lc);
	check_val("re-init open -> 1", dev_lc_open_begin(&lc), 1);
	check_val("re-init close -> 1", dev_lc_close_begin(&lc), 1);
}

/* -------------------------------------------------------------------------- */
/* 3. 排空超时：持 open 超时后必须可重试                                      */
/* -------------------------------------------------------------------------- */
void test_drain_timeout_with_open()
{
	struct dev_lifecycle lc;

	dev_lc_init(&lc);
	check_val("hold open", dev_lc_open_begin(&lc), 1);
	dev_lc_remove_start(&lc);

	check_val("drain held-open -> TIMEOUT", dev_lc_remove_drain(&lc, 20), MINI_ERR_TIMEOUT);
	check_val("opens untouched by timeout", dev_lc_opens(&lc), 1);
	check_val("close after timeout -> 1", dev_lc_close_begin(&lc), 1);
	check_val("drain retry after close -> OK", dev_lc_remove_drain(&lc, 100), MINI_OK);
	check_val("opens locked", raw(&lc.opens), -1);

	dev_lc_remove_finish(&lc);
}

/* -------------------------------------------------------------------------- */
/* 4. 排空超时：持 io 超时后必须可重试（不能永久卡死）                         */
/* -------------------------------------------------------------------------- */
void test_drain_timeout_with_io_retry()
{
	struct dev_lifecycle lc;
	std::future<int>  fut;

	dev_lc_init(&lc);
	check_val("hold io", dev_lc_io_begin(&lc), MINI_OK);
	dev_lc_remove_start(&lc);

	check_val("drain held-io -> TIMEOUT", dev_lc_remove_drain(&lc, 20), MINI_ERR_TIMEOUT);
	check_val("opens already locked", raw(&lc.opens), -1);
	dev_lc_io_end(&lc);
	check_val("io released == 0", dev_lc_io_active_count(&lc), 0);

	fut = std::async(std::launch::async,
			 [&lc] { return (int)dev_lc_remove_drain(&lc, MINI_WAIT_FOREVER); });

	if (fut.wait_for(std::chrono::milliseconds(500)) != std::future_status::ready) {
		std::printf("[FAIL] drain retry after io timeout hangs forever\n");
		++hosttest::fail();
		/* 后台线程仍在自旋，直接结束进程，避免测试卡住 */
		std::fflush(stdout);
		std::_Exit(1);
	}

	check_val("drain retry after io release -> OK", fut.get(), MINI_OK);
	check_val("io locked", raw(&lc.io_active), -1);
	dev_lc_remove_finish(&lc);
}

/* -------------------------------------------------------------------------- */
/* 5. 并发强压：多线程 open/close/io，中途 remove_start + drain                */
/* -------------------------------------------------------------------------- */
struct WorkerCtx {
	struct dev_lifecycle*     lc;
	std::atomic<bool>         stop;
	std::atomic<unsigned long> open_ok;
	std::atomic<unsigned long> close_err;
	std::atomic<unsigned long> io_ok;
};

void opener_worker(WorkerCtx* ctx)
{
	while (!ctx->stop.load(std::memory_order_relaxed)) {
		int ret = dev_lc_open_begin(ctx->lc);

		if (ret < 0)
			continue;

		ctx->open_ok.fetch_add(1, std::memory_order_relaxed);
		dev_lc_open_end(ctx->lc);

		if (dev_lc_io_begin(ctx->lc) == MINI_OK)
			dev_lc_io_end(ctx->lc);

		if (dev_lc_close_begin(ctx->lc) < 0)
			ctx->close_err.fetch_add(1, std::memory_order_relaxed);
		dev_lc_close_end(ctx->lc);
	}
}

void io_worker(WorkerCtx* ctx)
{
	while (!ctx->stop.load(std::memory_order_relaxed)) {
		if (dev_lc_io_begin(ctx->lc) == MINI_OK) {
			ctx->io_ok.fetch_add(1, std::memory_order_relaxed);
			dev_lc_io_end(ctx->lc);
		}
	}
}

void test_concurrent()
{
	constexpr int kRounds  = 100;
	constexpr int kOpeners = 8;
	constexpr int kIoers   = 8;
	unsigned long bad_normal  = 0;
	unsigned long bad_drain   = 0;
	unsigned long close_errs  = 0;
	unsigned long total_opens = 0;
	unsigned long total_ios   = 0;

	for (int round = 0; round < kRounds; ++round) {
		struct dev_lifecycle lc;
		WorkerCtx ctx{ &lc, false, 0, 0, 0 };
		std::vector<std::thread> th;

		dev_lc_init(&lc);
		for (int i = 0; i < kOpeners; ++i)
			th.emplace_back(opener_worker, &ctx);
		for (int i = 0; i < kIoers; ++i)
			th.emplace_back(io_worker, &ctx);

		std::this_thread::sleep_for(std::chrono::microseconds(300));
		ctx.stop.store(true, std::memory_order_relaxed);
		for (std::thread& t : th)
			t.join();

		if (dev_lc_opens(&lc) != 0 || dev_lc_io_active_count(&lc) != 0 ||
		    dev_lc_state(&lc) != DEV_LC_LIVE)
			++bad_normal;
		close_errs += ctx.close_err.load();
		total_opens += ctx.open_ok.load();
		total_ios += ctx.io_ok.load();
	}

	for (int round = 0; round < kRounds; ++round) {
		struct dev_lifecycle lc;
		WorkerCtx ctx{ &lc, false, 0, 0, 0 };
		std::vector<std::thread> th;
		int drain_ret;

		dev_lc_init(&lc);
		for (int i = 0; i < kOpeners; ++i)
			th.emplace_back(opener_worker, &ctx);
		for (int i = 0; i < kIoers; ++i)
			th.emplace_back(io_worker, &ctx);

		std::this_thread::sleep_for(std::chrono::microseconds(300));
		dev_lc_remove_start(&lc);
		drain_ret = dev_lc_remove_drain(&lc, 2000);
		ctx.stop.store(true, std::memory_order_relaxed);
		for (std::thread& t : th)
			t.join();

		if (drain_ret != MINI_OK || raw(&lc.opens) != -1 ||
		    raw(&lc.io_active) != -1)
			++bad_drain;
		close_errs += ctx.close_err.load();

		dev_lc_remove_finish(&lc);
		if (dev_lc_state(&lc) != DEV_LC_UNINITIALIZED || dev_lc_opens(&lc) != 0 ||
		    dev_lc_io_active_count(&lc) != 0)
			++bad_drain;
	}

	check_val("concurrent normal rounds stay balanced", (long long)bad_normal, 0);
	check_val("concurrent drain rounds lock cleanly", (long long)bad_drain, 0);
	check_val("no unmatched close under stress", (long long)close_errs, 0);
	check("stress actually exercised open/close", total_opens > 10000);
	check("stress actually exercised io", total_ios > 10000);
	std::printf("  stress: opens=%lu io=%lu\n", total_opens, total_ios);
}
} // namespace

int main()
{
	std::printf("== dev_lifecycle host stress ==\n");

	test_null_and_uninit();
	test_sequential_refcount();
	test_drain_timeout_with_open();
	test_drain_timeout_with_io_retry();
	test_concurrent();

	return hosttest::summary("dev_lifecycle");
}
