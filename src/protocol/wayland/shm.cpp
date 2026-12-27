#include "protocol/wayland/shm.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <utility>

#include <sys/stat.h>
#include <unistd.h>

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>

namespace vesper::wayland {
namespace {

// The two mandatory wl_shm formats have the same pixel width.
constexpr std::uint32_t kFormatArgb = WL_SHM_FORMAT_ARGB8888;
constexpr std::uint32_t kFormatXrgb = WL_SHM_FORMAT_XRGB8888;

ShmPool* pool_from_resource(wl_resource* resource) noexcept {
    return static_cast<ShmPool*>(wl_resource_get_user_data(resource));
}

void buffer_destroy(wl_client* /*client*/, wl_resource* resource) noexcept {
    wl_resource_destroy(resource);
}

void buffer_destroyed(wl_resource* resource) noexcept {
    auto* buffer = static_cast<ShmBuffer*>(wl_resource_get_user_data(resource));
    buffer->resource = nullptr;
    buffer->unref();
}

void pool_resize(wl_client* /*client*/, wl_resource* pool_resource, std::int32_t size) noexcept {
    ShmPool* pool = pool_from_resource(pool_resource);
    if (size <= 0 || !pool->resize(static_cast<std::size_t>(size))) {
        // The spec gives a refused resize no word of its own; an
        // implementation error ends the guest's misuse honestly instead of
        // leaving the two sides disagreeing about the mapping's size.
        wl_resource_post_error(pool_resource, WL_DISPLAY_ERROR_IMPLEMENTATION,
                               "shm pool resize refused");
    }
}

void pool_destroy(wl_client* /*client*/, wl_resource* pool_resource) noexcept {
    wl_resource_destroy(pool_resource);
}

// A buffer can outlive the protocol object that created it.
void pool_destroyed(wl_resource* pool_resource) noexcept {
    pool_from_resource(pool_resource)->unref();
}

const struct wl_buffer_interface kBufferTable = {
    .destroy = buffer_destroy,
};

void pool_create_buffer(wl_client* client, wl_resource* pool_resource, std::uint32_t id,
                        std::int32_t offset, std::int32_t width, std::int32_t height,
                        std::int32_t stride, std::uint32_t format) noexcept {
    ShmPool* pool = pool_from_resource(pool_resource);
    if (format != kFormatArgb && format != kFormatXrgb) {
        wl_resource_post_error(pool_resource, WL_SHM_ERROR_INVALID_FORMAT,
                               "format %u is not one the desk reads", format);
        return;
    }
    // The shape checks run in the wide types: a stride or a height big
    // enough to overflow int math is exactly the guest this catches.
    if (width <= 0 || height <= 0 || stride < 0 || offset < 0) {
        wl_resource_post_error(pool_resource, WL_SHM_ERROR_INVALID_STRIDE,
                               "buffer shape is not a rectangle");
        return;
    }
    if (!pool->fits(static_cast<std::size_t>(offset), width, height,
                    static_cast<std::size_t>(stride))) {
        // Either the geometry refused (a stride under one row of pixels is
        // no stride) or the buffer leaves the pool's mapping.
        wl_resource_post_error(pool_resource, WL_SHM_ERROR_INVALID_STRIDE,
                               "buffer does not fit its pool");
        return;
    }
    auto* buffer = new (std::nothrow) ShmBuffer;
    if (buffer == nullptr) {
        wl_client_post_no_memory(client);
        return;
    }
    buffer->pool = pool;
    buffer->offset = static_cast<std::size_t>(offset);
    buffer->stride_bytes = static_cast<std::size_t>(stride);
    buffer->width = width;
    buffer->height = height;
    buffer->has_alpha = format == kFormatArgb;
    pool->ref();
    wl_resource* resource = wl_resource_create(client, &wl_buffer_interface,
                                               wl_resource_get_version(pool_resource), id);
    if (resource == nullptr) {
        pool->unref();
        delete buffer;
        wl_client_post_no_memory(client);
        return;
    }
    buffer->resource = resource;
    wl_resource_set_implementation(resource, &kBufferTable, buffer, &buffer_destroyed);
}

const struct wl_shm_pool_interface kPoolTable = {
    .create_buffer = pool_create_buffer,
    .destroy = pool_destroy,
    .resize = pool_resize,
};

void shm_create_pool(wl_client* client, wl_resource* shm_resource, std::uint32_t id,
                     std::int32_t fd, std::int32_t size) noexcept {
    if (fd < 0 || size <= 0) {
        if (fd >= 0) {
            ::close(fd);
        }
        wl_resource_post_error(shm_resource, WL_SHM_ERROR_INVALID_FD,
                               "a pool needs a real fd and a size");
        return;
    }
    ShmPool* pool = ShmPool::adopt(fd, static_cast<std::size_t>(size));
    if (pool == nullptr) {
        wl_resource_post_error(shm_resource, WL_SHM_ERROR_INVALID_FD, "invalid shm backing file");
        return;
    }
    wl_resource* resource = wl_resource_create(client, &wl_shm_pool_interface,
                                               wl_resource_get_version(shm_resource), id);
    if (resource == nullptr) {
        pool->unref();
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kPoolTable, pool, &pool_destroyed);
}

const struct wl_shm_interface kShmTable = {
    .create_pool = shm_create_pool,
    .release = nullptr, // beyond the advertised wl_shm v1
};

} // namespace

void ShmBuffer::ref() noexcept {
    ++refs;
}

void ShmBuffer::unref() noexcept {
    if (--refs == 0) {
        pool->unref();
        delete this;
    }
}

ShmPool* ShmPool::adopt(int fd, std::size_t bytes) noexcept {
    auto* pool = new (std::nothrow) ShmPool;
    if (pool == nullptr) {
        ::close(fd);
        return nullptr;
    }
    pool->fd_ = fd;
    pool->refs_ = 1; // the pool resource's own hold
    if (!pool->resize(bytes)) {
        pool->unref();
        return nullptr;
    }
    return pool;
}

void ShmPool::ref() noexcept {
    ++refs_;
}

void ShmPool::unref() noexcept {
    if (--refs_ == 0) {
        ::close(fd_);
        delete this;
    }
}

bool ShmPool::resize(std::size_t bytes) noexcept {
    struct stat info{};
    if (bytes <= bytes_ || ::fstat(fd_, &info) != 0 || !S_ISREG(info.st_mode) ||
        std::cmp_less(info.st_size, bytes)) {
        return false;
    }
    bytes_ = bytes;
    return true;
}

bool ShmPool::fits(std::size_t offset, int width, int height,
                   std::size_t stride_bytes) const noexcept {
    // The last row needs no padding. Divide first to avoid overflow on 32-bit targets.
    if (width <= 0 || height <= 0 || offset > bytes_ ||
        static_cast<std::size_t>(width) > stride_bytes / sizeof(std::uint32_t)) {
        return false;
    }
    const std::size_t row = static_cast<std::size_t>(width) * sizeof(std::uint32_t);
    return row <= bytes_ - offset &&
           static_cast<std::size_t>(height - 1) <= (bytes_ - offset - row) / stride_bytes;
}

bool ShmPool::read_pixels(std::size_t offset, std::span<std::uint32_t> pixels) const noexcept {
    auto remaining = std::as_writable_bytes(pixels);
    if (offset > bytes_ || remaining.size() > bytes_ - offset) {
        return false;
    }
    while (!remaining.empty()) {
        const auto count =
            ::pread(fd_, remaining.data(), remaining.size(), static_cast<off_t>(offset));
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            return false;
        }
        offset += static_cast<std::size_t>(count);
        remaining = remaining.subspan(static_cast<std::size_t>(count));
    }
    return true;
}

void bind_shm(wl_client* client, void* /*data*/, std::uint32_t version, std::uint32_t id) noexcept {
    wl_resource* resource =
        wl_resource_create(client, &wl_shm_interface, static_cast<int>(version), id);
    if (resource == nullptr) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kShmTable, nullptr, nullptr);
    // The format words are the pool's menu; the desk reads exactly these
    // two, in the order every compositor sends them.
    wl_shm_send_format(resource, kFormatArgb);
    wl_shm_send_format(resource, kFormatXrgb);
}

ShmBuffer* shm_buffer_from_resource(wl_resource* resource) noexcept {
    if (resource == nullptr ||
        wl_resource_instance_of(resource, &wl_buffer_interface, &kBufferTable) == 0) {
        return nullptr;
    }
    return static_cast<ShmBuffer*>(wl_resource_get_user_data(resource));
}

} // namespace vesper::wayland
