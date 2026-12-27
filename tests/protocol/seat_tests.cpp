#include "cases.hpp"
#include "protocol/lane.hpp"
#include "protocol/sparring_client.hpp"
#include "protocol/wayland/seat.hpp"
#include "protocol/wayland/shell.hpp"
#include "testing.hpp"
#include "wm/surface_input.hpp"

#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/bindings/events/modifiers.hpp"
#include "visor/bindings/events/pointer_words.hpp"

#include <sys/socket.h>

#include <wayland-client-protocol.h>
#include <wayland-util.h>

#include <algorithm>
#include <array>
#include <cstdint>

namespace {

using vesper::testing::Lane;
using vesper::testing::SparringClient;
using vesper::wayland::Seat;
using vesper::wayland::ShellSurface;
using vesper::wm::SurfaceInput;
using PointerEvent = SparringClient::PointerEvent;
using visor::base::PointI;
using visor::base::RectI;
using visor::base::SizeI;

// BTN_LEFT's own Linux number, and two evdev keys the judgments feed.
constexpr std::uint32_t kBtnLeft = 0x110;
constexpr std::uint32_t kKeyA = 30;     // evdev KEY_A
constexpr std::uint32_t kKeyLeft = 105; // evdev KEY_LEFT, visor's 0x112 folded back

/// One lane with a mapped toplevel and both seat hands bound: the shape
/// every input judgment starts from.
class SeatLane {
  public:
    explicit SeatLane(std::uint32_t seat_version = 5) {
        if (!lane.up) {
            return;
        }
        const bool armed = lane.client.survey_globals(lane.server) && lane.client.bind_shm() &&
                           lane.client.bind_compositor() && lane.client.bind_wm_base() &&
                           lane.client.bind_seat(lane.server, seat_version) &&
                           lane.client.make_pool(64UZ * 32U * 4U) &&
                           lane.client.settle(lane.server) &&
                           lane.client.make_surface() != nullptr &&
                           lane.client.make_toplevel(lane.server, "Typist");
        if (!armed) {
            return;
        }
        wl_buffer* buffer = lane.client.make_buffer(0, 64, 32, 64, WL_SHM_FORMAT_XRGB8888);
        if (buffer == nullptr) {
            return;
        }
        lane.client.attach(buffer);
        lane.client.commit();
        ok = lane.client.settle(lane.server);
    }

    bool ok = false;
    Lane lane;
};

void run_keyboard_tests() {
    SeatLane seat_lane;
    VESPER_CHECK(seat_lane.ok);
    Lane& lane = seat_lane.lane;
    Seat& seat = lane.server.seat();
    ShellSurface* shell = lane.server.shell_surface(0);
    VESPER_CHECK(shell != nullptr);
    if (shell == nullptr) {
        return;
    }

    // The keymap file rode with the keyboard object.
    VESPER_CHECK(lane.client.keymap_bytes() > 0);

    // Focus crosses once; keys ride the focus, code for code.
    seat.keyboard_enter(shell->surface());
    lane.server.note_time_ms(1000);
    seat.key(kKeyA, true);
    seat.key(kKeyA, false);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.keyboard_enters(), 1);
    VESPER_CHECK_EQ(lane.client.key_count(), 2UZ);
    const auto* first = lane.client.key_at(0);
    const auto* second = lane.client.key_at(1);
    if (first != nullptr) {
        VESPER_CHECK_EQ(first->code, kKeyA);
        VESPER_CHECK(first->pressed);
    }
    if (second != nullptr) {
        VESPER_CHECK_EQ(second->code, kKeyA);
        VESPER_CHECK(!second->pressed);
    }

    // The desk's named arrow arrives as evdev's own number.
    seat.key(0x112, true);
    VESPER_CHECK(lane.client.settle(lane.server));
    const auto* arrow = lane.client.key_at(2);
    VESPER_CHECK(arrow != nullptr);
    if (arrow != nullptr) {
        VESPER_CHECK_EQ(arrow->code, kKeyLeft);
    }

    // The modifier set rides as the xkb mask.
    seat.set_modifiers(visor::host::Modifiers{.shift = true});
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.last_modifiers(), 1U);

    // Leaving is one word, and further keys land nowhere.
    seat.keyboard_leave();
    seat.key(kKeyA, true);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.keyboard_leaves(), 1);
    VESPER_CHECK_EQ(lane.client.key_count(), 3UZ);
}

