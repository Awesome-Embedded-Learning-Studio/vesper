#include "cases.hpp"
#include "protocol/sparring_client.hpp"
#include "protocol/wayland/server.hpp"
#include "protocol/wayland/shell.hpp"
#include "testing.hpp"
#include "wm/window_manager.hpp"

#include "fake_color_host.hpp"
#include "fonts/demo_font.hpp"
#include "ui/desktop/desktop.hpp"
#include "ui/style/theme.hpp"
#include "ui/window_frame/window_frame.hpp"

#include "compositor/output/host_output.hpp"
#include "compositor/output/output.hpp"
#include "compositor/render/software/software_renderer.hpp"
#include "runtime/desktop_frame.hpp"
#include "runtime/wayland_loop.hpp"
#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/ui/dirty_regions.hpp"

#include <sys/socket.h>

#include <wayland-client-protocol.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace {

using vesper::desktop::Desktop;
using vesper::host::FakeColorHost;
using vesper::runtime::FrameResult;
using vesper::testing::SparringClient;
using vesper::wayland::Server;
using vesper::wayland::ShellSurface;
using vesper::wm::WindowManager;
using visor::base::PointI;
using visor::base::RectI;
using visor::base::SizeI;

// A thousand frames on one buffer: the roadmap's own no-deadlock number.
constexpr int kFrameCount = 1000;

constexpr SizeI kScreen{.w = 320, .h = 256};
constexpr RectI kScreenBounds{.pos = PointI{0, 0}, .size = kScreen};
// The render strip: 64 rows tall, the same strip shape the fbdev lane
// draws with -- the damage judgment counts these.
using Strip = vesper::compositor::SoftwareCanvas<SizeI{.w = 320, .h = 64}>;

class TestOutput final : public vesper::compositor::Output {
  public:
    explicit TestOutput(FakeColorHost& host) : output_{host} {}

    bool submit(RectI region, std::span<const std::uint8_t> pixels,
                std::size_t stride_bytes) noexcept override {
        return !busy && output_.submit(region, pixels, stride_bytes);
    }
    bool busy = false;

  private:
    vesper::compositor::HostOutput output_;
};

struct CadenceScene {
    FakeColorHost host{320, 256};
    visor::ui::DirtyRegions dirty{};
    Strip strip{};
    Desktop desktop{kScreenBounds, vesper::desktop::style::kColorDeskTheme};
    Server server;
    WindowManager desk{desktop, server, vesper::fonts::kDemoFont};
    vesper::compositor::SoftwareRenderer renderer{strip};
    TestOutput output{host};
    vesper::runtime::DesktopFrame frames{desktop, dirty, renderer, output};
    vesper::runtime::WaylandLoop loop{server, desk, frames, host.table()};
    SparringClient client;

    [[nodiscard]] bool build() {
        std::array<int, 2> fds{};
        if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()) != 0) {
            return false;
        }
        if (server.adopt_client(fds[1]) == nullptr || !client.connect_fd(fds[0])) {
            return false;
        }
        const bool armed = client.survey_globals(server) && client.bind_shm() &&
                           client.bind_compositor() && client.bind_wm_base() &&
                           client.make_pool(64UZ * 64U * 4U) && client.make_surface() != nullptr &&
                           client.make_toplevel(server, "Ticker");
        if (!armed) {
            return false;
        }
        wl_buffer* buffer = client.make_buffer(0, 64, 64, 64, WL_SHM_FORMAT_XRGB8888);
        if (buffer == nullptr) {
            return false;
        }
        client.attach(buffer);
        client.damage(0, 0, 64, 64);
        client.commit();
        if (!client.settle(server)) {
            return false;
        }
        round();
        return true;
    }

    void round(std::uint64_t elapsed = 16, FrameResult expected = FrameResult::Complete) {
        host.advance_ms(elapsed);
        VESPER_CHECK(client.settle(server));
        VESPER_CHECK(loop.dispatch());
        VESPER_CHECK_EQ(loop.present(), expected);
        VESPER_CHECK(client.settle(server));
    }
};

