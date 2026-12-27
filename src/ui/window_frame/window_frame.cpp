#include "ui/window_frame/window_frame.hpp"

#include "ui/style/style.hpp"

#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/base/helpers/rect_helper.hpp"
#include "visor/bindings/events/modifiers.hpp"
#include "visor/canvas/color.hpp"
#include "visor/draw/mono_font.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/text.hpp"
#include "visor/ui/theme.hpp"
#include "visor/ui/widgets/widget.hpp"
#include <algorithm>
#include <cstdint>
#include <string_view>

namespace vesper::desktop {

using visor::base::PointI;
using visor::base::RectI;
using visor::base::SizeI;
using visor::canvas::ColorRole;
using visor::ui::CornerRadius;

bool WindowFrame::active() const noexcept {
    return active_;
}

namespace {

/// Shrinks each corner, so an inset fill keeps the outer silhouette one
/// pixel thick instead of letting its own corners poke past it.
CornerRadius inset_corners(CornerRadius radius, int by) noexcept {
    const auto shrink = [by](std::uint8_t value) {
        return static_cast<std::uint8_t>(std::max(static_cast<int>(value) - by, 0));
    };
    return CornerRadius{
        .top_left = shrink(radius.top_left),
        .top_right = shrink(radius.top_right),
        .bottom_right = shrink(radius.bottom_right),
        .bottom_left = shrink(radius.bottom_left),
    };
}

/// Paint one layer of the frame without touching the rectangular guest area.
/// Only the two horizontal strips contain the outer rounded corners.
void paint_frame_layer(const visor::ui::Painter& painter, RectI area, RectI cutout, ColorRole role,
                       CornerRadius radius) noexcept {
    if (cutout.is_empty()) {
        painter.fill_rounded(area, role, radius);
        return;
    }
    const auto strip = [](PointI origin, int width, int height) {
        return RectI{.pos = origin, .size = {.w = width, .h = height}};
    };
    const int right = cutout.pos.x + cutout.size.w;
    const int bottom = cutout.pos.y + cutout.size.h;
    painter.fill_rounded(strip(area.pos, area.size.w, cutout.pos.y - area.pos.y), role,
                         {.top_left = radius.top_left, .top_right = radius.top_right});
    painter.fill_rounded(
        strip({area.pos.x, bottom}, area.size.w, area.pos.y + area.size.h - bottom), role,
        {.bottom_right = radius.bottom_right, .bottom_left = radius.bottom_left});
    painter.fill(strip({area.pos.x, cutout.pos.y}, cutout.pos.x - area.pos.x, cutout.size.h), role);
    painter.fill(strip({right, cutout.pos.y}, area.pos.x + area.size.w - right, cutout.size.h),
                 role);
}

/// Right to left: close, maximize/restore, minimize. A tiny client can
/// leave room for fewer buttons. Never paint or hit outside the band.
RectI button_box(RectI band, int index) noexcept {
    const int offset = band.size.w - ((index + 1) * (style::kCloseInset + style::kCloseBoxSize));
    if (offset < 0 || band.size.h < style::kTitleBarHeight) {
        return {};
    }
    return {
        .pos = {band.pos.x + offset, band.pos.y + style::kCloseInset},
        .size = {.w = style::kCloseBoxSize, .h = style::kCloseBoxSize},
    };
}

} // namespace

WindowFrame::WindowFrame(RectI bounds, std::string_view title, const visor::draw::MonoFont& font,
                         RectI desktop_bounds) noexcept
    : Widget{bounds}, title_{title}, font_{font}, close_{button_box(bounds, 0)}, maximize_{RectI{}},
      minimize_{RectI{}}, desktop_bounds_{desktop_bounds} {
    // Outlined on purpose: a filled button paints in Accent, the same ink
    // the active band wears, and would vanish into it. The hollow box with
    // the title font's X reads on both band states.
    close_.set_outlined(true);
    close_.set_label("X", font_);
    // The close box fires into this frame: the handler's context word is the
    // frame itself, the plain-pointer vocabulary Button's activation takes.
    close_.set_on_activate(&WindowFrame::on_close_activated, this);
    maximize_.set_outlined(true);
    maximize_.set_label("+", font_);
    maximize_.set_on_activate(&WindowFrame::on_control_activated, this);
    minimize_.set_outlined(true);
    minimize_.set_label("-", font_);
    minimize_.set_on_activate(&WindowFrame::on_control_activated, this);
    layout_children();
}

void WindowFrame::on_close_activated([[maybe_unused]] visor::ui::Button& self,
                                     void* context) noexcept {
    auto* const frame = static_cast<WindowFrame*>(context);
    if (!frame->visible() || !frame->close_.visible()) {
        return;
    }
    if (frame->on_close_ != nullptr) {
        frame->on_close_(*frame, frame->close_context_);
        return; // the desk answered; whatever it does is the close
    }
    frame->close();
}

bool WindowFrame::initialize() noexcept {
    return add_child(&close_) && add_child(&maximize_) && add_child(&minimize_);
}

void WindowFrame::set_on_control(ControlHandler handler, void* context) noexcept {
    on_control_ = handler;
    control_context_ = context;
    layout_children();
}

void WindowFrame::on_control_activated(visor::ui::Button& self, void* context) noexcept {
    auto& frame = *static_cast<WindowFrame*>(context);
    if (frame.visible() && self.visible() && frame.on_control_ != nullptr) {
        frame.on_control_(frame,
                          &self == &frame.minimize_ ? Control::Minimize : Control::ToggleMaximize,
                          frame.control_context_);
    }
}

void WindowFrame::arrange(RectI box, RectI work_area, Mode mode) noexcept {
    desktop_bounds_ = work_area;
    dragging_ = false;
    if (mode_ != mode) {
        mode_ = mode;
        maximize_.set_label(mode == Mode::Maximized ? "=" : "+", font_);
        invalidate(bounds());
    }
    set_bounds(box);
    layout_children();
}

void WindowFrame::set_title(std::string_view title) noexcept {
    title_ = title;
    invalidate(title_bar());
}

bool WindowFrame::set_content(visor::ui::Widget* content, Backing backing) noexcept {
    if (content == nullptr || content_ != nullptr) {
        return false;
    }
    if (!add_child(content)) {
        return false;
    }
    content_ = content;
    backing_ = backing;
    layout_children();
    return true;
}

RectI WindowFrame::title_bar() const noexcept {
    if (mode_ == Mode::Fullscreen) {
        return {};
    }
    return RectI{
        .pos = bounds().pos,
        .size = {.w = bounds().size.w, .h = std::min(bounds().size.h, kTitleBarHeight)},
    };
}

RectI WindowFrame::content_area() const noexcept {
    if (mode_ == Mode::Fullscreen) {
        return bounds();
    }
    // The content sits under the band with one padding unit of air on every
    // side, the frame's one-pixel border included. The band owns the top
    // row, so the content's top pad measures from the band's bottom edge.
    const PointI origin{bounds().pos.x + 1 + style::kContentPadding,
                        bounds().pos.y + kTitleBarHeight + style::kContentPadding};
    const SizeI size{
        .w = std::max(0, bounds().size.w - kChrome.w),
        .h = std::max(0, bounds().size.h - kChrome.h),
    };
    return RectI{.pos = origin, .size = size};
}

RectI WindowFrame::close_box() const noexcept {
    return button_box(title_bar(), 0);
}

RectI WindowFrame::maximize_box() const noexcept {
    return on_control_ != nullptr ? button_box(title_bar(), 1) : RectI{};
}

RectI WindowFrame::minimize_box() const noexcept {
    return on_control_ != nullptr ? button_box(title_bar(), 2) : RectI{};
}

void WindowFrame::set_on_focus(FocusHandler handler, void* context) noexcept {
    on_focus_ = handler;
    focus_context_ = context;
}

void WindowFrame::set_active(bool on) noexcept {
    if (active_ == on) {
        return;
    }
    active_ = on;
    // The band's ink is the only change; the content and the close box do
    // not know about the state.
    invalidate(bounds());
}

void WindowFrame::set_position(PointI pos) noexcept {
    if (pos == bounds().pos) {
        return;
    }
    // Widget::set_bounds reports the old and the new box; the frame adds no
    // reporting of its own. The children then walk through the same method,
    // their reports landing inside the frame's two boxes.
    set_bounds(RectI{.pos = pos, .size = bounds().size});
    layout_children();
}

void WindowFrame::reshape(SizeI size) noexcept {
    if (size.w == bounds().size.w && size.h == bounds().size.h) {
        return;
    }
    set_bounds(RectI{.pos = bounds().pos, .size = size});
    layout_children();
}

void WindowFrame::set_on_close(CloseHandler handler, void* context) noexcept {
    on_close_ = handler;
    close_context_ = context;
}

void WindowFrame::close() noexcept {
    dragging_ = false;
    if (auto* holder = focused_widget()) {
        holder->set_focused(false);
    }
    set_visible(false);
}

void WindowFrame::layout_children() noexcept {
    const auto place = [](visor::ui::Button& button, RectI box) {
        button.set_bounds(box);
        button.set_visible(!box.is_empty());
    };
    place(close_, close_box());
    place(maximize_, maximize_box());
    place(minimize_, minimize_box());
    if (content_ != nullptr) {
        content_->set_bounds(content_area());
    }
}

void WindowFrame::on_pointer_down([[maybe_unused]] PointI at,
                                  [[maybe_unused]] visor::host::Modifiers modifiers) noexcept {
    if (!visible()) {
        return;
    }
    // The press reached the frame itself, so the desktop's cue fires before
    // the band test: clicking the border or the band hands this frame the
    // keyboard, the way a window manager focuses on any press.
    if (on_focus_ != nullptr) {
        on_focus_(*this, focus_context_);
    }
    // Only a press on the band starts a drag; the close box and the content
    // take their own presses before this handler. The band test is the
    // frame's own judgment of where the press landed -- a press on the
    // border pixels drags too, which reads as grabbing the frame.
    if (mode_ != Mode::Floating || !title_bar().contains(at)) {
        return;
    }
    dragging_ = true;
    drag_offset_ = PointI{at.x - bounds().pos.x, at.y - bounds().pos.y};
}

void WindowFrame::on_pointer_move(PointI at) noexcept {
    // Capture keeps the moves coming while the press is held, wherever the
    // pointer goes; without a held press this is a hover visit and changes
    // nothing. The leash clamps the drag into the desktop: a frame that
    // could leave it could strand its title band out of reach.
    if (!dragging_) {
        return;
    }
    PointI next{at.x - drag_offset_.x, at.y - drag_offset_.y};
    const int slack_x = std::max(desktop_bounds_.size.w - bounds().size.w, 0);
    const int slack_y = std::max(desktop_bounds_.size.h - bounds().size.h, 0);
    next.x = std::clamp(next.x, desktop_bounds_.pos.x, desktop_bounds_.pos.x + slack_x);
    next.y = std::clamp(next.y, desktop_bounds_.pos.y, desktop_bounds_.pos.y + slack_y);
    set_position(next);
}

#ifdef VESPER_VISOR_AUX_INPUT
void WindowFrame::on_pointer_cancel() noexcept {
    dragging_ = false;
}
#endif

void WindowFrame::on_pointer_up([[maybe_unused]] PointI at) noexcept {
    dragging_ = false;
}

void WindowFrame::on_double_click(PointI at, visor::host::Modifiers /*modifiers*/) noexcept {
    if (visible() && on_control_ != nullptr && title_bar().contains(at)) {
        on_control_(*this, Control::ToggleMaximize, control_context_);
    }
}

void WindowFrame::on_draw(const visor::ui::Painter& painter) const noexcept {
    if (mode_ == Mode::Fullscreen) {
        return;
    }
    // One-pixel silhouette in Border, face in Background, band in Accent
    // when active and in the plain face when not. The children (close box,
    // content) paint on top of this ground. Rounding comes from the theme's
    // corner radius, so a scheme with square corners paints square windows.
    const CornerRadius outer = theme() != nullptr ? theme()->corner_radius : CornerRadius{};
    const CornerRadius inner = inset_corners(outer, 1);
    const RectI cutout = backing_ == Backing::Transparent ? content_area() : RectI{};
    paint_frame_layer(painter, bounds(), cutout, ColorRole::Border, outer);
    paint_frame_layer(painter, visor::base::inset(bounds(), 1), cutout, ColorRole::Background,
                      inner);

    const RectI band = visor::base::inset(title_bar(), 1);
    painter.fill_rounded(band, active_ ? ColorRole::Accent : ColorRole::Background, inner);

    const int title_y =
        band.pos.y + std::max((band.size.h - static_cast<int>(font_.line_height)) / 2, 0);
    const PointI at{bounds().pos.x + style::kTitleInset, title_y};
    RectI caption = band;
    for (const auto* button : {&close_, &maximize_, &minimize_}) {
        if (button->visible()) {
            caption.size.w =
                std::max(0, button->bounds().pos.x - caption.pos.x - style::kCloseInset);
        }
    }
    visor::ui::draw_text_clipped(painter, caption, at, font_, title_,
                                 active_ ? ColorRole::OnAccent : ColorRole::Foreground, 1);
}

} // namespace vesper::desktop
