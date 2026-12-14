// Task 5.4b, rules S01-S07 (certifried/PATCHES.md): frontend/components/OBSSourceLabel.cpp exactly as the app compiles
// it (the upstream file with the rebrand rules applied), against this tree's libobs (no video, no audio) and Qt's
// "minimal" platform (no screen).
//
// The label listens to its source's "rename", "remove" and "destroy" signals. libobs calls these on its own threads:
// "destroy" always on the destruction task thread, "rename" and "remove" on whichever thread renames or removes the
// source (obs-websocket's request threads, for example). At app exit (OBSBasic::ClearSceneData) the UI thread deletes
// the Sources dock's labels while the destruction thread destroys their sources. OBS 33.0.3's destroy callback
// disconnected the label's connections from that thread, racing the UI thread's own disconnects, and the handler could be
// freed under the UI thread (the Task 5.4 crash: pthread_mutex_unlock on a freed signal handler).
//
// What this proves about the patched file:
//   1. no label callback touches the label off its own thread: every signal the label emits is seen on the UI thread;
//   2. a hand-off queued for a label that is deleted before it runs is dropped (never runs on a deleted label);
//   3. the label is deleted on the UI thread while its source's "destroy" signal is running (forced, every time): no
//      emit during the deletion, no crash;
//   4. whichever side finishes first, every connection is released: libobs' allocation count returns to where it was;
//   5. a rename made on the UI thread still updates the label at once (unchanged behaviour);
//   6. a few hundred unforced exits (release and delete at random moments) neither crash nor leak.

#include "check.hpp"

#include <obs.h>
#include <obs.hpp>
#include <components/OBSSourceLabel.hpp>

#include <QApplication>
#include <QThread>

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <random>
#include <string>
#include <thread>

