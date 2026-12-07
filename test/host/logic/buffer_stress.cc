/**
 * @file buffer_stress.cc
 * @brief algorithm/buffer 本机强压：SPSC 环形 FIFO / 零拷贝 FIFO / 双缓冲
 * @note  编译真实 circle_fifo_buffer.c / double_buffer.c。
 *        - 单线程：容量、越界、块读写截断、环绕
 *        - 多线程：严格单生产者单消费者，校验顺序、无丢失、无重复
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "buffer.h"
#include "check.hh"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <future>
#include <thread>
#include <vector>

using hosttest::check;
using hosttest::check_val;

namespace
{
template <typename T>
T wait_value(const char* what, std::future<T>&& fut, int timeout_ms)
{
	if (fut.wait_for(std::chrono::milliseconds(timeout_ms)) != std::future_status::ready) {
		std::printf("[FAIL] %s: timed out (%d ms)\n", what, timeout_ms);
		std::fflush(stdout);
		std::_Exit(1);
	}
	return fut.get();
}

void wait_done(const char* what, std::future<void>&& fut, int timeout_ms)
{
	if (fut.wait_for(std::chrono::milliseconds(timeout_ms)) != std::future_status::ready) {
		std::printf("[FAIL] %s: timed out (%d ms)\n", what, timeout_ms);
		std::fflush(stdout);
		std::_Exit(1);
	}
	fut.get();
}

/* -------------------------------------------------------------------------- */
/* 1. 入参 / 容量边界                                                         */
/* -------------------------------------------------------------------------- */
void test_invalid_params()
{
	fifo_data_type	   storage[8];
	fifo_data_type	   out[8];
	struct fifo_spsc   f;
	uint16_t	   actual = 123;
	bool		   flag	  = true;

	check_val("fifo_init(NULL)", fifo_init(nullptr, storage, 8), BUFF_ERR_INVAL);
	check_val("fifo_init(buf NULL)", fifo_init(&f, nullptr, 8), BUFF_ERR_INVAL);
	check_val("fifo_init(size 0)", fifo_init(&f, storage, 0), BUFF_ERR_INVAL);
	check_val("fifo_init(not pow2)", fifo_init(&f, storage, 7), BUFF_ERR_INVAL);
	check_val("fifo_init ok", fifo_init(&f, storage, 8), BUFF_OK);

	check_val("fifo_write_data(NULL)", fifo_write_data(nullptr, 1), BUFF_ERR_INVAL);
	check_val("fifo_read_data(out NULL)", fifo_read_data(&f, nullptr), BUFF_ERR_INVAL);
	check_val("fifo_write_block(NULL)", fifo_write_block(nullptr, out, 1, &actual),
		  BUFF_ERR_INVAL);
	check_val("fifo_write_block(len 0)", fifo_write_block(&f, out, 0, &actual),
		  BUFF_ERR_INVAL);
	check_val("fifo_read_block(NULL)", fifo_read_block(nullptr, out, 1, &actual),
		  BUFF_ERR_INVAL);
	check_val("fifo_isfull(out NULL)", fifo_isfull(&f, nullptr), BUFF_ERR_INVAL);
	check_val("fifo_isempty(out NULL)", fifo_isempty(&f, nullptr), BUFF_ERR_INVAL);
	check_val("fifo_get_count(out NULL)", fifo_get_count(&f, nullptr), BUFF_ERR_INVAL);
	check_val("fifo_isfull ok", fifo_isfull(&f, &flag), BUFF_OK);
	check("fifo initially not full", !flag);

	std::uint8_t raw[64];
	struct fifo_uni_spsc u;
	check_val("fifo_uni_init(NULL)", fifo_uni_init(nullptr, raw, 1, 8), BUFF_ERR_INVAL);
	check_val("fifo_uni_init(item_size 0)", fifo_uni_init(&u, raw, 0, 8), BUFF_ERR_INVAL);
	check_val("fifo_uni_init(count 0)", fifo_uni_init(&u, raw, 1, 0), BUFF_ERR_INVAL);
	check_val("fifo_uni_init(not pow2)", fifo_uni_init(&u, raw, 1, 3), BUFF_ERR_INVAL);
	check_val("fifo_uni_init ok", fifo_uni_init(&u, raw, 1, 8), BUFF_OK);

	double_buffer_data_type b1[4];
	double_buffer_data_type b2[4];
	struct double_buffer_spsc d;
	check_val("double_buffer_init(size 0)", double_buffer_init(&d, b1, b2, 0), BUFF_ERR_INVAL);
	check_val("double_buffer_init(not pow2)", double_buffer_init(&d, b1, b2, 3),
		  BUFF_ERR_INVAL);
	check_val("double_buffer_init ok", double_buffer_init(&d, b1, b2, 4), BUFF_OK);

	std::uint8_t r1[8];
	std::uint8_t r2[8];
	struct dual_buffer_spsc db;
	check_val("dual_buffer_init(item_size 0)", dual_buffer_init(&db, r1, r2, 0, 4),
		  BUFF_ERR_INVAL);
	check_val("dual_buffer_init(not pow2)", dual_buffer_init(&db, r1, r2, 1, 3),
		  BUFF_ERR_INVAL);
	check_val("dual_buffer_init ok", dual_buffer_init(&db, r1, r2, 1, 4), BUFF_OK);
}