void run_focus_death_tests() {
    SeatLane seat_lane;
    VESPER_CHECK(seat_lane.ok);
    Lane& lane = seat_lane.lane;
    Seat& seat = lane.server.seat();
    ShellSurface* shell = lane.server.shell_surface(0);
    VESPER_CHECK(shell != nullptr);
    if (shell == nullptr) {
        return;
    }

    // A guest dies under the keyboard: headless clipboard tools bind a seat,
    // live briefly and hang up while the desk still aims the keyboard at
    // some guest. The keys and modifiers that arrive after the goodbye must
    // land nowhere -- a post to the dead guest's freed keyboard objects is
    // the compositor's own death, the one wl-copy's timeouts taught.
    seat.keyboard_enter(shell->surface());
    VESPER_CHECK(lane.client.settle(lane.server));
    lane.client.disconnect();
    VESPER_CHECK(lane.server.dispatch(0));
    seat.set_modifiers(visor::host::Modifiers{.shift = true});
    seat.key(kKeyA, true);
    seat.keyboard_leave();
    VESPER_CHECK_EQ(lane.server.client_count(), 0);
}

void run_bare_hands_tests() {
    Lane lane;
    VESPER_CHECK(lane.up);
    SparringClient& guest = lane.client;
    // The clipboard demo car's shape: the seat bound, the hands declined.
    guest.set_take_hands(false);
    const bool armed = guest.survey_globals(lane.server) && guest.bind_shm() &&
                       guest.bind_compositor() && guest.bind_wm_base() &&
                       guest.bind_seat(lane.server) && guest.make_pool(64UZ * 32U * 4U) &&
                       guest.settle(lane.server) && guest.make_surface() != nullptr &&
                       guest.make_toplevel(lane.server, "Bare");
    VESPER_CHECK(armed);
    ShellSurface* shell = lane.server.shell_surface(0);
    VESPER_CHECK(shell != nullptr);
    if (shell == nullptr || shell->surface() == nullptr) {
        return;
    }

    // The focus crosses to a guest that took no hands. Keys, modifiers and
    // the crossing's own words land nowhere; the seat posts to the object
    // only when the guest actually holds one. This is the crash that a
    // modifier press over such a guest taught: the guard, not the guest.
    lane.server.seat().keyboard_enter(shell->surface());
    VESPER_CHECK(guest.settle(lane.server));
    lane.server.seat().key(kKeyA, true);
    lane.server.seat().set_modifiers(visor::host::Modifiers{.shift = true});
    lane.server.seat().pointer_enter(shell->surface(), PointI{1, 1});
    lane.server.seat().pointer_button(kBtnLeft, true);
    lane.server.seat().pointer_wheel(0, 12);
    VESPER_CHECK(guest.settle(lane.server));
    VESPER_CHECK_EQ(guest.key_count(), 0UZ);
    VESPER_CHECK(guest.alive());
}

void run_pointer_tests() {
    SeatLane seat_lane;
    VESPER_CHECK(seat_lane.ok);
    Lane& lane = seat_lane.lane;
    Seat& seat = lane.server.seat();
    ShellSurface* shell = lane.server.shell_surface(0);
    VESPER_CHECK(shell != nullptr);
    if (shell == nullptr) {
        return;
    }

    // Enter carries its position with it; motion and button follow.
    seat.pointer_enter(shell->surface(), PointI{2, 3});
    lane.server.note_time_ms(2000);
    seat.pointer_motion(PointI{5, 6});
    seat.pointer_button(kBtnLeft, true);
    seat.pointer_button(kBtnLeft, false);
    VESPER_CHECK(lane.client.settle(lane.server));

    // Qt waits for the frame after release. A later scroll must not be needed to finish a click.
    using enum PointerEvent::Kind;
    const auto click = std::to_array<PointerEvent>({
        {.kind = Enter},
        {.kind = Frame},
        {.kind = Motion},
        {.kind = Frame},
        {.kind = Press},
        {.kind = Frame},
        {.kind = Release},
        {.kind = Frame},
    });
    VESPER_CHECK(std::ranges::equal(lane.client.pointer_events(), click));
    VESPER_CHECK_EQ(lane.client.pointer_enters(), 1);
    VESPER_CHECK_EQ(lane.client.motion_count(), 2UZ);
    const auto* enter_at = lane.client.motion_at(0);
    const auto* moved = lane.client.motion_at(1);
    VESPER_CHECK(enter_at != nullptr);
    VESPER_CHECK(moved != nullptr);
    if (enter_at != nullptr && moved != nullptr) {
        VESPER_CHECK_EQ(enter_at->x, 2);
        VESPER_CHECK_EQ(enter_at->y, 3);
        VESPER_CHECK_EQ(moved->x, 5);
        VESPER_CHECK_EQ(moved->y, 6);
    }

    VESPER_CHECK_EQ(lane.client.button_count(), 2UZ);
    const auto* pressed = lane.client.button_at(0);
    const auto* released = lane.client.button_at(1);
    VESPER_CHECK(pressed != nullptr);
    VESPER_CHECK(released != nullptr);
    if (pressed != nullptr && released != nullptr) {
        VESPER_CHECK_EQ(pressed->code, kBtnLeft);
        VESPER_CHECK(pressed->pressed);
        VESPER_CHECK_EQ(released->code, kBtnLeft);
        VESPER_CHECK(!released->pressed);
    }

    // Re-entering the same face carries no second enter word.
    seat.pointer_enter(shell->surface(), PointI{7, 7});
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.pointer_enters(), 1);

    seat.pointer_leave();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.pointer_leaves(), 1);
    const auto crossing = std::to_array<PointerEvent>(
        {{.kind = Motion}, {.kind = Frame}, {.kind = Leave}, {.kind = Frame}});
    VESPER_CHECK(std::ranges::ends_with(lane.client.pointer_events(), crossing));
}

