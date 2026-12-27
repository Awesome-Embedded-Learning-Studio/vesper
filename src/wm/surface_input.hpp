#pragma once

#include <cstdint>

#include "protocol/wayland/seat.hpp"
#include "protocol/wayland/shell.hpp"

#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/bindings/events.hpp"
#include "visor/bindings/events/modifiers.hpp"
#include "visor/bindings/events/pointer_words.hpp"
#include "visor/ui/widgets/widget.hpp"

namespace vesper::wm {

/// Hit target for one guest. The image is a separate scene layer and must
/// not be repainted here when Visor draws the decorations and focus ring.
class SurfaceInput final : public visor::ui::Widget {
  public:
    /// @brief What a corner drag calls with the wanted face size: the
    ///        desk's cue to ask the guest for a new face (W1's gesture).
    using ResizeHandler = void (*)(SurfaceInput& self, visor::base::SizeI wanted, void* context);
    using FocusHandler = void (*)(SurfaceInput& self, void* context) noexcept;

    /// The corner grip's side, in pixels: presses inside the bottom-right
    /// square of this size belong to the desk's resize, not the guest.
    static constexpr int kResizeGrip = 10;

    /// The smallest face the grip will ask for; a grid thinner than one
    /// glyph row is a frame, not a face.
    static constexpr int kMinFace = 32;

    /// Both protocol objects are borrowed for the lifetime of the widget.
    SurfaceInput(visor::base::RectI bounds, wayland::ShellSurface* shell,
                 wayland::Seat* seat = nullptr) noexcept;

    /// Wires the corner drag's reaction; a canvas with no handler keeps
    /// the grip quiet (the press forwards to the guest as always), the
    /// same stance an unwired close box takes.
    void set_on_resize(ResizeHandler handler, void* context = nullptr) noexcept;
    void set_on_focus(FocusHandler handler, void* context) noexcept;
    void suspend() noexcept;
    [[nodiscard]] visor::base::RectI image_bounds() const noexcept;

    /// The desk's word after a dispatch round: whatever the guest last
    /// committed owes a repaint. The whole face, for the rounds that
    /// re-aimed the window or drew it first.
    void note_commit() noexcept;

    /// The same word with the guest's own damage report folded in: only
    /// the changed rectangle owes pixels (surface-local coordinates, empty
    /// reads as the whole face, out-of-bounds parts clip silently).
    void note_damage(visor::base::RectI surface_damage) noexcept;

    // The input overrides stay public the way RemoteCanvas's do: the
    // router calls them through the widget interface, and hiding them
    // would only promise an encapsulation the tree never asked for.
    void on_key_down(std::uint32_t code, visor::host::Modifiers modifiers) noexcept override;
    void on_key_up(std::uint32_t code, visor::host::Modifiers modifiers) noexcept override;
    void on_pointer_down(visor::base::PointI at,
                         visor::host::Modifiers modifiers) noexcept override;
    void on_pointer_up(visor::base::PointI at) noexcept override;
#ifdef VESPER_VISOR_AUX_INPUT
    void on_aux_pointer_down(const visor::host::PointerDown& event) noexcept override;
    void on_aux_pointer_up(const visor::host::PointerUp& event) noexcept override;
    void on_pointer_cancel() noexcept override;
#else
    /// The original router strips the button before delivering a press.
    void note_button(std::uint32_t button) noexcept;
#endif
    void on_pointer_move(visor::base::PointI at) noexcept override;
    void on_pointer_wheel(const visor::host::PointerWheel& wheel) noexcept override;
    [[nodiscard]] bool focusable() const noexcept override;

  protected:
    void on_draw(const visor::ui::Painter& painter) const noexcept override;

  private:
    /// The position folded into the surface's own coordinates.
    [[nodiscard]] visor::base::PointI local(visor::base::PointI at) const noexcept;
    void press(visor::base::PointI at, std::uint32_t button) noexcept;
    [[nodiscard]] bool on_padding(visor::base::PointI at) const noexcept;

    wayland::ShellSurface* shell_;
    wayland::Seat* seat_;
    ResizeHandler on_resize_ = nullptr;
    void* resize_context_ = nullptr;
    FocusHandler on_focus_ = nullptr;
    void* focus_context_ = nullptr;
    bool resizing_ = false;
    std::uint32_t pressed_button_ = 0;
#ifndef VESPER_VISOR_AUX_INPUT
    std::uint32_t next_button_ = 1;
#endif
};

} // namespace vesper::wm