void run_frame_rate_tests() {
    // The roadmap's C4 judgment: a single-buffer guest submits a thousand
    // frames on the desk's cadence -- write after release, commit, wait for
    // the frame's done word -- and never once deadlocks, its frame rate
    // exactly the desk's own tick count.
    CadenceScene scene;
    VESPER_CHECK(scene.build());
    wl_buffer* buffer = scene.client.make_buffer(0, 64, 64, 64, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);

    bool cadence_held = true;
    for (int i = 0; i < kFrameCount; ++i) {
        // The single buffer is free because the desk's last presentation
        // freed it -- a guest writing before that word would tear, and a
        // desk that never sends it would hang this loop forever. The
        // counts below are the wait, made visible instead of fatal.
        for (int word = 0; word < 64 * 64; ++word) {
            scene.client.pool_words()[static_cast<std::size_t>(word)] =
                (0xff00'0000U | (static_cast<unsigned>(i) & 0xffU));
        }
        scene.client.request_frame();
        scene.client.attach(buffer);
        scene.client.damage(0, 0, 64, 64);
        scene.client.commit();
        if (!scene.client.settle(scene.server)) {
            cadence_held = false;
            break;
        }
        // The desk's render consumed the pixels; the presentation beat
        // sends the callback and frees the buffer.
        scene.host.advance_ms(16);
        if (!scene.loop.dispatch() || scene.loop.present() != FrameResult::Complete) {
            cadence_held = false;
            break;
        }
        if (!scene.client.settle(scene.server)) {
            cadence_held = false;
            break;
        }
        if (scene.client.frame_done_count() != i + 1 || scene.client.release_count() != i + 2) {
            cadence_held = false;
            break;
        }
    }
    VESPER_CHECK(cadence_held);
    VESPER_CHECK_EQ(scene.client.frame_done_count(), kFrameCount);
    VESPER_CHECK_EQ(scene.client.release_count(), kFrameCount + 1);
    VESPER_CHECK(scene.client.alive());

    // The last frame's mark is on the desk, word for word.
    const ShellSurface* shell = scene.server.shell_surface(0);
    const vesper::desktop::WindowFrame* window = scene.desk.frame_of(shell);
    VESPER_CHECK(window != nullptr);
    if (window != nullptr) {
        const RectI content = window->content_area();
        VESPER_CHECK_EQ(scene.host.get(PointI{content.pos.x + 8, content.pos.y + 8}),
                        (0xff00'0000U | (static_cast<unsigned>(kFrameCount - 1) & 0xffU)));
    }
}

void run_damage_tests() {
    // Damage only reports change: a frame that dirtied one corner costs
    // the strips that corner touches, never the whole screen.
    CadenceScene scene;
    VESPER_CHECK(scene.build());

    // The first frame is already down (whole-screen debt at build); start
    // the ledger fresh.
    scene.host.clear_regions();

    scene.client.pool_words()[(40UZ * 64UZ) + 40UZ] = 0xffff'ffffU;
    // A commit with a corner-sized damage word.
    wl_buffer* buffer = scene.client.make_buffer(0, 64, 64, 64, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);
    scene.client.attach(buffer);
    scene.client.damage(40, 40, 8, 8);
    scene.client.commit();
    scene.round();

    const auto& regions = scene.host.regions();
    VESPER_CHECK(!regions.empty());
    // The strips of a 256-high screen over 64-high strips number four; a
    // corner-sized damage word touches exactly one of them. Full-screen
    // debt would submit all four.
    const ShellSurface* shell = scene.server.shell_surface(0);
    const vesper::desktop::WindowFrame* window = scene.desk.frame_of(shell);
    VESPER_CHECK(window != nullptr);
    if (window == nullptr) {
        return;
    }
    const int corner_y = window->content_area().pos.y + 40;
    std::size_t corner_strips = 0;
    for (const RectI& region : regions) {
        if (region.pos.y <= corner_y && region.pos.y + region.size.h > corner_y) {
            ++corner_strips;
        }
    }
    VESPER_CHECK_EQ(corner_strips, 1UZ);
    VESPER_CHECK_EQ(regions.size(), 1UZ);
    const RectI corner{
        .pos = window->content_area().pos + PointI{40, 40},
        .size = {.w = 8, .h = 8},
    };
    if (!regions.empty()) {
        VESPER_CHECK_EQ(regions.front(), corner);
    }

    // Two commits arrive before collection, with pixels on different strips.
    // Neither the first update nor its callback may be lost.
    scene.client.pool_words()[(8UZ * 64U) + 8U] = 0xff00'aa00U;
    scene.client.pool_words()[(60UZ * 64U) + 8U] = 0xffaa'0000U;
    for (const int y : {8, 60}) {
        scene.client.request_frame();
        scene.client.attach(buffer);
        scene.client.damage(8, y, 1, 1);
        scene.client.commit();
    }
    scene.round();
    VESPER_CHECK_EQ(scene.client.frame_done_count(), 2);
    VESPER_CHECK_EQ(scene.client.release_count(), 3);
    VESPER_CHECK_EQ(scene.host.get(window->content_area().pos + PointI{8, 8}), 0xff00'aa00U);
    VESPER_CHECK_EQ(scene.host.get(window->content_area().pos + PointI{8, 60}), 0xffaa'0000U);
}

void run_presentation_tests() {
    CadenceScene scene;
    VESPER_CHECK(scene.build());
    auto& client = scene.client;
    scene.host.clear_regions();
    client.request_frame();
    scene.round(1, FrameResult::Idle); // not committed
    VESPER_CHECK(!scene.server.needs_frame());
    client.commit();
    scene.round(1, FrameResult::Deferred);
    VESPER_CHECK(scene.server.needs_frame());
    VESPER_CHECK_EQ(client.frame_done_count(), 0);
    scene.round(14);
    VESPER_CHECK_EQ(client.frame_done_count(), 1);
    VESPER_CHECK(scene.host.regions().empty()); // callback only

    wl_buffer* buffer = client.make_buffer(0, 64, 64, 64, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);
    client.request_frame();
    client.attach(buffer);
    client.damage(5, 5, 1, 1);
    client.commit();
    scene.output.busy = true;
    scene.round(16, FrameResult::Retry);
    VESPER_CHECK(scene.server.needs_frame());
    VESPER_CHECK(scene.host.regions().empty());
    VESPER_CHECK_EQ(client.frame_done_count(), 1);
    VESPER_CHECK_EQ(client.release_count(), 1);
    scene.output.busy = false;
    scene.round(15, FrameResult::Deferred);
    scene.round(1);
    VESPER_CHECK_EQ(client.frame_done_count(), 2);
    VESPER_CHECK_EQ(client.release_count(), 2);
    VESPER_CHECK(!scene.server.needs_frame());
    scene.round(16, FrameResult::Idle);
    VESPER_CHECK_EQ(scene.host.regions().size(), 1UZ);
}

void run_released_pixels_tests() {
    CadenceScene scene;
    VESPER_CHECK(scene.build());
    auto& client = scene.client;
    const auto* window = scene.desk.frame_of(scene.server.shell_surface(0));
    VESPER_CHECK(window != nullptr);
    if (window == nullptr) {
        return;
    }
    // Sample inside the focus outline drawn by the widget tree.
    const PointI point = window->content_area().pos + PointI{8, 8};
    constexpr std::size_t pixel = (8UZ * 64U) + 8U;
    wl_buffer* buffer = client.make_buffer(0, 64, 64, 64, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);
    client.pool_words()[pixel] = 0xff00'33ddU;
    client.attach(buffer);
    client.damage(0, 0, 64, 64);
    client.commit();
    scene.round();
    VESPER_CHECK_EQ(client.release_count(), 2);
    VESPER_CHECK_EQ(scene.host.get(point), 0xff00'33ddU);

    // The client is drawing its next frame. A repaint for another window
    // must still use the last commit, even after a callback-only commit.
    client.pool_words()[pixel] = 0xffcc'5500U;
    client.request_frame();
    client.commit();
    scene.dirty.push(kScreenBounds);
    scene.round();
    VESPER_CHECK_EQ(client.frame_done_count(), 1);
    VESPER_CHECK_EQ(client.release_count(), 2);
    VESPER_CHECK_EQ(scene.host.get(point), 0xff00'33ddU);

    client.attach(buffer);
    client.damage(8, 8, 1, 1);
    client.commit();
    scene.round();
    VESPER_CHECK_EQ(client.release_count(), 3);
    VESPER_CHECK_EQ(scene.host.get(point), 0xffcc'5500U);
}

} // namespace

void run_compositor_cadence_tests() {
    run_frame_rate_tests();
    run_damage_tests();
    run_presentation_tests();
    run_released_pixels_tests();
}
