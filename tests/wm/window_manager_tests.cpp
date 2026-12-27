#include "cases.hpp"
#include "input/keymap.hpp"
#include "protocol/sparring_client.hpp"
#include "protocol/wayland/server.hpp"
#include "protocol/wayland/shell.hpp"
#include "testing.hpp"
#include "wm/window_manager.hpp"
#include "xdg-shell-client-protocol.h"

#include "fake_color_host.hpp"
#include "fonts/demo_font.hpp"
#include "ui/desktop/desktop.hpp"
#include "ui/style/theme.hpp"
#include "ui/window_frame/window_frame.hpp"

#include "compositor/output/host_output.hpp"
#include "compositor/render/software/software_renderer.hpp"
#include "runtime/desktop_frame.hpp"
#include "runtime/wayland_loop.hpp"
#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/bindings/events.hpp"
#include "visor/bindings/events/key_words.hpp"
#include "visor/bindings/events/modifiers.hpp"
#include "visor/bindings/events/pointer_words.hpp"
#include "visor/bindings/wayland/event_wire.hpp"
#include "visor/ui/dirty_regions.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/widgets/widget.hpp"

#include <sys/socket.h>
#include <unistd.h>

#include <wayland-client-protocol.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace {

using vesper::desktop::Desktop;
using vesper::desktop::WindowFrame;
using vesper::host::FakeColorHost;
using vesper::testing::SparringClient;
using vesper::wayland::Server;
using vesper::wayland::ShellSurface;
using vesper::wm::WindowAction;
using vesper::wm::WindowInfo;
using vesper::wm::WindowManager;
using visor::base::PointI;
using visor::base::RectI;
using visor::base::SizeI;
using visor::host::Event;
using visor::host::KeyDown;
using visor::host::KeyUp;
using visor::host::Modifiers;
using visor::host::PointerDown;
using visor::host::PointerMove;
using visor::host::PointerUp;

constexpr SizeI kScreen{.w = 480, .h = 320};
constexpr RectI kScreenBounds{.pos = PointI{0, 0}, .size = kScreen};
using Frame = vesper::compositor::SoftwareCanvas<kScreen>;

// Two guests' own colors: dusk gold and a deep teal, the words the pixel
// judgments look for through the whole window stack.
constexpr std::uint32_t kAmber = 0xffc9'8a2dU;
constexpr std::uint32_t kTeal = 0xff2d'8a9cU;

/// One assembled desk with its server and window layer, live against its
/// own fake color session.
struct Scene {
    FakeColorHost host{480, 320};
    visor::ui::DirtyRegions dirty;
    Frame frame{};
    Desktop desktop{kScreenBounds, vesper::desktop::style::kColorDeskTheme};
    Server server;
    WindowManager desk{desktop, server, vesper::fonts::kDemoFont};
    vesper::compositor::SoftwareRenderer renderer{frame};
    vesper::compositor::HostOutput output{host};
    vesper::runtime::DesktopFrame frames{desktop, dirty, renderer, output, 0};
    vesper::runtime::WaylandLoop loop{server, desk, frames, host.table()};
    std::array<SparringClient*, 4> guests{};
    std::size_t guest_count = 0;

    /// Registers a guest whose words the rounds should deliver.
    void watch(SparringClient& guest) {
        if (guest_count < static_cast<std::size_t>(guests.size())) {
            guests[guest_count++] = &guest;
        }
    }

    /// Lets every watched guest read what the desk sent.
    void arrive() {
        for (std::size_t i = 0; i < guest_count; ++i) {
            static_cast<void>(guests[i]->settle(server));
        }
    }

    void round() {
        host.advance_ms(1);
        VESPER_CHECK(loop.dispatch());
        VESPER_CHECK(loop.present() != vesper::runtime::FrameResult::Retry);
        arrive();
    }

    void feed(const Event& event) {
        VESPER_CHECK(host.push_event(event));
        round();
    }

    void click(PointI at) {
        feed(PointerDown{.button = 1, .pos = at});
        feed(PointerUp{.button = 1, .pos = at});
    }

    [[nodiscard]] WindowInfo info(std::size_t index = 0) const {
        const auto entry = desk.window_at(index);
        VESPER_CHECK(entry.has_value());
        return entry.value_or(WindowInfo{});
    }
};

/// One guest: a sparring client that maps one solid block of its color.
struct Guest {
    SparringClient client;
    int fd = -1;

    [[nodiscard]] bool connect(Server& server, const char* title) {
        std::array<int, 2> fds{};
        if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()) != 0) {
            return false;
        }
        if (server.adopt_client(fds[1]) == nullptr) {
            ::close(fds[0]);
            return false;
        }
        fd = fds[0];
        return client.connect_fd(fd) && client.survey_globals(server) && client.bind_shm() &&
               client.bind_compositor() && client.bind_wm_base() && client.bind_seat(server) &&
               client.make_pool(64UZ * 64U * 4U) && client.settle(server) &&
               client.make_surface() != nullptr && client.make_toplevel(server, title);
    }

    /// Commits one w x h block of the color, stride at least 64 words.
    [[nodiscard]] bool map_block(Server& server, std::uint32_t color, int width, int height) {
        const auto stride = width > 64 ? static_cast<std::size_t>(width) : 64UZ;
        wl_buffer* buffer = client.make_buffer(0, width, height, stride, WL_SHM_FORMAT_XRGB8888);
        if (buffer == nullptr) {
            return false;
        }
        for (int row = 0; row < height; ++row) {
            std::uint32_t* line = client.pool_words() + (static_cast<std::size_t>(row) * stride);
            for (int column = 0; column < width; ++column) {
                line[column] = color;
            }
        }
        client.attach(buffer);
        client.damage(0, 0, width, height);
        client.commit();
        return client.settle(server);
    }
};

