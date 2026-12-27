#include "host/operations.hpp"

#ifndef VESPER_VISOR_HOST_FUNCTIONS
// The pinned Visor revision keeps the operations as HostTable members, so the
// forwarding shims below carry that branch. A newer Visor exposes the same
// words as free functions beside HostTable and defines the macro; the
// header's using-declarations carry that branch and this file compiles empty.
#    include "visor/base/geometry/rect.hpp"
#    include "visor/bindings/display.hpp"
#    include "visor/bindings/events.hpp"
#    include "visor/bindings/host.hpp"
#    include "visor/bindings/spawn.hpp"

#    include <cstddef>
#    include <cstdint>

namespace vesper::host {

bool poll(const visor::host::HostTable& table, visor::host::Event& event) noexcept {
    return table.poll(event);
}

bool has_clock(const visor::host::HostTable& table) noexcept {
    return table.has_clock();
}

std::uint64_t now_ms(const visor::host::HostTable& table) noexcept {
    return table.now_ms();
}

bool submit_region(const visor::host::HostTable& table, visor::base::RectI region,
                   const std::uint8_t* pixels, std::size_t stride_bytes,
                   visor::host::PixelFormat format) noexcept {
    return table.submit_region(region, pixels, stride_bytes, format);
}

bool can_spawn(const visor::host::HostTable& table) noexcept {
    return table.can_spawn();
}

int spawn_child(const visor::host::HostTable& table,
                const visor::host::SpawnRequest& request) noexcept {
    return table.spawn_child(request);
}

} // namespace vesper::host
#endif
