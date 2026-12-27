#include "wm/window_manager.hpp"

#include "compositor/scene/scene.hpp"
#include "input/keymap.hpp"
#include "protocol/wayland/server.hpp"
#include "protocol/wayland/shell.hpp"
#include "ui/window_frame/window_frame.hpp"
#include "visor/base/geometry/point.hpp"
#include "visor/draw/mono_font.hpp"

#include "protocol/wayland/seat.hpp"
#include "protocol/wayland/surface.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/base/helpers/rect_helper.hpp"
#include "visor/bindings/events.hpp"
#include "visor/bindings/events/key_words.hpp"
#ifndef VESPER_VISOR_AUX_INPUT
#    include "visor/bindings/events/pointer_words.hpp"
#endif

#include "visor/ui/widgets/widget.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

namespace vesper::wm {
bool WindowManager::Slot::is_floating() const noexcept {
    return !fullscreen && placement == Placement::Floating;
}

using visor::base::RectI;
using visor::base::SizeI;
namespace {

// The cascade: every window ever placed takes the next seat, so two
// guests mapping in a row always overlap by construction -- the stacking
// judgment's own stage. The first seat clears the desk's icon column (56
// wide at x=16), where the local windows' launchers live.
constexpr int kCascadeStep = 24;
constexpr visor::base::PointI kFirstSeat{88, 56};

RectI fit(RectI box, RectI area) noexcept {
    box.size.w = std::min(box.size.w, area.size.w);
    box.size.h = std::min(box.size.h, area.size.h);
    box.pos.x = std::clamp(box.pos.x, area.pos.x, area.pos.x + area.size.w - box.size.w);
    box.pos.y = std::clamp(box.pos.y, area.pos.y, area.pos.y + area.size.h - box.size.h);
    return box;
}

SizeI decorated(SizeI size) noexcept {
    return {.w = size.w + WindowFrame::kChrome.w, .h = size.h + WindowFrame::kChrome.h};
}

std::string_view icon_key(std::string_view app_id) noexcept {
    constexpr std::string_view suffix = ".desktop";
    if (app_id.ends_with(suffix)) {
        app_id.remove_suffix(suffix.size());
    }
    return app_id.empty() ? "application-x-executable" : app_id;
}

std::optional<WindowAction> key_action(const visor::host::KeyDown& key, bool floating,
                                       bool fullscreen) noexcept {
    const auto mods = key.modifiers;
    if (mods.ctrl || mods.shift) {
        return std::nullopt;
    }
    // The Wayland host folds evdev function keys out of printable ASCII.
    // A raw 62 or 87 here would also catch '>' or 'W'.
    constexpr std::uint16_t evdev_f4 = 62;
    constexpr std::uint16_t evdev_f11 = 87;
    if (mods.alt) {
        if (!mods.super && key.code == input::text_code_for(evdev_f4, false)) {
            return WindowAction::Close;
        }
        return std::nullopt;
    }
    if (!mods.super) {
        if (key.code == input::text_code_for(evdev_f11, false)) {
            return fullscreen ? WindowAction::Restore : WindowAction::Fullscreen;
        }
        return std::nullopt;
    }
    switch (key.code) {
        case visor::host::kKeyLeft:
            return WindowAction::SnapLeft;
        case visor::host::kKeyRight:
            return WindowAction::SnapRight;
        case visor::host::kKeyUp:
            return WindowAction::Maximize;
        case visor::host::kKeyDown:
            return floating ? WindowAction::Minimize : WindowAction::Restore;
        case 'm':
            return WindowAction::Minimize;
        case 'f':
            return fullscreen ? WindowAction::Restore : WindowAction::Fullscreen;
        case 'q':
            return WindowAction::Close;
        default:
            return std::nullopt;
    }
}

} // namespace

WindowManager::WindowManager(Desktop& desktop, wayland::Server& server,
                             const visor::draw::MonoFont& title_font) noexcept
    : desktop_{desktop}, server_{server}, title_font_{title_font}, work_area_{desktop.bounds()} {
    server_.set_shell_hooks(wayland::ShellHooks{
        .on_map = &WindowManager::on_shell_map,
        .on_unmap = &WindowManager::on_shell_unmap,
        .context = this,
    });
}

WindowManager::~WindowManager() {
    server_.set_shell_hooks(wayland::ShellHooks{});
    for (Slot& slot : slots_) {
        drop_slot(slot);
    }
}

std::uint32_t WindowManager::id_of(const wayland::ShellSurface* shell) const noexcept {
    for (const Slot& slot : slots_) {
        if (slot.shell == shell) {
            return slot.id;
        }
    }
    return 0;
}

std::optional<WindowInfo> WindowManager::window_at(std::size_t index) const noexcept {
    for (const Slot& slot : slots_) {
        if (slot.frame == nullptr) {
            continue;
        }
        if (index == 0) {
            const auto app_id = slot.shell->app_id();
            return WindowInfo{
                .id = slot.id,
                .title = slot.shell->title(),
                .app_id = app_id,
                .focused = slot.focused,
                .minimized = !slot.frame->visible(),
                .maximized = !slot.fullscreen && slot.placement == Placement::Maximized,
                .fullscreen = slot.fullscreen,
                .icon_key = icon_key(app_id),
                .snapped_left = !slot.fullscreen && slot.placement == Placement::Left,
                .snapped_right = !slot.fullscreen && slot.placement == Placement::Right,
            };
        }
        --index;
    }
    return std::nullopt;
}

void WindowManager::Slot::remember_position() noexcept {
    if (is_floating()) {
        floating.pos = frame->bounds().pos;
    }
}

void WindowManager::Slot::configure() const noexcept {
    const auto size = frame->content_area().size;
    shell->configure(std::max(size.w, 1), std::max(size.h, 1),
                     !fullscreen && placement == Placement::Maximized, fullscreen, focused);
}

void WindowManager::Slot::refresh_title() noexcept {
    // The shell updates one buffer in place, including same-length edits.
    const std::string_view text = shell->title();
    if (std::string_view{title.data()} != text) {
        std::ranges::copy(text, title.begin());
        title[text.size()] = '\0';
        frame->set_title({title.data(), text.size()});
    }
}

void WindowManager::set_work_area(RectI area) noexcept {
    area = visor::base::intersect(area, desktop_.bounds());
    if (area.is_empty() || area == work_area_) {
        return;
    }
    work_area_ = area;
    for (Slot& slot : slots_) {
        if (slot.frame != nullptr) {
            slot.remember_position();
            arrange(slot);
            slot.configure();
        }
    }
}

void WindowManager::arrange(Slot& slot) noexcept {
    using Mode = WindowFrame::Mode;
    RectI box = work_area_;
    Mode mode = Mode::Maximized;
    if (slot.fullscreen) {
        mode = Mode::Fullscreen;
        box = desktop_.bounds();
    } else if (slot.placement == Placement::Floating) {
        mode = Mode::Floating;
        box = fit(slot.floating, work_area_);
    } else if (slot.placement != Placement::Maximized) {
        mode = Mode::Snapped;
        const int half = box.size.w / 2;
        if (slot.placement == Placement::Left) {
            box.size.w = std::max(1, half);
        } else {
            box.pos.x += half;
            box.size.w -= half;
        }
    }
    slot.frame->arrange(box, work_area_, mode);
    slot.canvas->set_on_resize(slot.is_floating() ? &WindowManager::on_face_resize : nullptr, this);
}

bool WindowManager::act(std::uint32_t id, WindowAction action) noexcept {
    Slot* slot = slot_by_id(id);
    if (slot == nullptr) {
        return false;
    }
    slot->remember_position();
    switch (action) {
        case WindowAction::Close:
            slot->shell->request_close(); // only unmap retires the ID
            return true;
        case WindowAction::Minimize:
            minimize(*slot);
            return true;
        case WindowAction::Activate:
            break;
        case WindowAction::Restore:
            // Undo one layer at a time: hidden -> visible -> previous
            // placement under fullscreen -> floating geometry.
            if (slot->frame->visible()) {
                if (slot->fullscreen) {
                    slot->fullscreen = false;
                } else {
                    slot->placement = Placement::Floating;
                }
            }
            break;
        case WindowAction::Fullscreen:
            slot->fullscreen = true;
            break;
        case WindowAction::Maximize:
            slot->fullscreen = false;
            slot->placement = Placement::Maximized;
            break;
        case WindowAction::SnapLeft:
        case WindowAction::SnapRight:
            slot->fullscreen = false;
            slot->placement = action == WindowAction::SnapLeft ? Placement::Left : Placement::Right;
            break;
        default:
            return false;
    }
    arrange(*slot);
    focus_slot(*slot);
    return true;
}

bool WindowManager::cycle(bool reverse) noexcept {
    // Use the stable slot order, not a stacking order that changes with
    // every raise(). A third press must be able to reach a third window.
    const auto* const focused = std::ranges::find(slots_, true, &Slot::focused);
    if (focused == slots_.end()) {
        if (Slot* top = topmost_slot()) {
            focus_slot(*top);
            return true;
        }
        return false;
    }
    auto pos = static_cast<std::size_t>(focused - slots_.begin());
    const auto step = reverse ? 1UZ : slots_.size() - 1;
    do {
        pos = (pos + step) % slots_.size();
        Slot& next = slots_[pos];
        if (next.frame != nullptr && next.frame->visible()) {
            focus_slot(next);
            return true;
        }
    } while (!slots_[pos].focused);
    return false;
}

bool WindowManager::shortcut(const visor::host::Event& event) noexcept {
#ifndef VESPER_VISOR_AUX_INPUT
    // Older Visor routes every button through on_pointer_down(at, mods).
    // Preserve its identity for clients, but don't treat a right-click on
    // a decoration as a request to close, minimize or move a window.
    if (const auto* down = std::get_if<visor::host::PointerDown>(&event);
        down != nullptr && (down->button == 2 || down->button == 3)) {
        const auto* hit = desktop_.hit_test(down->pos);
        for (const Slot& slot : slots_) {
            if (slot.canvas != nullptr && slot.canvas.get() == hit) {
                slot.canvas->note_button(down->button);
                return false;
            }
            if (within(slot.frame.get(), hit)) {
                return true;
            }
        }
        return false;
    }
#endif
    if (const auto* up = std::get_if<visor::host::KeyUp>(&event)) {
        // Modifiers and even the focused client can change between a
        // shortcut and its release. Never leak that release into a client.
        auto* held = std::ranges::find(held_shortcuts_, up->code);
        if (up->code != 0 && held != held_shortcuts_.end()) {
            *held = 0;
            return true;
        }
        return false;
    }
    const auto* key = std::get_if<visor::host::KeyDown>(&event);
    if (key == nullptr) {
        return false;
    }
    const auto mods = key->modifiers;
    if (key->code == visor::host::kKeyTab && mods.alt && !mods.ctrl && !mods.super) {
        if (!cycle(mods.shift)) {
            return false;
        }
    } else {
        auto* const slot = std::ranges::find(slots_, true, &Slot::focused);
        if (slot == slots_.end() || desktop_.focused_widget() != slot->canvas.get()) {
            return false;
        }
        if (key->code == visor::host::kKeyTab) {
            // Visor uses Tab to walk local widgets. A guest owns its own
            // traversal, including Shift+Tab and terminal completion.
            slot->canvas->on_key_down(key->code, mods);
            return true;
        }
        const auto action = key_action(*key, slot->is_floating(), slot->fullscreen);
        if (!action || !act(slot->id, *action)) {
            return false;
        }
    }
    if (!std::ranges::contains(held_shortcuts_, key->code)) {
        if (auto* free = std::ranges::find(held_shortcuts_, 0U); free != held_shortcuts_.end()) {
            *free = key->code;
        }
    }
    return true;
}

void WindowManager::minimize(Slot& slot) noexcept {
    slot.canvas->suspend();
    slot.frame->close();
    if (slot.focused) {
        focus_next_visible();
    }
}

bool WindowManager::collect_requests(Slot& slot) noexcept {
    using wayland::StateRequest;
    auto request = slot.shell->take_state_request();
    if (!request) {
        return false;
    }
    slot.remember_position();
    bool hide = false;
    do {
        switch (*request) {
            case StateRequest::Maximize:
                slot.placement = Placement::Maximized;
                break;
            case StateRequest::Unmaximize:
                if (slot.placement == Placement::Maximized) {
                    slot.placement = Placement::Floating;
                }
                break;
            case StateRequest::Fullscreen:
                slot.fullscreen = true;
                break;
            case StateRequest::Unfullscreen:
                slot.fullscreen = false;
                break;
            case StateRequest::Minimize:
                hide = true;
                break;
        }
        request = slot.shell->take_state_request();
    } while (request);
    arrange(slot);
    if (hide) {
        minimize(slot);
    }
    return true;
}

std::optional<compositor::Layer>
WindowManager::image_for(const visor::ui::Widget& window) const noexcept {
    for (const Slot& slot : slots_) {
        if (slot.frame.get() != &window || !window.visible() || slot.shell->surface() == nullptr ||
            !slot.canvas->visible() || slot.canvas->bounds().is_empty()) {
            continue;
        }
        const auto view = slot.shell->surface()->frame().view;
        if (view.words == nullptr) {
            break;
        }
        return compositor::Layer{
            .bounds = slot.canvas->image_bounds(),
            .content =
                compositor::ImageView{
                    .words = view.words,
                    .stride_words = view.stride_words,
                    .has_alpha = view.has_alpha,
                },
        };
    }
    return std::nullopt;
}

void WindowManager::collect() noexcept {
    for (Slot& slot : slots_) {
        if (slot.shell == nullptr || slot.shell->surface() == nullptr) {
            continue;
        }
        slot.refresh_title();
        const wayland::Surface::Frame frame = slot.shell->surface()->frame();
        if (frame.epoch != slot.epoch) {
            // More than one commit can arrive during a dispatch. The snapshot
            // includes all of them, but its damage describes only the last.
            const bool single_commit = frame.epoch == slot.epoch + 1;
            slot.epoch = frame.epoch;
            const SizeI size{.w = frame.view.width, .h = frame.view.height};
            const bool resized = size != slot.image_size;
            slot.image_size = size;
            // Only floating windows follow a changed client size. A slow
            // or fixed-size client cannot undo a snap or fill the panel.
            if (resized && slot.is_floating()) {
                slot.remember_position();
                slot.floating.size = decorated(size);
                arrange(slot);
            }
            if (slot.frame->visible()) {
                if (single_commit && !resized) {
                    slot.canvas->note_damage(frame.damage);
                } else {
                    slot.canvas->note_commit();
                }
            }
        }
        if (collect_requests(slot)) {
            slot.configure();
        }
    }
}

void WindowManager::release_focus() noexcept {
    defocus_all();
}

void WindowManager::settle_focus() noexcept {
    for (Slot& slot : slots_) {
        if (slot.focused) {
            reclaim_tree_focus(slot);
            return;
        }
    }
}

void WindowManager::reclaim_tree_focus(Slot& slot) noexcept {
    // The tree is shared with the desk's own windows, so the focused
    // guest's claim runs only so far. A keyboard sitting inside any
    // guest's frame -- the aim's own close button, another guest's band
    // child -- comes back to the aimed canvas: guest chrome is the desk's
    // own furniture. One held outside every guest frame -- an icon's
    // terminal, an about box -- belongs to that window: the guests step
    // aside whole, bands dark and the seat's keyboard word sent, instead
    // of stealing the tree back every round.
    visor::ui::Widget* holder = desktop_.focused_widget();
    if (holder == slot.canvas.get()) {
        return;
    }
    if (holder == nullptr) {
        slot.canvas->set_focused(true);
        return;
    }
    for (const Slot& other : slots_) {
        if (other.frame != nullptr && within(other.frame.get(), holder)) {
            holder->set_focused(false);
            slot.canvas->set_focused(true);
            return;
        }
    }
    defocus_all();
}

const WindowFrame* WindowManager::frame_of(const wayland::ShellSurface* shell) const noexcept {
    for (const Slot& slot : slots_) {
        if (slot.shell == shell) {
            return slot.frame.get();
        }
    }
    return nullptr;
}

std::size_t WindowManager::window_count() const noexcept {
    std::size_t count = 0;
    for (const Slot& slot : slots_) {
        if (slot.frame != nullptr) {
            ++count;
        }
    }
    return count;
}

void WindowManager::on_shell_map(wayland::ShellSurface& shell, void* context) noexcept {
    auto* desk = static_cast<WindowManager*>(context);
    desk->handle_map(shell);
}

void WindowManager::on_shell_unmap(wayland::ShellSurface& shell, void* context) noexcept {
    auto* desk = static_cast<WindowManager*>(context);
    desk->handle_unmap(shell);
}

void WindowManager::on_frame_focus(WindowFrame& frame, void* context) noexcept {
    // The press cue: the frame under the pointer takes the desk's focus.
    auto* desk = static_cast<WindowManager*>(context);
    Slot* slot = desk->slot_of_frame(frame);
    if (slot != nullptr) {
        desk->focus_slot(*slot);
    }
}

void WindowManager::on_frame_close(WindowFrame& frame, void* context) noexcept {
    // The protocol owner chooses the wire operation. Only unmap removes
    // the window, even when the client ignores this request.
    auto* desk = static_cast<WindowManager*>(context);
    const Slot* slot = desk->slot_of_frame(frame);
    if (slot != nullptr && slot->shell != nullptr) {
        slot->shell->request_close();
    }
}

void WindowManager::on_frame_control(WindowFrame& frame, WindowFrame::Control control,
                                     void* context) noexcept {
    auto& desk = *static_cast<WindowManager*>(context);
    const Slot* slot = desk.slot_of_frame(frame);
    if (slot == nullptr) {
        return;
    }
    WindowAction action = WindowAction::Minimize;
    if (control == WindowFrame::Control::ToggleMaximize) {
        action = slot->placement == Placement::Maximized ? WindowAction::Restore
                                                         : WindowAction::Maximize;
    }
    static_cast<void>(desk.act(slot->id, action));
}

void WindowManager::on_face_focus(SurfaceInput& canvas, void* context) noexcept {
    auto& desk = *static_cast<WindowManager*>(context);
    if (Slot* slot = desk.slot_of_canvas(canvas)) {
        desk.focus_slot(*slot);
    }
}

void WindowManager::on_face_resize(SurfaceInput& canvas, visor::base::SizeI wanted,
                                   void* context) noexcept {
    // The grip spoke; the desk clamps the want into its own bounds (the
    // face cannot push its frame past the desktop's edge) and asks. The
    // window follows when the guest answers, not when the grip moves --
    // the guest owns the pace, the same way it owns the close.
    auto* desk = static_cast<WindowManager*>(context);
    const Slot* slot = desk->slot_of_canvas(canvas);
    if (slot == nullptr || !slot->is_floating() || !slot->frame->visible()) {
        return;
    }
    const auto area = desk->work_area_;
    const int slack_w =
        area.pos.x + area.size.w - slot->frame->bounds().pos.x - WindowFrame::kChrome.w;
    const int slack_h =
        area.pos.y + area.size.h - slot->frame->bounds().pos.y - WindowFrame::kChrome.h;
    const auto fit = [](int requested, int available) {
        const int limit = std::max(available, 1);
        return std::clamp(requested, std::min(SurfaceInput::kMinFace, limit), limit);
    };
    const int width = fit(wanted.w, slack_w);
    const int height = fit(wanted.h, slack_h);
    slot->shell->request_resize(width, height);
}

void WindowManager::handle_map(wayland::ShellSurface& shell) noexcept {
    Slot* slot = nullptr;
    for (Slot& candidate : slots_) {
        if (candidate.frame == nullptr) {
            slot = &candidate;
            break;
        }
    }
    if (slot == nullptr || last_id_ == std::numeric_limits<std::uint32_t>::max()) {
        // Never wrap into an ID a panel may still hold.
        return;
    }
    const int step = static_cast<int>(last_id_ % kWindowCapacity) * kCascadeStep;
    const SizeI image_size{.w = shell.width(), .h = shell.height()};
    const RectI bounds{
        .pos = {work_area_.pos.x + kFirstSeat.x + step, work_area_.pos.y + kFirstSeat.y + step},
        .size = decorated(image_size),
    };
    auto frame = std::unique_ptr<WindowFrame>{
        new (std::nothrow) WindowFrame(fit(bounds, work_area_), {}, title_font_, work_area_)};
    if (!frame || !frame->initialize()) {
        return;
    }
    auto canvas = std::unique_ptr<SurfaceInput>{
        new (std::nothrow) SurfaceInput(frame->content_area(), &shell, &server_.seat())};
    if (!canvas || !frame->set_content(canvas.get(), WindowFrame::Backing::Transparent) ||
        !desktop_.add_child(frame.get())) {
        return;
    }
    frame->set_active(false);
    frame->set_on_focus(&WindowManager::on_frame_focus, this);
    frame->set_on_close(&WindowManager::on_frame_close, this);
    frame->set_on_control(&WindowManager::on_frame_control, this);
    canvas->set_on_resize(&WindowManager::on_face_resize, this);
    canvas->set_on_focus(&WindowManager::on_face_focus, this);
    *slot = Slot{
        .id = ++last_id_,
        .shell = &shell,
        .frame = std::move(frame),
        .canvas = std::move(canvas),
        .image_size = image_size,
        .floating = bounds,
    };
    slot->refresh_title();
    static_cast<void>(collect_requests(*slot));
    if (slot->frame->visible()) {
        focus_slot(*slot);
    } else {
        slot->configure();
    }
}

void WindowManager::handle_unmap(wayland::ShellSurface& shell) noexcept {
    Slot* slot = slot_of(&shell);
    if (slot == nullptr) {
        return;
    }
    const bool was_focused = slot->focused;
    drop_slot(*slot);
    if (was_focused) {
        focus_next_visible();
    }
}

void WindowManager::focus_next_visible() noexcept {
    if (Slot* heir = topmost_slot()) {
        focus_slot(*heir);
    } else {
        defocus_all();
    }
}

void WindowManager::focus_slot(Slot& slot) noexcept {
    if (!slot.focused) {
        defocus_all();
    }
    // The tree's keyboard is a single seat: a local window's widget may
    // hold it when this aim starts, and set_focused only sets its own
    // bit, so the old holder is dismissed by hand first.
    if (visor::ui::Widget* holder = desktop_.focused_widget();
        holder != nullptr && holder != slot.canvas.get()) {
        holder->set_focused(false);
    }
    slot.focused = true;
    slot.frame->set_visible(true);
    slot.canvas->set_visible(true);
    slot.frame->set_active(true);
    static_cast<void>(slot.frame->raise());
    slot.canvas->set_focused(true); // the tree's keyboard holder, one at a time
    server_.seat().keyboard_enter(slot.shell->surface());
    slot.configure();
}

void WindowManager::defocus_all() noexcept {
    for (Slot& slot : slots_) {
        if (slot.frame == nullptr || !slot.focused) {
            continue;
        }
        slot.focused = false;
        slot.frame->set_active(false);
        slot.canvas->set_focused(false);
        slot.configure();
    }
    server_.seat().keyboard_leave();
}

// The subtree walk mirrors visor's own draw()/hit_test() shape, recursion
// and all.
// NOLINTNEXTLINE(misc-no-recursion)
bool WindowManager::within(visor::ui::Widget* node, const visor::ui::Widget* target) noexcept {
    if (node == nullptr || target == nullptr) {
        return false;
    }
    if (node == target) {
        return true;
    }
    for (std::size_t i = 0; i < node->child_count(); ++i) {
        if (within(node->child(i), target)) {
            return true;
        }
    }
    return false;
}

WindowManager::Slot* WindowManager::topmost_slot() noexcept {
    // The desktop's child list stacks in add order with raise() moving to
    // the end; the last standing window in that list is the top one.
    for (std::size_t i = desktop_.child_count(); i-- > 0;) {
        const visor::ui::Widget* child = desktop_.child(i);
        for (Slot& slot : slots_) {
            if (slot.frame.get() == child && child->visible()) {
                return &slot;
            }
        }
    }
    return nullptr;
}

WindowManager::Slot* WindowManager::slot_by_id(std::uint32_t id) noexcept {
    for (Slot& slot : slots_) {
        if (slot.id == id && slot.frame != nullptr) {
            return &slot;
        }
    }
    return nullptr;
}

WindowManager::Slot* WindowManager::slot_of(const wayland::ShellSurface* shell) noexcept {
    for (Slot& slot : slots_) {
        if (slot.shell == shell) {
            return &slot;
        }
    }
    return nullptr;
}

WindowManager::Slot* WindowManager::slot_of_frame(const WindowFrame& frame) noexcept {
    for (Slot& slot : slots_) {
        if (slot.frame.get() == &frame) {
            return &slot;
        }
    }
    return nullptr;
}

WindowManager::Slot* WindowManager::slot_of_canvas(const SurfaceInput& canvas) noexcept {
    for (Slot& slot : slots_) {
        if (slot.canvas.get() == &canvas) {
            return &slot;
        }
    }
    return nullptr;
}

void WindowManager::drop_slot(Slot& slot) noexcept {
    if (slot.frame == nullptr) {
        return;
    }
    if (slot.focused) {
        server_.seat().keyboard_leave();
    }
    if (slot.shell->surface() != nullptr &&
        slot.shell->surface() == server_.seat().pointer_focus()) {
        server_.seat().pointer_leave();
    }
    static_cast<void>(desktop_.remove_child(slot.frame.get()));
    slot = Slot{};
}

} // namespace vesper::wm
