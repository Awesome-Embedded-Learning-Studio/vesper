#include "runtime/wayland_loop.hpp"

#include "host/operations.hpp"
#include "protocol/wayland/server.hpp"
#include "protocol/xwayland/xwayland.hpp"
#include "runtime/desktop_frame.hpp"
#include "runtime/shell_session.hpp"
#include "visor/bindings/events.hpp"
#include "visor/bindings/host.hpp"
#include "wm/window_manager.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <poll.h>

namespace vesper::runtime {

WaylandLoop::WaylandLoop(wayland::Server& server, wm::WindowManager& windows, DesktopFrame& frames,
                         visor::host::HostTable host, xwayland::XWayland* bridge,
                         ShellSession* shell) noexcept
    : server_{server}, windows_{windows}, frames_{frames}, host_{host}, bridge_{bridge},
      shell_{shell} {}

bool WaylandLoop::dispatch() noexcept {
    server_.note_time_ms(static_cast<std::uint32_t>(host::now_ms(host_)));
    if (!server_.dispatch(0)) {
        return false;
    }
    if (bridge_ != nullptr) {
        bridge_->pump();
    }
    windows_.collect();
    frames_.dispatch_input(
        host_,
        [](const visor::host::Event& event, bool captured, void* context) noexcept {
            auto& loop = *static_cast<WaylandLoop*>(context);
            return (!captured && loop.shell_ != nullptr && loop.shell_->filter(event)) ||
                   loop.windows_.shortcut(event);
        },
        this);
    windows_.settle_focus();
    if (shell_ != nullptr) {
        shell_->sync();
    }
    // Configures and input must not wait for a presentation deadline.
    server_.flush_clients();
    return true;
}

FrameResult WaylandLoop::present() noexcept {
    const auto now = host::now_ms(host_);
    const auto panel = shell_ != nullptr ? shell_->image() : std::nullopt;
    const auto result =
        frames_.present(now, &windows_, server_.needs_frame(), panel ? &*panel : nullptr);
    if (result == FrameResult::Complete) {
        server_.set_frame_time_ms(static_cast<std::uint32_t>(now));
        server_.end_frame();
    }
    return result;
}

void WaylandLoop::wait() const noexcept {
    // The nested Visor host exposes no pollable input fd. Keep a bound on
    // input latency, independent of the output's actual frame deadline.
    constexpr int input_poll_ms = 15;
    const int delay = frames_.wait_ms(host::now_ms(host_));
    std::array<pollfd, 2> sources{
        pollfd{.fd = server_.event_fd(), .events = POLLIN, .revents = 0},
        pollfd{.fd = bridge_ != nullptr ? bridge_->event_fd() : -1, .events = POLLIN, .revents = 0},
    };
    static_cast<void>(::poll(sources.data(), sources.size(),
                             delay < 0 ? input_poll_ms : std::min(delay, input_poll_ms)));
}

} // namespace vesper::runtime
