#pragma once

#include "protocol/wayland/surface.hpp"
#include "visor/base/geometry/rect.hpp"

#include <cstdint>
#include <wayland-server-core.h>

namespace vesper::wayland {

/// A private Wayland global. Authority belongs to the socketpair endpoint
/// adopted at launch, never to a PID, a title, or a claim from a client.
class PanelChannel {
  public:
    struct Receiver {
        virtual void panel_changed(visor::base::RectI bounds, visor::base::RectI work) noexcept = 0;
        virtual void action(std::uint32_t id, std::uint32_t operation) noexcept = 0;
        virtual void launch(std::uint32_t program) noexcept = 0;
        virtual void replace() noexcept = 0;

      protected:
        ~Receiver() = default;
    };

    PanelChannel() = default;
    PanelChannel(const PanelChannel&) = delete;
    PanelChannel& operator=(const PanelChannel&) = delete;

    [[nodiscard]] bool install(wl_display* display) noexcept;
    /// Install before dispatching this client's first get_registry. Passing
    /// null revokes the role and releases its reservation immediately.
    void authorize(wl_client* client, Receiver* receiver, visor::base::RectI output) noexcept;
    [[nodiscard]] bool bound() const noexcept;
    [[nodiscard]] bool needs_snapshot() const noexcept;
    [[nodiscard]] bool menu_open() const noexcept;
    void dismiss() noexcept;
    [[nodiscard]] Surface::Frame frame() const noexcept;
    void begin_snapshot() const noexcept;
    void window(std::uint32_t id, const char* title, const char* app_id,
                std::uint32_t flags) const noexcept;
    void end_snapshot() noexcept;
    void click(visor::base::PointI local, std::uint32_t button) const noexcept;
    void notice(const char* message) const noexcept;

  private:
    struct Watch {
        wl_listener listener{};
        PanelChannel* owner = nullptr;
    } watch_;
    wl_client* allowed_ = nullptr;
    wl_resource* binding_ = nullptr;
    Receiver* receiver_ = nullptr;
    Surface* surface_ = nullptr;
    visor::base::RectI output_{};
    std::uint32_t edge_ = 0;
    int extent_ = 0;
    bool initial_ = false;
    bool menu_ = false;

    void update() const noexcept;
    void detach() noexcept;
    static void gone(wl_listener* listener, void* data) noexcept;
    static void bind(wl_client* client, void* data, std::uint32_t version,
                     std::uint32_t id) noexcept;
    static void unbind(wl_resource* resource) noexcept;
    static void attach(wl_client* client, wl_resource* resource, wl_resource* surface,
                       std::uint32_t edge, std::uint32_t extent) noexcept;
};

} // namespace vesper::wayland
