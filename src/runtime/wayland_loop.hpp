#pragma once

#include "protocol/wayland/server.hpp"
#include "protocol/xwayland/xwayland.hpp"
#include "runtime/desktop_frame.hpp"
#include "runtime/shell_session.hpp"
#include "visor/bindings/host.hpp"
#include "wm/window_manager.hpp"

namespace vesper::runtime {

/// The only place that coordinates protocol progress, input, window policy
/// and frame completion. Both clocks come from the host, including in tests.
class WaylandLoop {
  public:
    WaylandLoop(wayland::Server& server, wm::WindowManager& windows, DesktopFrame& frames,
                visor::host::HostTable host, xwayland::XWayland* bridge = nullptr,
                ShellSession* shell = nullptr) noexcept;

    [[nodiscard]] bool dispatch() noexcept;
    [[nodiscard]] FrameResult present() noexcept;
    void wait() const noexcept;

  private:
    wayland::Server& server_;
    wm::WindowManager& windows_;
    DesktopFrame& frames_;
    visor::host::HostTable host_;
    xwayland::XWayland* bridge_;
    ShellSession* shell_;
};

} // namespace vesper::runtime
