#include "cases.hpp"
#include "compositor/scheduler/frame_scheduler.hpp"
#include "testing.hpp"

#include <cstdint>
#include <limits>

namespace {

using vesper::compositor::FrameScheduler;

void run_cadence_tests() {
    FrameScheduler scheduler;
    VESPER_CHECK_EQ(scheduler.wait_ms(0), -1);
    VESPER_CHECK(!scheduler.due(0));
    scheduler.finish_frame(0, false);
    VESPER_CHECK_EQ(scheduler.wait_ms(0), -1);

    scheduler.request_frame();
    VESPER_CHECK(scheduler.due(0));
    scheduler.finish_frame(0, true);
    VESPER_CHECK_EQ(scheduler.wait_ms(0), -1);

    // Input can wake the loop repeatedly without moving the next frame earlier or later.
    for (int now = 0; now < 16; ++now) {
        scheduler.request_frame();
        VESPER_CHECK(!scheduler.due(now));
        VESPER_CHECK_EQ(scheduler.wait_ms(now), 16 - now);
    }
    VESPER_CHECK(scheduler.due(16));
    scheduler.finish_frame(16, true);
    VESPER_CHECK_EQ(scheduler.wait_ms(32), -1);

    // After a long idle period, draw once immediately and do not catch up missed ticks.
    scheduler.request_frame();
    VESPER_CHECK(scheduler.due(1'000));
    scheduler.finish_frame(1'000, true);
    scheduler.request_frame();
    VESPER_CHECK_EQ(scheduler.wait_ms(1'000), 16);
}

void run_retry_tests() {
    FrameScheduler scheduler{5};
    scheduler.request_frame();
    scheduler.finish_frame(20, false);
    VESPER_CHECK_EQ(scheduler.wait_ms(20), 5);
    scheduler.finish_frame(23, true); // Too early to retire the pending retry.
    VESPER_CHECK(!scheduler.due(24));
    VESPER_CHECK(scheduler.due(25));
    scheduler.finish_frame(25, false);
    scheduler.request_frame();
    VESPER_CHECK_EQ(scheduler.wait_ms(29), 1);
    scheduler.finish_frame(30, true);
    VESPER_CHECK_EQ(scheduler.wait_ms(30), -1);

    FrameScheduler offscreen{0};
    offscreen.request_frame();
    offscreen.finish_frame(42, true);
    offscreen.request_frame();
    VESPER_CHECK(offscreen.due(42));
    offscreen.finish_frame(42, false);
    VESPER_CHECK_EQ(offscreen.wait_ms(42), 1);
    VESPER_CHECK(offscreen.due(43));
    offscreen.finish_frame(43, true);
    VESPER_CHECK_EQ(offscreen.wait_ms(43), -1);
}

void run_clock_boundary_tests() {
    constexpr auto last = std::numeric_limits<std::uint64_t>::max();
    FrameScheduler scheduler{5};
    scheduler.request_frame();
    scheduler.finish_frame(last - 2, true);
    scheduler.request_frame();
    VESPER_CHECK_EQ(scheduler.wait_ms(last), 3);
    VESPER_CHECK_EQ(scheduler.wait_ms(0), 2);
    VESPER_CHECK(!scheduler.due(1));
    VESPER_CHECK(scheduler.due(2));

    constexpr auto interval = std::numeric_limits<std::uint32_t>::max();
    FrameScheduler slow{interval};
    slow.request_frame();
    slow.finish_frame(0, true);
    slow.request_frame();
    VESPER_CHECK_EQ(slow.wait_ms(0), std::numeric_limits<int>::max());
    VESPER_CHECK_EQ(slow.wait_ms(interval - 1), 1);
    VESPER_CHECK(slow.due(interval));
}

} // namespace

void run_frame_scheduler_tests() {
    run_cadence_tests();
    run_retry_tests();
    run_clock_boundary_tests();
}
