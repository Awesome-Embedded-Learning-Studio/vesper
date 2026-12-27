#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

#include "compositor/scene/scene.hpp"
#include "protocol/wayland/server.hpp"
#include "protocol/wayland/shell.hpp"

#include "ui/desktop/desktop.hpp"
#include "ui/window_frame/window_frame.hpp"
#include "wm/surface_input.hpp"
#include "wm/window_images.hpp"

#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/bindings/events.hpp"
#include "visor/draw/mono_font.hpp"

namespace vesper::wm {

using desktop::Desktop;
using desktop::WindowFrame;

enum class WindowAction : std::uint8_t {
    Activate,
    Minimize,
    Maximize,
    Restore,
    Fullscreen,
    SnapLeft,
    SnapRight,
    Close,
};

/// Text is borrowed until the next protocol dispatch. IDs survive focus,
/// placement and visibility changes, but never an unmap.
struct WindowInfo {
    std::uint32_t id = 0;
    std::string_view title;
    std::string_view app_id;
    bool focused = false;
    bool minimized = false;
    bool maximized = false;
    bool fullscreen = false;
    std::string_view icon_key;
    bool snapped_left = false;
    bool snapped_right = false;
};

/**
 * @brief The desk's window layer for Wayland guests (the roadmap's C3):
 *        every mapped toplevel becomes a framed window on the desktop.
 *
 * The desk owns nothing but the wiring: on_map frames the guest's face at
 * the next cascade seat, on_unmap takes the window down again, and the
 * close button asks the guest first -- a Wayland window closes when its
 * guest says so, never by the desk's own hand. Focus is the one desk-side
 * privilege: clicking a window (frame, band or face) activates it, raises
 * it, and aims the seat's keyboard at its guest, one window at a time.
 *
 * The widget tree is authoritative for placement, stacking and hit tests.
 * The frame loop owns dispatch and presentation, not window policy.
 */
class WindowManager final : public WindowImages {
  public:
    static constexpr std::size_t kWindowCapacity = 8;

    /// The desktop hosts the windows and the server feeds them; the font
    /// titles the frames. Both are borrowed for the desk's whole life.
    WindowManager(Desktop& desktop, wayland::Server& server,
                  const visor::draw::MonoFont& title_font) noexcept;
    ~WindowManager();

    WindowManager(const WindowManager&) = delete;
    WindowManager& operator=(const WindowManager&) = delete;

    /// Update geometry and damage after the protocol dispatch.
    void collect() noexcept;

    [[nodiscard]] std::optional<compositor::Layer>
    image_for(const visor::ui::Widget& window) const noexcept override;

    /// No holes, even when earlier windows were destroyed. Includes minimized windows.
    [[nodiscard]] std::optional<WindowInfo> window_at(std::size_t index) const noexcept;
    [[nodiscard]] std::uint32_t id_of(const wayland::ShellSurface* shell) const noexcept;
    [[nodiscard]] bool act(std::uint32_t id, WindowAction action) noexcept;
    void set_work_area(visor::base::RectI area) noexcept;
    [[nodiscard]] bool shortcut(const visor::host::Event& event) noexcept;

    /// Reconcile local widget focus after dispatch. Pointer hover never
    /// changes keyboard focus: a click or explicit activation does.
    void settle_focus() noexcept;

    /// The desk's eye moving elsewhere: a local window (an icon's terminal,
    /// an about box) took the press, so every guest's band goes dark and
    /// the seat's keyboard lets go. The tree's focus is not touched -- the
    /// local window seated whoever it seated.
    void release_focus() noexcept;

    /// The framed window a shell surface wears, or null for a stranger;
    /// the judgments walk it to find where a guest's pixels sit.
    [[nodiscard]] const WindowFrame* frame_of(const wayland::ShellSurface* shell) const noexcept;

    /// The number of windows standing.
    [[nodiscard]] std::size_t window_count() const noexcept;

  private:
    enum class Placement : std::uint8_t { Floating, Maximized, Left, Right };

    struct Slot {
        std::uint32_t id = 0;
        wayland::ShellSurface* shell = nullptr;
        std::unique_ptr<WindowFrame> frame;
        std::unique_ptr<SurfaceInput> canvas;
        std::array<char, wayland::ShellSurface::kTitleCapacity> title{};
        std::uint64_t epoch = 0;
        visor::base::SizeI image_size{};
        visor::base::RectI floating{};
        Placement placement = Placement::Floating;
        bool fullscreen = false;
        bool focused = false;

        [[nodiscard]] bool is_floating() const noexcept;
        void remember_position() noexcept;
        void configure() const noexcept;
        void refresh_title() noexcept;
    };

    static void on_shell_map(wayland::ShellSurface& shell, void* context) noexcept;
    static void on_shell_unmap(wayland::ShellSurface& shell, void* context) noexcept;
    static void on_frame_focus(WindowFrame& frame, void* context) noexcept;
    static void on_frame_close(WindowFrame& frame, void* context) noexcept;
    static void on_frame_control(WindowFrame& frame, WindowFrame::Control control,
                                 void* context) noexcept;
    static void on_face_focus(SurfaceInput& canvas, void* context) noexcept;
    /// The corner drag's word: the wanted face clamped into the desktop,
    /// then the resize ask the guest answers with its next commit.
    static void on_face_resize(SurfaceInput& canvas, visor::base::SizeI wanted,
                               void* context) noexcept;

    void handle_map(wayland::ShellSurface& shell) noexcept;
    void handle_unmap(wayland::ShellSurface& shell) noexcept;
    bool collect_requests(Slot& slot) noexcept;
    void arrange(Slot& slot) noexcept;
    void minimize(Slot& slot) noexcept;
    void focus_next_visible() noexcept;
    [[nodiscard]] bool cycle(bool reverse) noexcept;
    void focus_slot(Slot& slot) noexcept;
    void defocus_all() noexcept;
    /// The focused guest's share of the shared tree: a keyboard pressed
    /// into the frame's own chrome (a band, the close button) is called
    /// back to the canvas, while a keyboard a local window holds is that
    /// window's share -- the guests step aside whole instead of stealing.
    void reclaim_tree_focus(Slot& slot) noexcept;
    /// Whether target sits in node's subtree; the shared-tree judgment the
    /// reclaim decision walks. visor keeps parent pointers private, so the
    /// walk goes down the children instead of up the parents.
    [[nodiscard]] static bool within(visor::ui::Widget* node,
                                     const visor::ui::Widget* target) noexcept;
    /// The topmost standing window, for the handoff a closing focused
    /// window owes its survivors.
    [[nodiscard]] Slot* topmost_slot() noexcept;
    [[nodiscard]] Slot* slot_by_id(std::uint32_t id) noexcept;
    [[nodiscard]] Slot* slot_of(const wayland::ShellSurface* shell) noexcept;
    [[nodiscard]] Slot* slot_of_frame(const WindowFrame& frame) noexcept;
    [[nodiscard]] Slot* slot_of_canvas(const SurfaceInput& canvas) noexcept;
    void drop_slot(Slot& slot) noexcept;

    Desktop& desktop_;
    wayland::Server& server_;
    const visor::draw::MonoFont& title_font_;
    visor::base::RectI work_area_;
    std::array<Slot, kWindowCapacity> slots_{};
    std::uint32_t last_id_ = 0;
    std::array<std::uint32_t, 10> held_shortcuts_{};
};

} // namespace vesper::wm