void run_wheel_tests() {
    SeatLane seat_lane;
    VESPER_CHECK(seat_lane.ok);
    Lane& lane = seat_lane.lane;
    if (!seat_lane.ok) {
        return;
    }
    Seat& seat = lane.server.seat();
    seat.pointer_enter(lane.server.shell_surface(0)->surface(), PointI{2, 3});
    seat.pointer_wheel(0, 0);
    seat.pointer_wheel(2, -1);
    VESPER_CHECK(lane.client.settle(lane.server));

    // One source and one frame for a diagonal scroll. Each v5 discrete step count
    // precedes the corresponding continuous distance. No v8 axis_value120 is legal.
    using enum PointerEvent::Kind;
    constexpr auto horizontal = WL_POINTER_AXIS_HORIZONTAL_SCROLL;
    constexpr auto vertical = WL_POINTER_AXIS_VERTICAL_SCROLL;
    const auto expected = std::to_array<PointerEvent>({
        {.kind = Enter},
        {.kind = Frame},
        {.kind = AxisSource, .axis_or_source = WL_POINTER_AXIS_SOURCE_WHEEL},
        {.kind = AxisDiscrete, .axis_or_source = horizontal, .value = 2},
        {.kind = Axis, .axis_or_source = horizontal, .value = wl_fixed_from_int(20)},
        {.kind = AxisDiscrete, .axis_or_source = vertical, .value = -1},
        {.kind = Axis, .axis_or_source = vertical, .value = wl_fixed_from_int(-10)},
        {.kind = Frame},
    });
    VESPER_CHECK(std::ranges::equal(lane.client.pointer_events(), expected));
}

void run_legacy_pointer_tests() {
    // clip_pair binds v1. Even a v4 client has no frame, source or discrete events.
    for (const std::uint32_t version : {1U, 4U}) {
        SeatLane seat_lane{version};
        VESPER_CHECK(seat_lane.ok);
        if (!seat_lane.ok) {
            continue;
        }
        Lane& lane = seat_lane.lane;
        VESPER_CHECK_EQ(wl_pointer_get_version(lane.client.pointer_proxy()), version);
        Seat& seat = lane.server.seat();
        seat.pointer_enter(lane.server.shell_surface(0)->surface(), PointI{1, 1});
        seat.pointer_motion(PointI{2, 3});
        seat.pointer_button(kBtnLeft, true);
        seat.pointer_button(kBtnLeft, false);
        seat.pointer_wheel(0, -1);
        seat.pointer_leave();
        VESPER_CHECK(lane.client.settle(lane.server));
        using enum PointerEvent::Kind;
        constexpr auto vertical = WL_POINTER_AXIS_VERTICAL_SCROLL;
        const auto expected = std::to_array<PointerEvent>({
            {.kind = Enter},
            {.kind = Motion},
            {.kind = Press},
            {.kind = Release},
            {.kind = Axis, .axis_or_source = vertical, .value = wl_fixed_from_int(-10)},
            {.kind = Leave},
        });
        VESPER_CHECK(std::ranges::equal(lane.client.pointer_events(), expected));
    }
}