namespace {

using namespace std::chrono_literals;

constexpr const char *kTypeId = "cf_label_test_source";

void *testCreate(obs_data_t *, obs_source_t *)
{
	static int token = 0;
	return &token; // libobs only needs a non-null data pointer
}

void testDestroy(void *) {}

const char *testName(void *)
{
	return "CertiFried label test source";
}

void registerTestSource()
{
	obs_source_info info = {};
	info.id = kTypeId;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = 0;
	info.get_name = testName;
	info.create = testCreate;
	info.destroy = testDestroy;
	obs_register_source(&info);
}

int g_serial = 0;

obs_source_t *makeSource()
{
	const std::string name = "cf label test " + std::to_string(++g_serial);
	return obs_source_create(kTypeId, name.c_str(), nullptr, nullptr);
}

bool onUiThread()
{
	return QThread::currentThread() == qApp->thread();
}

void noTask(void *) {}

// As OBSBasic::ClearSceneData: run the UI thread's queue once libobs' destruction thread is done. libobs' own wait
// (obs_wait_for_destroy_queue) returns at once without video and audio, so a no-op task is queued on the destruction
// thread and waited for instead: that queue runs in order, so every destroy queued before it has finished.
void drain()
{
	QCoreApplication::sendPostedEvents(nullptr);
	obs_queue_task(OBS_TASK_DESTROY, noTask, nullptr, true);
	QCoreApplication::sendPostedEvents(nullptr);
}

// Every emission of one of the label's signals, as seen from the emitting thread (a direct connection).
struct Seen {
	std::atomic<int> total{0};
	std::atomic<int> offThread{0};
	std::atomic<int> duringDelete{0};
};

// A label that says when its deletion has started: its own destructor runs before ~OBSSourceLabel destroys the
// label's connections.
class TrackedLabel : public OBSSourceLabel {
public:
	TrackedLabel(obs_source_t *source, std::atomic<bool> *deleting) : OBSSourceLabel(source), deleting_(deleting) {}
	~TrackedLabel() override { deleting_->store(true); }

private:
	std::atomic<bool> *deleting_;
};

template<typename Signal> void watch(OBSSourceLabel *label, Signal signal, Seen &seen, std::atomic<bool> *deleting)
{
	QObject::connect(
		label, signal, label,
		[&seen, deleting]() {
			seen.total++;
			if (!onUiThread()) {
				seen.offThread++;
			}
			if (deleting && deleting->load()) {
				seen.duringDelete++;
			}
		},
		Qt::DirectConnection);
}

bool waitFor(const std::atomic<bool> &flag, std::chrono::milliseconds limit)
{
	const auto end = std::chrono::steady_clock::now() + limit;
	while (!flag.load()) {
		if (std::chrono::steady_clock::now() > end) {
			return false;
		}
		std::this_thread::sleep_for(1ms);
	}
	return true;
}

// 1 and 2: "destroy" arrives on the destruction thread; the label hears it on the UI thread, or not at all once deleted.
void destroyIsHandedToTheLabelsThread()
{
	obs_source_t *source = makeSource();
	CHECK(source != nullptr);
	auto *label = new OBSSourceLabel(source);
	Seen seen;
	watch(label, &OBSSourceLabel::destroyed, seen, nullptr);

	obs_source_release(source); // the last reference: "destroy" is signalled on libobs' destruction thread
	drain();
	CHECK(seen.total == 1);
	CHECK(seen.offThread == 0);
	delete label;
	drain();
}

// 1 and 5: a rename from another thread reaches the label on its own thread; a rename on the UI thread is immediate.
void renameIsHandedToTheLabelsThread()
{
	obs_source_t *source = makeSource();
	auto *label = new OBSSourceLabel(source);
	Seen seen;
	watch(label, &OBSSourceLabel::renamed, seen, nullptr);

	std::thread([source]() { obs_source_set_name(source, "cf label renamed off thread"); }).join();
	CHECK(seen.offThread == 0);
	drain();
	CHECK(label->text() == QStringLiteral("cf label renamed off thread"));
	CHECK(seen.total == 1);
	CHECK(seen.offThread == 0);

	obs_source_set_name(source, "cf label renamed on the UI thread");
	CHECK(label->text() == QStringLiteral("cf label renamed on the UI thread")); // no event loop needed
	CHECK(seen.total == 2);

	delete label;
	obs_source_release(source);
	drain();
}

// 1: a remove from another thread reaches the label on its own thread.
void removeIsHandedToTheLabelsThread()
{
	obs_source_t *source = makeSource();
	auto *label = new OBSSourceLabel(source);
	Seen seen;
	watch(label, &OBSSourceLabel::removed, seen, nullptr);

	std::thread([source]() { obs_source_remove(source); }).join();
	CHECK(seen.offThread == 0);
	drain();
	CHECK(seen.total == 1);
	CHECK(seen.offThread == 0);

	delete label;
	obs_source_release(source);
	drain();
}

// 2: a queued hand-off for a label deleted before the UI thread got to it is dropped.
void queuedHandOffForADeletedLabelIsDropped()
{
	obs_source_t *source = makeSource();
	auto *label = new OBSSourceLabel(source);
	Seen seen;
	watch(label, &OBSSourceLabel::renamed, seen, nullptr);

	std::thread([source]() { obs_source_set_name(source, "cf label renamed then deleted"); }).join();
	delete label; // before the UI thread ran its queue
	drain();
	CHECK(seen.total == 0);
	obs_source_release(source);
	drain();
}

// 3: the exit race, forced. A callback connected to "destroy" before the label's runs first and holds the signal until
// the UI thread has started deleting the label; the UI thread then waits in the label's destructor for the "destroy"
// signal to end. The label's own "destroy" callback runs while its label is half destroyed on the UI thread.
struct Gate {
	std::atomic<bool> entered{false};
	std::atomic<bool> *deleting = nullptr;
	std::atomic<bool> timedOut{false};
};

void gateCallback(void *data, calldata_t *)
{
	auto *gate = static_cast<Gate *>(data);
	gate->entered = true;
	if (!waitFor(*gate->deleting, 5000ms)) {
		gate->timedOut = true;
	}
	std::this_thread::sleep_for(20ms); // the UI thread is now inside ~OBSSourceLabel
}

void labelDeletedWhileDestroySignalRuns(int rounds)
{
	int offThread = 0, duringDelete = 0, seenAfter = 0, timeouts = 0;
	for (int i = 0; i < rounds; i++) {
		obs_source_t *source = makeSource();
		std::atomic<bool> deleting{false};
		Gate gate;
		gate.deleting = &deleting;
		signal_handler_connect(obs_source_get_signal_handler(source), "destroy", gateCallback, &gate);

		auto *label = new TrackedLabel(source, &deleting);
		Seen seen;
		watch(label, &OBSSourceLabel::destroyed, seen, &deleting);

		obs_source_release(source);
		if (!waitFor(gate.entered, 5000ms)) {
			timeouts++;
		}
		delete label; // on the UI thread, while "destroy" runs on the destruction thread
		drain();

		offThread += seen.offThread;
		duringDelete += seen.duringDelete;
		seenAfter += seen.total;
		timeouts += gate.timedOut ? 1 : 0;
	}
	std::printf("forced overlap: %d rounds, %d emits off the UI thread, %d during the deletion, %d after it, "
		    "%d timeouts\n",
		    rounds, offThread, duringDelete, seenAfter, timeouts);
	CHECK(timeouts == 0);
	CHECK(offThread == 0);
	CHECK(duringDelete == 0);
	CHECK(seenAfter == 0); // the queued "destroyed" was for a label that no longer exists
}

// 4: every connection is released whichever side finishes first. libobs counts its live allocations (bnum_allocs):
// a connection left behind keeps the source's signal handler allocated.
void noLeakWhicheverSideFinishesFirst()
{
	const long before = bnum_allocs();

	// The label goes first, then the source.
	{
		obs_source_t *source = makeSource();
		auto *label = new OBSSourceLabel(source);
		delete label;
		obs_source_release(source);
		drain();
	}
	CHECK(bnum_allocs() == before);

	// The source goes first (destroyed and freed); the label's connections keep only its signal handler alive until
	// the label goes.
	{
		obs_source_t *source = makeSource();
		auto *label = new OBSSourceLabel(source);
		obs_source_release(source);
		drain();
		const long held = bnum_allocs();
		CHECK(held > before);
		delete label;
		drain();
		CHECK(bnum_allocs() < held);
	}
	CHECK(bnum_allocs() == before);
	std::printf("allocations: %ld before, %ld after\n", before, bnum_allocs());
}

// 6: unforced exits, as many as the app could ever do, at random moments on both sides.
void randomExits(int rounds)
{
	const long before = bnum_allocs();
	std::mt19937 rng(0x5eed);
	std::uniform_int_distribution<int> spin(0, 400);
	for (int i = 0; i < rounds; i++) {
		obs_source_t *source = makeSource();
		auto *label = new OBSSourceLabel(source);
		obs_source_release(source);
		const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(spin(rng));
		while (std::chrono::steady_clock::now() < until) {
		}
		delete label;
		if (i % 16 == 15) {
			drain();
		}
	}
	drain();
	std::printf("random exits: %d rounds, allocations %ld before, %ld after\n", rounds, before, bnum_allocs());
	CHECK(bnum_allocs() == before);
}

// libobs logs every source made and destroyed (and, with no graphics, every texture it skips): warnings and errors only.
void quietLog(int level, const char *format, va_list args, void *)
{
	if (level <= LOG_WARNING) {
		std::vfprintf(stderr, format, args);
		std::fputc('\n', stderr);
	}
}

} // namespace

