// Run the real panel, file manager and a program from a private directory.
// Only the outer display and its clock are synthetic. All input goes through
// the same event loop as the nested desktop, including the shell replacement.
#include "compositor/output/host_output.hpp"
#include "compositor/render/software/software_renderer.hpp"
#include "fake_color_host.hpp"
#include "fonts/title_font.hpp"
#include "protocol/wayland/panel_channel.hpp"
#include "protocol/wayland/server.hpp"
#include "runtime/desktop_frame.hpp"
#include "runtime/shell_session.hpp"
#include "runtime/wayland_loop.hpp"
#include "testing.hpp"
#include "ui/desktop/desktop.hpp"
#include "ui/style/theme.hpp"
#include "ui/window_frame/window_frame.hpp"
#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/bindings/events/key_words.hpp"
#include "visor/bindings/events/modifiers.hpp"
#include "visor/bindings/events/pointer_words.hpp"
#include "visor/ui/dirty_regions.hpp"
#include "wm/window_manager.hpp"

#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdlib.h> // NOLINT(modernize-deprecated-headers) -- POSIX setenv and mkdtemp
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <print>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {
using visor::base::PointI;
using visor::base::RectI;
using visor::base::SizeI;
using Clock = std::chrono::steady_clock;
constexpr SizeI kSize{.w = 1280, .h = 800};
constexpr RectI kOutput{.pos = {0, 0}, .size = kSize};

class Desk {
  public:
    vesper::host::FakeColorHost host{kSize.w, kSize.h};
    visor::ui::DirtyRegions dirty;
    vesper::desktop::Desktop desktop{kOutput, vesper::desktop::style::kColorDeskTheme};
    vesper::wayland::Server server;
    vesper::wm::WindowManager windows{desktop, server, vesper::fonts::title::kTitleFont};
    vesper::compositor::SoftwareCanvas<SizeI{.w = 1280, .h = 32}> canvas;
    vesper::compositor::SoftwareRenderer renderer{canvas};
    vesper::compositor::HostOutput output{host};
    vesper::runtime::DesktopFrame frames{desktop, dirty, renderer, output};
    const char* display = server.publish_socket();
    vesper::runtime::ShellSession session{server,
                                          windows,
                                          dirty,
                                          host.table(),
                                          kOutput,
                                          {
                                              .panel = VESPER_PANEL_PATH,
                                              .dock = VESPER_DOCK_PATH,
                                              .files = VESPER_FILES_PATH,
                                              .terminal = VESPER_TERMINAL_PATH,
                                              .display = display,
                                          }};
    vesper::runtime::WaylandLoop loop{server, windows, frames, host.table(), nullptr, &session};

    bool tick() {
        host.advance_ms(16);
        return loop.dispatch() && loop.present() != vesper::runtime::FrameResult::Retry;
    }

    template <typename Predicate>
    bool until(const char* step, Predicate ready) {
        const auto deadline = Clock::now() + std::chrono::seconds{4};
        do {
            if (!tick()) {
                break;
            }
            if (ready()) {
                return true;
            }
            pollfd fd{.fd = server.event_fd(), .events = POLLIN, .revents = 0};
            static_cast<void>(::poll(&fd, 1, 4));
        } while (Clock::now() < deadline);
        std::println(stderr, "Timeout: {} ({} windows, {} clients)", step, windows.window_count(),
                     server.client_count());
        return false;
    }

    bool click(PointI point, std::uint32_t button = 1) {
        return host.push_event(visor::host::PointerMove{.pos = point}) &&
               host.push_event(visor::host::PointerDown{.button = button, .pos = point}) &&
               host.push_event(visor::host::PointerUp{.button = button, .pos = point}) && tick();
    }

    bool key(std::uint32_t code, visor::host::Modifiers modifiers = {}) {
        return host.push_event(visor::host::KeyDown{.code = code, .modifiers = modifiers}) &&
               tick() &&
               host.push_event(visor::host::KeyUp{.code = code, .modifiers = modifiers}) && tick();
    }

    bool menu(int x) {
        const auto panel = session.image();
        if (!panel) {
            return false;
        }
        const auto origin = panel->bounds.pos;
        return click({origin.x + 48, origin.y + 22}) &&
               until("open menu", [&] { return server.panel().menu_open(); }) &&
               click({origin.x + x, origin.y + 22});
    }

    [[nodiscard]] const vesper::desktop::WindowFrame* frame(int index) const {
        return windows.frame_of(server.shell_surface(index));
    }
};

// Compare the actual composited readout with a literal 42 typed into this
// same Qt instance. This avoids coupling the test to installed fonts, theme
// colors or a screenshot. Repainting a pressed button is not a calculation.
using Readout = std::vector<std::uint32_t>;

Readout readout(const Desk& desk, int index) {
    const auto* frame = desk.frame(index);
    if (frame == nullptr || !frame->active()) {
        return {};
    }
    const auto area = frame->content_area();
    constexpr int inset = 10;
    constexpr int height = 84;
    const int width = area.size.w - (2 * inset);
    if (area.size.h < inset + height || width <= 0) {
        return {};
    }
    Readout pixels;
    pixels.reserve(static_cast<Readout::size_type>(width) * height);
    for (int y = inset; y < inset + height; ++y) {
        for (int x = inset; x < inset + width; ++x) {
            pixels.push_back(desk.host.get({area.pos.x + x, area.pos.y + y}));
        }
    }
    return pixels;
}

bool prepare_expression(Desk& desk, Readout& expected) {
    const auto zero = readout(desk, 1);
    if (zero.empty()) {
        return false;
    }
    const auto type = [&](std::uint32_t code) {
        const auto previous = readout(desk, 1);
        return desk.key(code) && desk.until("Qt digit or operator", [&] {
            const auto current = readout(desk, 1);
            return !current.empty() && current != previous;
        });
    };
    if (!type('4') || !type('2')) {
        return false;
    }
    expected = readout(desk, 1);
    if (expected == zero || !type(visor::host::kKeyBackspace) ||
        !type(visor::host::kKeyBackspace) || readout(desk, 1) != zero) {
        return false;
    }
    return type('5') && type('1') && type('-') && type('9') && readout(desk, 1) != expected;
}

bool exercise(Desk& desk, std::string_view input) {
    desk.server.note_output_extent(kSize.w, kSize.h);
    if (desk.display == nullptr || !desk.session.start() ||
        !desk.until("taskbar", [&] { return desk.session.work_area().size.h == 756; }) ||
        !desk.menu(140) || !desk.until("Files", [&] { return desk.frame(0) != nullptr; })) {
        return false;
    }
    const auto files = desk.windows.window_at(0);
    if (!files || files->app_id != "vesper.files" || !files->focused) {
        return false;
    }
    const auto first = desk.frame(0)->content_area().pos;
    const PointI row{first.x + 264, first.y + 88};
    // A dismissing press over Up must not visit the parent directory.
    const PointI up{first.x + 30, first.y + 26};
    const auto menu = [&] { return desk.server.panel().menu_open(); };
    const auto closed = [&] { return !menu(); };
    if (!desk.click({48, 778}) || !desk.until("Apps", menu) || !desk.click(up) ||
        !desk.until("dismiss outside", closed) || !desk.click({48, 778}) ||
        !desk.until("Apps again", menu) || !desk.key(KEY_ESC) || !desk.until("Escape", closed)) {
        return false;
    }
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
    if (!desk.click(row, visor::host::kPointerSecondary) || !desk.click(up) ||
        !desk.click(row, visor::host::kPointerSecondary) || !desk.key(KEY_ESC)) {
        return false;
    }
#endif
    if (!desk.click(row) || !desk.click(row) ||
        !desk.until("program launched from Files", [&] { return desk.frame(1) != nullptr; })) {
        return false;
    }
    const auto app = desk.windows.window_at(1);
    if (!app || !app->focused || app->id == files->id) {
        return false;
    }
    std::println("Files opened {}", app->title);
    Readout expected;
    if (!input.empty() && !prepare_expression(desk, expected)) {
        std::println(stderr, "Could not calibrate Qt readout or enter 51-9");
        return false;
    }
    const auto expression = input.empty() ? Readout{} : readout(desk, 1);
    if (!desk.menu(360) ||
        !desk.until("Dock", [&] { return desk.session.work_area().size.h == 736; })) {
        return false;
    }
    const auto same_app = desk.windows.window_at(1);
    if (!same_app || same_app->id != app->id || !same_app->focused) {
        return false;
    }
    if (!input.empty()) {
        const auto* calculator = desk.frame(1);
        if (calculator == nullptr || expression.empty() || readout(desk, 1) != expression) {
            std::println(stderr, "Qt expression changed while replacing the panel");
            return false;
        }
        // Center of '=' in the CFDesktop calculator at its default size.
        const auto at = calculator->content_area().pos;
        const bool sent = input == "--mouse" ? desk.click({at.x + 274, at.y + 305})
                                             : desk.key(visor::host::kKeyEnter);
        if (!sent || !desk.until("Qt 51-9 = 42", [&] { return readout(desk, 1) == expected; })) {
            return false;
        }
        std::println("{}: 51-9 matched the rendered 42 after switching to Dock", input);
    }
    const auto first_task = PointI{336 + 130, 736 + 22};
    if (!desk.click(first_task) || !desk.until("focus Files via new Dock", [&] {
            const auto info = desk.windows.window_at(0);
            return info && info->id == files->id && info->focused;
        })) {
        return false;
    }
    if (!desk.key(visor::host::kKeyTab, {.alt = true}) || desk.frame(1) == nullptr ||
        !desk.frame(1)->active() || !desk.key(visor::host::kKeyTab, {.alt = true})) {
        return false;
    }
    if (desk.frame(0) == nullptr || !desk.frame(0)->active()) {
        return false;
    }
    const auto close = desk.frame(0)->close_box().pos;
    if (!desk.click({close.x + 2, close.y + 2}) || !desk.until("Files closed, child remains", [&] {
            const auto info = desk.windows.window_at(0);
            return desk.windows.window_count() == 1 && info && info->id == app->id && info->focused;
        })) {
        return false;
    }
    if (!desk.menu(360) ||
        !desk.until("taskbar restored", [&] { return desk.session.work_area().size.h == 756; })) {
        return false;
    }
    if (!desk.click({130, 778}) || !desk.until("minimize", [&] {
            const auto info = desk.windows.window_at(0);
            return info && info->minimized;
        })) {
        return false;
    }
    if (!desk.click({130, 778}) ||
        !desk.until("restore",
                    [&] {
                        const auto info = desk.windows.window_at(0);
                        return info && info->id == app->id && !info->minimized && info->focused;
                    }) ||
        desk.frame(0) == nullptr) {
        return false;
    }
    if (!input.empty() &&
        !desk.until("restored Qt result", [&] { return readout(desk, 0) == expected; })) {
        return false;
    }
    const auto quit = desk.frame(0)->close_box().pos;
    return desk.click({quit.x + 2, quit.y + 2}) && desk.until("close program", [&] {
        return desk.windows.window_count() == 0 && desk.server.client_count() == 1;
    }) && desk.host.rejected_count() == 0;
}

} // namespace