/// Where a guest's face sits on the desk.
[[nodiscard]] PointI content_probe(const Scene& scene, const ShellSurface* shell, int dx, int dy) {
    const WindowFrame* found = scene.desk.frame_of(shell);
    const RectI content = found != nullptr ? found->content_area() : RectI{};
    return PointI{content.pos.x + dx, content.pos.y + dy};
}

void run_two_windows_tests() {
    Scene scene;
    Guest amber;
    Guest teal;
    VESPER_CHECK(amber.connect(scene.server, "Amber"));
    scene.watch(amber.client);
    VESPER_CHECK(amber.map_block(scene.server, kAmber, 64, 32));
    scene.round();
    VESPER_CHECK_EQ(scene.desk.window_count(), 1UZ);
    VESPER_CHECK_EQ(scene.host.get(content_probe(scene, scene.server.shell_surface(0), 4, 4)),
                    kAmber);

    VESPER_CHECK(teal.connect(scene.server, "Teal"));
    scene.watch(teal.client);
    VESPER_CHECK(teal.map_block(scene.server, kTeal, 64, 32));
    scene.round();
    VESPER_CHECK_EQ(scene.desk.window_count(), 2UZ);

    // Both faces stand beside the cascade's overlap: each guest's own
    // corner shows its own color.
    const ShellSurface* amber_shell = scene.server.shell_surface(0);
    const ShellSurface* teal_shell = scene.server.shell_surface(1);
    VESPER_CHECK_EQ(scene.host.get(content_probe(scene, amber_shell, 4, 4)), kAmber);
    VESPER_CHECK_EQ(scene.host.get(content_probe(scene, teal_shell, 60, 28)), kTeal);
}