int main(int argc, char **argv)
{
	base_set_log_handler(quietLog, nullptr);
	qputenv("QT_QPA_PLATFORM", "minimal");
	QApplication app(argc, argv);

	if (!obs_startup("en-US", nullptr, nullptr)) {
		std::fprintf(stderr, "obs_startup failed\n");
		return 1;
	}
	registerTestSource();

	// One round first, so libobs' lazily made tables exist before any allocation count is taken.
	destroyIsHandedToTheLabelsThread();

	// Each phase is named on stderr (unbuffered) first, so a crash shows where it happened.
	const auto phase = [](const char *name) { std::fprintf(stderr, "phase: %s\n", name); };
	phase("destroy is handed to the label's thread");
	destroyIsHandedToTheLabelsThread();
	phase("rename is handed to the label's thread");
	renameIsHandedToTheLabelsThread();
	phase("remove is handed to the label's thread");
	removeIsHandedToTheLabelsThread();
	phase("a queued hand-off for a deleted label is dropped");
	queuedHandOffForADeletedLabelIsDropped();
	phase("the label is deleted while its source's destroy signal runs (forced)");
	labelDeletedWhileDestroySignalRuns(50);
	phase("no leak whichever side finishes first");
	noLeakWhicheverSideFinishesFirst();
	phase("random exits");
	randomExits(400);

	drain();
	obs_shutdown();
	return CHECK_RESULT();
}
