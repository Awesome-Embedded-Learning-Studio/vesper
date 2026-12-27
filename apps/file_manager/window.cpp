// Visor's pinned WaylandWindowHost has a fixed title and size. This client
// keeps the Visor painter and key mapping, but handles xdg configure itself.
#include "base/shared_memory.hpp"
#include "file_manager/view.hpp"

#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/bindings/events/key_words.hpp"
#include "visor/bindings/events/modifiers.hpp"
#include "visor/bindings/wayland/event_wire.hpp"
#include "visor/bindings/wayland/key_repeat.hpp"
#include "visor/canvas/pixel_traits.hpp"
#include "visor/ui/canvas_painter.hpp"

#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <variant> // IWYU pragma: keep

// NOLINTBEGIN(misc-include-cleaner) -- generated Wayland listener declarations
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include <wayland-util.h>

#include "xdg-shell-client-protocol.h"

namespace {

using visor::base::PointI;
using visor::base::RectI;
using visor::base::SizeI;
namespace wire = visor::host::wayland;

// A borrowed, bounded canvas over the released shm plane. There is no second
// full-size software image to copy, nor a fixed allocation at maximum size.
struct Plane {
    using Traits = visor::canvas::Xrgb8888Traits;
    using Pixel = Traits::Pixel;
    static constexpr int kWidth = 4096;
    static constexpr int kHeight = 2160;
    RectI bounds;
    Pixel* data;

    [[nodiscard]] bool set(PointI at, Pixel pixel) const noexcept {
        if (!bounds.contains(at)) {
            return false;
        }
        data[(at.y * bounds.size.w) + at.x] = pixel;
        return true;
    }
    [[nodiscard]] Pixel get(PointI at) const noexcept {
        return bounds.contains(at) ? data[(at.y * bounds.size.w) + at.x] : 0;
    }
};

struct Buffer {
    wl_buffer* handle = nullptr;
    bool available = true;
};

const wl_buffer_listener kBuffer{
    .release = [](void* data, wl_buffer*) { static_cast<Buffer*>(data)->available = true; },
};

struct Window {
    Window() = default;
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    ~Window();
    bool open();
    void reset_buffers();
    bool resize();
    void paint();
    bool run();

    vesper::files::View view;
    wl_display* display = nullptr;
    wl_compositor* compositor = nullptr;
    wl_shm* shm = nullptr;
    xdg_wm_base* base = nullptr;
    wl_surface* surface = nullptr;
    xdg_surface* role = nullptr;
    xdg_toplevel* toplevel = nullptr;
    wl_seat* seat = nullptr;
    wl_keyboard* keyboard = nullptr;
    wl_pointer* pointer = nullptr;
    std::array<Buffer, 2> buffers{};
    vesper::base::SharedMemory memory;
    SizeI size{};
    SizeI requested = vesper::files::kInitialSize;
    SizeI configured{};
    PointI cursor;
    wire::KeyRepeat repeat;
    visor::host::Modifiers modifiers{};
    bool repeating = false;
    bool closed = false;
    bool dirty = true;
};

std::uint64_t now_us() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

Window& window(void* data) {
    return *static_cast<Window*>(data);
}

const wl_keyboard_listener kKeyboard{
    .keymap = [](void*, wl_keyboard*, std::uint32_t, int fd, std::uint32_t) { ::close(fd); },
    .enter = [](void*, wl_keyboard*, std::uint32_t, wl_surface*, wl_array*) {},
    .leave =
        [](void* data, wl_keyboard*, std::uint32_t, wl_surface*) {
            auto& win = window(data);
            win.repeat.cancel();
            win.repeating = false;
            win.view.blur();
            win.dirty = true;
            win.modifiers = {};
        },
    .key =
        [](void* data, wl_keyboard*, std::uint32_t, std::uint32_t, std::uint32_t raw,
           std::uint32_t state) {
            auto& win = window(data);
            const bool down = state == WL_KEYBOARD_KEY_STATE_PRESSED;
            const auto event = wire::translate_key(raw, down, win.modifiers);
            if (!event) {
                return;
            }
            const auto code = down ? std::get<visor::host::KeyDown>(*event).code
                                   : std::get<visor::host::KeyUp>(*event).code;
            // A held Enter must not run a second program after changing folders.
            if (code == visor::host::kKeyDown || code == visor::host::kKeyUp) {
                win.repeat.key(code, down, !win.modifiers.alt, now_us());
                win.repeating = down && !win.modifiers.alt;
            }
            if (down) {
                win.view.key(code, win.modifiers);
                win.dirty = true;
            }
        },
    .modifiers =
        [](void* data, wl_keyboard*, std::uint32_t, std::uint32_t depressed, std::uint32_t,
           std::uint32_t,
           std::uint32_t) { window(data).modifiers = wire::translate_modifiers(depressed); },
    .repeat_info = [](void* data, wl_keyboard*, std::int32_t rate,
                      std::int32_t delay) { window(data).repeat.configure(rate, delay, now_us()); },
};

const wl_pointer_listener kPointer{
    .enter = [](void* data, wl_pointer*, std::uint32_t, wl_surface*, wl_fixed_t x,
                wl_fixed_t y) { window(data).cursor = {wl_fixed_to_int(x), wl_fixed_to_int(y)}; },
    .leave = [](void* data, wl_pointer*, std::uint32_t,
                wl_surface*) { window(data).view.cancel_press(); },
    .motion =
        [](void* data, wl_pointer*, std::uint32_t, wl_fixed_t x, wl_fixed_t y) {
            auto& win = window(data);
            win.cursor = {wl_fixed_to_int(x), wl_fixed_to_int(y)};
            win.dirty = win.view.drag(win.cursor) || win.dirty;
        },
    .button =
        [](void* data, wl_pointer*, std::uint32_t, std::uint32_t time, std::uint32_t button,
           std::uint32_t state) {
            if (button == wire::kButtonLeft || button == wire::kButtonRight) {
                auto& win = window(data);
                win.view.button(win.cursor, button == wire::kButtonLeft,
                                state == WL_POINTER_BUTTON_STATE_PRESSED, time);
                win.dirty = true;
            }
        },
    .axis =
        [](void* data, wl_pointer*, std::uint32_t, std::uint32_t axis, wl_fixed_t distance) {
            if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && distance != 0) {
                auto& win = window(data);
                const int steps = wl_fixed_to_int(distance) / 10;
                const int direction = distance < 0 ? -1 : 1;
                win.view.wheel(win.cursor, steps != 0 ? steps : direction);
                win.dirty = true;
            }
        },
    // Bind seat v4: a single axis event, no second discrete/frame path.
    .frame = nullptr,
    .axis_source = nullptr,
    .axis_stop = nullptr,
    .axis_discrete = nullptr,
    .axis_value120 = nullptr,
    .axis_relative_direction = nullptr,
    .warp = nullptr,
};

