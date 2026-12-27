#include "protocol/wayland/shell.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string_view>

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <wayland-util.h>

#include "protocol/wayland/surface.hpp"
#include "xdg-shell-server-protocol.h"

namespace vesper::wayland {

std::size_t ShellBook::count() const noexcept {
    return count_;
}

std::uint32_t ShellBook::next_serial() noexcept {
    return ++next_serial_;
}

namespace {

ShellSurface* shell_of(wl_resource* resource) noexcept {
    return static_cast<ShellSurface*>(wl_resource_get_user_data(resource));
}

void copy_metadata(std::span<char> target, std::string_view text) noexcept {
    std::size_t size = std::min(target.size() - 1, text.size());
    // A truncated UTF-8 label must not end inside a multibyte character.
    while (size > 0 && size < text.size() &&
           (static_cast<unsigned char>(text[size]) & 0xc0U) == 0x80U) {
        --size;
    }
    if (size != 0) {
        std::memmove(target.data(), text.data(), size);
    }
    target[size] = '\0';
}

// --- the positioner: accepted and forgotten ------------------------------

void positioner_destroy(wl_client* /*client*/, wl_resource* resource) noexcept {
    wl_resource_destroy(resource);
}

void positioner_noop(wl_client* /*client*/, wl_resource* /*resource*/) noexcept {
    // The reactive word of the newer positioners: popups are a later
    // chapter, so the word is collected, never read.
}

void positioner_noop_ints(wl_client* /*client*/, wl_resource* /*resource*/, std::int32_t /*a*/,
                          std::int32_t /*b*/) noexcept {
    // Sizes and offsets place popups, and the desk hosts no popups yet.
}

void positioner_noop_rect(wl_client* /*client*/, wl_resource* /*resource*/, std::int32_t /*x*/,
                          std::int32_t /*y*/, std::int32_t /*width*/,
                          std::int32_t /*height*/) noexcept {}

void positioner_noop_uint(wl_client* /*client*/, wl_resource* /*resource*/,
                          std::uint32_t /*value*/) noexcept {
    // Anchor and gravity arrive as one enum word each: still a popup's
    // business.
}

// The version-3 serial word reads nowhere yet, but the slot still needs a
// body: a null slot aborts the compositor the day a guest sends it.
void positioner_noop_serial(wl_client* /*client*/, wl_resource* /*resource*/,
                            std::uint32_t /*serial*/) noexcept {}

const struct xdg_positioner_interface kPositionerTable = {
    .destroy = positioner_destroy,
    .set_size = positioner_noop_ints,
    .set_anchor_rect = positioner_noop_rect,
    .set_anchor = positioner_noop_uint,
    .set_gravity = positioner_noop_uint,
    .set_constraint_adjustment = positioner_noop_uint,
    .set_offset = positioner_noop_ints,
    .set_reactive = positioner_noop,
    .set_parent_size = positioner_noop_ints,
    .set_parent_configure = positioner_noop_serial,
};

// --- the wm_base words that need no shell state ----------------------------

void wm_base_destroy(wl_client* /*client*/, wl_resource* resource) noexcept {
    wl_resource_destroy(resource);
}

void wm_base_create_positioner(wl_client* client,
                               wl_resource* wm_base, // NOLINT(misc-const-correctness)
                               std::uint32_t id) noexcept {
    wl_resource* resource =
        wl_resource_create(client, &xdg_positioner_interface, wl_resource_get_version(wm_base), id);
    if (resource == nullptr) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kPositionerTable, nullptr, nullptr);
}

void wm_base_pong(wl_client* /*client*/, wl_resource* /*resource*/,
                  std::uint32_t /*serial*/) noexcept {
    // The desk sends no pings yet, so no pong carries news; the word is
    // accepted so a responsive guest never hears silence as an error.
}

const struct xdg_wm_base_interface kWmBaseTable = {
    .destroy = wm_base_destroy,
    .create_positioner = wm_base_create_positioner,
    .get_xdg_surface = ShellSurface::Wiring::wm_base_get_xdg_surface,
    .pong = wm_base_pong,
};

// --- the quiet xdg_surface words --------------------------------------------

void xdg_surface_get_popup(wl_client* /*client*/, wl_resource* xdg_surface, std::uint32_t /*id*/,
                           wl_resource* /*parent*/, wl_resource* /*positioner*/) noexcept {
    // Menus and tooltips are a later chapter; the honest word for one now
    // is an implementation error, not a silent misplace.
    wl_resource_post_error(xdg_surface, WL_DISPLAY_ERROR_IMPLEMENTATION,
                           "the desk hosts no popups yet");
}

void xdg_surface_set_window_geometry(wl_client* /*client*/, wl_resource* /*resource*/,
                                     std::int32_t /*x*/, std::int32_t /*y*/, std::int32_t /*width*/,
                                     std::int32_t /*height*/) noexcept {
    // The desk's geometry is the buffer's geometry; the guest's own window
    // math (shadows, decorations) has no pixels here to subtract.
}

const struct xdg_surface_interface kXdgSurfaceTable = {
    .destroy = ShellSurface::Wiring::xdg_surface_destroy_request,
    .get_toplevel = ShellSurface::Wiring::xdg_surface_get_toplevel,
    .get_popup = xdg_surface_get_popup,
    .set_window_geometry = xdg_surface_set_window_geometry,
    .ack_configure = ShellSurface::Wiring::xdg_surface_ack_configure,
};

// --- xdg_toplevel -------------------------------------------------------------

void toplevel_destroy_request(wl_client* /*client*/, wl_resource* resource) noexcept {
    wl_resource_destroy(resource);
}

template <StateRequest Request>
void toplevel_request(wl_client* /*client*/, wl_resource* resource) noexcept {
    ShellSurface::Wiring::toplevel_request(resource, Request);
}

void toplevel_set_fullscreen(wl_client* /*client*/, wl_resource* resource,
                             wl_resource* /*output*/) noexcept {
    // There is only one output, including when the preference is null.
    ShellSurface::Wiring::toplevel_request(resource, StateRequest::Fullscreen);
}

void toplevel_set_parent(wl_client* /*client*/, wl_resource* /*resource*/,
                         wl_resource* /*parent*/) noexcept {}

void toplevel_move(wl_client* /*client*/, wl_resource* /*resource*/, wl_resource* /*seat*/,
                   std::uint32_t /*serial*/) noexcept {
    // The desk drags by its own title band; a guest asking the desk to
    // move its window is filed under the same cabinet.
}

void toplevel_resize(wl_client* /*client*/, wl_resource* /*resource*/, wl_resource* /*seat*/,
                     std::uint32_t /*serial*/, std::uint32_t /*edges*/) noexcept {
    // Resizing is a later chapter (the desk's windows carry fixed faces
    // for now); the word is heard and filed.
}

void toplevel_size_hints(wl_client* /*client*/, wl_resource* /*resource*/, std::int32_t /*width*/,
                         std::int32_t /*height*/) noexcept {
    // Min and max size hints, the same filing cabinet.
}

void toplevel_show_window_menu(wl_client* /*client*/, wl_resource* /*resource*/,
                               wl_resource* /*seat*/, std::uint32_t /*serial*/, std::int32_t /*x*/,
                               std::int32_t /*y*/) noexcept {
    // No window menu exists to show.
}

const struct xdg_toplevel_interface kToplevelTable = {
    .destroy = toplevel_destroy_request,
    .set_parent = toplevel_set_parent,
    .set_title = ShellSurface::Wiring::toplevel_set_title,
    .set_app_id = ShellSurface::Wiring::toplevel_set_app_id,
    .show_window_menu = toplevel_show_window_menu,
    .move = toplevel_move,
    .resize = toplevel_resize,
    .set_max_size = toplevel_size_hints,
    .set_min_size = toplevel_size_hints,
    .set_maximized = toplevel_request<StateRequest::Maximize>,
    .unset_maximized = toplevel_request<StateRequest::Unmaximize>,
    .set_fullscreen = toplevel_set_fullscreen,
    .unset_fullscreen = toplevel_request<StateRequest::Unfullscreen>,
    .set_minimized = toplevel_request<StateRequest::Minimize>,
};

} // namespace

