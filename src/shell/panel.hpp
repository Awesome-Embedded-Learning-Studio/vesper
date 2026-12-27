#pragma once

#include "visor/base/geometry/rect.hpp"
#include "visor/draw/mono_font.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/widgets/label/label.hpp"
#include "visor/ui/widgets/widget.hpp"

#include <string_view>

namespace vesper::shell {

/// Optional built-in bottom panel. Mount it before the windows that should
/// cover it. The compositor and desktop root do not reserve or paint a bar.
class Panel final : public visor::ui::Widget {
  public:
    Panel(visor::base::RectI screen, std::string_view name,
          const visor::draw::MonoFont& font) noexcept;
    [[nodiscard]] const visor::ui::Label& banner() const noexcept;

  protected:
    void on_draw(const visor::ui::Painter& painter) const noexcept override;

  private:
    visor::ui::Label banner_;
};

} // namespace vesper::shell
