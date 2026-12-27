#include "panel.hpp"

#include "base/shared_memory.hpp"

#include <poll.h>
#include <unistd.h>

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

#include "vesper-shell-v1-client-protocol.h"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <print>
#include <span>
#include <string>
#include <vector>

namespace vesper::panel {
namespace {

struct Clock {
    std::string text;
    int timeout_ms;
};

Clock local_clock() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    std::array<char, 6> label{};
    if (::localtime_r(&now, &local) == nullptr ||
        std::strftime(label.data(), label.size(), "%H:%M", &local) == 0) {
        return {.text = "--:--", .timeout_ms = 60000};
    }
    return {.text = label.data(), .timeout_ms = (60 - (local.tm_sec % 60)) * 1000};
}

struct Buffer {
    base::SharedMemory memory;
    wl_buffer* handle = nullptr;
    std::span<std::uint32_t> pixels;
    bool busy = false;

    void reset() noexcept {
        if (handle != nullptr) {
            wl_buffer_destroy(handle);
            handle = nullptr;
        }
        pixels = {};
    }

    // One memfd per buffer lets a resize replace just the released plane.
    // Vesper copies on commit, so a second plane is only needed under load.
    bool prepare(wl_shm* shm, int width, int height, bool alpha) noexcept {
        const auto words = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        if (handle != nullptr && pixels.size() == words) {
            return true;
        }
        reset();
        const auto bytes = static_cast<std::int32_t>(words * sizeof(std::uint32_t));
        const int fd = memory.create("vesper-panel", bytes);
        if (fd < 0) {
            return false;
        }
        pixels = {static_cast<std::uint32_t*>(memory.data()), words};
        wl_shm_pool* pool = wl_shm_create_pool(shm, fd, bytes);
        ::close(fd);
        if (pool == nullptr) {
            return false;
        }
        const auto format = alpha ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888;
        handle = wl_shm_pool_create_buffer(pool, 0, width, height, width * 4, format);
        wl_shm_pool_destroy(pool);
        static constexpr wl_buffer_listener listener{
            .release = [](void* data, wl_buffer*) { static_cast<Buffer*>(data)->busy = false; },
        };
        return handle != nullptr && wl_buffer_add_listener(handle, &listener, this) == 0;
    }
};

struct Client {
    explicit Client(Style style) : panel{style}, alpha{style == Style::Dock} {}
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    ~Client() {
        for (Buffer& buffer : buffers) {
            buffer.reset();
        }
        if (shell != nullptr) {
            vesper_shell_v1_destroy(shell);
        }
        if (surface != nullptr) {
            wl_surface_destroy(surface);
        }
        if (shm != nullptr) {
            wl_shm_destroy(shm);
        }
        if (compositor != nullptr) {
            wl_compositor_destroy(compositor);
        }
        if (display != nullptr) {
            wl_display_disconnect(display);
        }
    }

    Panel panel;
    bool alpha;
    wl_display* display = nullptr;
    wl_compositor* compositor = nullptr;
    wl_shm* shm = nullptr;
    wl_surface* surface = nullptr;
    vesper_shell_v1* shell = nullptr;
    std::vector<Window> pending;
    std::array<Buffer, 2> buffers{};
    std::string clock;
    int width = 0;
    bool dirty = false;
    bool menu = false;

    void click(int x, int y, std::uint32_t button) {
        const Command command = panel.click({x, y}, button);
        switch (command.kind) {
            case Command::Kind::Act:
                vesper_shell_v1_act(shell, command.window, command.value);
                break;
            case Command::Kind::Launch:
                vesper_shell_v1_launch(shell, command.value);
                break;
            case Command::Kind::Replace:
                vesper_shell_v1_replace(shell);
                break;
            default:
                break;
        }
        dirty = true;
    }

