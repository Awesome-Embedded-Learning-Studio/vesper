#pragma once

#include <cstdint>

namespace vesper::compositor {

/// One pending frame per output. The event loop supplies a monotonic millisecond
/// clock and calls finish_frame after a due attempt, before accepting more work.
class FrameScheduler {
  public:
    explicit FrameScheduler(std::uint32_t interval_ms = 16) noexcept;
    void request_frame() noexcept;
    [[nodiscard]] bool due(std::uint64_t now_ms) const noexcept;
    /// Poll timeout: -1 while idle, zero when ready, otherwise the remaining delay.
    [[nodiscard]] int wait_ms(std::uint64_t now_ms) const noexcept;
    void finish_frame(std::uint64_t now_ms, bool submitted) noexcept;

  private:
    std::uint64_t last_attempt_ms_ = 0;
    std::uint32_t interval_ms_;
    std::uint32_t delay_ms_ = 0; // The first frame has no predecessor to wait for.
    bool pending_ = false;
};

} // namespace vesper::compositor
