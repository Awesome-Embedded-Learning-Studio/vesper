#pragma once

#include "visor/base/geometry/rect.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>

namespace vesper::compositor {

/// The default is conservative. Only producers that paint every pixel of
/// the layer (such as the desktop background) may promise opaque coverage.
struct PaintId {
    std::uint32_t value = 0;
    bool opaque = false;
};

/// The caller keeps the pixels alive through rendering. The image has the
/// layer's dimensions, with normalized opaque XRGB (0xffRRGGBB) or
/// premultiplied ARGB pixels.
struct ImageView {
    const std::uint32_t* words = nullptr;
    std::size_t stride_words = 0;
    bool has_alpha = false;
};

struct Layer {
    visor::base::RectI bounds{};
    std::variant<PaintId, ImageView> content;

    [[nodiscard]] bool opaque() const noexcept;
};

/// One frame in back-to-front paint order. Only the descriptors are copied.
class Scene {
  public:
    static constexpr std::size_t kCapacity = 64;

    /// Rejects an empty bounds box and an image view whose stride overflows
    /// the word count; the arithmetic lives in scene.cpp beside the check.
    [[nodiscard]] bool add(Layer layer) noexcept;

    [[nodiscard]] std::span<const Layer> layers() const noexcept;

  private:
    std::array<Layer, kCapacity> layers_{};
    std::size_t count_ = 0;
};

} // namespace vesper::compositor
