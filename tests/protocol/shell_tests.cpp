#include "cases.hpp"
#include "protocol/lane.hpp"
#include "protocol/sparring_client.hpp"
#include "protocol/wayland/shell.hpp"
#include "testing.hpp"

#include "compositor/output/host_output.hpp"
#include "compositor/render/software/software_renderer.hpp"
#include "fake_color_host.hpp"
#include "fonts/demo_font.hpp"
#include "runtime/desktop_frame.hpp"
#include "ui/desktop/desktop.hpp"
#include "ui/style/theme.hpp"
#include "ui/window_frame/window_frame.hpp"
#include "wm/window_manager.hpp"

#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/ui/dirty_regions.hpp"

#include "xdg-shell-client-protocol.h"

#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include <wayland-util.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace {

using vesper::desktop::Desktop;
using vesper::desktop::WindowFrame;
using vesper::host::FakeColorHost;
using vesper::testing::Lane;
using vesper::wayland::ShellSurface;
using vesper::wayland::StateRequest;
using vesper::wm::WindowManager;
using visor::base::PointI;
using visor::base::RectI;
using visor::base::SizeI;

// The dusk-gold block: the desk's own amber, the word the map judgment
// looks for on the canvas.
constexpr std::uint32_t kAmber = 0xffc9'8a2dU;

/// The map/unmap tally the hooks count into.
struct HookTally {
    int maps = 0;
    int unmaps = 0;
};

void on_shell_map(ShellSurface& /*shell*/, void* context) noexcept {
    ++static_cast<HookTally*>(context)->maps;
}

void on_shell_unmap(ShellSurface& shell, void* context) noexcept {
    VESPER_CHECK(!shell.mapped());
    ++static_cast<HookTally*>(context)->unmaps;
}

/// One lane standing on configured shell ground: shm, surface and a
/// toplevel born and acked, ready to map a face.
class ShellLane {
  public:
    explicit ShellLane(const char* title = "Amber", bool auto_ack = true) {
        if (!lane.up) {
            return;
        }
        lane.server.set_shell_hooks(vesper::wayland::ShellHooks{
            .on_map = &on_shell_map,
            .on_unmap = &on_shell_unmap,
            .context = &tally,
        });
        ok = lane.client.survey_globals(lane.server) && lane.client.bind_shm() &&
             lane.client.bind_compositor() && lane.client.bind_wm_base() &&
             lane.client.make_pool(64UZ * 32U * 4U) && lane.client.settle(lane.server) &&
             lane.client.make_surface() != nullptr &&
             lane.client.make_toplevel(lane.server, title, auto_ack);
    }

    bool ok = false;
    HookTally tally;
    Lane lane;
};

void run_map_tests() {
    ShellLane shell_lane;
    VESPER_CHECK(shell_lane.ok);
    Lane& lane = shell_lane.lane;

    VESPER_CHECK_EQ(lane.server.shell_surface_count(), 1);
    const ShellSurface* shell = lane.server.shell_surface(0);
    VESPER_CHECK(shell != nullptr);
    if (shell == nullptr) {
        return; // the checks below read through this pointer
    }
    VESPER_CHECK(!shell->mapped());
    VESPER_CHECK(std::strcmp(shell->title(), "Amber") == 0);

    wl_buffer* buffer = lane.client.make_buffer(0, 64, 32, 64, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);
    for (int i = 0; i < 64 * 32; ++i) {
        lane.client.pool_words()[i] = kAmber;
    }
    lane.client.attach(buffer);
    lane.client.damage(0, 0, 64, 32);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));

    VESPER_CHECK(shell->mapped());
    VESPER_CHECK_EQ(shell->width(), 64);
    VESPER_CHECK_EQ(shell->height(), 32);
    VESPER_CHECK_EQ(shell_lane.tally.maps, 1);
    VESPER_CHECK_EQ(shell_lane.tally.unmaps, 0);

    // A null commit takes the face down; a buffered commit brings it back.
    lane.client.attach(nullptr);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK(!shell->mapped());
    VESPER_CHECK_EQ(shell_lane.tally.unmaps, 1);
    lane.client.attach(buffer);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK(shell->mapped());
    VESPER_CHECK_EQ(shell_lane.tally.maps, 2);
}