const wl_seat_listener kSeat{
    .capabilities =
        [](void* data, wl_seat* seat, std::uint32_t caps) {
            auto& win = window(data);
            if ((caps & WL_SEAT_CAPABILITY_POINTER) != 0 && win.pointer == nullptr) {
                win.pointer = wl_seat_get_pointer(seat);
                wl_pointer_add_listener(win.pointer, &kPointer, data);
            }
            if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0 && win.keyboard == nullptr) {
                win.keyboard = wl_seat_get_keyboard(seat);
                wl_keyboard_add_listener(win.keyboard, &kKeyboard, data);
            }
        },
    .name = [](void*, wl_seat*, const char*) {},
};

const wl_registry_listener kRegistry{
    .global =
        [](void* data, wl_registry* registry, std::uint32_t name, const char* type,
           std::uint32_t version) {
            auto& win = window(data);
            const auto bind = [&]<typename T>(T*& target, const wl_interface& interface,
                                              std::uint32_t limit = 1) {
                if (target == nullptr && std::strcmp(type, interface.name) == 0) {
                    target = static_cast<T*>(
                        wl_registry_bind(registry, name, &interface, std::min(version, limit)));
                }
            };
            bind(win.compositor, wl_compositor_interface);
            bind(win.shm, wl_shm_interface);
            bind(win.base, xdg_wm_base_interface);
            bind(win.seat, wl_seat_interface, 4);
        },
    .global_remove = [](void*, wl_registry*, std::uint32_t) {},
};

const xdg_wm_base_listener kBase{
    .ping = [](void*, xdg_wm_base* base, std::uint32_t serial) { xdg_wm_base_pong(base, serial); },
};

const xdg_surface_listener kRole{
    .configure =
        [](void* data, xdg_surface* role, std::uint32_t serial) {
            xdg_surface_ack_configure(role, serial);
            auto& win = window(data);
            win.configured = win.requested;
            win.dirty = true;
        },
};

const xdg_toplevel_listener kToplevel{
    .configure =
        [](void* data, xdg_toplevel*, std::int32_t width, std::int32_t height, wl_array*) {
            if (width > 0 && height > 0) {
                window(data).requested = {
                    .w = std::clamp(width, 320, Plane::kWidth),
                    .h = std::clamp(height, 160, Plane::kHeight),
                };
            }
        },
    .close = [](void* data, xdg_toplevel*) { window(data).closed = true; },
    .configure_bounds = nullptr,
    .wm_capabilities = nullptr,
};