void run_focus_isolation_tests() {
    SeatLane seat_lane;
    VESPER_CHECK(seat_lane.ok);
    Lane& lane = seat_lane.lane;
    Seat& seat = lane.server.seat();
    ShellSurface* first_shell = lane.server.shell_surface(0);
    VESPER_CHECK(first_shell != nullptr);
    if (first_shell == nullptr) {
        return;
    }
    seat.keyboard_enter(first_shell->surface());
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.keyboard_enters(), 1);

    // A second guest maps its own face; focus crosses to it.
    SparringClient second;
    std::array<int, 2> fds{};
    VESPER_CHECK_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()), 0);
    VESPER_CHECK(lane.server.adopt_client(fds[1]) != nullptr);
    VESPER_CHECK(second.connect_fd(fds[0]));
    VESPER_CHECK(second.survey_globals(lane.server) && second.bind_shm() &&
                 second.bind_compositor() && second.bind_wm_base() &&
                 second.bind_seat(lane.server) && second.make_pool(32UZ * 32U * 4U) &&
                 second.make_surface() != nullptr && second.make_toplevel(lane.server, "Rival") &&
                 second.settle(lane.server));
    VESPER_CHECK(lane.server.shell_surface_count() == 2);
    ShellSurface* second_shell = lane.server.shell_surface(1);
    VESPER_CHECK(second_shell != nullptr);
    wl_buffer* buffer = second.make_buffer(0, 32, 32, 32, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);
    second.attach(buffer);
    second.commit();
    VESPER_CHECK(second.settle(lane.server));

    seat.keyboard_enter(second_shell->surface());
    seat.pointer_enter(first_shell->surface(), PointI{1, 1});
    seat.pointer_enter(second_shell->surface(), PointI{2, 2});
    seat.key(kKeyA, true);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK(second.settle(lane.server));

    using enum PointerEvent::Kind;
    const auto departed = std::to_array<PointerEvent>(
        {{.kind = Enter}, {.kind = Frame}, {.kind = Leave}, {.kind = Frame}});
    const auto arrived = std::to_array<PointerEvent>({{.kind = Enter}, {.kind = Frame}});
    VESPER_CHECK(std::ranges::equal(lane.client.pointer_events(), departed));
    VESPER_CHECK(std::ranges::equal(second.pointer_events(), arrived));

    // The first guest heard the leave and not the key; the second heard
    // the enter and the key.
    VESPER_CHECK_EQ(lane.client.keyboard_leaves(), 1);
    VESPER_CHECK_EQ(lane.client.key_count(), 0UZ);
    VESPER_CHECK_EQ(second.keyboard_enters(), 1);
    VESPER_CHECK_EQ(second.key_count(), 1UZ);
    const auto* crossed = second.key_at(0);
    VESPER_CHECK(crossed != nullptr);
    if (crossed != nullptr) {
        VESPER_CHECK_EQ(crossed->code, kKeyA);
    }
}

void run_canvas_forwarding_tests() {
    // The widget half of C2: the canvas folds positions into the surface's
    // own coordinates and rides every word down the seat's wire.
    SeatLane seat_lane;
    VESPER_CHECK(seat_lane.ok);
    Lane& lane = seat_lane.lane;
    ShellSurface* shell = lane.server.shell_surface(0);
    VESPER_CHECK(shell != nullptr);
    if (shell == nullptr) {
        return;
    }
    SurfaceInput canvas{RectI{.pos = PointI{100, 60}, .size = SizeI{.w = 64, .h = 32}}, shell,
                        &lane.server.seat()};

    lane.server.seat().keyboard_enter(shell->surface());
    canvas.on_key_down(kKeyA, visor::host::Modifiers{});
    canvas.on_key_up(kKeyA, visor::host::Modifiers{});
    canvas.on_pointer_down(PointI{103, 65}, visor::host::Modifiers{});
    canvas.on_pointer_move(PointI{110, 70});
    canvas.on_pointer_up(PointI{120, 70});
    canvas.on_pointer_wheel(visor::host::PointerWheel{.dx = 0, .dy = -1, .pos = PointI{0, 0}});
    VESPER_CHECK(lane.client.settle(lane.server));

    VESPER_CHECK_EQ(lane.client.key_count(), 2UZ);
    VESPER_CHECK_EQ(lane.client.button_count(), 2UZ);
    VESPER_CHECK_EQ(std::ranges::count(lane.client.pointer_events(), PointerEvent::Kind::Axis,
                                       &PointerEvent::kind),
                    1);
    // The press at desk point (103, 65) crossed as surface point (3, 5).
    const auto* enter_at = lane.client.motion_at(0);
    VESPER_CHECK(enter_at != nullptr);
    if (enter_at != nullptr) {
        VESPER_CHECK_EQ(enter_at->x, 3);
        VESPER_CHECK_EQ(enter_at->y, 5);
    }
}

} // namespace

void run_compositor_seat_tests() {
    run_keyboard_tests();
    run_focus_death_tests();
    run_bare_hands_tests();
    run_pointer_tests();
    run_wheel_tests();
    run_legacy_pointer_tests();
    run_focus_isolation_tests();
    run_canvas_forwarding_tests();
}