int main(int argc, const char* const* argv) {
    const std::string_view input = argc == 3 ? argv[2] : "";
    const bool calculator = input == "--mouse" || input == "--keyboard";
    if ((argc != 2 && !calculator) || !std::filesystem::path{argv[1]}.is_absolute() ||
        ::access(argv[1], X_OK) != 0) {
        std::println(stderr, "Expected: <absolute program path> [--mouse|--keyboard]");
        return 2;
    }
    std::string pattern{"/tmp/vesper-session-XXXXXX"};
    const char* root = ::mkdtemp(pattern.data());
    if (root == nullptr) {
        return 2;
    }
    const auto folder = std::filesystem::path{root} / "Applications";
    const auto demo = folder / "Demo program";
    std::error_code error;
    if (!std::filesystem::create_directory(folder, error) ||
        ::symlink(argv[1], demo.c_str()) != 0 || ::setenv("XDG_RUNTIME_DIR", root, 1) != 0 ||
        ::setenv("VESPER_FILES_ROOT", folder.c_str(), 1) != 0) {
        return 2;
    }
    {
        Desk desk;
        VESPER_CHECK(exercise(desk, input));
    }
    // Remove only the exact fixture link and empty directories, never its target.
    VESPER_CHECK_EQ(::unlink(demo.c_str()), 0);
    VESPER_CHECK_EQ(::rmdir(folder.c_str()), 0);
    VESPER_CHECK_EQ(::rmdir(root), 0);
    return vesper::testing::failure_count() == 0 ? 0 : 1;
}