    bool paint(const std::string& time) {
        if (width == 0 || (!dirty && time == clock)) {
            return true;
        }
        for (Buffer& buffer : buffers) {
            if (buffer.busy) {
                continue;
            }
            if (!buffer.prepare(shm, width, panel.height(), alpha)) {
                return false;
            }
            panel.draw(buffer.pixels, width, time);
            if (panel.menu_open() != menu) {
                menu = panel.menu_open();
                vesper_shell_v1_set_menu(shell, menu ? 1U : 0U);
            }
            wl_surface_attach(surface, buffer.handle, 0, 0);
            wl_surface_damage(surface, 0, 0, width, panel.height());
            wl_surface_commit(surface);
            buffer.busy = true;
            clock = time;
            dirty = false;
            break;
        }
        return true;
    }
};

const vesper_shell_v1_listener kShell{
    .output =
        [](void* data, vesper_shell_v1*, std::int32_t width, std::int32_t height) {
            auto& client = *static_cast<Client*>(data);
            const int next = client.panel.width(width);
            if (next < 240 || height / 2 < client.panel.height()) {
                client.width = -1;
            } else if (client.width != next) {
                client.width = next;
                client.dirty = true;
            }
        },
    .reset = [](void* data, vesper_shell_v1*) { static_cast<Client*>(data)->pending.clear(); },
    .window =
        [](void* data, vesper_shell_v1*, std::uint32_t id, const char* title, const char* app_id,
           std::uint32_t flags) {
            static_cast<Client*>(data)->pending.push_back(
                {.id = id, .title = title, .app_id = app_id, .flags = flags});
        },
    .done =
        [](void* data, vesper_shell_v1*) {
            auto& client = *static_cast<Client*>(data);
            if (client.panel.publish(client.pending)) {
                client.dirty = true;
            }
        },
    .click = [](void* data, vesper_shell_v1*, std::int32_t x, std::int32_t y,
                std::uint32_t button) { static_cast<Client*>(data)->click(x, y, button); },
    .notice =
        [](void* data, vesper_shell_v1*, const char* message) {
            auto& client = *static_cast<Client*>(data);
            client.panel.notice(message, local_clock().text);
            client.dirty = true;
        },
    .dismiss =
        [](void* data, vesper_shell_v1*) {
            auto& client = *static_cast<Client*>(data);
            client.panel.dismiss();
            client.dirty = true;
        },
};

const wl_registry_listener kRegistry{
    .global =
        [](void* data, wl_registry* registry, std::uint32_t name, const char* interface,
           std::uint32_t) {
            auto& client = *static_cast<Client*>(data);
            if (std::strcmp(interface, "wl_compositor") == 0) {
                client.compositor = static_cast<wl_compositor*>(
                    wl_registry_bind(registry, name, &wl_compositor_interface, 1));
            } else if (std::strcmp(interface, "wl_shm") == 0) {
                client.shm =
                    static_cast<wl_shm*>(wl_registry_bind(registry, name, &wl_shm_interface, 1));
            } else if (std::strcmp(interface, "vesper_shell_v1") == 0) {
                client.shell = static_cast<vesper_shell_v1*>(
                    wl_registry_bind(registry, name, &vesper_shell_v1_interface, 1));
                if (client.shell != nullptr) {
                    vesper_shell_v1_add_listener(client.shell, &kShell, &client);
                }
            }
        },
    .global_remove = [](void*, wl_registry*, std::uint32_t) {},
};

// Single-threaded and using only the default queue. Sleep until the next
// minute or a Wayland event, and retry a blocked flush on POLLOUT.
bool wait_for_events(wl_display* display, int timeout_ms) {
    pollfd fd{.fd = wl_display_get_fd(display), .events = POLLIN, .revents = 0};
    if (wl_display_flush(display) < 0) {
        if (errno != EAGAIN) {
            return false;
        }
        fd.events = POLLIN | POLLOUT;
    }
    if (::poll(&fd, 1, timeout_ms) < 0) {
        return errno == EINTR;
    }
    const auto ready = static_cast<unsigned>(fd.revents);
    constexpr unsigned errors = POLLHUP | POLLERR | POLLNVAL;
    if ((ready & errors) != 0) {
        return false;
    }
    return (ready & POLLIN) == 0 || wl_display_dispatch(display) >= 0;
}

} // namespace

int run(Style style) {
    Client client{style};
    client.display = wl_display_connect(nullptr);
    if (client.display == nullptr) {
        std::println(stderr, "vesper shell: cannot connect to the Wayland display");
        return 1;
    }
    wl_registry* registry = wl_display_get_registry(client.display);
    if (registry == nullptr) {
        return 1;
    }
    wl_registry_add_listener(registry, &kRegistry, &client);
    const int result = wl_display_roundtrip(client.display);
    wl_registry_destroy(registry);
    if (result < 0 || client.compositor == nullptr || client.shm == nullptr ||
        client.shell == nullptr) {
        std::println(stderr, "vesper shell: run as the compositor's configured shell "
                             "(requires wl_compositor, wl_shm and vesper_shell_v1)");
        return 1;
    }
    client.surface = wl_compositor_create_surface(client.compositor);
    if (client.surface == nullptr) {
        return 1;
    }
    vesper_shell_v1_attach(client.shell, client.surface, VESPER_SHELL_V1_EDGE_BOTTOM,
                           static_cast<std::uint32_t>(client.panel.height()));
    while (wl_display_dispatch_pending(client.display) >= 0) {
        const Clock now = local_clock();
        if (client.width < 0) {
            std::println(stderr, "vesper shell: output too small for this panel");
            return 1;
        }
        if (!client.paint(now.text)) {
            std::println(stderr, "vesper shell: cannot allocate shared buffer");
            return 1;
        }
        if (!wait_for_events(client.display, now.timeout_ms)) {
            break;
        }
    }
    return 0;
}

} // namespace vesper::panel
