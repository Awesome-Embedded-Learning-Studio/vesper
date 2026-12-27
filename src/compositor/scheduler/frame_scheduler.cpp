#include "compositor/scheduler/frame_scheduler.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace vesper::compositor {

FrameScheduler::FrameScheduler(std::uint32_t interval_ms) noexcept : interval_ms_{interval_ms} {}

void FrameScheduler::request_frame() noexcept {
    pending_ = true;
}

bool FrameScheduler::due(std::uint64_t now_ms) const noexcept {
    return wait_ms(now_ms) == 0;
}

int FrameScheduler::wait_ms(std::uint64_t now_ms) const noexcept {
    if (!pending_) {
        return -1;
    }
    // Unsigned elapsed time also works when the clock wraps during a wait.
    const auto elapsed = now_ms - last_attempt_ms_;
    if (elapsed >= delay_ms_) {
        return 0;
    }
    constexpr std::uint64_t timeout_max = std::numeric_limits<int>::max();
    return static_cast<int>(std::min(delay_ms_ - elapsed, timeout_max));
}

void FrameScheduler::finish_frame(std::uint64_t now_ms, bool submitted) noexcept {
    if (!due(now_ms)) {
        return;
    }
    last_attempt_ms_ = now_ms;
    // An unthrottled output may submit again immediately, but never spin on failure.
    delay_ms_ = !submitted && interval_ms_ == 0 ? 1U : interval_ms_;
    pending_ = !submitted;
}

} // namespace vesper::compositor
