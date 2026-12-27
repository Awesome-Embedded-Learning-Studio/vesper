#pragma once

#include "visor/base/geometry/rect.hpp"
#include "visor/draw/mono_bitmap.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/theme.hpp"
#include "visor/ui/widgets/widget.hpp"

namespace vesper::desktop {

/// The root owns the background, not the shell. A panel, launcher, or window
/// is an ordinary child whose position in the tree determines stacking.
class Desktop final : public visor::ui::Widget {
  public:
    /// The theme must outlive the tree.
    Desktop(visor::base::RectI bounds, const visor::ui::Theme& theme) noexcept;

    /// Sets the desk's picture, painted once at the desktop's origin under
    /// everything the children add. A null pointer (or never
    /// calling) keeps the plain ground fill. The bitmap is a borrowed view:
    /// the storage (usually a decoded PbmImage) must outlive the desktop,
    /// the same line the theme and font pointers draw. Parts reaching past
    /// the desktop's box clip silently.
    void set_wallpaper(const visor::draw::MonoBitmap* art) noexcept;

    /// Paint just the root, without recursively drawing the windows. The
    /// compositor schedules those separately in the same order as hit testing.
    void draw_background(const visor::ui::Painter& painter) const noexcept;

  protected:
    void on_draw(const visor::ui::Painter& painter) const noexcept override;

  private:
    const visor::draw::MonoBitmap* wallpaper_ = nullptr;
};

} // namespace vesper::desktop
