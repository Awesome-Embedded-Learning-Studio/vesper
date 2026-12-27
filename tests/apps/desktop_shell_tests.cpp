#include "desktop_shell/panel.hpp"
#include "testing.hpp"
#include "vesper-shell-v1-client-protocol.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using vesper::panel::Command;
using vesper::panel::Panel;
using vesper::panel::Style;
using vesper::panel::Window;
using Kind = Command::Kind;

void check_panel(Style style) {
    Panel panel{style};
    const int width = panel.width(1280);
    VESPER_CHECK_EQ(width, style == Style::Dock ? 608 : 1280);
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width * panel.height()));
    const auto draw = [&] { panel.draw(pixels, width, "12:34"); };
    const auto click = [&](int x, std::uint32_t button = 1) {
        const Command result = panel.click({x, 22}, button);
        draw();
        return result;
    };
    draw();
    VESPER_CHECK_EQ(pixels.front() == 0, style == Style::Dock);
    click(48);
    VESPER_CHECK(click(140) == (Command{Kind::Launch, VESPER_SHELL_V1_PROGRAM_FILES}));
    click(48);
    VESPER_CHECK(click(250) == (Command{Kind::Launch, VESPER_SHELL_V1_PROGRAM_TERMINAL}));
    click(48);
    VESPER_CHECK(click(360) == (Command{Kind::Replace}));

    std::vector<Window> windows{
        {.id = 7, .title = "Files", .app_id = "files", .flags = VESPER_SHELL_V1_FLAGS_MINIMIZED},
        {
            .id = 2,
            .title = "Terminal",
            .app_id = "terminal",
            .flags = VESPER_SHELL_V1_FLAGS_FOCUSED,
        },
    };
    VESPER_CHECK(panel.publish(windows));
    draw();
    VESPER_CHECK(click(130) == (Command{Kind::Act, VESPER_SHELL_V1_ACTION_MINIMIZE, 2}));
    click(130, 3);
    VESPER_CHECK(click(360) == (Command{Kind::Act, VESPER_SHELL_V1_ACTION_MAXIMIZE, 2}));
    click(width - 150);
    VESPER_CHECK(click(130) == (Command{Kind::Act, VESPER_SHELL_V1_ACTION_ACTIVATE, 7}));
    const auto before = pixels;
    panel.notice("Opened Files", "12:32");
    panel.notice("Opened Terminal", "12:33");
    draw();
    VESPER_CHECK(pixels != before);
    click(width - 88);
    const auto newest = pixels;
    click(width - 24);
    VESPER_CHECK(pixels != newest);
    click(48);
    VESPER_CHECK(pixels == before);

    panel.notice(std::string(250, 'A') + " 中文", "12:34");
    draw();
    click(width - 88);
    const auto first_part = pixels;
    click(width - 24);
    VESPER_CHECK(pixels != first_part);
    click(width - 52);
    VESPER_CHECK(pixels == first_part);
    click(48);

    windows.clear();
    for (std::uint32_t i = 1; i <= 30; ++i) {
        windows.push_back({.id = i, .title = std::to_string(i), .app_id = "", .flags = 0});
    }
    VESPER_CHECK(panel.publish(windows));
    draw();
    click(width - 198);
    const auto later = click(130);
    VESPER_CHECK_EQ(later.kind, Kind::Act);
    VESPER_CHECK(later.window > 1);
    VESPER_CHECK(click(130) == later);
    VESPER_CHECK(click(-1) == Command{});
    VESPER_CHECK(click(width) == Command{});
}

} // namespace

int main() {
    check_panel(Style::Taskbar);
    check_panel(Style::Dock);
    return vesper::testing::failure_count() == 0 ? 0 : 1;
}
