#include "wm/surface_input.hpp"

#include "input/keymap.hpp"
#include "protocol/wayland/seat.hpp"
#include "protocol/wayland/shell.hpp"

#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/bindings/events/modifiers.hpp"
#include "visor/bindings/events/pointer_words.hpp"
#include "visor/bindings/wayland/event_wire.hpp"
#include "visor/canvas/color.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/widgets/widget.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace vesper::wm {
namespace {

namespace wire = visor::host::wayland;

/// The desk speaks the text convention -- every host folds evdev inside its
/// own gate, and the desk's consumers eat code points -- while the Wayland
/// wire speaks evdev. A typable code goes back to its key number before the
/// seat carries it; the core's named keys and the arrows ride values the
/// inverse table does not type, and zero means pass-through.
std::uint32_t wire_code(std::uint32_t code) noexcept {
    // TextFoldTable moves non-printing evdev keys in the ASCII range
    // above 0x10000. Undo that escape for unclaimed function keys and
    // modifiers before a client looks them up in its xkb keymap.
    constexpr std::uint32_t opaque = 0x10000U;
    if (code >= opaque + 32 && code <= opaque + 126) {
        return code - opaque;
    }
    const std::uint32_t wire = vesper::input::evdev_code_for(code);
    return wire != 0 ? wire : code;
}

} // namespace

SurfaceInput::SurfaceInput(visor::base::RectI bounds, wayland::ShellSurface* shell,
                           wayland::Seat* seat) noexcept
    : Widget{bounds}, shell_{shell}, seat_{seat} {}

visor::base::RectI SurfaceInput::image_bounds() const noexcept {
    const auto box = bounds();
    return {
        .pos = box.pos,
        .size =
            {
                .w = std::min(shell_->width(), box.size.w),
                .h = std::min(shell_->height(), box.size.h),
            },
    };
}

bool SurfaceInput::on_padding(visor::base::PointI at) const noexcept {
    if (!bounds().contains(at) || image_bounds().contains(at)) {
        return false;
    }
    // Uncovered space belongs to the frame, not to the old client image.
    // An ongoing implicit grab still gets motion and release outside it.
    if (seat_ != nullptr && pressed_button_ == 0) {
        seat_->pointer_leave();
    }
    return true;
}

void SurfaceInput::on_draw(const visor::ui::Painter& painter) const noexcept {
    // During an asynchronous resize an old or grid-rounded buffer may not
    // cover the new canvas yet. Paint only the uncovered strips, never the
    // client's actual pixels (including transparent ones).
    const auto box = bounds();
    const auto [width, height] = image_bounds().size;
    if (width < box.size.w) {
        painter.fill(
            {
                .pos = {box.pos.x + width, box.pos.y},
                .size = {.w = box.size.w - width, .h = height},
            },
            visor::canvas::ColorRole::Background);
    }
    if (height < box.size.h) {
        painter.fill(
            {
                .pos = {box.pos.x, box.pos.y + height},
                .size = {.w = box.size.w, .h = box.size.h - height},
            },
            visor::canvas::ColorRole::Background);
    }
}

void SurfaceInput::set_on_focus(FocusHandler handler, void* context) noexcept {
    on_focus_ = handler;
    focus_context_ = context;
}

void SurfaceInput::suspend() noexcept {
    resizing_ = false;
    pressed_button_ = 0;
    set_focused(false);
    set_visible(false);
    if (seat_ != nullptr && seat_->pointer_focus() == shell_->surface()) {
        seat_->pointer_leave();
    }
}

void SurfaceInput::note_commit() noexcept {
    invalidate(bounds());
}

void SurfaceInput::note_damage(visor::base::RectI surface_damage) noexcept {
    if (surface_damage.is_empty()) {
        invalidate(bounds()); // the guest's word for "the whole face"
        return;
    }
    // The report is surface-local; the debt is canvas-shaped. The overlap
    // of the two is everything the desk owes, clipped where the guest
    // over-reports.
    const visor::base::RectI moved{
        .pos = visor::base::PointI{bounds().pos.x + surface_damage.pos.x,
                                   bounds().pos.y + surface_damage.pos.y},
        .size = surface_damage.size,
    };
    const int left = moved.pos.x > bounds().pos.x ? moved.pos.x : bounds().pos.x;
    const int top = moved.pos.y > bounds().pos.y ? moved.pos.y : bounds().pos.y;
    const int moved_right = moved.pos.x + moved.size.w;
    const int moved_bottom = moved.pos.y + moved.size.h;
    const int own_right = bounds().pos.x + bounds().size.w;
    const int own_bottom = bounds().pos.y + bounds().size.h;
    const int right = moved_right < own_right ? moved_right : own_right;
    const int bottom = moved_bottom < own_bottom ? moved_bottom : own_bottom;
    const visor::base::RectI owed{
        .pos = visor::base::PointI{left, top},
        .size = visor::base::SizeI{.w = right - left, .h = bottom - top},
    };
    if (!owed.is_empty()) {
        invalidate(owed);
    }
}

visor::base::PointI SurfaceInput::local(visor::base::PointI at) const noexcept {
    return visor::base::PointI{at.x - bounds().pos.x, at.y - bounds().pos.y};
}