// --- ShellSurface, the desk's view ------------------------------------------

ShellSurface::~ShellSurface() {
    if (surface_ != nullptr) {
        surface_->detach_role(this);
    }
    unmap();
    if (book_ != nullptr) {
        book_->remove(this);
    }
}

void ShellSurface::unmap() noexcept {
    if (mapped_) {
        mapped_ = false;
        if (book_->hooks.on_unmap != nullptr) {
            book_->hooks.on_unmap(*this, book_->hooks.context);
        }
    }
}

ShellSurface* ShellSurface::adopt_xwindow(Surface& surface, ShellBook& book,
                                          const char* title) noexcept {
    auto* shell = new (std::nothrow) ShellSurface{};
    if (shell == nullptr || !book.add(shell)) {
        delete shell;
        return nullptr;
    }
    shell->book_ = &book;
    if (!surface.attach_role(&commit_notice, &surface_gone, shell)) {
        delete shell;
        return nullptr;
    }
    shell->surface_ = &surface;
    shell->acked_ = true; // X windows have no xdg configure handshake.
    shell->set_xwindow_metadata(title != nullptr ? title : "", {});
    // Either protocol stream may arrive first, including the first buffer.
    commit_notice(surface, shell);
    return shell;
}

const char* ShellSurface::title() const noexcept {
    return title_.data();
}

