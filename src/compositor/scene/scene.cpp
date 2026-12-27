#include "compositor/scene/scene.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <variant>

namespace vesper::compositor {

bool Layer::opaque() const noexcept {
    if (const auto* image = std::get_if<ImageView>(&content)) {
        return !image->has_alpha;
    }
    return std::get<PaintId>(content).opaque;
}

bool Scene::add(Layer layer) noexcept {
    if (count_ == kCapacity || layer.bounds.is_empty()) {
        return false;
    }
    if (const auto* image = std::get_if<ImageView>(&layer.content)) {
        // The last visible row need not include padding. Check its end
        // without first multiplying an untrusted stride by the height.
        constexpr auto max_words = std::numeric_limits<std::size_t>::max() / sizeof(std::uint32_t);
        const auto width = static_cast<std::size_t>(layer.bounds.size.w);
        const auto height = static_cast<std::size_t>(layer.bounds.size.h);
        if (image->words == nullptr || image->stride_words < width ||
            image->stride_words > max_words ||
            height - 1 > (max_words - width) / image->stride_words) {
            return false;
        }
    }
    layers_[count_++] = layer;
    return true;
}

std::span<const Layer> Scene::layers() const noexcept {
    return {layers_.data(), count_};
}

} // namespace vesper::compositor