/* -------------------------------------------------------------------------- */
/* 2. fifo_spsc 单线程：满/空/块截断/环绕                                     */
/* -------------------------------------------------------------------------- */
void test_fifo_spsc_single()
{
	fifo_data_type	   storage[8];
	struct fifo_spsc   f;
	fifo_data_type	   out[16];
	uint16_t	   actual = 0;
	uint16_t	   count  = 0;
	bool		   flag	  = false;

	check_val("spsc init", fifo_init(&f, storage, 8), BUFF_OK);

	for (fifo_data_type i = 0; i < 8; ++i)
		check_val("spsc fill", fifo_write_data(&f, i), BUFF_OK);
	check_val("spsc full write rejected", fifo_write_data(&f, 99), BUFF_ERR_FULL);
	check_val("spsc isfull", fifo_isfull(&f, &flag), BUFF_OK);
	check("spsc full flag", flag);
	check_val("spsc count 8", fifo_get_count(&f, &count), BUFF_OK);
	check_val("spsc count value", count, 8);
	actual = 123;
	check_val("spsc write_block on full", fifo_write_block(&f, out, 1, &actual),
		  BUFF_ERR_FULL);
	check_val("spsc full actual 0", actual, 0);

	check_val("spsc read_block 3", fifo_read_block(&f, out, 3, &actual), BUFF_OK);
	check_val("spsc read_block 3 actual", actual, 3);
	check("spsc read_block 3 order", out[0] == 0 && out[1] == 1 && out[2] == 2);

	fifo_data_type block[4] = { 3, 4, 5, 6 };
	check_val("spsc write_block partial", fifo_write_block(&f, block, 4, &actual), BUFF_OK);
	check_val("spsc partial actual 3", actual, 3);

	check_val("spsc drain 8", fifo_read_block(&f, out, 8, &actual), BUFF_OK);
	check_val("spsc drain actual 8", actual, 8);
	/* 剩余 5 个旧元素 (3..7) + 新写入被截断的前 3 个 (3,4,5) */
	check("spsc drain order",
	      out[0] == 3 && out[1] == 4 && out[2] == 5 && out[3] == 6 && out[4] == 7 &&
		  out[5] == 3 && out[6] == 4 && out[7] == 5);
	check_val("spsc extra read", fifo_read_data(&f, out), BUFF_ERR_EMPTY);
	check_val("spsc isempty", fifo_isempty(&f, &flag), BUFF_OK);
	check("spsc empty flag", flag);

	/* 环绕：写一个读一个，跨越 r_ptr/w_ptr 的 16 位回绕 */
	fifo_data_type next = 0;
	for (int round = 0; round < 100000; ++round) {
		if (fifo_write_data(&f, next) != BUFF_OK) {
			check("spsc wrap write", false);
			return;
		}
		fifo_data_type v = 0;
		if (fifo_read_data(&f, &v) != BUFF_OK || v != next) {
			check("spsc wrap read/order", false);
			return;
		}
		++next;
	}
	check("spsc wraparound 100k", true);
}

/* -------------------------------------------------------------------------- */
/* 3. fifo_spsc SPSC 多线程：顺序 + 无丢失                                    */
/* -------------------------------------------------------------------------- */
void test_fifo_spsc_threads()
{
	static fifo_data_type storage[1024];
	struct fifo_spsc      f;
	constexpr std::uint64_t kItems = 500000;

	check_val("spsc threads init", fifo_init(&f, storage, 1024), BUFF_OK);

	auto producer = std::async(std::launch::async, [&f] {
		for (std::uint64_t i = 0; i < kItems; ++i) {
			while (fifo_write_data(&f, (fifo_data_type)i) != BUFF_OK)
				std::this_thread::yield();
		}
	});

	auto consumer = std::async(std::launch::async, [&f] {
		std::uint64_t mismatch = 0;
		for (std::uint64_t i = 0; i < kItems; ++i) {
			fifo_data_type v = 0;
			while (fifo_read_data(&f, &v) != BUFF_OK)
				std::this_thread::yield();
			if (v != (fifo_data_type)i)
				++mismatch;
		}
		return mismatch;
	});

	wait_done("spsc producer", std::move(producer), 30000);
	check_val("spsc consumer order", wait_value("spsc consumer", std::move(consumer), 30000),
		  0);
}

