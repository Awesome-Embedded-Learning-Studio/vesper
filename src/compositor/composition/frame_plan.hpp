#pragma once

#include "compositor/scene/scene.hpp"
#include "visor/base/geometry/rect.hpp"

#include <array>
#include <cstddef>
#include <span>

namespace vesper::compositor {

/// Clip in scene coordinates. Keep the original bounds so a renderer can
/// locate the corresponding source pixels even for partially visible images.
struct DrawQuad {
    Layer layer{};
    visor::base::RectI clip{};
};

class FramePlan {
  public:
    visor::base::RectI damage{};

    [[nodiscard]] std::span<const DrawQuad> quads() const noexcept;

  private:
    friend FramePlan compose(const Scene& scene, visor::base::RectI output,
                             std::span<const visor::base::RectI> damage) noexcept;

    std::array<DrawQuad, Scene::kCapacity> quads_{};
    std::size_t count_ = 0;
};

/// Clip damage to one output before merging it into a single submission.
/// No damage means no work. Quads retain the scene's back-to-front order.
[[nodiscard]] FramePlan compose(const Scene& scene, visor::base::RectI output,
                                std::span<const visor::base::RectI> damage) noexcept;

} // namespace vesper::compositor
