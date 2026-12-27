// One nested Wayland window hosts a display for independent applications.
// Only a shell launched on its own socketpair can list and control windows.
#include "compositor/output/host_output.hpp"
#include "compositor/render/software/software_renderer.hpp"
#include "fonts/title_font.hpp"
#include "fonts/ui_font.hpp"
#include "icons/desktop_icons.hpp"
#include "input/keymap.hpp"
#include "protocol/wayland/server.hpp"
#include "protocol/xwayland/xwayland.hpp"
#include "runtime/desktop_frame.hpp"
#include "runtime/shell_session.hpp"
#include "runtime/wayland_loop.hpp"
#include "shell/launcher.hpp"
#include "ui/desktop/desktop.hpp"
#include "ui/icon/icon.hpp"
#include "ui/style/style.hpp"
#include "ui/style/theme.hpp"
#include "ui/window_frame/window_frame.hpp"
#include "wm/window_manager.hpp"

#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/bindings/display.hpp"
#include "visor/bindings/host.hpp"
#include "visor/bindings/posix/spawn.hpp"
#include "visor/bindings/wayland/wayland_window_host.hpp"
#include "visor/canvas/color.hpp"
#include "visor/ui/dirty_regions.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/text.hpp"
#include "visor/ui/widgets/widget.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <print>
#include <system_error>
#include <utility>

namespace {
using vesper::desktop::Icon;
using vesper::desktop::WindowFrame;
using vesper::fonts::title::kTitleFont;
using vesper::fonts::ui::kUiFont;
using vesper::runtime::ShellSession;
using vesper::wm::WindowManager;
using visor::base::PointI;
using visor::base::RectI;
using visor::base::SizeI;
using visor::canvas::ColorRole;
namespace style = vesper::desktop::style;
namespace art = vesper::examples;

constexpr SizeI kScreen{.w = 1280, .h = 800};
constexpr RectI kOutput{.pos = {0, 0}, .size = kScreen};
constexpr RectI kFirstIcon{
    .pos = {16, 16},
    .size = {.w = style::kIconSlotWidth, .h = style::kIconSlotHeight},
};
constexpr std::array kWelcome{
    Icon::Layer{.art = &art::kWindowFrameArt, .ink = ColorRole::Accent},
    Icon::Layer{.art = &art::kWindowContentArt, .ink = ColorRole::Foreground},
};
constexpr std::array kFiles{
    Icon::Layer{.art = &art::kFolderArt, .ink = ColorRole::Accent},
    Icon::Layer{.art = &art::kFolderEdge, .ink = ColorRole::Foreground},
};
constexpr std::array kTerminal{
    Icon::Layer{.art = &art::kTermBodyArt, .ink = ColorRole::Muted},
    Icon::Layer{.art = &art::kTermGoldArt, .ink = ColorRole::Accent},
};

class Welcome final : public visor::ui::Widget {
  public:
    using Widget::Widget;

  protected:
    void on_draw(const visor::ui::Painter& painter) const noexcept override {
        const auto origin = bounds().pos;
        visor::ui::draw_text(painter, origin, kTitleFont, "Welcome to Vesper",
                             ColorRole::Foreground, 1);
        painter.fill({.pos = {origin.x, origin.y + 17}, .size = {.w = 155, .h = 1}},
                     ColorRole::Border);
        int y = origin.y + 25;
        for (const char* line : {
                 "Double-click FILES to browse.",
                 "Alt+Tab switches windows.",
                 "Apps switches the panel or Dock.",
             }) {
            visor::ui::draw_text(painter, PointI{origin.x, y}, kUiFont, line, ColorRole::Foreground,
                                 1);
            y += static_cast<int>(kUiFont.line_height) + 4;
        }
    }
};

/// Use the configured program, a flat installation, or the build tree. Never search PATH.
std::filesystem::path binary(const char* variable, const std::filesystem::path& relative) {
    if (const char* named = std::getenv(variable); named != nullptr && *named != '\0') {
        return named;
    }
    std::error_code error;
    const auto self = std::filesystem::read_symlink("/proc/self/exe", error);
    if (error) {
        return {};
    }
    const auto beside = self.parent_path() / relative.filename();
    return std::filesystem::is_regular_file(beside, error)
               ? beside
               : self.parent_path().parent_path() / relative;
}

struct Launch {
    ShellSession& session;
    std::uint32_t program;
};

struct Selection {
    Icon* current = nullptr;
    static void select(Icon& icon, void* context) noexcept {
        auto& selected = static_cast<Selection*>(context)->current;
        if (selected != nullptr && selected != &icon) {
            selected->set_selected(false);
        }
        selected = &icon;
        icon.set_selected(true);
    }
};

void focus_about(WindowFrame& frame, void* context) noexcept {
    static_cast<WindowManager*>(context)->release_focus();
    static_cast<void>(frame.raise());
    frame.set_active(true);
}

void fit_about(WindowFrame& frame, RectI area) noexcept {
    auto box = frame.bounds();
    box.pos.x = std::clamp(box.pos.x, area.pos.x, area.pos.x + area.size.w - box.size.w);
    box.pos.y = std::clamp(box.pos.y, area.pos.y, area.pos.y + area.size.h - box.size.h);
    frame.arrange(box, area, WindowFrame::Mode::Floating);
}
} // namespace

