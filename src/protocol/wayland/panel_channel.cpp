#include "protocol/wayland/panel_channel.hpp"

#include "protocol/wayland/surface.hpp"
#include "vesper-shell-v1-server-protocol.h"
#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"

#include <cstdint>
#include <utility>
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <wayland-util.h>

namespace vesper::wayland {

bool PanelChannel::bound() const noexcept {
    return binding_ != nullptr;
}

bool PanelChannel::needs_snapshot() const noexcept {
    return initial_;
}

bool PanelChannel::menu_open() const noexcept {
    return menu_;
}

namespace {

PanelChannel& channel(wl_resource* resource) noexcept {
    return *static_cast<PanelChannel*>(wl_resource_get_user_data(resource));
}

} // namespace

bool PanelChannel::install(wl_display* display) noexcept {
    // The same filter is applied to registry advertisements and bind requests.
    wl_display_set_global_filter(
        display,
        [](const wl_client* client, const wl_global* global, void* data) {
            return wl_global_get_interface(global) != &vesper_shell_v1_interface ||
                   static_cast<const PanelChannel*>(data)->allowed_ == client;
        },
        this);
    return wl_global_create(display, &vesper_shell_v1_interface, 1, this, bind) != nullptr;
}

void PanelChannel::authorize(wl_client* client, Receiver* receiver,
                             visor::base::RectI output) noexcept {
    if (allowed_ != nullptr) {
        wl_list_remove(&watch_.listener.link);
        allowed_ = nullptr;
    }
    if (binding_ != nullptr) {
        wl_resource_destroy(binding_);
    }
    receiver_ = receiver;
    output_ = output;
    if (client != nullptr && receiver != nullptr) {
        allowed_ = client;
        watch_.owner = this;
        watch_.listener.notify = gone;
        wl_client_add_destroy_listener(client, &watch_.listener);
    }
}

void PanelChannel::gone(wl_listener* listener, void* /*data*/) noexcept {
    const Watch* watch = nullptr;
    watch = wl_container_of(listener, watch, listener);
    wl_list_remove(&listener->link);
    watch->owner->allowed_ = nullptr;
    // Client teardown owns the destruction of the binding and its surfaces.
}

void PanelChannel::bind(wl_client* client, void* data, std::uint32_t /*version*/,
                        std::uint32_t id) noexcept {
    auto& self = *static_cast<PanelChannel*>(data);
    if (self.allowed_ != client || self.binding_ != nullptr) {
        wl_client_post_implementation_error(client, "unavailable panel binding");
        return;
    }
    self.binding_ = wl_resource_create(client, &vesper_shell_v1_interface, 1, id);
    if (self.binding_ == nullptr) {
        wl_client_post_no_memory(client);
        return;
    }
    static constexpr struct vesper_shell_v1_interface requests{
        .destroy = [](wl_client*, wl_resource* resource) { wl_resource_destroy(resource); },
        .attach = attach,
        .act = [](wl_client*, wl_resource* resource, std::uint32_t window_id,
                  std::uint32_t op) { channel(resource).receiver_->action(window_id, op); },
        .launch = [](wl_client*, wl_resource* resource,
                     std::uint32_t program) { channel(resource).receiver_->launch(program); },
        .replace = [](wl_client*,
                      wl_resource* resource) { channel(resource).receiver_->replace(); },
        .set_menu =
            [](wl_client*, wl_resource* resource, std::uint32_t open) {
                auto& self = channel(resource);
                self.menu_ = self.surface_ != nullptr && open == 1;
            },
    };
    wl_resource_set_implementation(self.binding_, &requests, data, unbind);
    self.initial_ = true;
    vesper_shell_v1_send_output(self.binding_, self.output_.size.w, self.output_.size.h);
}

void PanelChannel::unbind(wl_resource* resource) noexcept {
    auto& self = channel(resource);
    self.binding_ = nullptr;
    self.initial_ = false;
    self.detach();
}

void PanelChannel::detach() noexcept {
    menu_ = false;
    if (surface_ != nullptr) {
        surface_->detach_role(this);
        surface_ = nullptr;
        receiver_->panel_changed({}, output_);
    }
}

void PanelChannel::attach(wl_client* /*client*/, wl_resource* resource, wl_resource* surface,
                          std::uint32_t edge, std::uint32_t extent) noexcept {
    auto& self = channel(resource);
    auto* target = surface_from_resource(surface);
    const auto size = self.output_.size;
    const int across = edge <= VESPER_SHELL_V1_EDGE_TOP ? size.h : size.w;
    if (edge > VESPER_SHELL_V1_EDGE_RIGHT || extent == 0 || across <= 0 ||
        std::cmp_greater(extent, across / 2) || self.surface_ != nullptr || target == nullptr ||
        target->frame().view.words != nullptr ||
        !target->attach_role(
            [](Surface&, void* context) noexcept {
                static_cast<const PanelChannel*>(context)->update();
            },
            [](Surface&, void* context) noexcept { static_cast<PanelChannel*>(context)->detach(); },
            &self)) {
        wl_resource_post_error(resource, WL_DISPLAY_ERROR_INVALID_OBJECT,
                               "invalid panel role or reservation");
        return;
    }
    self.edge_ = edge;
    self.extent_ = static_cast<int>(extent);
    self.surface_ = target;
}

void PanelChannel::update() const noexcept {
    const auto view = frame().view;
    if (view.words == nullptr) {
        receiver_->panel_changed({}, output_);
        return;
    }
    const bool horizontal = edge_ <= VESPER_SHELL_V1_EDGE_TOP;
    if (view.width > output_.size.w || view.height > output_.size.h ||
        (horizontal ? view.height : view.width) != extent_) {
        receiver_->panel_changed({}, output_);
        wl_resource_post_error(binding_, WL_DISPLAY_ERROR_INVALID_OBJECT,
                               "panel does not fit reserved strip");
        return;
    }
    auto work = output_;
    visor::base::RectI bounds{.pos = output_.pos, .size = {.w = view.width, .h = view.height}};
    if (horizontal) {
        bounds.pos.x += (work.size.w - view.width) / 2;
        work.size.h -= extent_;
        if (edge_ == VESPER_SHELL_V1_EDGE_BOTTOM) {
            bounds.pos.y += work.size.h;
        } else {
            work.pos.y += extent_;
        }
    } else {
        bounds.pos.y += (work.size.h - view.height) / 2;
        work.size.w -= extent_;
        if (edge_ == VESPER_SHELL_V1_EDGE_RIGHT) {
            bounds.pos.x += work.size.w;
        } else {
            work.pos.x += extent_;
        }
    }
    receiver_->panel_changed(bounds, work);
}

Surface::Frame PanelChannel::frame() const noexcept {
    return surface_ != nullptr ? surface_->frame() : Surface::Frame{};
}

void PanelChannel::begin_snapshot() const noexcept {
    vesper_shell_v1_send_reset(binding_);
}

void PanelChannel::window(std::uint32_t id, const char* title, const char* app_id,
                          std::uint32_t flags) const noexcept {
    vesper_shell_v1_send_window(binding_, id, title, app_id, flags);
}

void PanelChannel::end_snapshot() noexcept {
    vesper_shell_v1_send_done(binding_);
    initial_ = false;
}

void PanelChannel::click(visor::base::PointI local, std::uint32_t button) const noexcept {
    if (bound()) {
        vesper_shell_v1_send_click(binding_, local.x, local.y, button);
    }
}

void PanelChannel::dismiss() noexcept {
    if (menu_ && bound()) {
        // Until set_menu(0) arrives the old menu is still on screen. A
        // second outside press must not reach a window underneath it.
        vesper_shell_v1_send_dismiss(binding_);
    }
}

void PanelChannel::notice(const char* message) const noexcept {
    if (bound()) {
        vesper_shell_v1_send_notice(binding_, message);
    }
}

} // namespace vesper::wayland
