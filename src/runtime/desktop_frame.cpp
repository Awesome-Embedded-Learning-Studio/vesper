#include "runtime/desktop_frame.hpp"

#include "compositor/composition/frame_plan.hpp"
#include "compositor/output/output.hpp"
#include "compositor/render/renderer.hpp"
#include "compositor/scene/scene.hpp"
#include "host/operations.hpp"
#include "ui/desktop/desktop.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/bindings/events.hpp"
#include "visor/bindings/events/key_words.hpp"
#include "visor/bindings/host.hpp"
#include "visor/ui/dirty_regions.hpp"
#include "visor/ui/input_router.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/theme.hpp"
#include "visor/ui/widgets/widget.hpp"
#include "wm/window_images.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>

namespace vesper::runtime {
namespace {

using compositor::PaintId;
using compositor::Scene;
using visor::ui::Widget;

/// The desktop tree owns stacking and hit testing. Take a shallow snapshot
/// only on a due frame, so a widget or image cannot dangle across dispatch.
class DesktopScene final : public compositor::PaintSource {
  public:
    explicit DesktopScene(desktop::Desktop& desktop) noexcept : desktop_{desktop} {}

    [[nodiscard]] bool build(Scene& scene, const wm::WindowImages* windows,
                             const compositor::Layer* panel, const Widget* overlay) noexcept {
        if (!scene.add(
                {.bounds = desktop_.bounds(), .content = PaintId{.value = 0, .opaque = true}})) {
            return false;
        }
        for (std::size_t i = 0; i < desktop_.child_count(); ++i) {
            const Widget* child = desktop_.child(i);
            if (!child->visible() || child->bounds().is_empty()) {
                continue;
            }
            // The frame has a transparent content hole. Composite the image
            // beneath its chrome, before any higher window or local widget.
            if (windows != nullptr) {
                const auto image = windows->image_for(*child);
                if (image && !scene.add(*image)) {
                    return false;
                }
                // A borderless fullscreen client occupies the whole frame.
                // Do not paint the input widget's focus ring over its pixels.
                if (image && image->bounds == child->bounds()) {
                    continue;
                }
            }
            if (!add_widget(scene, *child)) {
                return false;
            }
        }
        if (panel != nullptr && !scene.add(*panel)) {
            return false;
        }
        return overlay == nullptr || !overlay->visible() || overlay->bounds().is_empty() ||
               add_widget(scene, *overlay);
    }

    [[nodiscard]] const visor::ui::Theme& theme() const noexcept override {
        return desktop_.theme() != nullptr ? *desktop_.theme() : visor::ui::kLightTheme;
    }

    [[nodiscard]] bool paint(PaintId id,
                             const visor::ui::Painter& painter) const noexcept override {
        if (id.value == 0) {
            desktop_.draw_background(painter);
        } else if (id.value <= count_) {
            widgets_[id.value - 1]->draw(painter);
        } else {
            return false;
        }
        return true;
    }

  private:
    [[nodiscard]] bool add_widget(Scene& scene, const Widget& widget) noexcept {
        const PaintId id{.value = static_cast<std::uint32_t>(count_ + 1)};
        if (!scene.add({.bounds = widget.bounds(), .content = id})) {
            return false;
        }
        widgets_[count_++] = &widget;
        return true;
    }

    desktop::Desktop& desktop_;
    std::array<const Widget*, Scene::kCapacity> widgets_{};
    std::size_t count_ = 0;
};

// A client can disconnect between a press and release. Test live identities
// rather than dereferencing the router's potentially retired capture pointer.
// NOLINTNEXTLINE(misc-no-recursion) -- bounded by the same tree as Widget::draw.
bool has_capture(Widget& root, const Widget* owner, std::uint32_t id) noexcept {
    if (!root.visible()) {
        return false;
    }
    if (&root == owner) {
        return root.id() == id;
    }
    for (std::size_t i = 0; i < root.child_count(); ++i) {
        if (has_capture(*root.child(i), owner, id)) {
            return true;
        }
    }
    return false;
}

} // namespace

DesktopFrame::DesktopFrame(desktop::Desktop& desktop, visor::ui::DirtyRegions& dirty,
                           compositor::Renderer& renderer, compositor::Output& output,
                           std::uint32_t interval_ms) noexcept
    : desktop_{desktop}, dirty_{dirty}, renderer_{renderer}, output_{output},
      scheduler_{interval_ms} {
    desktop_.set_dirty_sink(&dirty_);
    dirty_.push(desktop_.bounds());
    scheduler_.request_frame();
}

void DesktopFrame::set_overlay(Widget& overlay) noexcept {
    if (overlay_ != nullptr) {
        dirty_.push(overlay_->bounds());
    }
    overlay_ = &overlay;
    overlay.set_dirty_sink(&dirty_);
    dirty_.push(overlay.bounds());
}

int DesktopFrame::dispatch_input(const visor::host::HostTable& host, InputFilter filter,
                                 void* context) noexcept {
    if (const Widget* owner = input_.press_owner();
        owner != nullptr && !has_capture(desktop_, owner, capture_id_)) {
        input_ = {};
    }
    const auto now = host::now_ms(host);
    int count = 0;
    visor::host::Event event;
    while (host::poll(host, event)) {
        ++count;
        if (filter == nullptr || !filter(event, input_.press_owner() != nullptr, context)) {
            visor::ui::dispatch_event(desktop_, input_, event, now, host::has_clock(host));
        }
        if (std::holds_alternative<visor::host::KeyDown>(event) ||
            std::holds_alternative<visor::host::KeyUp>(event)) {
            break;
        }
    }
    const Widget* owner = input_.press_owner();
    capture_id_ = owner != nullptr ? owner->id() : 0;
    return count;
}

FrameResult DesktopFrame::present(std::uint64_t now_ms, const wm::WindowImages* windows,
                                  bool needs_frame, const compositor::Layer* panel) noexcept {
    if (dirty_.count() != 0 || needs_frame) {
        scheduler_.request_frame();
    }
    if (!scheduler_.due(now_ms)) {
        return scheduler_.wait_ms(now_ms) < 0 ? FrameResult::Idle : FrameResult::Deferred;
    }
    if (dirty_.count() != 0) {
        std::array<visor::base::RectI, visor::ui::DirtyRegions::kCapacity> damage{};
        for (std::size_t i = 0; i < dirty_.count(); ++i) {
            damage[i] = dirty_.at(i);
        }
        DesktopScene local{desktop_};
        Scene scene;
        if (!local.build(scene, windows, panel, overlay_)) {
            scheduler_.finish_frame(now_ms, false);
            return FrameResult::Retry;
        }
        const auto plan =
            compositor::compose(scene, desktop_.bounds(), std::span{damage}.first(dirty_.count()));
        if (!plan.damage.is_empty() && !renderer_.render(plan, local, output_)) {
            scheduler_.finish_frame(now_ms, false);
            return FrameResult::Retry;
        }
        dirty_.clear();
    }
    scheduler_.finish_frame(now_ms, true);
    return FrameResult::Complete;
}

int DesktopFrame::wait_ms(std::uint64_t now_ms) const noexcept {
    return scheduler_.wait_ms(now_ms);
}

} // namespace vesper::runtime
