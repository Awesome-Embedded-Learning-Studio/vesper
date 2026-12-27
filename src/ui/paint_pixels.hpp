#pragma once

#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/canvas/color.hpp"
#include "visor/draw/mono_bitmap.hpp"
#include "visor/ui/painter.hpp"

#include <concepts>
#include <cstdint>
#include <span>

#if __has_include("visor/draw/pixel_source.hpp")
#    include "visor/draw/pixel_source.hpp"
#endif

namespace vesper::desktop {

// Visor's unified pixel source replaces two distinct operations. Artwork is
// a mask, whereas an image must replace even the black pixels underneath it.
template <typename Color>
    requires(std::same_as<Color, visor::canvas::ColorRole> ||
             std::same_as<Color, visor::canvas::Ink>)
inline void paint_mask(const visor::ui::Painter& painter, visor::base::PointI at,
                       const visor::draw::MonoBitmap& mask, Color ink) noexcept {
#if __has_include("visor/draw/pixel_source.hpp")
    painter.draw_pixels(at, visor::draw::PixelSource{mask}, ink, 1);
#else
    painter.draw_bitmap(at, mask, ink, 1);
#endif
}

void paint_xrgb(const visor::ui::Painter& painter, visor::base::RectI area,
                std::span<const std::uint32_t> words) noexcept;

} // namespace vesper::desktop
