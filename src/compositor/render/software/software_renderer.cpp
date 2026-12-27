#include "compositor/render/software/software_renderer.hpp"

#include "compositor/composition/frame_plan.hpp"
#include "compositor/output/output.hpp"
#include "compositor/render/renderer.hpp"
#include "compositor/render/software/blend.hpp"
#include "compositor/scene/scene.hpp"
#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/base/helpers/rect_helper.hpp"
#include "visor/canvas/pixel_traits.hpp"
#include "visor/ui/canvas_painter.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <variant>

namespace vesper::compositor {
namespace {

using visor::base::RectI;

// CanvasPainter clips in scene coordinates, then addresses a local canvas
// starting at zero. Offset the view, never the original widget geometry.
struct Tile {
    // UI inks and private-channel imagery have always been XRGB. Only
    // explicit ARGB image layers participate in source-over blending.
    using Traits = visor::canvas::Xrgb8888Traits;
    using Pixel = Traits::Pixel;
    // Pen needs compile-time upper bounds. The actual runtime clip is
    // enforced both by the painter's window and by set().
    static constexpr int kWidth = std::numeric_limits<int>::max();
    static constexpr int kHeight = std::numeric_limits<int>::max();

    std::uint8_t* pixels;
    std::size_t stride;
    visor::base::SizeI size;

    // Coverage masks blend against the pixel already painted in this tile.
    [[nodiscard]] Pixel get(visor::base::PointI point) const noexcept {
        if (point.x < 0 || point.x >= size.w || point.y < 0 || point.y >= size.h) {
            return {};
        }
        return Traits::load(pixels + (static_cast<std::size_t>(point.y) * stride),
                            static_cast<std::size_t>(point.x));
    }

    [[nodiscard]] bool set(visor::base::PointI point, Pixel ink) const noexcept {
        if (point.x < 0 || point.x >= size.w || point.y < 0 || point.y >= size.h) {
            return false;
        }
        Traits::store(pixels + (static_cast<std::size_t>(point.y) * stride),
                      static_cast<std::size_t>(point.x), ink);
        return true;
    }
};

void blit(const Tile& tile, const ImageView& image, visor::base::PointI offset) noexcept {
    const auto width = static_cast<std::size_t>(tile.size.w);
    for (int y = 0; y < tile.size.h; ++y) {
        auto* dst = tile.pixels + (static_cast<std::size_t>(y) * tile.stride);
        const auto* src =
            image.words + (static_cast<std::size_t>(offset.y + y) * image.stride_words) + offset.x;
        if (!image.has_alpha && std::endian::native == std::endian::little) {
            std::memcpy(dst, src, width * sizeof(std::uint32_t));
        } else {
            for (std::size_t x = 0; x < width; ++x) {
                blend(dst, x, src[x]);
            }
        }
    }
}

} // namespace

bool SoftwareRenderer::render(const FramePlan& plan, const PaintSource& local,
                              Output& output) noexcept {
    const RectI area = plan.damage;
    if (area.is_empty()) {
        return true;
    }
    constexpr int limit = std::numeric_limits<int>::max();
    if (area.size.w > size_.w || area.pos.x > limit - area.size.w ||
        area.pos.y > limit - area.size.h) {
        return false;
    }
    for (int row = 0; row < area.size.h;) {
        const int rows = std::min(size_.h, area.size.h - row);
        const RectI strip{
            .pos = {area.pos.x, area.pos.y + row},
            .size = {.w = area.size.w, .h = rows},
        };
        // An empty or translucent scene cannot inherit old scratch pixels.
        // A desktop or fully covering XRGB layer avoids this extra pass.
        const auto quads = plan.quads();
        if (quads.empty() || !quads.front().layer.opaque() || quads.front().clip != area) {
            for (int y = 0; y < rows; ++y) {
                auto* dst = pixels_.data() + (static_cast<std::size_t>(y) * stride_);
                for (int x = 0; x < area.size.w; ++x) {
                    Tile::Traits::store(dst, static_cast<std::size_t>(x), 0xff00'0000U);
                }
            }
        }
        for (const auto& quad : quads) {
            const RectI clip = visor::base::intersect(strip, quad.clip);
            if (clip.is_empty()) {
                continue;
            }
            const auto delta = clip.pos - strip.pos;
            const auto start = (static_cast<std::size_t>(delta.y) * stride_) +
                               (static_cast<std::size_t>(delta.x) * sizeof(std::uint32_t));
            Tile tile{.pixels = pixels_.data() + start, .stride = stride_, .size = clip.size};
            if (const auto* image = std::get_if<ImageView>(&quad.layer.content)) {
                blit(tile, *image, clip.pos - quad.layer.bounds.pos);
            } else {
                const visor::ui::CanvasPainter<Tile> painter{tile, clip, local.theme()};
                if (!local.paint(std::get<PaintId>(quad.layer.content), painter)) {
                    return false;
                }
            }
        }
        if (!output.submit(strip, pixels_, stride_)) {
            return false;
        }
        row += rows;
    }
    return true;
}

} // namespace vesper::compositor
