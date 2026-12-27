#include "cases.hpp"
#include "compositor/composition/frame_plan.hpp"
#include "compositor/output/host_output.hpp"
#include "compositor/output/output.hpp"
#include "compositor/render/renderer.hpp"
#include "compositor/render/software/software_renderer.hpp"
#include "compositor/scene/scene.hpp"
#include "fake_color_host.hpp"
#include "fonts/demo_font.hpp"
#include "runtime/desktop_frame.hpp"
#include "shell/panel.hpp"
#include "testing.hpp"
#include "ui/desktop/desktop.hpp"
#include "ui/style/theme.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/canvas/color.hpp"
#include "visor/ui/dirty_regions.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/run_loop.hpp"
#include "visor/ui/theme.hpp"
#include "visor/ui/widgets/widget.hpp"

#include <array>
#include <cstdint>

namespace {

using vesper::compositor::FramePlan;
using vesper::compositor::HostOutput;
using vesper::compositor::Output;
using vesper::compositor::PaintSource;
using vesper::compositor::Renderer;
using vesper::compositor::SoftwareCanvas;
using vesper::compositor::SoftwareRenderer;
using vesper::desktop::Desktop;
using vesper::host::FakeColorHost;
using vesper::runtime::DesktopFrame;
using vesper::runtime::FrameResult;
using visor::base::RectI;
using visor::base::SizeI;

constexpr SizeI kScreen{.w = 96, .h = 55};
constexpr RectI kBounds{.pos = {}, .size = kScreen};
using Frame = SoftwareCanvas<kScreen>;

// A second renderer can inspect the plan without knowing the desktop type.
class Observer final : public Renderer {
  public:
    bool render(const FramePlan& plan, const PaintSource& /*local*/,
                Output& /*output*/) noexcept override {
        ++calls;
        last = plan.damage;
        return accept;
    }
    bool accept = true;
    int calls = 0;
    RectI last{};
};

void run_deadline_tests() {
    FakeColorHost host{kScreen.w, kScreen.h};
    HostOutput output{host};
    Observer renderer;
    visor::ui::DirtyRegions dirty;
    Desktop desktop{kBounds, vesper::desktop::style::kColorDeskTheme};
    DesktopFrame frames{desktop, dirty, renderer, output, 16};
    VESPER_CHECK_EQ(frames.present(0), FrameResult::Complete);
    VESPER_CHECK_EQ(renderer.last, kBounds);
    VESPER_CHECK_EQ(frames.present(1), FrameResult::Idle);
    VESPER_CHECK_EQ(frames.wait_ms(1), -1);
    dirty.push({.pos = {-5, 3}, .size = {.w = 10, .h = 3}});
    VESPER_CHECK_EQ(frames.present(2), FrameResult::Deferred);
    dirty.push({.pos = {9, 7}, .size = {.w = 4, .h = 3}});
    VESPER_CHECK_EQ(frames.present(8), FrameResult::Deferred);
    VESPER_CHECK_EQ(frames.wait_ms(8), 8);
    VESPER_CHECK_EQ(renderer.calls, 1);
    renderer.accept = false;
    VESPER_CHECK_EQ(frames.present(16), FrameResult::Retry);
    VESPER_CHECK_EQ(dirty.count(), 2UZ);
    renderer.accept = true;
    VESPER_CHECK_EQ(frames.present(32), FrameResult::Complete);
    const RectI merged{.pos = {0, 3}, .size = {.w = 13, .h = 7}};
    VESPER_CHECK_EQ(renderer.last, merged);
    VESPER_CHECK_EQ(dirty.count(), 0UZ);
    VESPER_CHECK_EQ(frames.present(48, nullptr, true), FrameResult::Complete);
    VESPER_CHECK_EQ(renderer.calls, 3);
    VESPER_CHECK_EQ(host.flush_count(), 0);
}

void run_software_tests() {
    FakeColorHost host{kScreen.w, kScreen.h};
    HostOutput output{host};
    SoftwareCanvas<SizeI{.w = 100, .h = 16}> strip;
    SoftwareRenderer renderer{strip};
    visor::ui::DirtyRegions dirty;
    Desktop desktop{kBounds, vesper::desktop::style::kColorDeskTheme};
    vesper::shell::Panel panel{kBounds, "VESPER", vesper::fonts::kDemoFont};
    VESPER_CHECK(desktop.add_child(&panel));
    DesktopFrame frames{desktop, dirty, renderer, output, 0};
    VESPER_CHECK_EQ(frames.present(0), FrameResult::Complete);
    VESPER_CHECK_EQ(host.regions().size(), 4UZ);
    if (host.regions().empty()) {
        return;
    }
    VESPER_CHECK_EQ(host.regions().back().size.h, 7);
    Frame reference;
    FakeColorHost expected{kScreen.w, kScreen.h};
    visor::ui::render_window(desktop, reference, kBounds, expected.table());
    for (int y = 0; y < kScreen.h; ++y) {
        for (int x = 0; x < kScreen.w; ++x) {
            VESPER_CHECK_EQ(host.get({x, y}), expected.get({x, y}));
        }
    }
    host.clear_regions();
    const RectI small{.pos = {11, 13}, .size = {.w = 8, .h = 8}};
    dirty.push(small);
    VESPER_CHECK_EQ(frames.present(1), FrameResult::Complete);
    VESPER_CHECK_EQ(host.regions().size(), 1UZ);
    if (!host.regions().empty()) {
        VESPER_CHECK_EQ(host.regions().front(), small);
    }
    VESPER_CHECK_EQ(host.rejected_count(), 0);
    const std::array<std::uint8_t, 4> short_row{};
    VESPER_CHECK(!output.submit(small, short_row, 32));
    VESPER_CHECK(!output.submit(kBounds, strip.pixels(), 0));
    VESPER_CHECK_EQ(host.flush_count(), 5);
}

class NoWidgets final : public PaintSource {
  public:
    [[nodiscard]] const visor::ui::Theme& theme() const noexcept override {
        return visor::ui::kLightTheme;
    }
    [[nodiscard]] bool paint(vesper::compositor::PaintId /*id*/,
                             const visor::ui::Painter& /*painter*/) const noexcept override {
        return false;
    }
};

void run_image_tests() {
    // Reuse one frame plan across two independent renderers. The source is
    // partially off-screen and the last row has no trailing padding.
    constexpr RectI output_bounds{.pos = {}, .size = {.w = 3, .h = 2}};
    const std::array<std::uint32_t, 7> pixels{
        0U, 0x8040'1000U, 0xffff'ffffU, 0U, 0U, 0xff11'2233U, 0U,
    };
    vesper::compositor::Scene scene;
    VESPER_CHECK(scene.add({
        .bounds = {.pos = {-1, 0}, .size = {.w = 3, .h = 2}},
        .content = vesper::compositor::ImageView{.words = pixels.data(),
                                                 .stride_words = 4,
                                                 .has_alpha = true},
    }));
    const auto plan = vesper::compositor::compose(scene, output_bounds, std::array{output_bounds});
    FakeColorHost host{3, 2};
    HostOutput output{host};
    const NoWidgets local;
    Observer observer;
    VESPER_CHECK(observer.render(plan, local, output));
    VESPER_CHECK_EQ(observer.last, output_bounds);
    SoftwareCanvas<SizeI{.w = 4, .h = 1}> storage;
    storage.fill(0xffff'ffffU);
    SoftwareRenderer renderer{storage};
    VESPER_CHECK(renderer.render(plan, local, output));
    VESPER_CHECK_EQ(host.get({0, 0}), 0xff40'1000U);
    VESPER_CHECK_EQ(host.get({1, 0}), 0xffff'ffffU);
    VESPER_CHECK_EQ(host.get({0, 1}), 0xff11'2233U);
    VESPER_CHECK_EQ(host.get({1, 1}), 0xff00'0000U);
    VESPER_CHECK_EQ(host.get({2, 1}), 0xff00'0000U);
    VESPER_CHECK_EQ(storage.get({3, 0}), 0xffff'ffffU);
    const auto clear = vesper::compositor::compose({}, output_bounds, std::array{output_bounds});
    VESPER_CHECK(renderer.render(clear, local, output));
    VESPER_CHECK_EQ(host.get({1, 0}), 0xff00'0000U);
}

class Pointer final : public visor::ui::Widget {
  public:
    using Widget::Widget;

  protected:
    void on_draw(const visor::ui::Painter& painter) const noexcept override {
        painter.fill(bounds(), visor::canvas::Ink::black());
    }
};

void run_overlay_tests() {
    FakeColorHost host{kScreen.w, kScreen.h};
    HostOutput output{host};
    Frame storage;
    SoftwareRenderer renderer{storage};
    visor::ui::DirtyRegions dirty;
    Desktop desktop{kBounds, vesper::desktop::style::kColorDeskTheme};
    Pointer cursor{{.pos = {1, 2}, .size = {.w = 2, .h = 2}}};
    DesktopFrame frames{desktop, dirty, renderer, output, 0};
    frames.set_overlay(cursor);
    VESPER_CHECK_EQ(frames.present(0), FrameResult::Complete);
    VESPER_CHECK_EQ(host.get({1, 2}), 0xff00'0000U);
    VESPER_CHECK(desktop.hit_test({1, 2}) != &cursor);
    cursor.set_bounds({.pos = {7, 5}, .size = {.w = 2, .h = 2}});
    VESPER_CHECK_EQ(frames.present(1), FrameResult::Complete);
    VESPER_CHECK_EQ(host.get({1, 2}), vesper::desktop::style::kColorDeskTheme.background.argb);
    VESPER_CHECK_EQ(host.get({7, 5}), 0xff00'0000U);
}

} // namespace

void run_pipeline_tests() {
    run_deadline_tests();
    run_software_tests();
    run_image_tests();
    run_overlay_tests();
}