/* -------------------------------------------------------------------------- */
/* 4. fifo_uni 零拷贝 SPSC 多线程                                            */
/* -------------------------------------------------------------------------- */
void test_fifo_uni_threads()
{
	static std::uint8_t storage[128 * sizeof(std::uint64_t)];
	struct fifo_uni_spsc u;
	constexpr std::uint64_t kItems = 300000;

	check_val("uni init", fifo_uni_init(&u, storage, sizeof(std::uint64_t), 128), BUFF_OK);

	auto producer = std::async(std::launch::async, [&u] {
		for (std::uint64_t i = 0; i < kItems; ++i) {
			void* slot = nullptr;
			while (fifo_uni_write_acquire(&u, &slot) != BUFF_OK)
				std::this_thread::yield();
			std::memcpy(slot, &i, sizeof(i));
			if (fifo_uni_write_commit(&u) != BUFF_OK)
				std::_Exit(2);
		}
	});

	auto consumer = std::async(std::launch::async, [&u] {
		std::uint64_t mismatch = 0;
		for (std::uint64_t i = 0; i < kItems; ++i) {
			void* slot = nullptr;
			while (fifo_uni_read_peek(&u, &slot) != BUFF_OK)
				std::this_thread::yield();
			std::uint64_t v = 0;
			std::memcpy(&v, slot, sizeof(v));
			if (v != i)
				++mismatch;
			if (fifo_uni_read_release(&u) != BUFF_OK)
				std::_Exit(3);
		}
		return mismatch;
	});

	wait_done("uni producer", std::move(producer), 30000);
	check_val("uni consumer order", wait_value("uni consumer", std::move(consumer), 30000), 0);
}

/* -------------------------------------------------------------------------- */
/* 5. 双缓冲 / dual_buffer 语义                                               */
/* -------------------------------------------------------------------------- */
void test_double_and_dual()
{
	double_buffer_data_type b1[4];
	double_buffer_data_type b2[4];
	struct double_buffer_spsc d;

	check_val("double init", double_buffer_init(&d, b1, b2, 4), BUFF_OK);
	std::uint64_t seq = 0;
	for (int round = 0; round < 2000; ++round) {
		for (int i = 0; i < 4; ++i) {
			if (double_buffer_write_data(&d, (double_buffer_data_type)seq) != BUFF_OK) {
				check("double write", false);
				return;
			}
			++seq;
		}
		for (int i = 0; i < 4; ++i) {
			double_buffer_data_type v = 0;
			if (double_buffer_read_data(&d, &v) != BUFF_OK ||
			    v != (double_buffer_data_type)(seq - 4 + i)) {
				check("double read order", false);
				return;
			}
		}
	}
	check("double buffer 2000 rounds", true);

	std::uint8_t r1[8];
	std::uint8_t r2[8];
	struct dual_buffer_spsc db;
	std::uint16_t actual = 0;

	check_val("dual init", dual_buffer_init(&db, r1, r2, 1, 4), BUFF_OK);
	std::uint8_t in[8], out[8];
	for (int i = 0; i < 8; ++i)
		in[i] = (std::uint8_t)(0x40 + i);
	check_val("dual write 8", dual_buffer_write_block(&db, in, 8, &actual), BUFF_OK);
	check_val("dual write 8 actual", actual, 8);
	check_val("dual write full", dual_buffer_write_block(&db, in, 1, &actual),
		  BUFF_ERR_FULL);
	check_val("dual full actual 0", actual, 0);
	check_val("dual read 5", dual_buffer_read_block(&db, out, 5, &actual), BUFF_OK);
	check_val("dual read 5 actual", actual, 5);
	check("dual read 5 order", std::memcmp(in, out, 5) == 0);
	check_val("dual read 3", dual_buffer_read_block(&db, out, 3, &actual), BUFF_OK);
	check_val("dual read 3 actual", actual, 3);
	check("dual read 3 order", std::memcmp(in + 5, out, 3) == 0);
	check_val("dual empty read", dual_buffer_read_block(&db, out, 1, &actual),
		  BUFF_ERR_EMPTY);
}
} // namespace

int run_buffer_tests()
{
	std::printf("== algorithm/buffer host stress ==\n");
	test_invalid_params();
	test_fifo_spsc_single();
	test_fifo_spsc_threads();
	test_fifo_uni_threads();
	test_double_and_dual();
	return 0;
}
