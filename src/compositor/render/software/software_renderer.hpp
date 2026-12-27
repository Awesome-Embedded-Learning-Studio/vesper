#pragma once

#include "compositor/composition/frame_plan.hpp"
#include "compositor/output/output.hpp"
#include "compositor/render/renderer.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/canvas/canvas.hpp"
#include "visor/canvas/pixel_traits.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace vesper::compositor {

template <visor::base::SizeI Size>
using SoftwareCanvas = visor::canvas::Canvas<Size, visor::canvas::Xrgb8888Traits>;

/// Borrow one scratch canvas. It can be a full frame on a nested host or a
/// short strip on fbdev. No per-layer backing surfaces are allocated.
class SoftwareRenderer final : public Renderer {
  public:
    template <visor::base::SizeI Size>
    explicit SoftwareRenderer(SoftwareCanvas<Size>& storage) noexcept
        : pixels_{storage.pixels()}, size_{Size}, stride_{storage.kStrideBytes} {
        static_assert(Size.w > 0 && Size.h > 0);
    }

    [[nodiscard]] bool render(const FramePlan& plan, const PaintSource& local,
                              Output& output) noexcept override;

  private:
    std::span<std::uint8_t> pixels_;
    visor::base::SizeI size_;
    std::size_t stride_;
};

} // namespace vesper::compositor
