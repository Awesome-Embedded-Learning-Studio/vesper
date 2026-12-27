#include "ui/desktop/desktop.hpp"

#include "ui/paint_pixels.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/canvas/color.hpp"
#include "visor/draw/mono_bitmap.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/theme.hpp"
#include "visor/ui/widgets/widget.hpp"

namespace vesper::desktop {

using visor::base::RectI;
using visor::canvas::ColorRole;

void Desktop::on_draw(const visor::ui::Painter& painter) const noexcept {
    draw_background(painter);
}

Desktop::Desktop(RectI bounds, const visor::ui::Theme& theme) noexcept : Widget{bounds} {
    set_theme(&theme);
}

void Desktop::set_wallpaper(const visor::draw::MonoBitmap* art) noexcept {
    wallpaper_ = art;
    // The ground pixels change with the picture, so the whole desk is owed;
    // the window boxes above repaint on top of it in the same walk.
    invalidate(bounds());
}

void Desktop::draw_background(const visor::ui::Painter& painter) const noexcept {
    painter.fill(bounds(), ColorRole::Background);
    if (wallpaper_ != nullptr) {
        paint_mask(painter, bounds().pos, *wallpaper_, ColorRole::Foreground);
    }
}

} // namespace vesper::desktop