void run_metadata_tests() {
    ShellLane guest;
    Lane& lane = guest.lane;
    const auto* shell = lane.server.shell_surface(0);
    VESPER_CHECK(guest.ok);
    VESPER_CHECK(shell != nullptr);
    if (!guest.ok || shell == nullptr) {
        return;
    }
    auto* toplevel = lane.client.toplevel_proxy();
    VESPER_CHECK(shell->app_id().empty());
    xdg_toplevel_set_app_id(toplevel, "org.vesper.Amber");
    lane.client.attach(lane.client.make_buffer(0, 64, 32, 64, WL_SHM_FORMAT_XRGB8888));
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK(shell->mapped());
    VESPER_CHECK_EQ(shell->app_id(), "org.vesper.Amber");

    // Changes do not require a buffer commit and do not trigger a configure.
    const auto serial = lane.client.last_configure_serial();
    xdg_toplevel_set_title(toplevel, "Blue");
    xdg_toplevel_set_app_id(toplevel, "blue");
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(std::string_view{shell->title()}, "Blue");
    VESPER_CHECK_EQ(shell->app_id(), "blue");
    VESPER_CHECK_EQ(lane.client.last_configure_serial(), serial);

    std::array<char, ShellSurface::kTitleCapacity + 2> title{};
    title.fill('a');
    std::memcpy(title.data() + title.size() - 4, "蓝", 4);
    xdg_toplevel_set_title(toplevel, title.data());
    xdg_toplevel_set_app_id(toplevel, "");
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(std::strlen(shell->title()), title.size() - 4);
    VESPER_CHECK(shell->app_id().empty());
}

