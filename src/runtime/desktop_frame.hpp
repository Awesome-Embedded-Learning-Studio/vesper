#pragma once

#include "compositor/output/output.hpp"
#include "compositor/render/renderer.hpp"
#include "compositor/scene/scene.hpp"
#include "compositor/scheduler/frame_scheduler.hpp"
#include "ui/desktop/desktop.hpp"
#include "visor/bindings/events.hpp"
#include "visor/bindings/host.hpp"
#include "visor/ui/dirty_regions.hpp"
#include "visor/ui/input_router.hpp"
#include "visor/ui/widgets/widget.hpp"
#include "wm/window_images.hpp"

#include <cstdint>

namespace vesper::runtime {

enum class FrameResult : std::uint8_t { Idle, Deferred, Complete, Retry };

/// One output, one deadline. Damage belongs to the caller's widget tree and
/// survives both scheduler deferral and output failure. No protocol dependency.
class DesktopFrame {
  public:
    DesktopFrame(desktop::Desktop& desktop, visor::ui::DirtyRegions& dirty,
                 compositor::Renderer& renderer, compositor::Output& output,
                 std::uint32_t interval_ms = 16) noexcept;

    /// Preserve Visor's one-key-per-round rule without triggering a render.
    using InputFilter = bool (*)(const visor::host::Event&, bool captured, void* context) noexcept;
    int dispatch_input(const visor::host::HostTable& host, InputFilter filter = nullptr,
                       void* context = nullptr) noexcept;
    /// Optional topmost decoration outside the hit-test tree, e.g. a software
    /// pointer. Like the desktop, it must outlive the frame driver.
    void set_overlay(visor::ui::Widget& overlay) noexcept;
    /// A committed callback or release may need a frame even without damage.
    [[nodiscard]] FrameResult present(std::uint64_t now_ms,
                                      const wm::WindowImages* windows = nullptr,
                                      bool needs_frame = false,
                                      const compositor::Layer* panel = nullptr) noexcept;
    [[nodiscard]] int wait_ms(std::uint64_t now_ms) const noexcept;

  private:
    desktop::Desktop& desktop_;
    visor::ui::DirtyRegions& dirty_;
    compositor::Renderer& renderer_;
    compositor::Output& output_;
    compositor::FrameScheduler scheduler_;
    visor::ui::InputRouter input_;
    const visor::ui::Widget* overlay_ = nullptr;
    std::uint32_t capture_id_ = 0;
};

} // namespace vesper::runtime