std::string_view ShellSurface::app_id() const noexcept {
    return app_id_.data();
}

std::optional<StateRequest> ShellSurface::take_state_request() noexcept {
    if (request_count_ == 0) {
        return std::nullopt;
    }
    const auto request = requests_.front();
    std::shift_left(requests_.begin(), requests_.begin() + request_count_, 1);
    --request_count_;
    // xdg-shell requires a reply even if policy keeps the current state.
    // Minimized has no corresponding xdg_toplevel state.
    needs_reply_ |= request != StateRequest::Minimize;
    return request;
}

int ShellSurface::width() const noexcept {
    return surface_ != nullptr ? surface_->frame().view.width : 0;
}

int ShellSurface::height() const noexcept {
    return surface_ != nullptr ? surface_->frame().view.height : 0;
}

bool ShellSurface::mapped() const noexcept {
    return mapped_;
}

Surface* ShellSurface::surface() const noexcept {
    return surface_;
}

void ShellSurface::set_close_handler(CloseHandler handler, void* context) noexcept {
    close_handler_ = handler;
    close_context_ = context;
}

void ShellSurface::set_resize_handler(ResizeHandler handler, void* context) noexcept {
    resize_handler_ = handler;
    resize_context_ = context;
    // An already committed X window can map during adoption, before its
    // bridge has installed the callback for the manager's first resize.
    if (handler != nullptr && xdg_surface_ == nullptr && desired_ &&
        (desired_->width != width() || desired_->height != height())) {
        handler(*this, desired_->width, desired_->height, context);
    }
}

void ShellSurface::set_xwindow_metadata(std::string_view title, std::string_view app_id) noexcept {
    copy_metadata(title_, title);
    copy_metadata(app_id_, app_id);
}

void ShellSurface::request_close() noexcept {
    if (toplevel_ != nullptr) {
        xdg_toplevel_send_close(toplevel_);
    } else if (close_handler_ != nullptr) {
        close_handler_(*this, close_context_);
    }
}

void ShellSurface::request_resize(int width, int height) noexcept {
    const auto state = desired_.value_or(Configuration{});
    configure(width, height, state.maximized, state.fullscreen, state.activated);
}

void ShellSurface::configure(int width, int height, bool maximized, bool fullscreen,
                             bool activated) noexcept {
    const Configuration next{
        .width = width,
        .height = height,
        .maximized = maximized,
        .fullscreen = fullscreen,
        .activated = activated,
    };
    if (xdg_surface_ == nullptr) {
        if (width <= 0 || height <= 0) {
            return;
        }
        const bool resized = desired_ ? width != desired_->width || height != desired_->height
                                      : width != this->width() || height != this->height();
        if (!resized) {
            return;
        }
        desired_ = next;
        if (resize_handler_ != nullptr) {
            resize_handler_(*this, width, height, resize_context_);
        }
        return;
    }
    if (toplevel_ == nullptr || (desired_ == next && !needs_reply_)) {
        return;
    }
    desired_ = next;
    needs_reply_ = false;
    send_configure();
}

void ShellSurface::send_configure() noexcept {
    deferred_ = pending_count_ == pending_serials_.size();
    if (deferred_ || !desired_) {
        return;
    }
    const Configuration& state = *desired_;
    std::array<std::uint32_t, 3> flags{};
    std::size_t count = 0;
    if (state.maximized) {
        flags[count++] = XDG_TOPLEVEL_STATE_MAXIMIZED;
    }
    if (state.fullscreen) {
        flags[count++] = XDG_TOPLEVEL_STATE_FULLSCREEN;
    }
    if (state.activated) {
        flags[count++] = XDG_TOPLEVEL_STATE_ACTIVATED;
    }
    wl_array states{
        .size = count * sizeof(flags.front()),
        .alloc = sizeof(flags),
        .data = flags.data(),
    };
    const auto serial = book_->next_serial();
    pending_serials_[pending_count_++] = serial;
    xdg_toplevel_send_configure(toplevel_, state.width, state.height, &states);
    xdg_surface_send_configure(xdg_surface_, serial);
}

