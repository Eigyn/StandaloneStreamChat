#include "bstts/load_monitor.hpp"
#include "test_harness.hpp"

using namespace bstts;

namespace {

LoadMonitor::Config smallConfig() {
  LoadMonitor::Config config;
  config.windowFrames = 10;
  config.enterWindows = 2;
  config.exitWindows = 3;
  return config;
}

// Feeds whole windows, with `slow` of each window's frames taking 25 ms.
void feed(LoadMonitor& monitor, int windows, int slow, float fastMs = 11.0f) {
  for (int window = 0; window < windows; ++window) {
    for (int frame = 0; frame < 10; ++frame) {
      monitor.onFrame(frame < slow ? 25.0f : fastMs);
    }
  }
}

}  // namespace

TEST(load_monitor_steady_frames_never_trip_at_any_refresh_rate) {
  for (const float frameMs : {13.9f, 11.1f, 8.33f}) {
    LoadMonitor monitor{smallConfig()};
    feed(monitor, 50, 0, frameMs);
    CHECK(!monitor.overloaded());
  }
}

// Frames that arrive early, with the next one making up for it, miss nothing. Speech paused
// at almost full frame rate on the headset (2026-12-19).
TEST(load_monitor_early_frames_at_full_rate_never_trip) {
  for (const float frameMs : {13.9f, 11.1f, 8.33f}) {
    for (const int every : {90, 30, 10}) {
      LoadMonitor monitor;
      for (int frame = 0; frame < 9000; ++frame) {
        const int at = frame % every;
        monitor.onFrame(at == 4 ? frameMs * 0.55f : at == 5 ? frameMs * 1.45f : frameMs);
      }
      CHECK(!monitor.overloaded());
    }
  }
}

TEST(load_monitor_trips_from_a_tenth_to_most_frames_missed) {
  for (const int slowOfTen : {1, 3, 5, 7}) {
    LoadMonitor monitor;
    for (int frame = 0; frame < 3 * 90; ++frame) {
      CHECK(!monitor.overloaded());
      monitor.onFrame(frame % 10 < slowOfTen ? 22.2f : 11.1f);
    }
    CHECK(monitor.overloaded());
  }
}

TEST(load_monitor_isolated_hitches_do_not_trip) {
  LoadMonitor monitor{smallConfig()};
  feed(monitor, 2, 0);
  // Bad windows that are never consecutive stay below the threshold.
  for (int i = 0; i < 20; ++i) {
    feed(monitor, 1, 5);
    feed(monitor, 1, 0);
  }
  CHECK(!monitor.overloaded());
}

TEST(load_monitor_sustained_pressure_trips_and_recovers_with_hysteresis) {
  LoadMonitor monitor{smallConfig()};
  feed(monitor, 2, 0);
  feed(monitor, 1, 5);
  CHECK(!monitor.overloaded());
  feed(monitor, 1, 5);
  CHECK(monitor.overloaded());

  // One good window is not a recovery.
  feed(monitor, 1, 0);
  CHECK(monitor.overloaded());
  feed(monitor, 1, 5);  // A relapse restarts the recovery count.
  feed(monitor, 2, 0);
  CHECK(monitor.overloaded());
  feed(monitor, 1, 0);
  CHECK(!monitor.overloaded());
}

TEST(load_monitor_reports_only_transitions) {
  LoadMonitor monitor{smallConfig()};
  int changes = 0;
  const auto run = [&](int windows, int slow) {
    for (int window = 0; window < windows; ++window) {
      for (int frame = 0; frame < 10; ++frame) {
        if (monitor.onFrame(frame < slow ? 25.0f : 11.0f)) ++changes;
      }
    }
  };
  run(2, 0);
  run(5, 5);
  CHECK_EQ(changes, 1);
  run(5, 0);
  CHECK_EQ(changes, 2);
}

TEST(load_monitor_ignores_non_positive_frame_times) {
  LoadMonitor monitor{smallConfig()};
  for (int i = 0; i < 1000; ++i) CHECK(!monitor.onFrame(0.0f));
  CHECK(!monitor.overloaded());
}
