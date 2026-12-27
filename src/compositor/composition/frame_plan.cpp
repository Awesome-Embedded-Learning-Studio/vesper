#include "compositor/composition/frame_plan.hpp"

#include "compositor/scene/scene.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/helpers/rect_helper.hpp"

#include <algorithm>
#include <cstdint>
#include <span>

namespace vesper::compositor {

std::span<const DrawQuad> FramePlan::quads() const noexcept {
    return {quads_.data(), count_};
}

namespace {

using visor::base::RectI;
using WideRect = visor::base::Rect<std::int64_t>;

// A valid origin and extent can have a right or bottom edge beyond INT_MAX.
WideRect widen(RectI rect) noexcept {
    return {.pos = {rect.pos.x, rect.pos.y}, .size = {.w = rect.size.w, .h = rect.size.h}};
}

// Every nonempty result starts at an input origin and fits inside the output.
RectI narrow(WideRect rect) noexcept {
    return {
        .pos = {static_cast<int>(rect.pos.x), static_cast<int>(rect.pos.y)},
        .size = {.w = static_cast<int>(rect.size.w), .h = static_cast<int>(rect.size.h)},
    };
}

bool covered(WideRect clip, std::span<const Layer> above) noexcept {
    // Only one known-opaque layer covering the entire clip is proof. Merging
    // partially covering layers into a bounding box could hide gaps.
    return std::ranges::any_of(above, [clip](const Layer& layer) {
        return layer.opaque() && visor::base::intersect(clip, widen(layer.bounds)) == clip;
    });
}

} // namespace

FramePlan compose(const Scene& scene, RectI output, std::span<const RectI> damage) noexcept {
    FramePlan plan;
    const WideRect screen = widen(output);
    WideRect repaint{};
    for (const auto& rect : damage) {
        const auto part = visor::base::intersect(screen, widen(rect));
        if (!part.is_empty()) {
            repaint = repaint.is_empty() ? part : visor::base::bounding_box(repaint, part);
        }
    }
    if (repaint.is_empty()) {
        return plan;
    }
    plan.damage = narrow(repaint);

    // At most one quad per scene layer, so this cannot exhaust the plan.
    auto remaining = scene.layers();
    while (!remaining.empty()) {
        const Layer& layer = remaining.front();
        remaining = remaining.subspan(1);
        const auto clip = visor::base::intersect(repaint, widen(layer.bounds));
        if (!clip.is_empty() && !covered(clip, remaining)) {
            plan.quads_[plan.count_++] = {.layer = layer, .clip = narrow(clip)};
        }
    }
    return plan;
}

} // namespace vesper::compositor
