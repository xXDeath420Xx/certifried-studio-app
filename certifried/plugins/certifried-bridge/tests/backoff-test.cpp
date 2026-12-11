#include "check.hpp"
#include "engine/backoff.hpp"

#include <chrono>
#include <vector>

using namespace std::chrono;
using cf::Backoff;
using cf::FailureWindow;

int main()
{
	steady_clock::time_point now{};
	auto clock = [&now] {
		return now;
	};

	// The sequence: 1, 2, 4, 8, 16, 30 s, then 60 s for good.
	{
		Backoff b(clock);
		std::vector<long long> got;
		for (int i = 0; i < 10; ++i) {
			b.started();
			now += seconds(5); // crashes 5 s after each start
			got.push_back(b.next().count());
		}
		CHECK((got ==
		       std::vector<long long>{1000, 2000, 4000, 8000, 16000, 30000, 60000, 60000, 60000, 60000}));
	}

	// Without a start in between it still walks the sequence (a start that failed outright).
	{
		Backoff b(clock);
		CHECK(b.next() == milliseconds(1000));
		CHECK(b.next() == milliseconds(2000));
		CHECK(b.next() == milliseconds(4000));
	}

	// Reset after 300 s healthy: an engine that ran 300 s since its last start starts over at 1 s.
	{
		Backoff b(clock);
		for (int i = 0; i < 6; ++i) {
			b.started();
			b.next();
		}
		b.started();
		now += seconds(299);
		CHECK(b.next() == milliseconds(60000)); // 299 s is not healthy yet

		b.started();
		now += seconds(300);
		CHECK(b.next() == milliseconds(1000));
		b.started();
		now += seconds(1);
		CHECK(b.next() == milliseconds(2000));
	}

	// Three failures in ten minutes give one notice; more failures in the same window give no more.
	{
		FailureWindow w(clock);
		CHECK(!w.record());
		now += minutes(4);
		CHECK(!w.record());
		now += minutes(4);
		CHECK(w.record()); // third within 10 min
		now += seconds(10);
		CHECK(!w.record());
		CHECK(!w.record());
	}

	// Failures spread wider than ten minutes never add up to a notice.
	{
		FailureWindow w(clock);
		for (int i = 0; i < 6; ++i) {
			CHECK(!w.record());
			now += minutes(6);
		}
		CHECK(w.count() <= 2);
	}

	// After ten quiet minutes since the notice, a new run of three failures notices again.
	{
		FailureWindow w(clock);
		w.record();
		w.record();
		CHECK(w.record());
		now += minutes(11);
		CHECK(!w.record());
		CHECK(!w.record());
		CHECK(w.record());
	}

	// The default clock works.
	{
		Backoff b;
		b.started();
		CHECK(b.next() == milliseconds(1000));
	}

	return CHECK_RESULT();
}