void run_state_request_tests() {
    ShellLane guest;
    Lane& lane = guest.lane;
    auto* shell = lane.server.shell_surface(0);
    VESPER_CHECK(guest.ok);
    VESPER_CHECK(shell != nullptr);
    if (!guest.ok || shell == nullptr) {
        return;
    }
    auto* toplevel = lane.client.toplevel_proxy();
    VESPER_CHECK(!lane.client.last_configure_maximized());
    VESPER_CHECK(!lane.client.last_configure_fullscreen());
    VESPER_CHECK(!lane.client.last_configure_activated());

    // Multiple independent requests can arrive before the first buffer.
    xdg_toplevel_set_maximized(toplevel);
    xdg_toplevel_set_fullscreen(toplevel, nullptr);
    lane.client.attach(lane.client.make_buffer(0, 64, 32, 64, WL_SHM_FORMAT_XRGB8888));
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(shell->take_state_request(), StateRequest::Maximize);
    VESPER_CHECK_EQ(shell->take_state_request(), StateRequest::Fullscreen);
    VESPER_CHECK(!shell->take_state_request());
    shell->configure(640, 480, false, true, true);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK(!lane.client.last_configure_maximized());
    VESPER_CHECK(lane.client.last_configure_fullscreen());
    VESPER_CHECK(lane.client.last_configure_activated());

    xdg_toplevel_unset_fullscreen(toplevel);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(shell->take_state_request(), StateRequest::Unfullscreen);
    shell->configure(640, 456, true, false, true);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK(lane.client.last_configure_maximized());
    VESPER_CHECK(!lane.client.last_configure_fullscreen());
    VESPER_CHECK(lane.client.last_configure_activated());

    // An idle collection has no wire effect, but an explicit no-op request
    // still requires a fresh serial, even at the same size.
    const auto serial = lane.client.last_configure_serial();
    shell->configure(640, 456, true, false, true);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.last_configure_serial(), serial);
    xdg_toplevel_set_maximized(toplevel);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(shell->take_state_request(), StateRequest::Maximize);
    shell->configure(640, 456, true, false, true);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK(lane.client.last_configure_serial() != serial);
    VESPER_CHECK(lane.client.last_configure_maximized());

    xdg_toplevel_unset_maximized(toplevel);
    xdg_toplevel_set_minimized(toplevel);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(shell->take_state_request(), StateRequest::Unmaximize);
    VESPER_CHECK_EQ(shell->take_state_request(), StateRequest::Minimize);
    VESPER_CHECK(!shell->take_state_request());
    shell->configure(64, 32, false, false, false);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.last_configure_w(), 64);
    VESPER_CHECK_EQ(lane.client.last_configure_h(), 32);
    VESPER_CHECK(!lane.client.last_configure_maximized());
    VESPER_CHECK(!lane.client.last_configure_fullscreen());
    VESPER_CHECK(!lane.client.last_configure_activated());
    VESPER_CHECK(shell->mapped());

    // Minimize is not a new configure state. A later activation does
    // require a configure even though both dimensions are unchanged.
    const auto inactive = lane.client.last_configure_serial();
    xdg_toplevel_set_minimized(toplevel);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(shell->take_state_request(), StateRequest::Minimize);
    shell->configure(64, 32, false, false, false);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.last_configure_serial(), inactive);
    shell->configure(64, 32, false, false, true);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK(lane.client.last_configure_serial() != inactive);
    VESPER_CHECK(lane.client.last_configure_activated());

    // On unmap stale requests and metadata must not reach the next mapping.
    xdg_toplevel_set_app_id(toplevel, "old");
    xdg_toplevel_set_fullscreen(toplevel, nullptr);
    lane.client.attach(nullptr);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK(!shell->take_state_request());
    VESPER_CHECK(shell->app_id().empty());
    VESPER_CHECK_EQ(std::string_view{shell->title()}, "");
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.last_configure_w(), 0);
}

void run_state_burst_tests() {
    ShellLane guest;
    Lane& lane = guest.lane;
    auto* shell = lane.server.shell_surface(0);
    VESPER_CHECK(guest.ok);
    VESPER_CHECK(shell != nullptr);
    if (!guest.ok || shell == nullptr) {
        return;
    }
    auto* toplevel = lane.client.toplevel_proxy();
    xdg_toplevel_set_minimized(toplevel);
    xdg_toplevel_set_fullscreen(toplevel, nullptr);
    for (int i = 0; i < 64; ++i) {
        xdg_toplevel_set_maximized(toplevel);
        xdg_toplevel_unset_maximized(toplevel);
    }
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(shell->take_state_request(), StateRequest::Minimize);
    VESPER_CHECK_EQ(shell->take_state_request(), StateRequest::Fullscreen);
    auto last = StateRequest::Maximize;
    while (const auto request = shell->take_state_request()) {
        last = *request;
    }
    VESPER_CHECK_EQ(last, StateRequest::Unmaximize);
}

void run_close_tests() {
    ShellLane shell_lane;
    VESPER_CHECK(shell_lane.ok);
    Lane& lane = shell_lane.lane;

    wl_buffer* buffer = lane.client.make_buffer(0, 64, 32, 64, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);
    lane.client.attach(buffer);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK(lane.server.shell_surface(0)->mapped());

    // The desk's close word crosses the wire and lands as the toplevel's
    // close event, the guest's own choice how to answer.
    lane.server.shell_surface(0)->request_close();
    lane.server.flush_clients();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK(lane.client.close_requested());
}

