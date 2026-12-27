#include "cases.hpp"
#include "protocol/wayland/server.hpp"
#include "protocol/wayland/shell.hpp"
#include "protocol/xwayland/xwayland.hpp"

#include "testing.hpp"
#include "ui/window_frame/window_frame.hpp"
#include "visor/bindings/host.hpp"
#include "visor/bindings/posix/spawn.hpp"
#include "wm/window_manager.hpp"

#include "fake_color_host.hpp"
#include "fonts/demo_font.hpp"
#include "ui/desktop/desktop.hpp"
#include "ui/style/theme.hpp"

#include "compositor/output/host_output.hpp"
#include "compositor/render/software/software_renderer.hpp"
#include "runtime/desktop_frame.hpp"
#include "runtime/wayland_loop.hpp"
#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/ui/dirty_regions.hpp"

#include <sys/wait.h>
#include <unistd.h>
#include <xcb/xcb.h>
#include <xcb/xproto.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <print>
#include <string_view>

// The C-name headers the fork/kill family lives in: the modernize lane
// wants their C++ spellings and the include lane wants these, so the two
// fight over the same lines and the lines opt out.
// NOLINTBEGIN(modernize-deprecated-headers,misc-include-cleaner)
#include <signal.h>
#include <stdlib.h>
// NOLINTEND(modernize-deprecated-headers,misc-include-cleaner)

