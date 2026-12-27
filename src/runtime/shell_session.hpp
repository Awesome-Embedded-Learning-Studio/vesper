#pragma once

#include "compositor/scene/scene.hpp"
#include "protocol/wayland/panel_channel.hpp"
#include "protocol/wayland/server.hpp"
#include "protocol/wayland/shell.hpp"
#include "runtime/guest_spawn.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/bindings/events.hpp"
#include "visor/bindings/host.hpp"
#include "visor/ui/dirty_regions.hpp"
#include "wm/window_manager.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace vesper::runtime {

/// Paths are configured by the desktop, never supplied over the wire. The
/// strings and the public socket name must outlive the session.
struct Programs {
    const char* panel = nullptr;
    const char* dock = nullptr;
    const char* files = nullptr;
    const char* terminal = nullptr;
    const char* display = nullptr;
};

/// Own the shell separately from the programs it starts. A shell switch is
/// deferred until after dispatch, outside libwayland's resource callbacks.
class ShellSession final : private wayland::PanelChannel::Receiver {
  public:
    ShellSession(wayland::Server& server, wm::WindowManager& windows,
                 visor::ui::DirtyRegions& dirty, visor::host::HostTable host,
                 visor::base::RectI output, Programs programs) noexcept;
    ~ShellSession();
    ShellSession(const ShellSession&) = delete;
    ShellSession& operator=(const ShellSession&) = delete;

    [[nodiscard]] bool start(bool dock = false) noexcept;
    void open(std::uint32_t program) noexcept;
    void sync() noexcept;
    [[nodiscard]] bool filter(const visor::host::Event& event) noexcept;
    [[nodiscard]] std::optional<compositor::Layer> image() const noexcept;
    [[nodiscard]] visor::base::RectI work_area() const noexcept;

  private:
    void panel_changed(visor::base::RectI bounds, visor::base::RectI work) noexcept override;
    void action(std::uint32_t id, std::uint32_t operation) noexcept override;
    void launch(std::uint32_t program) noexcept override;
    void replace() noexcept override;
    void publish() noexcept;
    [[nodiscard]] bool activate(const GuestSpawn& program) const noexcept;

    struct Entry {
        std::uint32_t id = 0;
        std::uint32_t flags = 0;
        std::array<char, wayland::ShellSurface::kTitleCapacity> title{};
        std::array<char, wayland::ShellSurface::kAppIdCapacity> app_id{};
    };

    wayland::Server& server_;
    wm::WindowManager& windows_;
    visor::ui::DirtyRegions& dirty_;
    visor::host::HostTable host_;
    visor::base::RectI output_;
    visor::base::RectI work_;
    visor::base::RectI bounds_{};
    Programs programs_;
    std::array<GuestSpawn, 2> shells_;
    std::array<GuestSpawn, 2> apps_;
    std::array<Entry, wm::WindowManager::kWindowCapacity> entries_{};
    std::size_t count_ = 0;
    std::uint32_t press_ = 0;
    bool dock_ = false;
    bool switch_requested_ = false;
    bool hidden_ = false;
    bool dismissing_ = false;
    bool escape_held_ = false;
};

} // namespace vesper::runtime