void run_unconfigured_refusal_tests() {
    ShellLane shell_lane("Impatient", false);
    VESPER_CHECK(shell_lane.ok);
    Lane& lane = shell_lane.lane;

    // The guest drew before acking any configure: the one xdg mistake with
    // its own word. The connection ends and the hooks stay quiet (a face
    // never mapped is a face never unmapped).
    wl_buffer* buffer = lane.client.make_buffer(0, 32, 32, 32, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);
    lane.client.attach(buffer);
    lane.client.commit();
    VESPER_CHECK(!lane.client.settle(lane.server));
    VESPER_CHECK(!lane.client.alive());
    VESPER_CHECK_EQ(shell_lane.tally.maps, 0);
}

void expect_invalid_serial(Lane& lane, std::uint32_t serial) {
    lane.client.ack_configure(serial);
    VESPER_CHECK(!lane.client.settle(lane.server));
    const wl_interface* interface = nullptr;
    std::uint32_t id = 0;
    const auto error = wl_display_get_protocol_error(lane.client.display(), &interface, &id);
    VESPER_CHECK_EQ(interface, &xdg_surface_interface);
    VESPER_CHECK_EQ(error, XDG_SURFACE_ERROR_INVALID_SERIAL);
}

void run_ack_tests() {
    {
        ShellLane guest("Unsent", false);
        VESPER_CHECK(guest.ok);
        if (guest.ok) {
            expect_invalid_serial(guest.lane, guest.lane.client.last_configure_serial() + 1U);
        }
    }
    {
        ShellLane guest("Duplicate");
        VESPER_CHECK(guest.ok);
        if (guest.ok) {
            expect_invalid_serial(guest.lane, guest.lane.client.last_configure_serial());
        }
    }

    ShellLane guest("Skip", false);
    Lane& lane = guest.lane;
    ShellSurface* shell = lane.server.shell_surface(0);
    VESPER_CHECK(guest.ok);
    VESPER_CHECK(shell != nullptr);
    if (!guest.ok || shell == nullptr) {
        return;
    }
    // Acking only the latest configure is legal and consumes every older one.
    const auto initial = lane.client.last_configure_serial();
    shell->request_resize(32, 32);
    shell->request_resize(64, 32);
    VESPER_CHECK(lane.client.settle(lane.server));
    const auto latest = lane.client.last_configure_serial();
    VESPER_CHECK(latest != initial);
    lane.client.ack_configure(latest);
    lane.client.attach(lane.client.make_buffer(0, 64, 32, 64, WL_SHM_FORMAT_XRGB8888));
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(guest.tally.maps, 1);
    expect_invalid_serial(lane, initial);
}

void run_foreign_ack_tests() {
    ShellLane guest("First", false);
    Lane& lane = guest.lane;
    ShellSurface* shell = lane.server.shell_surface(0);
    VESPER_CHECK(guest.ok);
    VESPER_CHECK(shell != nullptr);
    if (!guest.ok || shell == nullptr) {
        return;
    }

    // The other window's serial lies between two valid serials of this window.
    vesper::testing::SparringClient other;
    std::array<int, 2> fds{};
    const bool connected = ::socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()) == 0;
    VESPER_CHECK(connected);
    if (!connected) {
        return;
    }
    if (lane.server.adopt_client(fds[1]) == nullptr) {
        ::close(fds[0]);
        VESPER_CHECK(false);
        return;
    }
    const bool ready = other.connect_fd(fds[0]) && other.survey_globals(lane.server) &&
                       other.bind_compositor() && other.bind_wm_base() &&
                       other.make_surface() != nullptr &&
                       other.make_toplevel(lane.server, "Second", false);
    VESPER_CHECK(ready);
    if (!ready) {
        return;
    }
    shell->request_resize(48, 32);
    VESPER_CHECK(lane.client.settle(lane.server));
    expect_invalid_serial(lane, other.last_configure_serial());
    other.ack_configure(other.last_configure_serial());
    VESPER_CHECK(other.settle(lane.server));
}

