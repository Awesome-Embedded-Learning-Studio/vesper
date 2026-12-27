#include "protocol/lane.hpp"
#include "protocol/wayland/panel_channel.hpp"
#include "protocol/wayland/server.hpp"
#include "runtime/guest_spawn.hpp"
#include "testing.hpp"
#include "vesper-shell-v1-client-protocol.h"
#include "visor/base/geometry/rect.hpp"
#include "visor/bindings/host.hpp"
#include "visor/bindings/posix/spawn.hpp"

#include <wayland-server-core.h>

#include <chrono>
#include <cstdint>
#include <optional>

namespace {

using visor::base::RectI;
constexpr RectI kOutput{.pos = {}, .size = {.w = 1280, .h = 800}};

struct Receiver final : vesper::wayland::PanelChannel::Receiver {
    RectI area{};
    RectI work_area{};
    std::uint32_t window = 0;
    std::optional<std::uint32_t> operation;
    std::optional<std::uint32_t> program;
    bool switched = false;

    void panel_changed(RectI bounds, RectI work) noexcept override {
        area = bounds;
        work_area = work;
    }
    void action(std::uint32_t id, std::uint32_t op) noexcept override {
        window = id;
        operation = op;
    }
    void launch(std::uint32_t app) noexcept override { program = app; }
    void replace() noexcept override { switched = true; }
};

template <typename Predicate>
bool await(vesper::wayland::Server& server, Predicate done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
    while (!done()) {
        server.flush_clients();
        if (std::chrono::steady_clock::now() >= deadline || !server.dispatch(10)) {
            return false;
        }
        server.end_frame();
    }
    return true;
}

void exercise(const char* path, RectI expected, bool alpha) {
    // Keep the receiver alive through the server's final disconnect callbacks.
    Receiver receiver;
    vesper::testing::Lane lane;
    VESPER_CHECK(lane.up);
    if (!lane.up) {
        return;
    }
    auto& server = lane.server;
    auto& channel = server.panel();
    server.note_output_extent(kOutput.size.w, kOutput.size.h);
    visor::host::HostTable host{};
    host.spawn = &visor::host::spawn_via_posix;
    vesper::runtime::GuestSpawn shell;
    VESPER_CHECK(shell.launch(server, host, path, {}));
    if (shell.client() == nullptr) {
        return;
    }
    channel.authorize(shell.client(), &receiver, kOutput);
    VESPER_CHECK(await(server, [&] { return !receiver.area.is_empty(); }));
    VESPER_CHECK_EQ(receiver.area, expected);
    VESPER_CHECK_EQ(receiver.work_area.size.h, kOutput.size.h - expected.size.h);
    VESPER_CHECK_EQ(channel.frame().view.has_alpha, alpha);
    VESPER_CHECK_EQ(server.shell_surface_count(), 0);
    VESPER_CHECK(channel.needs_snapshot());
    if (!channel.bound()) {
        return;
    }

    // A second, ordinary connection to this same live display still sees
    // the public compositor, but never the panel's privileged global.
    VESPER_CHECK(lane.client.survey_globals(server));
    VESPER_CHECK(lane.client.find_global("wl_compositor") != nullptr);
    VESPER_CHECK(lane.client.find_global("vesper_shell_v1") == nullptr);

    const auto initial = channel.frame().epoch;
    channel.begin_snapshot();
    channel.window(3, "Terminal", "terminal", VESPER_SHELL_V1_FLAGS_FOCUSED);
    channel.window(5, "Files", "files", VESPER_SHELL_V1_FLAGS_MINIMIZED);
    channel.end_snapshot();
    VESPER_CHECK(await(server, [&] { return channel.frame().epoch > initial; }));

    // Each menu step waits for the client to submit its new hit targets.
    const auto click = [&](int x, std::uint32_t button = 1) {
        const auto before = channel.frame().epoch;
        channel.click({x, 22}, button);
        VESPER_CHECK(await(server, [&] { return channel.frame().epoch > before; }));
    };
    click(130);
    VESPER_CHECK_EQ(receiver.window, 3U);
    VESPER_CHECK_EQ(receiver.operation, VESPER_SHELL_V1_ACTION_MINIMIZE);
    click(130, 3);
    VESPER_CHECK(channel.menu_open());
    const auto before_dismiss = channel.frame().epoch;
    channel.dismiss();
    VESPER_CHECK(await(server, [&] { return channel.frame().epoch > before_dismiss; }));
    VESPER_CHECK(!channel.menu_open());
    click(130, 3);
    click(360);
    VESPER_CHECK(!channel.menu_open());
    VESPER_CHECK_EQ(receiver.operation, VESPER_SHELL_V1_ACTION_MAXIMIZE);
    click(expected.size.w - 150);
    click(130);
    VESPER_CHECK_EQ(receiver.window, 5U);
    VESPER_CHECK_EQ(receiver.operation, VESPER_SHELL_V1_ACTION_ACTIVATE);

    click(48);
    click(250);
    VESPER_CHECK_EQ(receiver.program, VESPER_SHELL_V1_PROGRAM_TERMINAL);
    click(48);
    click(140);
    VESPER_CHECK_EQ(receiver.program, VESPER_SHELL_V1_PROGRAM_FILES);

    const auto before_notice = channel.frame().epoch;
    channel.notice("Starting Files");
    VESPER_CHECK(await(server, [&] { return channel.frame().epoch > before_notice; }));
    click(expected.size.w - 88);
    click(48); // Back from history.
    click(48);
    click(360);
    VESPER_CHECK(receiver.switched);

    if (shell.client() != nullptr) {
        wl_client_destroy(shell.client());
    }
    VESPER_CHECK(!channel.bound());
    VESPER_CHECK(receiver.area.is_empty());
    VESPER_CHECK_EQ(receiver.work_area, kOutput);
    VESPER_CHECK(await(server, [&] { return !shell.alive(); }));
}

} // namespace

int main() {
    exercise(VESPER_PANEL_PATH, {.pos = {0, 756}, .size = {.w = 1280, .h = 44}}, false);
    exercise(VESPER_DOCK_PATH, {.pos = {336, 736}, .size = {.w = 608, .h = 64}}, true);
    return vesper::testing::failure_count() == 0 ? 0 : 1;
}
