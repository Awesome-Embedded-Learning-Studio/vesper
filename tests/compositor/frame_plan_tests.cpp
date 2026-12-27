#include "cases.hpp"
#include "compositor/composition/frame_plan.hpp"
#include "compositor/scene/scene.hpp"
#include "testing.hpp"
#include "visor/base/geometry/rect.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <variant>

namespace {

using vesper::compositor::compose;
using vesper::compositor::ImageView;
using vesper::compositor::PaintId;
using vesper::compositor::Scene;
using visor::base::RectI;

constexpr RectI rect(int x, int y, int width, int height) noexcept {
    return {.pos = {x, y}, .size = {.w = width, .h = height}};
}

void run_damage_tests() {
    constexpr auto output = rect(10, 20, 100, 50);
    Scene scene;
    VESPER_CHECK(scene.add({output, PaintId{1}}));
    VESPER_CHECK(scene.add({rect(90, 30, 5, 5), PaintId{2}}));
    VESPER_CHECK(scene.add({rect(-10, 10, 30, 20), PaintId{3}}));

    // The last rectangle is outside the output and must not enlarge the
    // enclosing box. The second layer touches only the right edge of damage.
    constexpr std::array damage{rect(0, 18, 15, 8), rect(80, 50, 10, 30), rect(200, 80, 10, 5)};
    const auto plan = compose(scene, output, damage);
    VESPER_CHECK_EQ(plan.damage, rect(10, 20, 80, 50));
    const auto quads = plan.quads();
    VESPER_CHECK_EQ(quads.size(), 2UZ);
    if (quads.size() == 2) {
        VESPER_CHECK_EQ(quads[0].clip, plan.damage);
        VESPER_CHECK_EQ(quads[1].clip, rect(10, 20, 10, 10));
        VESPER_CHECK_EQ(quads[1].layer.bounds, rect(-10, 10, 30, 20));
    }

    constexpr std::array outside{rect(110, 20, 12, 12), rect(9, 15, 0, 6), rect(50, 40, -1, 4)};
    VESPER_CHECK(compose(scene, output, outside).damage.is_empty());
    VESPER_CHECK(compose(scene, output, {}).quads().empty());
    VESPER_CHECK(compose(scene, {}, damage).quads().empty());
    const auto clear = compose(Scene{}, output, damage);
    VESPER_CHECK(clear.quads().empty());
    VESPER_CHECK_EQ(clear.damage, plan.damage);
}

void run_occlusion_tests() {
    constexpr auto output = rect(0, 0, 8, 8);
    constexpr std::array damage{output};
    const std::array<std::uint32_t, 80> pixels{};
    const ImageView opaque{.words = pixels.data(), .stride_words = 10, .has_alpha = false};
    const ImageView transparent{.words = pixels.data(), .stride_words = 10, .has_alpha = true};
    Scene scene;
    VESPER_CHECK(scene.add({output, opaque}));
    VESPER_CHECK(scene.add({output, PaintId{1}}));
    VESPER_CHECK(scene.add({output, transparent}));
    // Unknown UI coverage and ARGB pixels cannot prove occlusion. The two
    // opaque strips also leave a gap even though their bounding box is full.
    VESPER_CHECK(scene.add({rect(0, 0, 3, 8), opaque}));
    VESPER_CHECK(scene.add({rect(4, 0, 4, 8), opaque}));
    const auto plan = compose(scene, output, damage);
    const auto quads = plan.quads();
    VESPER_CHECK_EQ(quads.size(), 5UZ);
    if (quads.size() == 5) {
        VESPER_CHECK(std::holds_alternative<PaintId>(quads[1].layer.content));
        const auto* image = std::get_if<ImageView>(&quads[2].layer.content);
        VESPER_CHECK(image != nullptr);
        if (image != nullptr) {
            VESPER_CHECK(image->has_alpha);
            VESPER_CHECK_EQ(image->words, pixels.data());
            VESPER_CHECK_EQ(image->stride_words, 10UZ);
        }
        VESPER_CHECK_EQ(quads[3].clip, rect(0, 0, 3, 8));
        VESPER_CHECK_EQ(quads[4].clip, rect(4, 0, 4, 8));
    }

    // This time the repaint fits entirely inside the right strip. No layer
    // below it needs drawing, but the new translucent overlay still does.
    VESPER_CHECK(scene.add({output, transparent}));
    constexpr std::array corner{rect(5, 4, 2, 3)};
    const auto partial = compose(scene, output, corner);
    VESPER_CHECK_EQ(partial.quads().size(), 2UZ);
    if (partial.quads().size() == 2) {
        VESPER_CHECK_EQ(partial.quads()[0].layer.bounds, rect(4, 0, 4, 8));
        VESPER_CHECK_EQ(partial.quads()[0].clip, corner[0]);
        VESPER_CHECK_EQ(partial.quads()[1].layer.bounds, output);
    }
}

void run_capacity_tests() {
    constexpr auto output = rect(0, 0, 3, 5);
    const std::array<std::uint32_t, 15> pixels{};
    Scene scene;
    VESPER_CHECK(!scene.add({rect(0, 0, 0, 1), PaintId{}}));
    VESPER_CHECK(!scene.add({rect(0, 0, 1, -1), PaintId{}}));
    VESPER_CHECK(!scene.add({output, ImageView{nullptr, 3, false}}));
    VESPER_CHECK(!scene.add({output, ImageView{pixels.data(), 2, true}}));
    constexpr auto huge_stride = std::numeric_limits<std::size_t>::max() / 8;
    VESPER_CHECK(!scene.add({output, ImageView{pixels.data(), huge_stride, false}}));
    VESPER_CHECK(scene.layers().empty());

    for (std::uint32_t id = 0; id < Scene::kCapacity; ++id) {
        VESPER_CHECK(scene.add({output, PaintId{id}}));
    }
    VESPER_CHECK(!scene.add({output, ImageView{pixels.data(), 3, false}}));
    VESPER_CHECK_EQ(scene.layers().size(), Scene::kCapacity);
    const auto plan = compose(scene, output, std::array{output});
    VESPER_CHECK_EQ(plan.quads().size(), Scene::kCapacity);
    for (std::size_t i = 0; i < plan.quads().size(); ++i) {
        const auto* paint = std::get_if<PaintId>(&plan.quads()[i].layer.content);
        VESPER_CHECK(paint != nullptr);
        if (paint != nullptr) {
            VESPER_CHECK_EQ(paint->value, i);
        }
    }
}

void run_large_coordinate_tests() {
    constexpr int low = std::numeric_limits<int>::min();
    constexpr int high = std::numeric_limits<int>::max();
    constexpr auto output = rect(high - 5, low, 20, 20);
    constexpr std::array damage{
        rect(low, low, high, high),
        rect(high - 8, low + 2, high, 3),
        rect(high, low + 8, 5, 12),
    };
    Scene scene;
    VESPER_CHECK(scene.add({rect(low, low, high, high), PaintId{1}}));
    VESPER_CHECK(scene.add({rect(high, low, high, 12), PaintId{2}}));
    const auto plan = compose(scene, output, damage);
    VESPER_CHECK_EQ(plan.damage, rect(high - 5, low + 2, 20, 18));
    VESPER_CHECK_EQ(plan.quads().size(), 1UZ);
    if (!plan.quads().empty()) {
        VESPER_CHECK_EQ(plan.quads()[0].clip, rect(high, low + 2, 15, 10));
    }
}

} // namespace

void run_frame_plan_tests() {
    run_damage_tests();
    run_occlusion_tests();
    run_capacity_tests();
    run_large_coordinate_tests();
}
