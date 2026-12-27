#pragma once

#include "visor/bindings/host.hpp"

#include <cstddef>
#include <cstdint>

namespace vesper::host {

// New Visor exposes the operations beside HostTable. The pinned revision
// provides the same behavior as members, including the unwired-slot defaults.
#ifdef VESPER_VISOR_HOST_FUNCTIONS
using visor::host::can_spawn;
using visor::host::has_clock;
using visor::host::now_ms;
using visor::host::poll;
using visor::host::spawn_child;
using visor::host::submit_frame;
using visor::host::submit_region;
#else
[[nodiscard]] bool poll(const visor::host::HostTable& table, visor::host::Event& event) noexcept;

[[nodiscard]] bool has_clock(const visor::host::HostTable& table) noexcept;

[[nodiscard]] std::uint64_t now_ms(const visor::host::HostTable& table) noexcept;

[[nodiscard]] bool
submit_region(const visor::host::HostTable& table, visor::base::RectI region,
              const std::uint8_t* pixels, std::size_t stride_bytes,
              visor::host::PixelFormat format = visor::host::PixelFormat::Mono1) noexcept;

template <typename CanvasT>
[[nodiscard]] bool submit_frame(const visor::host::HostTable& table,
                                const CanvasT& canvas) noexcept {
    return table.submit_frame(canvas);
}

[[nodiscard]] bool can_spawn(const visor::host::HostTable& table) noexcept;

[[nodiscard]] int spawn_child(const visor::host::HostTable& table,
                              const visor::host::SpawnRequest& request) noexcept;
#endif

} // namespace vesper::host