void ShellSurface::reset_toplevel() noexcept {
    title_.front() = '\0';
    app_id_.front() = '\0';
    request_count_ = 0;
    needs_reply_ = false;
    desired_.reset();
    deferred_ = false;
}

void ShellSurface::commit_notice(Surface& surface, void* context) noexcept {
    auto* shell = static_cast<ShellSurface*>(context);
    const auto view = surface.frame().view;
    const bool content = view.words != nullptr;
    // X windows can also resize themselves. Suppress duplicates only while
    // our own resize is in flight, then compare against committed geometry.
    if (shell->xdg_surface_ == nullptr && shell->desired_ && shell->desired_->width == view.width &&
        shell->desired_->height == view.height) {
        shell->desired_.reset();
    }
    if (content && !shell->acked_) {
        // A buffer before any configure was acked is the one xdg mistake
        // the spec names a word for -- the birth commit itself is empty and
        // legal, so only a buffered commit counts as the mistake.
        wl_resource_post_error(shell->xdg_surface_, XDG_SURFACE_ERROR_UNCONFIGURED_BUFFER,
                               "a buffer committed before any configure");
        return;
    }
    const ShellHooks& hooks = shell->book_->hooks;
    if (content && !shell->mapped_) {
        shell->mapped_ = true;
        if (hooks.on_map != nullptr) {
            hooks.on_map(*shell, hooks.context);
        }
    } else if (!content && shell->mapped_) {
        shell->unmap();
        if (shell->toplevel_ != nullptr) {
            shell->reset_toplevel();
        }
    } else if (!content && shell->toplevel_ != nullptr && !shell->desired_) {
        // The initial empty commit asks for a configure. Leave the size to
        // the client until the window manager handles its queued requests.
        shell->request_resize(0, 0);
    }
}

void ShellSurface::surface_gone(Surface& /*surface*/, void* context) noexcept {
    auto* shell = static_cast<ShellSurface*>(context);
    shell->surface_ = nullptr;
    shell->unmap();
}

// --- ShellSurface::Wiring, the protocol tables' hands ----------------------

void ShellSurface::Wiring::wm_base_get_xdg_surface(wl_client* client, wl_resource* wm_base,
                                                   std::uint32_t id,
                                                   wl_resource* surface_resource) noexcept {
    auto* book = static_cast<ShellBook*>(wl_resource_get_user_data(wm_base));
    Surface* surface = surface_from_resource(surface_resource);
    if (surface == nullptr) {
        // This wm_base version carries no word for "not your surface", so
        // the honest answer is the display's own implementation error -- a
        // stranger's object is a stranger's object.
        wl_resource_post_error(wm_base, WL_DISPLAY_ERROR_IMPLEMENTATION,
                               "the surface is not one of this desk's");
        return;
    }
    wl_resource* resource =
        wl_resource_create(client, &xdg_surface_interface, wl_resource_get_version(wm_base), id);
    if (resource == nullptr) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* shell = new (std::nothrow) ShellSurface{};
    if (shell == nullptr || !book->add(shell)) {
        delete shell;
        wl_resource_destroy(resource);
        wl_client_post_no_memory(client);
        return;
    }
    // One role per surface: the attach itself refuses a second shell, and
    // the refusal is the wm_base role error, not an overwrite.
    if (!surface->attach_role(&ShellSurface::commit_notice, &ShellSurface::surface_gone, shell)) {
        book->remove(shell);
        delete shell;
        wl_resource_destroy(resource);
        wl_resource_post_error(wm_base, XDG_WM_BASE_ERROR_ROLE,
                               "the surface already carries a role");
        return;
    }
    shell->xdg_surface_ = resource;
    shell->surface_ = surface;
    shell->book_ = book;
    wl_resource_set_implementation(resource, &kXdgSurfaceTable, shell,
                                   &Wiring::xdg_surface_destroyed);
}

void ShellSurface::Wiring::xdg_surface_destroy_request(wl_client* /*client*/,
                                                       wl_resource* resource) noexcept {
    if (shell_of(resource)->toplevel_ != nullptr) {
        wl_resource_post_error(resource, XDG_SURFACE_ERROR_DEFUNCT_ROLE_OBJECT,
                               "destroy the toplevel before its xdg_surface");
        return;
    }
    wl_resource_destroy(resource);
}

void ShellSurface::Wiring::xdg_surface_destroyed(wl_resource* resource) noexcept {
    const auto* shell = shell_of(resource);
    // On disconnect libwayland can destroy the parent before the toplevel.
    // Detach its destroy callback's back pointer before freeing the shell.
    if (shell->toplevel_ != nullptr) {
        wl_resource_set_user_data(shell->toplevel_, nullptr);
    }
    delete shell;
}