bool Window::open() {
    display = wl_display_connect(nullptr);
    if (display == nullptr) {
        return false;
    }
    wl_registry* registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &kRegistry, this);
    const int result = wl_display_roundtrip(display);
    wl_registry_destroy(registry);
    if (result < 0 || compositor == nullptr || shm == nullptr || base == nullptr ||
        seat == nullptr) {
        return false;
    }
    xdg_wm_base_add_listener(base, &kBase, this);
    wl_seat_add_listener(seat, &kSeat, this);
    surface = wl_compositor_create_surface(compositor);
    role = xdg_wm_base_get_xdg_surface(base, surface);
    xdg_surface_add_listener(role, &kRole, this);
    toplevel = xdg_surface_get_toplevel(role);
    xdg_toplevel_add_listener(toplevel, &kToplevel, this);
    xdg_toplevel_set_title(toplevel, "Files");
    xdg_toplevel_set_app_id(toplevel, "vesper.files");
    xdg_toplevel_set_min_size(toplevel, 320, 160);
    wl_surface_commit(surface);
    return true;
}

void Window::reset_buffers() {
    for (auto& buffer : buffers) {
        if (buffer.handle != nullptr) {
            wl_buffer_destroy(buffer.handle);
            buffer = {};
        }
    }
}

Window::~Window() {
    reset_buffers();
    const auto drop = [](auto* proxy) {
        if (proxy != nullptr) {
            wl_proxy_destroy(reinterpret_cast<wl_proxy*>(proxy));
        }
    };
    drop(toplevel);
    drop(role);
    drop(surface);
    drop(keyboard);
    drop(pointer);
    drop(seat);
    drop(base);
    drop(shm);
    drop(compositor);
    if (display != nullptr) {
        wl_display_disconnect(display);
    }
}

bool Window::resize() {
    reset_buffers();
    size = configured;
    view.resize(size);
    const int bytes = size.w * size.h * 8;
    const int fd = memory.create("vesper-files", bytes);
    if (fd < 0) {
        return false;
    }
    auto* pool = wl_shm_create_pool(shm, fd, bytes);
    ::close(fd);
    if (pool == nullptr) {
        return false;
    }
    int offset = 0;
    for (auto& buffer : buffers) {
        buffer.handle = wl_shm_pool_create_buffer(pool, offset, size.w, size.h, size.w * 4,
                                                  WL_SHM_FORMAT_XRGB8888);
        if (buffer.handle == nullptr) {
            wl_shm_pool_destroy(pool);
            return false;
        }
        wl_buffer_add_listener(buffer.handle, &kBuffer, &buffer);
        offset += bytes / 2;
    }
    wl_shm_pool_destroy(pool);
    return true;
}

void Window::paint() {
    for (std::size_t i = 0; i < buffers.size(); ++i) {
        auto& buffer = buffers[i];
        if (!buffer.available) {
            continue;
        }
        auto* words = static_cast<std::uint32_t*>(memory.data());
        Plane plane{.bounds = {.size = size}, .data = words + (i * size.w * size.h)};
        const visor::ui::CanvasPainter<Plane> painter{plane, plane.bounds, vesper::files::theme()};
        view.draw(painter);
        wl_surface_attach(surface, buffer.handle, 0, 0);
        wl_surface_damage(surface, 0, 0, size.w, size.h);
        wl_surface_commit(surface);
        buffer.available = false;
        dirty = false;
        return;
    }
}

bool Window::run() {
    while (!closed) {
        if (auto code = repeat.poll(now_us())) {
            view.key(*code, modifiers);
            dirty = true;
        }
        dirty = view.tick() || dirty;
        if (configured != size && !resize()) {
            return false;
        }
        if (dirty && memory.data() != nullptr) {
            paint();
        }
        pollfd waiter{.fd = wl_display_get_fd(display), .events = POLLIN, .revents = 0};
        if (wl_display_flush(display) < 0) {
            if (errno != EAGAIN) {
                break;
            }
            waiter.events = POLLIN | POLLOUT;
        }
        const int idle_timeout = view.busy() ? 80 : -1;
        const int timeout = repeating ? 20 : idle_timeout;
        const int result = ::poll(&waiter, 1, timeout);
        if (result < 0 && errno != EINTR) {
            return false;
        }
        constexpr unsigned readable = POLLIN | POLLHUP | POLLERR;
        if (result > 0 && (static_cast<unsigned>(waiter.revents) & readable) != 0 &&
            wl_display_dispatch(display) < 0) {
            break;
        }
    }
    return true;
}

} // namespace
// NOLINTEND(misc-include-cleaner)

int main() {
    Window window;
    if (!window.open()) {
        std::println(stderr, "vesper_files: cannot connect to a Wayland desktop");
        return 1;
    }
    if (!window.run()) {
        std::println(stderr, "vesper_files: cannot present the file list");
        return 1;
    }
    return 0;
}
