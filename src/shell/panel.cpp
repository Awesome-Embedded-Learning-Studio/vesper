#include "shell/panel.hpp"

#include "ui/style/style.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/canvas/color.hpp"
#include "visor/draw/mono_font.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/widgets/widget.hpp"

#include <algorithm>
#include <string_view>

namespace vesper::shell {

const visor::ui::Label& Panel::banner() const noexcept {
    return banner_;
}

#include "visor/ui/widgets/label/label.hpp"

using desktop::style::kContentPadding;
using desktop::style::kPanelHeight;
using visor::canvas::ColorRole;

Panel::Panel(visor::base::RectI screen, std::string_view name,
             const visor::draw::MonoFont& font) noexcept
    : Widget{{
          .pos = {screen.pos.x, screen.pos.y + screen.size.h - kPanelHeight},
          .size = {.w = screen.size.w, .h = kPanelHeight},
      }},
      banner_{
          {bounds().pos.x + kContentPadding,
           bounds().pos.y + std::max((kPanelHeight - static_cast<int>(font.line_height)) / 2, 0)},
          name,
          font,
          ColorRole::Background} {
    static_cast<void>(add_child(&banner_));
}

void Panel::on_draw(const visor::ui::Painter& painter) const noexcept {
    painter.fill(bounds(), ColorRole::Foreground);
}

} // namespace vesper::shell