void run_resize_backpressure_tests() {
    ShellLane guest("Slow", false);
    Lane& lane = guest.lane;
    ShellSurface* shell = lane.server.shell_surface(0);
    VESPER_CHECK(guest.ok);
    VESPER_CHECK(shell != nullptr);
    if (!guest.ok || shell == nullptr) {
        return;
    }
    // A slow client may still ack its first configure after a long drag.
    // Keep the last unsent size and deliver it as soon as a slot opens.
    const auto initial = lane.client.last_configure_serial();
    constexpr int k_final_width = 1024;
    for (int width = 32; width <= k_final_width; ++width) {
        shell->request_resize(width, 42);
    }
    shell->configure(900, 42, false, true, true);
    shell->request_resize(k_final_width, 42);
    VESPER_CHECK(lane.client.settle(lane.server));
    const auto middle = lane.client.last_configure_serial();
    VESPER_CHECK(middle != initial);
    VESPER_CHECK(lane.client.last_configure_w() < k_final_width);
    lane.client.ack_configure(initial);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.last_configure_w(), k_final_width);
    VESPER_CHECK_EQ(lane.client.last_configure_h(), 42);
    VESPER_CHECK(lane.client.last_configure_fullscreen());
    VESPER_CHECK(lane.client.last_configure_activated());

    // Multiple acks in send order are valid even without a commit between them.
    lane.client.ack_configure(middle);
    lane.client.ack_configure(lane.client.last_configure_serial());
    VESPER_CHECK(lane.client.settle(lane.server));
}

void run_destroy_tests() {
    ShellLane shell_lane;
    VESPER_CHECK(shell_lane.ok);
    Lane& lane = shell_lane.lane;

    wl_buffer* buffer = lane.client.make_buffer(0, 64, 32, 64, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);
    lane.client.attach(buffer);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.server.shell_surface_count(), 1);

    // The guest's goodbye strikes the shell book and the desk hears the
    // unmap; the bare surface itself stays on the desk's surface book.
    lane.client.retire_toplevel();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.server.shell_surface_count(), 0);
    VESPER_CHECK_EQ(lane.server.surface_count(), 1);
    VESPER_CHECK_EQ(shell_lane.tally.unmaps, 1);
}

void run_abrupt_disconnect_tests() {
    for (const bool invalid_order : {false, true}) {
        ShellLane guest;
        VESPER_CHECK(guest.ok);
        if (!guest.ok) {
            continue;
        }
        Lane& lane = guest.lane;
        lane.client.attach(lane.client.make_buffer(0, 64, 32, 64, WL_SHM_FORMAT_XRGB8888));
        lane.client.commit();
        VESPER_CHECK(lane.client.settle(lane.server));
        VESPER_CHECK_EQ(guest.tally.maps, 1);
        if (invalid_order) {
            lane.client.retire_xdg_surface();
            VESPER_CHECK(!lane.client.settle(lane.server));
        }
        // A transport disconnect has no guaranteed order for resource callbacks.
        lane.client.disconnect();
        VESPER_CHECK(lane.server.dispatch(0));
        lane.server.end_frame();
        VESPER_CHECK_EQ(guest.tally.unmaps, 1);
        VESPER_CHECK_EQ(lane.server.shell_surface_count(), 0);
        VESPER_CHECK_EQ(lane.server.surface_count(), 0);
    }
}

