#pragma once

#include "visor/base/geometry/rect.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace vesper::compositor {

/// Synchronous XRGB output. The first byte belongs to the top-left pixel of
/// region. The storage may be reused immediately after submit returns.
class Output {
  public:
    [[nodiscard]] virtual bool submit(visor::base::RectI region,
                                      std::span<const std::uint8_t> pixels,
                                      std::size_t stride_bytes) noexcept = 0;

  protected:
    ~Output() = default;
};

} // namespace vesper::compositor
