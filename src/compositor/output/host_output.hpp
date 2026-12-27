#pragma once

#include "compositor/output/output.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/bindings/host.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace vesper::compositor {

/// HostTable's flush callback is void. Hosts with a rejection counter can
/// additionally report a failed buffer acquisition, so the frame is retried.
class HostOutput final : public Output {
  public:
    explicit HostOutput(visor::host::HostTable table) noexcept;

    template <typename Host>
        requires requires(Host& host, const Host& view) {
            host.table();
            view.rejected_count();
        }
    explicit HostOutput(Host& host) noexcept
        : table_{host.table()}, host_{&host}, rejected_{&rejections<Host>} {}

    [[nodiscard]] bool submit(visor::base::RectI region, std::span<const std::uint8_t> pixels,
                              std::size_t stride_bytes) noexcept override;

  private:
    template <typename Host>
    static int rejections(const void* context) noexcept {
        return static_cast<const Host*>(context)->rejected_count();
    }

    visor::host::HostTable table_;
    const void* host_ = nullptr;
    int (*rejected_)(const void*) noexcept = nullptr;
};

} // namespace vesper::compositor