void run_alpha_tests() {
    Scene scene;
    Guest lower;
    Guest upper;
    VESPER_CHECK(lower.connect(scene.server, "XRGB"));
    scene.watch(lower.client);
    // XRGB's unused high byte is deliberately zero. The lower window is still opaque.
    VESPER_CHECK(lower.map_block(scene.server, 0x0033'6699U, 64, 64));
    scene.round();
    VESPER_CHECK_EQ(scene.host.get(content_probe(scene, scene.server.shell_surface(0), 4, 4)),
                    0xff33'6699U);

    VESPER_CHECK(upper.connect(scene.server, "ARGB"));
    scene.watch(upper.client);
    // A padded row makes reading the source as a tightly packed image observable.
    wl_buffer* buffer = upper.client.make_buffer(0, 32, 32, 64, WL_SHM_FORMAT_ARGB8888);
    VESPER_CHECK(buffer != nullptr);
    if (buffer == nullptr) {
        return;
    }
    std::uint32_t* row = upper.client.pool_words() + (2UZ * 64U);
    row[2] = 0;
    row[3] = 0x8040'1000U; // premultiplied, so do not multiply RGB by alpha again
    row[4] = kAmber;
    upper.client.attach(buffer);
    upper.client.damage(0, 0, 32, 32);
    upper.client.commit();
    // Send the buffered commit before the desktop takes its scene snapshot.
    VESPER_CHECK(upper.client.settle(scene.server));
    scene.round();

    // These three pixels overlap the first window, not the desktop's solid background.
    const PointI at = content_probe(scene, scene.server.shell_surface(1), 2, 2);
    VESPER_CHECK_EQ(scene.host.get(at), 0xff33'6699U);
    VESPER_CHECK_EQ(scene.host.get({at.x + 1, at.y}), 0xff59'434cU);
    VESPER_CHECK_EQ(scene.host.get({at.x + 2, at.y}), kAmber);

    // Replay only the sample rectangle at a nonzero offset in a larger scratch canvas.
    auto& tile = scene.frame;
    tile.fill(kTeal);
    scene.dirty.push(RectI{.pos = at, .size = {.w = 3, .h = 1}});
    scene.round();
    VESPER_CHECK_EQ(tile.get({0, 0}), 0xff33'6699U);
    VESPER_CHECK_EQ(tile.get({1, 0}), 0xff59'434cU);
    VESPER_CHECK_EQ(tile.get({2, 0}), kAmber);
    VESPER_CHECK_EQ(tile.get({3, 0}), kTeal);
    VESPER_CHECK_EQ(tile.get({0, 1}), kTeal);

    // Changing only the lower guest must recompose the upper one, not reuse
    // a result flattened against the previous contents of the desktop.
    VESPER_CHECK(lower.map_block(scene.server, 0x4000'0000U, 64, 64));
    scene.round();
    VESPER_CHECK_EQ(scene.host.get(at), 0xff00'0000U);
    VESPER_CHECK_EQ(scene.host.get({at.x + 1, at.y}), 0xff40'1000U);
    VESPER_CHECK_EQ(scene.host.get({at.x + 2, at.y}), kAmber);
}

void run_focus_tests() {
    Scene scene;
    Guest amber;
    Guest teal;
    VESPER_CHECK(amber.connect(scene.server, "Amber"));
    scene.watch(amber.client);
    VESPER_CHECK(amber.map_block(scene.server, kAmber, 64, 32));
    VESPER_CHECK(teal.connect(scene.server, "Teal"));
    scene.watch(teal.client);
    VESPER_CHECK(teal.map_block(scene.server, kTeal, 64, 32));
    scene.round();

    // The newest face holds the desk: its guest hears the key, the other
    // one hears nothing.
    scene.feed(Event{KeyDown{.code = 30}});
    VESPER_CHECK_EQ(amber.client.key_count(), 0UZ);
    VESPER_CHECK_EQ(teal.client.key_count(), 1UZ);

    // A press inside the amber face moves the aim: amber hears the key
    // now, teal goes quiet, and the press itself crossed as a pointer
    // word to amber's guest.
    const PointI inside_amber = content_probe(scene, scene.server.shell_surface(0), 8, 8);
    scene.feed(Event{PointerDown{.button = 1, .pos = inside_amber}});
    scene.feed(Event{PointerUp{.button = 1, .pos = inside_amber}});
    scene.feed(Event{KeyDown{.code = 30}});
    VESPER_CHECK_EQ(amber.client.key_count(), 1UZ);
    VESPER_CHECK_EQ(teal.client.key_count(), 1UZ);
    VESPER_CHECK_EQ(amber.client.button_count(), 2UZ);

    // A text code crosses the canvas as the wire's evdev number: the desk
    // folds at its own gate, the guest reads its xkb table with the key
    // number the fold names.
    scene.feed(Event{KeyDown{.code = static_cast<std::uint32_t>('a')}});
    const auto* folded = amber.client.key_at(amber.client.key_count() - 1);
    VESPER_CHECK(folded != nullptr);
    if (folded != nullptr) {
        VESPER_CHECK_EQ(folded->code, 30U); // evdev KEY_A
    }

    // The text world's space (0x20 -- the fold retired the evdev 57, which
    // doubles as '9') crosses back as the wire's 57.
    scene.feed(Event{KeyDown{.code = 0x20}});
    const auto* space = amber.client.key_at(amber.client.key_count() - 1);
    VESPER_CHECK(space != nullptr);
    if (space != nullptr) {
        VESPER_CHECK_EQ(space->code, 57U); // evdev KEY_SPACE
    }

    // Wheel events carry their own location. A scroll over teal with no
    // intervening motion must not reach the previously focused amber client.
    const PointI inside_teal = content_probe(scene, scene.server.shell_surface(1), 48, 20);
    scene.feed(Event{visor::host::PointerWheel{.dy = 1, .pos = inside_teal}});
    VESPER_CHECK_EQ(amber.client.pointer_leaves(), 1);
    VESPER_CHECK_EQ(teal.client.pointer_enters(), 1);
    bool received_scroll = false;
    for (const auto& event : teal.client.pointer_events()) {
        if (event.kind == SparringClient::PointerEvent::Kind::Axis) {
            received_scroll = true;
        }
    }
    VESPER_CHECK(received_scroll);
}

void run_drag_tests() {
    Scene scene;
    Guest amber;
    VESPER_CHECK(amber.connect(scene.server, "Amber"));
    scene.watch(amber.client);
    VESPER_CHECK(amber.map_block(scene.server, kAmber, 64, 32));
    scene.round();
    const ShellSurface* amber_shell = scene.server.shell_surface(0);
    const WindowFrame* frame = scene.desk.frame_of(amber_shell);
    VESPER_CHECK(frame != nullptr);
    if (frame == nullptr) {
        return;
    }
    const RectI band = frame->title_bar();
    const PointI grab{band.pos.x + 20, band.pos.y + 6};
    const PointI old_seat = frame->bounds().pos;

    // Press on the band, walk 50 pixels right and 20 down, release: the
    // face follows, the old ground shows through.
    const PointI old_probe = content_probe(scene, amber_shell, 4, 4);
    scene.feed(Event{PointerDown{.button = 1, .pos = grab}});
    scene.feed(Event{PointerMove{.pos = PointI{grab.x + 25, grab.y + 6}}});
    scene.feed(Event{PointerMove{.pos = PointI{grab.x + 50, grab.y + 20}}});
    scene.feed(Event{PointerUp{.button = 1, .pos = PointI{grab.x + 50, grab.y + 20}}});
    scene.round();

    const WindowFrame* moved = scene.desk.frame_of(amber_shell);
    VESPER_CHECK(moved != nullptr);
    if (moved == nullptr) {
        return;
    }
    VESPER_CHECK_EQ(moved->bounds().pos.x, old_seat.x + 50);
    VESPER_CHECK_EQ(moved->bounds().pos.y, old_seat.y + 20);
    VESPER_CHECK(scene.host.get(old_probe) != kAmber);
    VESPER_CHECK_EQ(scene.host.get(content_probe(scene, amber_shell, 54, 28)), kAmber);
}

void run_pointer_grab_tests() {
    Scene scene;
    Guest amber;
    VESPER_CHECK(amber.connect(scene.server, "Amber"));
    scene.watch(amber.client);
    VESPER_CHECK(amber.map_block(scene.server, kAmber, 64, 32));
    scene.round();

    // The guest asks to draw its own cursor, the word weston-terminal
    // sends the moment it wants an I-beam. The desk must receive it and
    // live on: a null slot in the pointer's table aborts the compositor.
    amber.client.ask_own_cursor();
    VESPER_CHECK(amber.client.settle(scene.server));
    scene.round();

    // The implicit grab: a press inside the face keeps hearing the moves
    // after the pointer leaves the window whole, surface-local words and
    // all, until the release lands.
    const PointI inside = content_probe(scene, scene.server.shell_surface(0), 10, 10);
    scene.feed(Event{PointerDown{.button = 1, .pos = inside}});
    scene.feed(Event{PointerMove{.pos = PointI{inside.x - 100, inside.y - 100}}});
    scene.feed(Event{PointerUp{.button = 1, .pos = PointI{inside.x - 100, inside.y - 100}}});

    VESPER_CHECK_EQ(amber.client.button_count(), 2UZ);
    VESPER_CHECK(amber.client.motion_count() >= 2UZ);
    const auto* grabbed = amber.client.motion_at(amber.client.motion_count() - 1);
    VESPER_CHECK(grabbed != nullptr);
    if (grabbed != nullptr) {
        // 100 pixels up-left of the press reads as (-90, -90) in the
        // surface's own words: outside the face, still the guest's to hear.
        VESPER_CHECK_EQ(grabbed->x, -90);
        VESPER_CHECK_EQ(grabbed->y, -90);
    }

    // Retirement can happen between dispatches while the router still
    // remembers the down. A stray release must not touch a retired widget.
    scene.feed(Event{PointerDown{.button = 1, .pos = inside}});
    amber.client.retire_toplevel();
    VESPER_CHECK(amber.client.settle(scene.server));
    VESPER_CHECK_EQ(scene.desk.window_count(), 0UZ);
    scene.feed(Event{PointerMove{.pos = inside}});
    scene.feed(Event{PointerUp{.button = 1, .pos = inside}});
    VESPER_CHECK_EQ(amber.client.button_count(), 3UZ);
}

void run_auxiliary_button_tests() {
    Scene scene;
    Guest guest;
    VESPER_CHECK(guest.connect(scene.server, "Buttons"));
    scene.watch(guest.client);
    VESPER_CHECK(guest.map_block(scene.server, kAmber, 64, 32));
    scene.round();
    const auto* shell = scene.server.shell_surface(0);
    const auto* frame = scene.desk.frame_of(shell);
    VESPER_CHECK(frame != nullptr);
    if (frame == nullptr) {
        return;
    }
#ifdef VESPER_VISOR_AUX_INPUT
    constexpr auto secondary = visor::host::kPointerSecondary;
    constexpr auto middle = visor::host::kPointerMiddle;
#else
    constexpr auto secondary = 2U;
    constexpr auto middle = 3U;
#endif
    const auto click = [&](std::uint32_t button, PointI point) {
        scene.feed(PointerDown{.button = button, .pos = point});
        scene.feed(PointerUp{.button = button, .pos = point});
    };
    // The corner intercepts only a primary drag. A secondary click still
    // belongs to the application, including its matching button release.
    click(secondary, content_probe(scene, shell, 63, 31));
    click(middle, content_probe(scene, shell, 8, 8));
    click(secondary, frame->close_box().pos + PointI{2, 2});
    VESPER_CHECK(!guest.client.close_requested());
    VESPER_CHECK_EQ(guest.client.button_count(), 4UZ);
    if (guest.client.button_count() == 4) {
        VESPER_CHECK_EQ(guest.client.button_at(0)->code, visor::host::wayland::kButtonRight);
        VESPER_CHECK_EQ(guest.client.button_at(1)->code, visor::host::wayland::kButtonRight);
        VESPER_CHECK_EQ(guest.client.button_at(2)->code, visor::host::wayland::kButtonMiddle);
        VESPER_CHECK_EQ(guest.client.button_at(3)->code, visor::host::wayland::kButtonMiddle);
        VESPER_CHECK(guest.client.button_at(0)->pressed);
        VESPER_CHECK(!guest.client.button_at(1)->pressed);
    }
}

void run_close_tests() {
    Scene scene;
    Guest amber;
    Guest teal;
    VESPER_CHECK(amber.connect(scene.server, "Amber"));
    scene.watch(amber.client);
    VESPER_CHECK(amber.map_block(scene.server, kAmber, 64, 32));
    VESPER_CHECK(teal.connect(scene.server, "Teal"));
    scene.watch(teal.client);
    VESPER_CHECK(teal.map_block(scene.server, kTeal, 64, 32));
    scene.round();

    // The close box asks the amber guest first; the guest's own goodbye
    // takes the window down and hands the keyboard to whoever stands on
    // top.
    const WindowFrame* amber_frame = scene.desk.frame_of(scene.server.shell_surface(0));
    VESPER_CHECK(amber_frame != nullptr);
    if (amber_frame == nullptr) {
        return;
    }
    const RectI close_box = amber_frame->close_box();
    scene.feed(
        Event{PointerDown{.button = 1, .pos = PointI{close_box.pos.x + 2, close_box.pos.y + 2}}});
    scene.feed(
        Event{PointerUp{.button = 1, .pos = PointI{close_box.pos.x + 2, close_box.pos.y + 2}}});

    // The word crossed; the guest takes its own window down. The teal
    // shell is named before the close, because striking the first shell
    // moves the second one's seat in the book.
    VESPER_CHECK(amber.client.close_requested());
    const ShellSurface* teal_shell = scene.server.shell_surface(1);
    amber.client.retire_toplevel();
    VESPER_CHECK(amber.client.settle(scene.server));
    scene.round();

    VESPER_CHECK_EQ(scene.desk.window_count(), 1UZ);
    VESPER_CHECK_EQ(scene.host.get(content_probe(scene, teal_shell, 60, 28)), kTeal);
    // The heir hears the keys now.
    VESPER_CHECK(scene.server.seat().keyboard_focus() == teal_shell->surface());
    scene.feed(Event{KeyDown{.code = 30}});
    VESPER_CHECK_EQ(teal.client.key_count(), 1UZ);
}

void run_stacking_tests() {
    Scene scene;
    Guest amber;
    Guest teal;
    VESPER_CHECK(amber.connect(scene.server, "Amber"));
    scene.watch(amber.client);
    VESPER_CHECK(amber.map_block(scene.server, kAmber, 64, 32));
    VESPER_CHECK(teal.connect(scene.server, "Teal"));
    scene.watch(teal.client);
    VESPER_CHECK(teal.map_block(scene.server, kTeal, 64, 32));
    scene.round();

    // The cascade seats the second window 24 pixels over the first: the
    // faces' shared strip belongs to the later face until the earlier one
    // is raised. (2, 2) into the second face also sits inside the first.
    const PointI overlap = content_probe(scene, scene.server.shell_surface(1), 2, 2);
    VESPER_CHECK_EQ(scene.host.get(overlap), kTeal);

    const WindowFrame* amber_frame = scene.desk.frame_of(scene.server.shell_surface(0));
    VESPER_CHECK(amber_frame != nullptr);
    if (amber_frame == nullptr) {
        return;
    }
    const RectI band = amber_frame->title_bar();
    const PointI on_band{band.pos.x + 30, band.pos.y + 6};
    scene.feed(Event{PointerDown{.button = 1, .pos = on_band}});
    scene.feed(Event{PointerUp{.button = 1, .pos = on_band}});
    scene.round();

    VESPER_CHECK_EQ(scene.host.get(overlap), kAmber);
}

/// A plain focusable widget: a local window's stand-in for the shared-tree
/// judgments, the way an icon's terminal holds the keyboard.
struct Probe final : visor::ui::Widget {
    using visor::ui::Widget::Widget;

    [[nodiscard]] bool focusable() const noexcept override { return true; }

  protected:
    void on_draw(const visor::ui::Painter& /*painter*/) const noexcept override {}
};

void run_shared_tree_focus_tests() {
    Scene scene;
    Guest amber;
    VESPER_CHECK(amber.connect(scene.server, "Amber"));
    scene.watch(amber.client);
    VESPER_CHECK(amber.map_block(scene.server, kAmber, 64, 32));
    scene.round();
    VESPER_CHECK_EQ(scene.server.seat().keyboard_focus(), scene.server.shell_surface(0)->surface());

    // A local window takes the keyboard: the tree's focus crosses to it,
    // and the desk's next round steps the guests aside whole -- the band
    // goes dark, the seat's keyboard word is sent -- instead of stealing
    // the tree back.
    Probe probe{RectI{.pos = PointI{320, 200}, .size = SizeI{.w = 64, .h = 48}}};
    VESPER_CHECK(scene.desktop.add_child(&probe));
    // The seat change is explicit, the same line the local window's opener
    // runs: dismiss the old holder, then seat the new one.
    if (visor::ui::Widget* held = scene.desktop.focused_widget(); held != nullptr) {
        held->set_focused(false);
    }
    probe.set_focused(true);
    scene.round();
    VESPER_CHECK_EQ(scene.desktop.focused_widget(),
                    static_cast<visor::ui::Widget*>(&probe)); // the tree stays with the local one
    VESPER_CHECK(scene.server.seat().keyboard_focus() ==
                 nullptr); // the guest heard the keyboard leave
    VESPER_CHECK(!scene.desk.frame_of(scene.server.shell_surface(0))->active());

    // A press back on the guest's face re-aims the whole desk: the tree's
    // keyboard leaves the local window, the guest's band lights again.
    const PointI inside_amber = content_probe(scene, scene.server.shell_surface(0), 8, 8);
    scene.feed(Event{PointerDown{.button = 1, .pos = inside_amber}});
    scene.feed(Event{PointerUp{.button = 1, .pos = inside_amber}});
    scene.round();
    VESPER_CHECK(scene.desktop.focused_widget() != static_cast<visor::ui::Widget*>(&probe));
    VESPER_CHECK_EQ(scene.server.seat().keyboard_focus(), scene.server.shell_surface(0)->surface());
    VESPER_CHECK(scene.desk.frame_of(scene.server.shell_surface(0))->active());
    VESPER_CHECK(scene.desktop.remove_child(&probe));
}

void run_identity_tests() {
    Scene scene;
    Guest first;
    Guest second;
    Guest third;
    VESPER_CHECK(!scene.desk.window_at(0));
    VESPER_CHECK_EQ(scene.desk.id_of(nullptr), 0U);
    VESPER_CHECK(!scene.desk.act(0, WindowAction::Close));
    VESPER_CHECK(first.connect(scene.server, "Amber"));
    VESPER_CHECK_EQ(scene.desk.id_of(scene.server.shell_surface(0)), 0U);
    scene.watch(first.client);
    VESPER_CHECK(first.map_block(scene.server, kAmber, 64, 32));
    scene.round();
    const auto first_id = scene.info().id;
    VESPER_CHECK(first_id != 0);
    VESPER_CHECK_EQ(first_id, scene.desk.id_of(scene.server.shell_surface(0)));
    VESPER_CHECK_EQ(scene.info().icon_key, "application-x-executable");

    // The compositor must notice a same-length edit in the shell's mutable
    // buffer without requiring a new client image to arrive with it.
    auto* client_window = first.client.toplevel_proxy();
    xdg_toplevel_set_title(client_window, "Aster");
    xdg_toplevel_set_app_id(client_window, "org.example.Aster.desktop");
    VESPER_CHECK(first.client.settle(scene.server));
    scene.desk.collect();
    VESPER_CHECK(scene.dirty.count() != 0);
    VESPER_CHECK_EQ(scene.info().title, "Aster");
    VESPER_CHECK_EQ(scene.info().app_id, "org.example.Aster.desktop");
    VESPER_CHECK_EQ(scene.info().icon_key, "org.example.Aster");
    scene.round();

    VESPER_CHECK(second.connect(scene.server, "Second"));
    scene.watch(second.client);
    VESPER_CHECK(second.map_block(scene.server, kTeal, 64, 32));
    scene.round();
    const auto second_id = scene.info(1).id;
    VESPER_CHECK(second_id != first_id);
    VESPER_CHECK(scene.desk.act(first_id, WindowAction::Close));
    scene.round();
    VESPER_CHECK(first.client.close_requested());
    VESPER_CHECK_EQ(scene.desk.window_count(), 2UZ);
    first.client.retire_toplevel();
    VESPER_CHECK(first.client.settle(scene.server));
    VESPER_CHECK_EQ(scene.info().id, second_id);
    VESPER_CHECK(!scene.desk.window_at(1));
    VESPER_CHECK(third.connect(scene.server, "Third"));
    VESPER_CHECK(third.map_block(scene.server, kAmber, 64, 32));
    VESPER_CHECK(scene.info(0).id != first_id);
    VESPER_CHECK(scene.info(1).id != first_id);
    VESPER_CHECK(!scene.desk.act(first_id, WindowAction::Minimize));
    VESPER_CHECK(!scene.desk.act(second_id, static_cast<WindowAction>(255)));
    VESPER_CHECK(!scene.desk.window_at(2));
}

void run_placement_tests() {
    Scene scene;
    Guest guest;
    constexpr RectI area{.pos = {13, 17}, .size = {.w = 451, .h = 280}};
    scene.desk.set_work_area(area);
    VESPER_CHECK(guest.connect(scene.server, "Place"));
    scene.watch(guest.client);
    VESPER_CHECK(guest.map_block(scene.server, kAmber, 64, 32));
    scene.round();
    const auto* frame = scene.desk.frame_of(scene.server.shell_surface(0));
    VESPER_CHECK(frame != nullptr);
    if (frame == nullptr) {
        return;
    }
    const auto id = scene.info().id;
    const PointI grab = frame->title_bar().pos + PointI{6, 6};
    scene.feed(PointerDown{.button = 1, .pos = grab});
    scene.feed(PointerMove{.pos = {-30, -30}});
    scene.feed(PointerUp{.button = 1, .pos = {-30, -30}});
    const RectI normal = frame->bounds();
    VESPER_CHECK_EQ(normal.pos, area.pos);

    // A drag asks for a content size, not the frame size, and takes a
    // non-zero work-area origin into account on both axes.
    const auto grip = frame->content_area().pos + PointI{63, 31};
    scene.feed(PointerDown{.button = 1, .pos = grip});
    scene.feed(PointerMove{.pos = {900, 700}});
    scene.feed(PointerUp{.button = 1, .pos = {900, 700}});
    VESPER_CHECK_EQ(guest.client.last_configure_w(), area.size.w - WindowFrame::kChrome.w);
    VESPER_CHECK_EQ(guest.client.last_configure_h(), area.size.h - WindowFrame::kChrome.h);
    VESPER_CHECK_EQ(frame->bounds(), normal);

    VESPER_CHECK(scene.desk.act(id, WindowAction::SnapLeft));
    constexpr RectI left{.pos = area.pos, .size = {.w = 225, .h = 280}};
    VESPER_CHECK_EQ(frame->bounds(), left);
    VESPER_CHECK(scene.info().snapped_left);
    VESPER_CHECK(scene.desk.act(id, WindowAction::SnapRight));
    constexpr RectI right{.pos = {238, 17}, .size = {.w = 226, .h = 280}};
    VESPER_CHECK_EQ(frame->bounds(), right);
    VESPER_CHECK(scene.info().snapped_right);
    VESPER_CHECK(scene.desk.act(id, WindowAction::Fullscreen));
    scene.round();
    VESPER_CHECK_EQ(frame->content_area(), kScreenBounds);
    VESPER_CHECK(frame->title_bar().is_empty() && frame->close_box().is_empty());
    VESPER_CHECK(frame->maximize_box().is_empty() && frame->minimize_box().is_empty());
    VESPER_CHECK(guest.client.last_configure_fullscreen());
    VESPER_CHECK_EQ(guest.client.last_configure_w(), kScreen.w);
    VESPER_CHECK_EQ(guest.client.last_configure_h(), kScreen.h);
    VESPER_CHECK_EQ(scene.host.get({5, 5}), kAmber);
    const PointI padding{kScreen.w - 2, kScreen.h - 2};
    VESPER_CHECK_EQ(scene.host.get(padding),
                    vesper::desktop::style::kColorDeskTheme.background.argb);
    scene.feed(PointerMove{.pos = {5, 5}});
    scene.feed(PointerMove{.pos = padding});
    scene.click(padding);
    scene.feed(visor::host::PointerWheel{.dy = 1, .pos = padding});
    VESPER_CHECK_EQ(guest.client.button_count(), 0UZ);
    VESPER_CHECK(scene.server.seat().pointer_focus() == nullptr);

    // Once the client covers the screen, even the four extreme pixels
    // belong to it. Visor must not draw a focus outline over the image.
    VESPER_CHECK(guest.client.resize_pool(4UZ * kScreen.w * kScreen.h));
    VESPER_CHECK(guest.map_block(scene.server, kAmber, kScreen.w, kScreen.h));
    scene.round();
    VESPER_CHECK_EQ(scene.host.get({0, 0}), kAmber);
    VESPER_CHECK_EQ(scene.host.get({0, kScreen.h - 1}), kAmber);
    VESPER_CHECK_EQ(scene.host.get({kScreen.w - 1, 0}), kAmber);
    VESPER_CHECK_EQ(scene.host.get({kScreen.w - 1, kScreen.h - 1}), kAmber);
    scene.click({kScreen.w - 2, kScreen.h - 2});
    VESPER_CHECK_EQ(guest.client.button_count(), 2UZ); // no resize grip in fullscreen

    // Even an old or smaller commit cannot reset managed geometry.
    VESPER_CHECK(guest.map_block(scene.server, kTeal, 48, 48));
    scene.round();
    VESPER_CHECK_EQ(frame->bounds(), kScreenBounds);
    VESPER_CHECK(scene.desk.act(id, WindowAction::Restore));
    VESPER_CHECK_EQ(frame->bounds(), right);
    VESPER_CHECK(scene.desk.act(id, WindowAction::Maximize));
    scene.round();
    VESPER_CHECK_EQ(frame->bounds(), area);
    VESPER_CHECK(guest.client.last_configure_maximized());
    VESPER_CHECK(!guest.client.last_configure_fullscreen());
    VESPER_CHECK_EQ(guest.client.last_configure_w(), frame->content_area().size.w);
    VESPER_CHECK_EQ(guest.client.last_configure_h(), frame->content_area().size.h);
    VESPER_CHECK(scene.desk.act(id, WindowAction::Minimize));
    VESPER_CHECK(scene.info().maximized && scene.info().minimized);
    scene.desk.set_work_area(kScreenBounds);
    VESPER_CHECK(scene.desk.act(id, WindowAction::Activate));
    VESPER_CHECK_EQ(frame->bounds(), kScreenBounds);
    VESPER_CHECK(scene.desk.act(id, WindowAction::Restore));
    VESPER_CHECK_EQ(frame->bounds(), normal);
    // The still-committed 48x48 buffer must not spill past a 64x32 canvas.
    const auto image = scene.desk.image_for(*frame);
    VESPER_CHECK(image.has_value());
    if (image) {
        VESPER_CHECK_EQ(image->bounds.size.w, 48);
        VESPER_CHECK_EQ(image->bounds.size.h, 32);
    }

    constexpr RectI narrow{.pos = {120, 90}, .size = {.w = 60, .h = 52}};
    scene.desk.set_work_area(narrow);
    VESPER_CHECK_EQ(frame->bounds(), narrow);
    VESPER_CHECK_EQ(frame->content_area().size.w, 60 - WindowFrame::kChrome.w);
    scene.desk.set_work_area({});
    VESPER_CHECK_EQ(frame->bounds(), narrow);
}

void run_controls_tests() {
    Scene scene;
    Guest guest;
    VESPER_CHECK(guest.connect(scene.server, "Control"));
    scene.watch(guest.client);
    VESPER_CHECK(guest.map_block(scene.server, kAmber, 64, 32));
    scene.round();
    const auto* frame = scene.desk.frame_of(scene.server.shell_surface(0));
    VESPER_CHECK(frame != nullptr);
    if (frame == nullptr) {
        return;
    }
    const auto normal = frame->bounds();
    scene.click(frame->maximize_box().pos + PointI{3, 3});
    VESPER_CHECK(scene.info().maximized);
    VESPER_CHECK_EQ(frame->bounds(), kScreenBounds);
    scene.click(frame->maximize_box().pos + PointI{3, 3});
    VESPER_CHECK_EQ(frame->bounds(), normal);
    const PointI title = frame->title_bar().pos + PointI{8, 6};
    scene.click(title);
    scene.click(title);
    VESPER_CHECK(scene.info().maximized);
    const PointI maximized_title = frame->title_bar().pos + PointI{8, 6};
    scene.click(maximized_title);
    scene.click(maximized_title);
    VESPER_CHECK_EQ(frame->bounds(), normal);
    const PointI minimize = frame->minimize_box().pos + PointI{3, 3};
    scene.feed(PointerDown{.button = 1, .pos = minimize});
    scene.feed(PointerUp{.button = 1, .pos = {2, 2}});
    VESPER_CHECK(frame->visible());
    scene.click(minimize);
    VESPER_CHECK(scene.info().minimized);
    VESPER_CHECK(!frame->visible());
    VESPER_CHECK(!scene.desk.image_for(*frame));
    VESPER_CHECK(scene.desktop.focused_widget() == nullptr);
    VESPER_CHECK(scene.server.seat().keyboard_focus() == nullptr);
    VESPER_CHECK(!guest.client.last_configure_activated());
    VESPER_CHECK(scene.desk.act(scene.info().id, WindowAction::Restore));
    VESPER_CHECK(frame->visible() && scene.info().focused);
}

void run_focus_state_tests() {
    Scene scene;
    Guest amber;
    Guest teal;
    VESPER_CHECK(amber.connect(scene.server, "Amber"));
    scene.watch(amber.client);
    VESPER_CHECK(amber.map_block(scene.server, kAmber, 64, 32));
    VESPER_CHECK(teal.connect(scene.server, "Teal"));
    scene.watch(teal.client);
    VESPER_CHECK(teal.map_block(scene.server, kTeal, 64, 32));
    scene.round();
    const auto amber_id = scene.info(0).id;
    const auto teal_id = scene.info(1).id;
    const auto* amber_shell = scene.server.shell_surface(0);
    const auto* teal_shell = scene.server.shell_surface(1);
    const PointI inside = content_probe(scene, amber_shell, 4, 4);
    scene.feed(PointerMove{.pos = inside});
    VESPER_CHECK(scene.server.seat().pointer_focus() == amber_shell->surface());
    VESPER_CHECK(scene.server.seat().keyboard_focus() == teal_shell->surface());
    scene.click(inside);
    VESPER_CHECK(scene.info(0).focused);
    VESPER_CHECK(scene.desk.act(teal_id, WindowAction::Activate));
    scene.round();
    VESPER_CHECK(scene.info(1).focused);
    VESPER_CHECK(!scene.info(0).focused);
    VESPER_CHECK(teal.client.last_configure_activated());
    VESPER_CHECK(!amber.client.last_configure_activated());
    scene.desk.release_focus();
    scene.round();
    VESPER_CHECK(scene.server.seat().keyboard_focus() == nullptr);

    // Minimizing under a held press must retire its capture and bypass
    // both keyboard and pointer delivery, even for a stale direct callback.
    scene.feed(PointerDown{.button = 1, .pos = inside});
    auto* canvas = scene.desktop.focused_widget();
    VESPER_CHECK(canvas != nullptr);
    VESPER_CHECK(scene.desk.act(amber_id, WindowAction::Minimize));
    VESPER_CHECK(scene.server.seat().pointer_focus() == nullptr);
    VESPER_CHECK(scene.server.seat().keyboard_focus() == teal_shell->surface());
    if (canvas != nullptr) {
        canvas->on_key_down('z', {});
        canvas->on_pointer_down(inside, {});
        canvas->on_pointer_move(inside);
        canvas->on_pointer_wheel({.dy = 1, .pos = inside});
    }
    scene.feed(PointerMove{.pos = inside});
    scene.feed(PointerUp{.button = 1, .pos = inside});
    scene.feed(KeyDown{.code = 'a'});
    VESPER_CHECK_EQ(amber.client.button_count(), 3UZ);
    VESPER_CHECK_EQ(amber.client.key_count(), 0UZ);
    VESPER_CHECK_EQ(teal.client.key_count(), 1UZ);
    VESPER_CHECK(scene.server.seat().pointer_focus() == nullptr);
    teal.client.retire_toplevel();
    VESPER_CHECK(teal.client.settle(scene.server));
    scene.round();
    VESPER_CHECK(scene.info().minimized);
    VESPER_CHECK(!scene.info().focused);
    VESPER_CHECK(scene.server.seat().keyboard_focus() == nullptr);
    VESPER_CHECK(scene.desk.act(amber_id, WindowAction::Activate));
    VESPER_CHECK(scene.server.seat().keyboard_focus() == amber_shell->surface());
}

void run_client_request_tests() {
    Scene scene;
    Guest guest;
    VESPER_CHECK(guest.connect(scene.server, "Request"));
    scene.watch(guest.client);
    auto* window = guest.client.toplevel_proxy();
    xdg_toplevel_set_maximized(window);
    xdg_toplevel_set_fullscreen(window, nullptr);
    VESPER_CHECK(guest.map_block(scene.server, kTeal, 64, 32));
    scene.round();
    VESPER_CHECK(scene.info().fullscreen && scene.info().focused);
    VESPER_CHECK(guest.client.last_configure_fullscreen());
    VESPER_CHECK(guest.client.last_configure_activated());
    xdg_toplevel_unset_fullscreen(window);
    VESPER_CHECK(guest.client.settle(scene.server));
    scene.round();
    VESPER_CHECK(!scene.info().fullscreen);
    VESPER_CHECK(scene.info().maximized);
    VESPER_CHECK(guest.client.last_configure_maximized());
    const auto serial = guest.client.last_configure_serial();
    xdg_toplevel_set_maximized(window);
    VESPER_CHECK(guest.client.settle(scene.server));
    scene.round();
    VESPER_CHECK(guest.client.last_configure_serial() != serial);
    xdg_toplevel_unset_maximized(window);
    xdg_toplevel_set_minimized(window);
    VESPER_CHECK(guest.client.settle(scene.server));
    scene.round();
    VESPER_CHECK(!scene.info().maximized);
    VESPER_CHECK(scene.info().minimized);
    VESPER_CHECK(!guest.client.last_configure_maximized());
    VESPER_CHECK(!guest.client.last_configure_activated());
    VESPER_CHECK_EQ(guest.client.last_configure_w(), 64);
    VESPER_CHECK_EQ(guest.client.last_configure_h(), 32);
}

void run_shortcut_tests() {
    Scene scene;
    std::array<Guest, 3> guests;
    for (Guest& guest : guests) {
        VESPER_CHECK(guest.connect(scene.server, "Cycle"));
        scene.watch(guest.client);
        VESPER_CHECK(guest.map_block(scene.server, kAmber, 64, 32));
    }
    scene.round();
    const auto send = [&](std::uint32_t code, Modifiers mods) {
        scene.feed(KeyDown{.code = code, .modifiers = mods});
        scene.feed(KeyUp{.code = code}); // modifiers may already be released
    };
    const PointI inside = content_probe(scene, scene.server.shell_surface(2), 10, 10);
    scene.click(inside);
    send(visor::host::kKeyTab, {.alt = true});
    VESPER_CHECK(scene.info(1).focused);
    send(visor::host::kKeyTab, {.alt = true});
    VESPER_CHECK(scene.info(0).focused);
    send(visor::host::kKeyTab, {.shift = true, .alt = true});
    VESPER_CHECK(scene.info(1).focused);
    send(visor::host::kKeyLeft, {.super = true});
    VESPER_CHECK(scene.info(1).snapped_left);
    send(visor::host::kKeyRight, {.super = true});
    VESPER_CHECK(scene.info(1).snapped_right);
    send(visor::host::kKeyUp, {.super = true});
    VESPER_CHECK(scene.info(1).maximized);
    send(visor::host::kKeyDown, {.super = true});
    VESPER_CHECK(!scene.info(1).maximized);
    VESPER_CHECK(!scene.info(1).minimized);
    send(vesper::input::text_code_for(87, false), {});
    VESPER_CHECK(scene.info(1).fullscreen);
    send('f', {.super = true});
    VESPER_CHECK(!scene.info(1).fullscreen);
    send('m', {.super = true});
    VESPER_CHECK(scene.info(1).minimized && scene.info(0).focused);
    send(visor::host::kKeyTab, {.shift = true, .alt = true});
    VESPER_CHECK(scene.info(2).focused);
    VESPER_CHECK(!scene.desk.shortcut(PointerMove{.pos = inside}));
    VESPER_CHECK(!scene.desk.shortcut(KeyDown{.code = 'W'}));
    VESPER_CHECK(!scene.desk.shortcut(KeyDown{.code = '>', .modifiers = {.alt = true}}));
    scene.feed(KeyDown{.code = visor::host::kKeyTab});
    scene.feed(KeyUp{.code = visor::host::kKeyTab});
    VESPER_CHECK_EQ(guests[2].client.key_count(), 2UZ);
    VESPER_CHECK_EQ(guests[1].client.key_count(), 0UZ);
    // F4 alone is not Alt+F4. It reaches the guest as an evdev key, not
    // the private code used to distinguish it from '>' inside the desk.
    send(vesper::input::text_code_for(62, false), {});
    VESPER_CHECK_EQ(guests[2].client.key_count(), 4UZ);
    if (const auto* key = guests[2].client.key_at(2)) {
        VESPER_CHECK_EQ(key->code, 62U);
    }
    VESPER_CHECK(!guests[2].client.close_requested());
    send(vesper::input::text_code_for(62, false), {.alt = true});
    VESPER_CHECK(guests[2].client.close_requested());
    VESPER_CHECK_EQ(guests[2].client.key_count(), 4UZ);
    VESPER_CHECK_EQ(scene.desk.window_count(), 3UZ);
}

} // namespace

void run_compositor_desk_tests() {
    run_two_windows_tests();
    run_alpha_tests();
    run_focus_tests();
    run_drag_tests();
    run_pointer_grab_tests();
    run_auxiliary_button_tests();
    run_close_tests();
    run_stacking_tests();
    run_shared_tree_focus_tests();
    run_identity_tests();
    run_placement_tests();
    run_controls_tests();
    run_focus_state_tests();
    run_client_request_tests();
    run_shortcut_tests();
}
