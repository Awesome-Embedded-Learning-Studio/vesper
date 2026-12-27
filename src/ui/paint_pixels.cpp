#include "ui/paint_pixels.hpp"

#include "visor/base/geometry/rect.hpp"
#include "visor/ui/painter.hpp"
#if __has_include("visor/draw/pixel_source.hpp")
#    include "visor/bindings/display.hpp"
#    include "visor/draw/pixel_source.hpp"
#endif

#include <cstddef>
#include <cstdint>
#include <span>

namespace vesper::desktop {

void paint_xrgb(const visor::ui::Painter& painter, visor::base::RectI area,
                std::span<const std::uint32_t> words) noexcept {
    if (area.is_empty()) {
        return;
    }
    const auto width = static_cast<std::size_t>(area.size.w);
    if (words.size() / width < static_cast<std::size_t>(area.size.h)) {
        return;
    }
#if __has_include("visor/draw/pixel_source.hpp")
    const std::span bytes{reinterpret_cast<const std::uint8_t*>(words.data()), words.size_bytes()};
    painter.draw_pixels(area.pos,
                        visor::draw::PixelSource{visor::host::PixelFormat::XRGB8888, area.size,
                                                 bytes, width * sizeof(words[0])});
#else
    painter.draw_image(area.pos, words.data(), area.size.w, area.size.h, width);
#endif
}

} // namespace vesper::desktop