int main() {
    auto opened = visor::host::wayland::WaylandWindowHost::open(nullptr, kScreen.w, kScreen.h, 1,
                                                                visor::host::PixelFormat::XRGB8888);
    if (!opened) {
        std::println(stderr, "vesper-compositor: cannot open the outer Wayland display");
        return 1;
    }
    auto host = std::move(*opened);
    vesper::wayland::Server server;
    server.note_output_extent(kScreen.w, kScreen.h);
    const char* socket = server.publish_socket();
    if (socket == nullptr) {
        std::println(stderr, "vesper-compositor: cannot publish a display in XDG_RUNTIME_DIR");
        return 1;
    }
    const auto panel = binary("VESPER_PANEL", "apps/desktop_shell/vesper_panel");
    const auto dock = binary("VESPER_DOCK", "apps/desktop_shell/vesper_dock");
    const auto files = binary("VESPER_FILES", "apps/file_manager/vesper_files");
    const auto terminal = binary("VESPER_TERMINAL", "apps/terminal/vesper_terminal");
    const vesper::runtime::Programs programs{
        .panel = panel.c_str(),
        .dock = dock.c_str(),
        .files = files.c_str(),
        .terminal = terminal.c_str(),
        .display = socket,
    };

    // Keep local widgets alive until the guests have unmapped and returned focus.
    static vesper::compositor::SoftwareCanvas<kScreen> frame;
    visor::ui::DirtyRegions dirty{};
    vesper::desktop::Desktop desktop{kOutput, style::kColorDeskTheme};
    Welcome welcome{RectI{}};
    WindowFrame about{
        {.pos = {150, 60}, .size = {.w = 230, .h = 110}}, "About", kTitleFont, kOutput};
    Icon welcome_icon{kFirstIcon, kWelcome, "WELCOME", kUiFont};
    Selection selection;
    std::array<std::optional<Icon>, 2> icons{};
    WindowManager windows{desktop, server, kTitleFont};
    visor::host::HostTable birth = host.table();
    birth.spawn = &visor::host::spawn_via_posix;
    vesper::xwayland::XWayland bridge;
    const bool has_bridge = bridge.launch(server, birth);
    ShellSession session{server, windows, dirty, birth, kOutput, programs};
    about.set_on_focus(focus_about, &windows);
    struct About {
        WindowFrame& frame;
        WindowManager& windows;
    } opener{.frame = about, .windows = windows};
    welcome_icon.set_on_activate(
        [](Icon&, void* context) {
            const auto& target = *static_cast<const About*>(context);
            target.frame.set_visible(true);
            focus_about(target.frame, &target.windows);
        },
        &opener);
    welcome_icon.set_on_select(Selection::select, &selection);

    vesper::shell::Launcher launcher{{
        .pos = {kFirstIcon.pos.x, kFirstIcon.pos.y + style::kIconSlotHeight + style::kCaptionGap},
        .size = kFirstIcon.size,
    }};
    if (!desktop.add_child(&welcome_icon) ||
        !launcher.add({.caption = "FILES", .layers = kFiles, .path = programs.files, .argv = {}}) ||
        !launcher.add(
            {.caption = "TERMINAL", .layers = kTerminal, .path = programs.terminal, .argv = {}})) {
        return 1;
    }
    std::array actions{
        Launch{.session = session, .program = 0},
        Launch{.session = session, .program = 1},
    };
    for (std::size_t i = 0; i < launcher.count(); ++i) {
        const auto& entry = *launcher.at(i);
        auto& icon = icons[i].emplace(launcher.slot_for(i), entry.layers, entry.caption, kUiFont);
        icon.set_on_select(Selection::select, &selection);
        icon.set_on_activate(
            [](Icon&, void* context) {
                const auto& action = *static_cast<const Launch*>(context);
                action.session.open(action.program);
            },
            &actions[i]);
        if (!desktop.add_child(&icon)) {
            return 1;
        }
    }
    if (!about.initialize() || !about.set_content(&welcome) || !desktop.add_child(&about)) {
        return 1;
    }
    about.close();
    if (!session.start()) {
        std::println(stderr, "vesper-compositor: cannot start panel {}", panel.c_str());
    }
    if (has_bridge) {
        std::println("vesper-compositor: X bridge on DISPLAY={}", bridge.display());
    }
    std::println("vesper-compositor: published {}", socket);
    static_cast<void>(::fflush(stdout));

    vesper::input::TextFoldTable folded{host.table()};
    vesper::compositor::HostOutput output{host};
    vesper::compositor::SoftwareRenderer renderer{frame};
    vesper::runtime::DesktopFrame frames{desktop, dirty, renderer, output};
    vesper::runtime::WaylandLoop loop{
        server, windows, frames, folded.table(), has_bridge ? &bridge : nullptr, &session};
    auto work = kOutput;
    while (!host.close_requested()) {
        if (!loop.dispatch()) {
            std::println(stderr, "vesper-compositor: Wayland dispatch failed");
            return 1;
        }
        if (work != session.work_area()) {
            work = session.work_area();
            fit_about(about, work);
        }
        static_cast<void>(loop.present());
        loop.wait();
    }
    return 0;
}
