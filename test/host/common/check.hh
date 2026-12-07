/**
 * @file check.hh
 * @brief host 侧测试公共断言（仅用于 test 下的 host 测试，不进入固件）
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef LOGIC_HOST_CHECK_HH
#define LOGIC_HOST_CHECK_HH

#include <cstdio>

namespace hosttest
{
inline int& pass()
{
	static int v = 0;
	return v;
}

inline int& fail()
{
	static int v = 0;
	return v;
}

inline void check(const char* what, bool ok)
{
	if (ok) {
		++pass();
		return;
	}
	++fail();
	std::printf("[FAIL] %s\n", what);
}

inline void check_val(const char* what, long long got, long long want)
{
	if (got == want) {
		++pass();
		return;
	}
	++fail();
	std::printf("[FAIL] %s: got %lld, want %lld\n", what, got, want);
}

inline int summary(const char* name)
{
	std::printf("RESULT %s: %d pass, %d fail\n", name, pass(), fail());
	return fail() == 0 ? 0 : 1;
}
} // namespace hosttest

#endif /* LOGIC_HOST_CHECK_HH */
