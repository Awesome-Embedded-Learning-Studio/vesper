#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// The library's C names keep their own shape here; the house style has no
// word to say about a borrowed spelling.
struct wl_client;   // NOLINT(readability-identifier-naming)
struct wl_resource; // NOLINT(readability-identifier-naming)

namespace vesper::wayland {

/// Read-only view of a surface's committed pixels. XRGB is opaque and ARGB
/// carries premultiplied color. Only a new commit can change this image.
struct BufferView {
    const std::uint32_t* words = nullptr;
    int width = 0;
    int height = 0;
    std::size_t stride_words = 0;
    bool has_alpha = false; // ARGB8888 words against XRGB8888 padding bytes
};

/// Reading by offset keeps buffers valid across pool growth. A truncated
/// backing file results in a short read, not SIGBUS in the compositor.
class ShmPool {
  public:
    /// Takes ownership of the fd, including on failure.
    [[nodiscard]] static ShmPool* adopt(int fd, std::size_t bytes) noexcept;

    void ref() noexcept;
    /// Drops one holder; the last one closes the fd and frees the pool.
    void unref() noexcept;

    /// Wayland pools may only grow, and the client must grow the file first.
    [[nodiscard]] bool resize(std::size_t bytes) noexcept;
    [[nodiscard]] bool fits(std::size_t offset, int width, int height,
                            std::size_t stride_bytes) const noexcept;
    [[nodiscard]] bool read_pixels(std::size_t offset,
                                   std::span<std::uint32_t> pixels) const noexcept;

  private:
    ShmPool() = default;
    ~ShmPool() = default;

    int fd_ = -1;
    std::size_t bytes_ = 0;
    int refs_ = 0;
};

/// A wl_buffer names byte ranges in the pool, never a cached mapping address.
struct ShmBuffer {
    ShmPool* pool = nullptr;
    std::size_t offset = 0;
    std::size_t stride_bytes = 0;
    int width = 0;
    int height = 0;
    bool has_alpha = false;
    wl_resource* resource = nullptr;
    int refs = 1;

    void ref() noexcept;
    void unref() noexcept;
};

/// The wl_shm global's bind door and the request tables that stand behind
/// it; the server wires this into wl_global_create.
void bind_shm(wl_client* client, void* data, std::uint32_t version, std::uint32_t id) noexcept;

/// The ShmBuffer behind a wl_buffer resource, or null when the resource is
/// not a buffer of ours -- the surface chapter's guard before it reads.
[[nodiscard]] ShmBuffer* shm_buffer_from_resource(wl_resource* resource) noexcept;

} // namespace vesper::wayland