namespace {

using vesper::desktop::Desktop;
using vesper::desktop::WindowFrame;
using vesper::host::FakeColorHost;
using vesper::wayland::Server;
using vesper::wayland::ShellSurface;
using vesper::wm::WindowManager;
using vesper::xwayland::XWayland;
using visor::base::PointI;
using visor::base::RectI;
using visor::base::SizeI;

constexpr SizeI kScreen{.w = 320, .h = 256};
constexpr RectI kScreenBounds{.pos = PointI{0, 0}, .size = kScreen};
using Strip = vesper::compositor::SoftwareCanvas<SizeI{.w = 320, .h = 64}>;

// The desk's amber, the word the X guest draws and the judgment reads.
constexpr std::uint32_t kAmber = 0xffc9'8a2dU;

void run_readiness_timeout_tests() {
    const char* original = std::getenv("VESPER_XWAYLAND");
    std::array<char, 4096> saved{};
    if (original != nullptr) {
        static_cast<void>(std::snprintf(saved.data(), saved.size(), "%s", original));
    }
    static_cast<void>(::setenv("VESPER_XWAYLAND", "/proc/self/exe", 1));
    Server server;
    XWayland bridge;
    // The unwired stance first: a table without the fourth slot cannot
    // birth, and the bridge says so at the door.
    VESPER_CHECK(!bridge.launch(server, visor::host::HostTable{}));
    // The wired stance with a never-ready stand-in: the birth succeeds,
    // the displayfd word never arrives, and the budget reclaims all.
    visor::host::HostTable birth;
    birth.spawn = &visor::host::spawn_via_posix;
    const auto started = std::chrono::steady_clock::now();
    VESPER_CHECK(!bridge.launch(server, birth));
    const auto elapsed = std::chrono::steady_clock::now() - started;
    VESPER_CHECK(elapsed < std::chrono::seconds{5});
    VESPER_CHECK(!bridge.alive());
    VESPER_CHECK_EQ(bridge.event_fd(), -1);
    VESPER_CHECK_EQ(server.client_count(), 0);
    if (original != nullptr) {
        static_cast<void>(::setenv("VESPER_XWAYLAND", saved.data(), 1));
    } else {
        static_cast<void>(::unsetenv("VESPER_XWAYLAND"));
    }
}

/// Where the bridge and its X guest sit, when the machine carries them.
const char* xwayland_binary() noexcept {
    const char* override = std::getenv("VESPER_XWAYLAND");
    return override != nullptr && override[0] != '\0' ? override : "/usr/bin/Xwayland";
}

const char* xhello_binary() noexcept {
    const char* override = std::getenv("VESPER_XHELLO");
    return override != nullptr && override[0] != '\0' ? override : "../examples/xhello";
}

// Use our own X client to change properties after mapping and to exercise
// both resize entry points. No external X application is needed here.
void run_xwindow_tests(Server& server, XWayland& bridge, const auto& round) {
    using std::literals::operator""sv;
    auto* connection = xcb_connect(bridge.display(), nullptr);
    if (xcb_connection_has_error(connection) != 0) {
        VESPER_CHECK(false);
        xcb_disconnect(connection);
        return;
    }
    const auto intern = [&](std::string_view name) {
        const auto cookie =
            xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(name.size()), name.data());
        auto* reply = xcb_intern_atom_reply(connection, cookie, nullptr);
        const xcb_atom_t atom = reply != nullptr ? reply->atom : XCB_NONE;
        std::free(reply);
        return atom;
    };
    const auto net_name = intern("_NET_WM_NAME");
    const auto gtk_app_id = intern("_GTK_APPLICATION_ID");
    const auto utf8 = intern("UTF8_STRING");
    const auto* screen = xcb_setup_roots_iterator(xcb_get_setup(connection)).data;
    const auto window = xcb_generate_id(connection);
    const std::array<std::uint32_t, 2> attributes{
        screen->black_pixel,
        XCB_EVENT_MASK_STRUCTURE_NOTIFY,
    };
    xcb_create_window(connection, XCB_COPY_FROM_PARENT, window, screen->root, 0, 0, 96, 64, 0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual,
                      XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, attributes.data());
    const auto set = [&](xcb_atom_t property, xcb_atom_t type, std::string_view value) {
        xcb_change_property(connection, XCB_PROP_MODE_REPLACE, window, property, type, 8,
                            static_cast<std::uint32_t>(value.size()), value.data());
    };
    const auto until = [&](const auto& ready) {
        xcb_flush(connection);
        for (int attempt = 0; attempt < 200; ++attempt) {
            round();
            if (ready()) {
                return true;
            }
            ::usleep(10'000);
        }
        return false;
    };
    set(XCB_ATOM_WM_NAME, XCB_ATOM_STRING, "Fallback");
    set(net_name, utf8, "Amber");
    set(XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, "instance\0AmberApp\0"sv);
    xcb_map_window(connection, window);
    const bool mapped = until([&] {
        const auto* shell = server.shell_surface(0);
        return bridge.owns(shell) && shell->mapped();
    });
    VESPER_CHECK(mapped);
    if (mapped) {
        auto* shell = server.shell_surface(0);
        const auto resized = [&](int width, int height) {
            SizeI notified{};
            const bool committed = until([&] {
                while (auto* event = xcb_poll_for_event(connection)) {
                    if (event->response_type == XCB_CONFIGURE_NOTIFY) {
                        const auto* configure =
                            reinterpret_cast<const xcb_configure_notify_event_t*>(event);
                        notified = {.w = configure->width, .h = configure->height};
                        // Repaint on resize like a real client. Shrinking a
                        // window need not expose any new background pixels.
                        xcb_clear_area(connection, 0, window, 0, 0, 0, 0);
                        xcb_flush(connection);
                    }
                    std::free(event);
                }
                return notified.w == width && notified.h == height && bridge.owns(shell) &&
                       shell->width() == width && shell->height() == height;
            });
            if (!committed) {
                std::println(
                    stderr, "resize expected {}x{}, X11 notified {}x{}, Wayland committed {}x{}",
                    width, height, notified.w, notified.h, bridge.owns(shell) ? shell->width() : 0,
                    bridge.owns(shell) ? shell->height() : 0);
            }
            return committed;
        };
        VESPER_CHECK_EQ(std::string_view{shell->title()}, "Amber");
        VESPER_CHECK_EQ(shell->app_id(), "AmberApp");
        set(gtk_app_id, utf8, "org.vesper.Amber");
        VESPER_CHECK(
            until([&] { return bridge.owns(shell) && shell->app_id() == "org.vesper.Amber"; }));
        xcb_delete_property(connection, window, gtk_app_id);
        set(net_name, utf8, "Blue");
        set(XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, "blue\0\0"sv);
        VESPER_CHECK(until([&] {
            return bridge.owns(shell) && std::string_view{shell->title()} == "Blue" &&
                   shell->app_id() == "blue";
        }));
        xcb_delete_property(connection, window, net_name);
        xcb_delete_property(connection, window, XCB_ATOM_WM_CLASS);
        VESPER_CHECK(until([&] {
            return bridge.owns(shell) && std::string_view{shell->title()} == "Fallback" &&
                   shell->app_id().empty();
        }));
        if (bridge.owns(shell)) {
            shell->request_resize(128, 80);
            VESPER_CHECK(resized(128, 80));
        }
        if (bridge.owns(shell)) {
            shell->configure(96, 64, false, false, true);
            VESPER_CHECK(resized(96, 64));
        }
        // If the application changes its own size, restoring the previous
        // dimensions is no longer a duplicate request.
        const std::array<std::uint32_t, 2> size{108, 72};
        xcb_configure_window(connection, window, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT,
                             size.data());
        VESPER_CHECK(resized(108, 72));
        if (bridge.owns(shell)) {
            shell->request_resize(96, 64);
            VESPER_CHECK(resized(96, 64));
        }
    }
    xcb_destroy_window(connection, window);
    VESPER_CHECK(until([&] { return server.shell_surface_count() == 0; }));
    xcb_disconnect(connection);
}

void run_live_bridge_tests() {
    // The C5 judgment, live: a real Xwayland process, a real X11 program,
    // one amber face on the desk and one graceful goodbye. The judgment is
    // loud about a missing Xwayland rather than quietly green -- the
    // environment owes the binary (arch: xorg-xwayland), the desk owes the
    // rest.
    if (::access(xwayland_binary(), X_OK) != 0) {
        std::println("SKIP compositor/xwayland: no Xwayland at {} (install xorg-xwayland to arm)",
                     xwayland_binary());
        return;
    }
    FakeColorHost host{320, 256};
    visor::ui::DirtyRegions dirty{};
    Strip strip{};
    Desktop desktop{kScreenBounds, vesper::desktop::style::kColorDeskTheme};
    Server server;
    WindowManager desk{desktop, server, vesper::fonts::kDemoFont};
    XWayland bridge;
    vesper::compositor::SoftwareRenderer renderer{strip};
    vesper::compositor::HostOutput output{host};
    vesper::runtime::DesktopFrame frames{desktop, dirty, renderer, output, 0};

    server.note_output_extent(kScreen.w, kScreen.h);
    const bool launched = bridge.launch(server, host.table());
    VESPER_CHECK(launched);
    if (!launched) {
        return;
    }
    VESPER_CHECK(!bridge.owns(nullptr));
    const bool running = bridge.alive();
    VESPER_CHECK(running);
    if (!running) {
        std::println(stderr, "FAIL compositor/xwayland: Xwayland died at birth");
        return;
    }
    vesper::runtime::WaylandLoop loop{server, desk, frames, host.table(), &bridge};

    const auto round = [&] {
        host.advance_ms(10);
        VESPER_CHECK(loop.dispatch());
        VESPER_CHECK(loop.present() != vesper::runtime::FrameResult::Retry);
    };
    run_xwindow_tests(server, bridge, round);
    if (::access(xhello_binary(), X_OK) != 0) {
        std::println("SKIP compositor/xwayland: no xhello at {} (build the examples first)",
                     xhello_binary());
        return;
    }

    // The X guest, pointed at the display the bridge took.
    std::array<char, 32> display_env{};
    static_cast<void>(
        std::snprintf(display_env.data(), display_env.size(), "DISPLAY=%s", bridge.display()));
    const auto guest = ::fork();
    if (guest == 0) {
        static_cast<void>(::putenv(display_env.data()));
        ::execl(xhello_binary(), "xhello", static_cast<char*>(nullptr));
        _exit(127);
    }
    VESPER_CHECK(guest > 0);
    if (guest < 0) {
        return;
    }

    ShellSurface* hello = nullptr;
    for (int waited = 0; waited < 400 && hello == nullptr; ++waited) {
        round();
        ::usleep(20'000);
        for (int i = 0; i < server.shell_surface_count(); ++i) {
            ShellSurface* candidate = server.shell_surface(i);
            if (candidate != nullptr && candidate->mapped() && bridge.owns(candidate)) {
                hello = candidate;
            }
        }
    }
    VESPER_CHECK(hello != nullptr);
    VESPER_CHECK(bridge.owns(hello));
    if (hello == nullptr) {
        static_cast<void>(::kill(guest, SIGKILL));
        static_cast<void>(::waitpid(guest, nullptr, 0));
        return;
    }

    // The amber face, pixel for pixel, through the whole bridge.
    const WindowFrame* window = desk.frame_of(hello);
    VESPER_CHECK(window != nullptr);
    round();
    round();
    bool amber_found = false;
    if (window != nullptr) {
        const RectI content = window->content_area();
        for (int y = content.pos.y + 8; y < content.pos.y + 56 && !amber_found; y += 4) {
            for (int x = content.pos.x + 8; x < content.pos.x + 88; x += 4) {
                if (host.get(PointI{x, y}) == kAmber) {
                    amber_found = true;
                    break;
                }
            }
        }
    }
    VESPER_CHECK(amber_found);

    // The graceful goodbye: the desk's close word for an X face rides
    // WM_DELETE_WINDOW (the same route the close box takes), the guest
    // leaves, the window comes down.
    hello->request_close();
    bool closed = false;
    for (int waited = 0; waited < 400 && !closed; ++waited) {
        round();
        ::usleep(20'000);
        if (!bridge.owns(hello)) {
            closed = true;
        }
    }
    int status = 0;
    auto exited = ::waitpid(guest, &status, WNOHANG);
    for (int waited = 0; waited < 100 && exited == 0; ++waited) {
        ::usleep(10'000);
        exited = ::waitpid(guest, &status, WNOHANG);
    }
    VESPER_CHECK_EQ(exited, guest);
    VESPER_CHECK(WIFEXITED(status));
    VESPER_CHECK_EQ(WEXITSTATUS(status), 0);
    if (exited == 0) {
        static_cast<void>(::kill(guest, SIGKILL));
        static_cast<void>(::waitpid(guest, nullptr, 0));
    }
    VESPER_CHECK(closed);
}

} // namespace

void run_compositor_xwayland_tests() {
    run_readiness_timeout_tests();
    run_live_bridge_tests();
}