void SurfaceInput::on_key_down(std::uint32_t code, visor::host::Modifiers modifiers) noexcept {
    if (visible() && seat_ != nullptr && seat_->keyboard_focus() == shell_->surface()) {
        seat_->set_modifiers(modifiers);
        seat_->key(wire_code(code), true);
    }
}

void SurfaceInput::on_key_up(std::uint32_t code, visor::host::Modifiers modifiers) noexcept {
    if (visible() && seat_ != nullptr && seat_->keyboard_focus() == shell_->surface()) {
        seat_->set_modifiers(modifiers);
        seat_->key(wire_code(code), false);
    }
}

void SurfaceInput::set_on_resize(ResizeHandler handler, void* context) noexcept {
    on_resize_ = handler;
    resize_context_ = context;
    if (handler == nullptr) {
        resizing_ = false;
    }
}

#ifndef VESPER_VISOR_AUX_INPUT
void SurfaceInput::note_button(std::uint32_t button) noexcept {
    next_button_ = button;
}
#endif

void SurfaceInput::on_pointer_down(visor::base::PointI at,
                                   visor::host::Modifiers /*modifiers*/) noexcept {
#ifdef VESPER_VISOR_AUX_INPUT
    press(at, wire::kButtonLeft);
#else
    // The original Wayland host maps right to 2 and middle to 3.
    const auto button = std::exchange(next_button_, 1U);
    if (button == 2 || button == 3) {
        press(at, button == 2 ? wire::kButtonRight : wire::kButtonMiddle);
    } else {
        press(at, wire::kButtonLeft);
    }
#endif
}

#ifdef VESPER_VISOR_AUX_INPUT
void SurfaceInput::on_aux_pointer_down(const visor::host::PointerDown& event) noexcept {
    if (event.button == visor::host::kPointerSecondary ||
        event.button == visor::host::kPointerMiddle) {
        press(event.pos, event.button == visor::host::kPointerSecondary ? wire::kButtonRight
                                                                        : wire::kButtonMiddle);
    }
}

void SurfaceInput::on_aux_pointer_up(const visor::host::PointerUp& event) noexcept {
    on_pointer_up(event.pos);
}

void SurfaceInput::on_pointer_cancel() noexcept {
    resizing_ = false;
    pressed_button_ = 0;
}
#endif

void SurfaceInput::press(visor::base::PointI at, std::uint32_t button) noexcept {
    if (!visible()) {
        return;
    }
    if (on_focus_ != nullptr) {
        on_focus_(*this, focus_context_);
    }
    // The desk's own grip: a press in the bottom-right square starts a
    // resize instead of a guest press, the one corner of the face the
    // window manager keeps for itself. Capture keeps the moves coming for
    // the drag's whole life, the band's own trick. The test runs in the
    // face's own coordinates -- the router's at is the scene's word.
    const visor::base::PointI face = local(at);
    if (button == wire::kButtonLeft && on_resize_ != nullptr &&
        face.x >= bounds().size.w - kResizeGrip && face.y >= bounds().size.h - kResizeGrip) {
        resizing_ = true;
        return;
    }
    if (seat_ != nullptr && shell_->surface() != nullptr && !on_padding(at)) {
        pressed_button_ = button;
        seat_->pointer_enter(shell_->surface(), local(at));
        seat_->pointer_button(button, true);
    }
}

void SurfaceInput::on_pointer_up(visor::base::PointI at) noexcept {
    if (resizing_) {
        resizing_ = false;
        return;
    }
    if (visible() && pressed_button_ != 0 && seat_ != nullptr && shell_->surface() != nullptr) {
        if (seat_->pointer_focus() != shell_->surface()) {
            seat_->pointer_enter(shell_->surface(), local(at));
        }
        seat_->pointer_button(std::exchange(pressed_button_, 0U), false);
    }
}

void SurfaceInput::on_pointer_move(visor::base::PointI at) noexcept {
    if (!visible()) {
        return;
    }
    if (resizing_) {
        // The wanted face is the drag's own geometry in face coordinates,
        // floored at one readable cell block; the desk that wired the
        // handler clamps the rest (the desktop's edge is its knowledge,
        // not this widget's).
        const visor::base::PointI face = local(at);
        const visor::base::SizeI wanted{
            .w = std::max(face.x + (kResizeGrip / 2), kMinFace),
            .h = std::max(face.y + (kResizeGrip / 2), kMinFace),
        };
        on_resize_(*this, wanted, resize_context_);
        return;
    }
    if (seat_ != nullptr && shell_->surface() != nullptr &&
        (pressed_button_ != 0 || !on_padding(at))) {
        seat_->pointer_enter(shell_->surface(), local(at));
    }
}

void SurfaceInput::on_pointer_wheel(const visor::host::PointerWheel& wheel) noexcept {
    if (!visible() || seat_ == nullptr || shell_->surface() == nullptr ||
        (wheel.dx == 0 && wheel.dy == 0) || on_padding(wheel.pos)) {
        return;
    }
    if (seat_->pointer_focus() != shell_->surface()) {
        seat_->pointer_enter(shell_->surface(), local(wheel.pos));
    }
    seat_->pointer_wheel(wheel.dx, wheel.dy);
}

bool SurfaceInput::focusable() const noexcept {
    return true;
}

} // namespace vesper::wm