void ShellSurface::Wiring::xdg_surface_get_toplevel(wl_client* client, wl_resource* xdg_surface,
                                                    std::uint32_t id) noexcept {
    ShellSurface* shell = shell_of(xdg_surface);
    if (shell->toplevel_ != nullptr) {
        // One toplevel per xdg_surface: a second ask is the protocol's own
        // already-constructed mistake.
        wl_resource_post_error(xdg_surface, XDG_SURFACE_ERROR_ALREADY_CONSTRUCTED,
                               "a toplevel already stands on this surface");
        return;
    }
    wl_resource* toplevel = wl_resource_create(client, &xdg_toplevel_interface,
                                               wl_resource_get_version(xdg_surface), id);
    if (toplevel == nullptr) {
        wl_client_post_no_memory(client);
        return;
    }
    shell->toplevel_ = toplevel;
    wl_resource_set_implementation(toplevel, &kToplevelTable, shell, &Wiring::toplevel_destroyed);
}

void ShellSurface::Wiring::toplevel_destroyed(wl_resource* resource) noexcept {
    auto* shell = shell_of(resource);
    if (shell == nullptr) {
        return; // xdg_surface was destroyed first during disconnect.
    }
    shell->toplevel_ = nullptr;
    shell->pending_count_ = 0;
    shell->acked_ = false;
    shell->unmap();
    shell->reset_toplevel();
}

void ShellSurface::Wiring::toplevel_set_title(wl_client* /*client*/, wl_resource* resource,
                                              const char* title) noexcept {
    copy_metadata(shell_of(resource)->title_, title != nullptr ? title : "");
}

void ShellSurface::Wiring::toplevel_set_app_id(wl_client* /*client*/, wl_resource* resource,
                                               const char* app_id) noexcept {
    copy_metadata(shell_of(resource)->app_id_, app_id != nullptr ? app_id : "");
}

void ShellSurface::Wiring::toplevel_request(wl_resource* resource, StateRequest request) noexcept {
    auto* shell = shell_of(resource);
    auto& requests = shell->requests_;
    auto& count = shell->request_count_;
    if (count == requests.size()) {
        // Bound pre-map bursts. Keep the last occurrence of each action in
        // order, so a flood of maximize requests cannot erase a minimize.
        count = 0;
        for (auto* it = requests.begin(); it != requests.end(); ++it) {
            if (std::find(it + 1, requests.end(), *it) == requests.end()) {
                requests[count++] = *it;
            }
        }
    }
    requests[count++] = request;
}

void ShellSurface::Wiring::xdg_surface_ack_configure(wl_client* /*client*/, wl_resource* resource,
                                                     std::uint32_t serial) noexcept {
    auto* shell = shell_of(resource);
    // Match in send order, not by numeric range: serials can wrap and other
    // surfaces share the counter. An ack consumes its entire prefix.
    auto* const first = shell->pending_serials_.data();
    auto* const end = first + shell->pending_count_;
    auto* const match = std::find(first, end, serial);
    if (match == end) {
        wl_resource_post_error(resource, XDG_SURFACE_ERROR_INVALID_SERIAL,
                               "no pending configure with serial %u", serial);
        return;
    }
    const auto* const kept_end = std::move(match + 1, end, first);
    shell->pending_count_ = static_cast<std::size_t>(kept_end - first);
    shell->acked_ = true;
    if (shell->deferred_) {
        shell->send_configure();
    }
}

// --- ShellBook ----------------------------------------------------------------

bool ShellBook::add(ShellSurface* shell) noexcept {
    if (count_ >= slots_.size()) {
        return false;
    }
    slots_[count_++] = shell;
    return true;
}

void ShellBook::remove(ShellSurface* shell) noexcept {
    for (std::size_t i = 0; i < count_; ++i) {
        if (slots_[i] == shell) {
            slots_[i] = slots_[count_ - 1];
            --count_;
            return;
        }
    }
}

ShellSurface* ShellBook::at(std::size_t index) const noexcept {
    return index < count_ ? slots_[index] : nullptr;
}

// --- the bind door --------------------------------------------------------------

void bind_wm_base(wl_client* client, void* data, std::uint32_t version, std::uint32_t id) noexcept {
    wl_resource* resource =
        wl_resource_create(client, &xdg_wm_base_interface, static_cast<int>(version), id);
    if (resource == nullptr) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kWmBaseTable, data, nullptr);
}

} // namespace vesper::wayland
