#pragma once

// Minimal assert-style checks for the CTest executables: a failed CHECK prints the
// expression and line, and the test returns non-zero from main via CHECK_RESULT().

#include <cstdio>

namespace cf_test {
inline int &failures()
{
	static int count = 0;
	return count;
}
} // namespace cf_test

#define CHECK(expr)                                                                       \
	do {                                                                              \
		if (!(expr)) {                                                            \
			std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
			++cf_test::failures();                                            \
		}                                                                         \
	} while (0)

#define CHECK_RESULT()                                                              \
	(cf_test::failures() == 0 ? (std::printf("all checks passed\n"), 0)         \
				  : (std::fprintf(stderr, "%d check(s) failed\n", \
						  cf_test::failures()),            \
				     1))
