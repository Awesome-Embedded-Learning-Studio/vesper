#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "protocol/wayland/surface.hpp"

#include "visor/base/geometry/point.hpp"
#include "visor/bindings/events/modifiers.hpp"

#include <wayland-server-core.h>

struct wl_client;   // NOLINT(readability-identifier-naming)
struct wl_resource; // NOLINT(readability-identifier-naming)

namespace vesper::wayland {

class Surface;

/**
 * @brief The desk's one seat (the roadmap's C2): keyboard and pointer words
 *        for whichever guest holds the focus.
 *
 * The seat keeps one binding per client that bound it (the seat resource
 * itself plus whatever pointer and keyboard objects that client asked for)
 * and sends every word to the focused surface's client only. Focus is the
 * desk's decision, handed in through pointer_enter and keyboard_enter; the
 * seat never guesses it. Key codes and button codes pass through in Linux
 * native form -- the one translation is the desk's own named arrows, which
 * the visor convention deliberately parks outside evdev's numbers and
 * which the wire expects back inside them.
 *
 * The clock word rides beside the events: the desk notes its time once per
 * round and every key, motion and wheel word carries it.
 */
class Seat {
    struct Binding; // the per-client state, spelled in full below

  public:
    static constexpr std::size_t kClientCapacity = 16;

    Seat() noexcept;
    ~Seat();

    Seat(const Seat&) = delete;
    Seat& operator=(const Seat&) = delete;

    /// The desk's clock word for this round; keys, motions and wheels
    /// carry it verbatim.
    void note_time_ms(std::uint32_t ms) noexcept;

    // --- the pointer, in surface-local words --------------------------------

    /// Pointer focus crosses to a surface (null leaves nobody); the guest
    /// hears enter or leave with the position it stands at.
    void pointer_enter(Surface* surface, visor::base::PointI at) noexcept;
    void pointer_leave() noexcept;

    /// A motion while the focus holds; surface-local coordinates.
    void pointer_motion(visor::base::PointI at) noexcept;

    /// A button word; the code passes through in Linux native form.
    void pointer_button(std::uint32_t button, bool pressed) noexcept;

    /// One wheel motion in detents. Both axes share a frame on v5 pointers,
    /// with discrete steps in addition to the distance all versions receive.
    void pointer_wheel(std::int32_t dx, std::int32_t dy) noexcept;

    /// The surface under the pointer, if any.
    [[nodiscard]] Surface* pointer_focus() const noexcept;

    // --- the keyboard -------------------------------------------------------

    /// Keyboard focus crosses to a surface (null leaves nobody).
    void keyboard_enter(Surface* surface) noexcept;
    void keyboard_leave() noexcept;

    /// A key word; the code arrives in Linux native form, the desk's named
    /// arrows folded back into evdev's numbers on the way.
    void key(std::uint32_t code, bool pressed) noexcept;

    /// The modifier set the desk holds; the guest hears the xkb masks.
    void set_modifiers(visor::host::Modifiers modifiers) noexcept;

    /// The surface holding the keyboard, if any.
    [[nodiscard]] Surface* keyboard_focus() const noexcept;

    /// Hands the keyboard-focus client to a listener the desk wires in (the
    /// selection's delivery follows the keyboard). The seat names no
    /// consumer itself; a null notifier is a seat nobody wired, and focus
    /// still crosses without a word to anyone.
    void set_keyboard_client_notifier(void (*notify)(wl_client* client, void* context) noexcept,
                                      void* context) noexcept;

    // The protocol tables' hands, the Wiring shape again: every request
    // and every resource-goodbye that reaches this seat's state.
    struct Wiring {
        /// The binding a seat-side resource belongs to; the goodbye hands
        /// find their slot through it.
        [[nodiscard]] static Binding* binding_of_resource(Seat* seat,
                                                          wl_resource* resource) noexcept;
        static void bind(wl_client* client, void* data, std::uint32_t version,
                         std::uint32_t id) noexcept;
        static void seat_get_pointer(wl_client* client, wl_resource* seat,
                                     std::uint32_t id) noexcept;
        static void seat_get_keyboard(wl_client* client, wl_resource* seat,
                                      std::uint32_t id) noexcept;
        static void seat_get_touch(wl_client* client, wl_resource* seat, std::uint32_t id) noexcept;
        static void seat_release(wl_client* client, wl_resource* seat) noexcept;
        static void pointer_destroyed(wl_resource* resource) noexcept;
        static void keyboard_destroyed(wl_resource* resource) noexcept;
        static void seat_destroyed(wl_resource* resource) noexcept;
    };

  private:
    friend struct Wiring;

    /// One client's seat belongings.
    struct Binding {
        wl_client* client = nullptr;
        wl_resource* seat = nullptr;
        wl_resource* pointer = nullptr;
        wl_resource* keyboard = nullptr;
    };

    /// The aim's own death word: the focused wl_surface's resource tells the
    /// seat before its destroyer chain runs, so a guest dying under the
    /// focus (a killed clipboard tool, a torn-down X client) clears the aim
    /// instead of leaving it pointing at freed memory. The listener rides
    /// with a back-pointer, and the struct stays standard-layout so the
    /// container recovery is plain offsetof arithmetic.
    struct FocusDeath {
        Seat* seat = nullptr;
        wl_listener listener{}; // the link self-aims when unarmed
    };
    static_assert(std::is_standard_layout_v<FocusDeath>);

    static void keyboard_focus_died(wl_listener* listener, void* data) noexcept;
    static void pointer_focus_died(wl_listener* listener, void* data) noexcept;
    static void arm_focus_death(FocusDeath& death, wl_resource* surface_resource) noexcept;
    static void disarm_focus_death(FocusDeath& death) noexcept;

    [[nodiscard]] Binding* binding_of_client(wl_client* client) noexcept;
    [[nodiscard]] Binding* binding_of_surface(Surface* surface) noexcept;
    [[nodiscard]] Binding* pointer_binding() noexcept;
    [[nodiscard]] Binding* keyboard_binding() noexcept;
    [[nodiscard]] std::uint32_t next_serial() noexcept;

    std::array<Binding, kClientCapacity> bindings_{};
    Surface* pointer_focus_ = nullptr;
    Surface* keyboard_focus_ = nullptr;
    FocusDeath pointer_death_{};
    FocusDeath keyboard_death_{};
    void (*keyboard_notifier_)(wl_client* client, void* context) noexcept = nullptr;
    void* notifier_context_ = nullptr;
    std::uint32_t time_ms_ = 0;
    std::uint32_t serial_ = 0;
    int keymap_fd_ = -1;
    std::size_t keymap_bytes_ = 0;
};

/// The wl_seat global's bind door and the request tables behind it.
void bind_seat(wl_client* client, void* data, std::uint32_t version, std::uint32_t id) noexcept;

/// The evdev number a desk key code stands for: the visor convention parks
/// its named arrows outside evdev's printable band, and the wire wants them
/// back inside it; everything else passes through untouched.
[[nodiscard]] std::uint32_t evdev_keycode(std::uint32_t desk_code) noexcept;

} // namespace vesper::wayland
