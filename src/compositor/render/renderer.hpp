#pragma once

#include "compositor/composition/frame_plan.hpp"
#include "compositor/output/output.hpp"
#include "compositor/scene/scene.hpp"

namespace visor::ui {
class Painter;
struct Theme;
} // namespace visor::ui

namespace vesper::compositor {

/// Local UI is replayable, unlike image layers which already have pixels.
/// Only the producer knows how a PaintId maps to a particular widget.
class PaintSource {
  public:
    [[nodiscard]] virtual const visor::ui::Theme& theme() const noexcept = 0;
    [[nodiscard]] virtual bool paint(PaintId id,
                                     const visor::ui::Painter& painter) const noexcept = 0;

  protected:
    ~PaintSource() = default;
};

class Renderer {
  public:
    /// No dispatch or retained pointers: the plan and all its image views
    /// live only until this call returns. False keeps the entire frame dirty.
    [[nodiscard]] virtual bool render(const FramePlan& plan, const PaintSource& local,
                                      Output& output) noexcept = 0;

  protected:
    ~Renderer() = default;
};

} // namespace vesper::compositor
