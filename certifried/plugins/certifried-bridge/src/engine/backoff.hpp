#pragma once

// Restart pacing for studio-engine (Task 2.6). No libobs, no Windows: unit tested in tests/backoff-test.cpp.

#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>

namespace cf {

using SteadyClock = std::function<std::chrono::steady_clock::time_point()>;

// Delays 1 s, 2 s, 4 s, 8 s, 16 s, 30 s, then 60 s for every later restart. An engine that stayed up for 300 s
// since its last start() was healthy: the next delay starts over at 1 s.
class Backoff {
public:
	static constexpr std::chrono::milliseconds kHealthy{300 * 1000};

	explicit Backoff(SteadyClock now = nullptr);

	// The engine started now.
	void started();
	// How long to wait before the next start, in milliseconds.
	std::chrono::milliseconds next();

private:
	SteadyClock now_;
	std::size_t step_ = 0;
	bool hasStart_ = false;
	std::chrono::steady_clock::time_point lastStart_{};
};

// "A non-modal notice only after 3 failures in 10 minutes": record() returns true when this failure is the third
// within the window, and at most once per window, so a crash loop shows one notice every 10 minutes at most.
class FailureWindow {
public:
	static constexpr std::size_t kFailures = 3;
	static constexpr std::chrono::minutes kWindow{10};

	explicit FailureWindow(SteadyClock now = nullptr);

	bool record();
	std::size_t count() const { return times_.size(); }

private:
	SteadyClock now_;
	std::deque<std::chrono::steady_clock::time_point> times_;
	bool noticed_ = false;
	std::chrono::steady_clock::time_point lastNotice_{};
};

} // namespace cf
