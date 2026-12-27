#pragma once

#include "visor/canvas/pixel_traits.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace vesper::compositor {

/// Premultiplied ARGB over the actual XRGB pixel below the layer.
constexpr void blend(std::uint8_t* row, std::size_t x, std::uint32_t source) noexcept {
    using visor::canvas::Xrgb8888Traits;
    const auto alpha = source >> 24U;
    if (alpha == 255U) [[likely]] {
        Xrgb8888Traits::store(row, x, source);
        return;
    }
    if (alpha == 0U) {
        return;
    }

    const auto below = Xrgb8888Traits::load(row, x);
    // Source-over: only the destination needs scaling. Round to nearest
    // and saturate each channel independently for malformed source pixels.
    const auto channel = [=](unsigned shift) {
        const auto src = (source >> shift) & 0xffU;
        const auto dst = (below >> shift) & 0xffU;
        const auto remaining = ((dst * (255U - alpha)) + 127U) / 255U;
        return std::min(255U, src + remaining) << shift;
    };
    Xrgb8888Traits::store(row, x, 0xff00'0000U | channel(16) | channel(8) | channel(0));
}

} // namespace vesper::compositor