void run_desk_pixel_tests() {
    // The C1 judgment itself: a guest's amber block, laid on the desk's
    // canvas through the whole chain -- shm buffer, xdg toplevel, window
    // frame, image layer, renderer -- reads back word for word.
    ShellLane shell_lane("Block");
    VESPER_CHECK(shell_lane.ok);
    Lane& lane = shell_lane.lane;
    constexpr SizeI screen{.w = 320, .h = 240};
    constexpr RectI screen_bounds{.pos = PointI{0, 0}, .size = screen};
    FakeColorHost host{320, 240};
    visor::ui::DirtyRegions dirty{};
    vesper::compositor::SoftwareCanvas<screen> frame{};
    Desktop desktop{screen_bounds, vesper::desktop::style::kColorDeskTheme};
    WindowManager windows{desktop, lane.server, vesper::fonts::kDemoFont};
    vesper::compositor::SoftwareRenderer renderer{frame};
    vesper::compositor::HostOutput output{host};
    vesper::runtime::DesktopFrame frames{desktop, dirty, renderer, output};

    wl_buffer* buffer = lane.client.make_buffer(0, 64, 32, 64, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);
    for (int i = 0; i < 64 * 32; ++i) {
        lane.client.pool_words()[i] = kAmber;
    }
    lane.client.attach(buffer);
    lane.client.damage(0, 0, 64, 32);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    ShellSurface* shell = lane.server.shell_surface(0);
    VESPER_CHECK(shell != nullptr);
    if (shell == nullptr) {
        return;
    }
    VESPER_CHECK(shell->mapped());

    windows.collect();
    windows.release_focus(); // sample all the way to the edge, without a focus outline
    VESPER_CHECK_EQ(frames.present(0, &windows), vesper::runtime::FrameResult::Complete);
    const WindowFrame* win = windows.frame_of(shell);
    VESPER_CHECK(win != nullptr);
    if (win == nullptr) {
        return;
    }
    const RectI content = win->content_area();
    VESPER_CHECK_EQ(host.get(PointI{content.pos.x + 2, content.pos.y + 2}), kAmber);
    VESPER_CHECK_EQ(host.get(PointI{content.pos.x + 63, content.pos.y + 31}), kAmber);
    // The guest cannot paint past its right edge.
    VESPER_CHECK(host.get(PointI{content.pos.x + 70, content.pos.y + 2}) != kAmber);
}

/// The desk's resize ask (W1) end to end: the configure carries the size,
/// the guest acks and commits a face of that shape, and the desk's own
/// width()/height() read the answer back.
void run_resize_tests() {
    Lane lane;
    VESPER_CHECK(lane.up);
    // The pool sized for two full faces of the wanted shape.
    constexpr int k_wanted_w = 320;
    constexpr int k_wanted_h = 200;
    VESPER_CHECK(lane.client.survey_globals(lane.server) && lane.client.bind_shm() &&
                 lane.client.bind_compositor() && lane.client.bind_wm_base() &&
                 lane.client.make_pool(2UZ * k_wanted_w * k_wanted_h * 4U) &&
                 lane.client.settle(lane.server));
    VESPER_CHECK(lane.client.make_surface() != nullptr);
    VESPER_CHECK(lane.client.make_toplevel(lane.server, "Resized"));
    // The birth configure carries zeroes; the desk's ask carries the size.
    VESPER_CHECK(lane.server.shell_surface_count() == 1);
    ShellSurface* shell = lane.server.shell_surface(0);
    VESPER_CHECK(shell != nullptr);
    if (shell == nullptr) {
        return;
    }
    shell->request_resize(k_wanted_w, k_wanted_h);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.last_configure_w(), k_wanted_w);
    VESPER_CHECK_EQ(lane.client.last_configure_h(), k_wanted_h);
    // The answer: a buffer of the wanted shape, committed whole.
    wl_buffer* face =
        lane.client.make_buffer(0, k_wanted_w, k_wanted_h, k_wanted_w, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(face != nullptr);
    lane.client.attach(face);
    lane.client.damage(0, 0, k_wanted_w, k_wanted_h);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(shell->width(), k_wanted_w);
    VESPER_CHECK_EQ(shell->height(), k_wanted_h);
    VESPER_CHECK(shell->mapped());
}

} // namespace

void run_compositor_shell_tests() {
    run_map_tests();
    run_metadata_tests();
    run_state_request_tests();
    run_state_burst_tests();
    run_close_tests();
    run_unconfigured_refusal_tests();
    run_ack_tests();
    run_foreign_ack_tests();
    run_resize_backpressure_tests();
    run_destroy_tests();
    run_abrupt_disconnect_tests();
    run_desk_pixel_tests();
    run_resize_tests();
}
