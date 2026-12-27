#include "compositor/output/host_output.hpp"

#include "host/operations.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/bindings/display.hpp"
#include "visor/bindings/host.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace vesper::compositor {

HostOutput::HostOutput(visor::host::HostTable table) noexcept : table_{table} {}

bool HostOutput::submit(visor::base::RectI region, std::span<const std::uint8_t> pixels,
                        std::size_t stride_bytes) noexcept {
    const auto& info = table_.info;
    if (info.format != visor::host::PixelFormat::XRGB8888 || region.is_empty() ||
        region.pos.x < 0 || region.pos.y < 0 || info.screen.w < region.size.w ||
        info.screen.h < region.size.h || region.pos.x > info.screen.w - region.size.w ||
        region.pos.y > info.screen.h - region.size.h) {
        return false;
    }
    const auto width = static_cast<std::size_t>(region.size.w);
    if (width > stride_bytes / 4U || width > pixels.size() / 4U ||
        static_cast<std::size_t>(region.size.h - 1) >
            (pixels.size() - (width * 4U)) / stride_bytes) {
        return false;
    }
    const int before = rejected_ != nullptr ? rejected_(host_) : 0;
    return host::submit_region(table_, region, pixels.data(), stride_bytes, info.format) &&
           (rejected_ == nullptr || rejected_(host_) == before);
}

} // namespace vesper::compositor
