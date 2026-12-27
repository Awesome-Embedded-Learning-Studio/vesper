#pragma once

#include "compositor/scene/scene.hpp"
#include "visor/ui/widgets/widget.hpp"

#include <optional>

namespace vesper::wm {

/// Resolve a guest's current contents without exposing the wire protocol to
/// the desktop scene. Local widgets have no separate image layer.
class WindowImages {
  public:
    [[nodiscard]] virtual std::optional<compositor::Layer>
    image_for(const visor::ui::Widget& window) const noexcept = 0;

  protected:
    ~WindowImages() = default;
};

} // namespace vesper::wm
