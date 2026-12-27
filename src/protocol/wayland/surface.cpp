#include "protocol/wayland/surface.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <wayland-util.h>

#include "protocol/wayland/shm.hpp"
#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/base/helpers/rect_helper.hpp"

namespace vesper::wayland {

std::size_t SurfaceBook::count() const noexcept {
    return count_;
}

wl_resource* Surface::resource() const noexcept {
    return resource_;
}

namespace {

// Bound the CPU snapshot to 64 MiB per surface and bound the number of
// row reads for narrow, heavily padded buffers. Both limits admit 4K.
constexpr int kMaxExtent = 16384;
constexpr std::size_t kMaxPixels = 16UZ * 1024 * 1024;

// Damage can precede attach, so clip to the largest supported surface
// before taking unions, then to the actual image at commit.
visor::base::RectI bounded_damage(visor::base::RectI area) noexcept {
    const auto edge = [](std::int64_t start, int length) {
        return static_cast<int>(std::clamp<std::int64_t>(start + length, 0, kMaxExtent));
    };
    const int left = edge(area.pos.x, 0);
    const int top = edge(area.pos.y, 0);
    return {
        .pos = {left, top},
        .size =
            {
                .w = edge(area.pos.x, area.size.w) - left,
                .h = edge(area.pos.y, area.size.h) - top,
            },
    };
}

bool read_region(const ShmBuffer& buffer, std::uint32_t* image, visor::base::RectI area) noexcept {
    const auto width = static_cast<std::size_t>(buffer.width);
    const auto left = static_cast<std::size_t>(area.pos.x);
    const auto top = static_cast<std::size_t>(area.pos.y);
    auto rows = static_cast<std::size_t>(area.size.h);
    auto words = static_cast<std::size_t>(area.size.w);
    // Contiguous full-width updates need only one read, even for a full frame.
    if (words == width && buffer.stride_bytes == width * sizeof(std::uint32_t)) {
        words *= rows;
        rows = 1;
    }
    for (std::size_t y = top; y < top + rows; ++y) {
        const std::size_t offset =
            buffer.offset + (y * buffer.stride_bytes) + (left * sizeof(std::uint32_t));
        const std::span row{image + (y * width) + left, words};
        if (!buffer.pool->read_pixels(offset, row)) {
            return false;
        }
        if (!buffer.has_alpha) {
            for (auto& pixel : row) {
                pixel |= 0xff00'0000U;
            }
        }
    }
    return true;
}

void discard_callbacks(const wl_list& callbacks) noexcept {
    while (wl_list_empty(&callbacks) == 0) {
        wl_resource_destroy(wl_resource_from_link(callbacks.next));
    }
}

Surface* surface_of(wl_resource* resource) noexcept {
    return static_cast<Surface*>(wl_resource_get_user_data(resource));
}

void surface_destroy_request(wl_client* /*client*/, wl_resource* resource) noexcept {
    wl_resource_destroy(resource);
}

void surface_destroyed(wl_resource* resource) noexcept {
    delete surface_of(resource);
}

void surface_attach(wl_client* /*client*/, wl_resource* resource, wl_resource* buffer,
                    std::int32_t x, std::int32_t y) noexcept {
    // The offset words are gone from the modern protocol (shm buffers must
    // sit at the origin); a guest still sending them is tolerated and
    // ignored rather than killed, the same leniency weston shows.
    static_cast<void>(x);
    static_cast<void>(y);
    surface_of(resource)->handle_attach(buffer);
}

void surface_damage(wl_client* /*client*/, wl_resource* resource, std::int32_t x, std::int32_t y,
                    std::int32_t width, std::int32_t height) noexcept {
    // The protocol's own word for "everything": a non-positive extent is
    // the whole surface, not a refusal.
    if (width <= 0 || height <= 0) {
        surface_of(resource)->handle_damage(visor::base::RectI{});
        return;
    }
    surface_of(resource)->handle_damage(visor::base::RectI{
        .pos = visor::base::PointI{x, y},
        .size = visor::base::SizeI{.w = width, .h = height},
    });
}

void surface_frame(wl_client* client, wl_resource* resource, std::uint32_t id) noexcept {
    surface_of(resource)->handle_frame_request(client, id);
}

void surface_commit(wl_client* /*client*/, wl_resource* resource) noexcept {
    surface_of(resource)->handle_commit();
}

void surface_ignore_region(wl_client* /*client*/, wl_resource* /*resource*/,
                           wl_resource* /*region*/) noexcept {
    // Opaque and input regions carry optimizations the desk has not bought
    // yet; the words are accepted and forgotten.
}

void surface_ignore_int(wl_client* /*client*/, wl_resource* /*resource*/,
                        std::int32_t /*value*/) noexcept {
    // Buffer transform and scale: the desk draws identity and 1:1, and a
    // guest asking otherwise is tolerated rather than killed (its pixels
    // may render wrong before they render never).
}

const struct wl_surface_interface kSurfaceTable = {
    .destroy = surface_destroy_request,
    .attach = surface_attach,
    .damage = surface_damage,
    .frame = surface_frame,
    .set_opaque_region = surface_ignore_region,
    .set_input_region = surface_ignore_region,
    .commit = surface_commit,
    .set_buffer_transform = surface_ignore_int,
    .set_buffer_scale = surface_ignore_int,
    .damage_buffer = surface_damage,
    .offset = nullptr, // beyond the advertised wl_surface v4
    .get_release = nullptr,
};

void region_destroy(wl_client* /*client*/, wl_resource* resource) noexcept {
    wl_resource_destroy(resource);
}

void region_noop(wl_client* /*client*/, wl_resource* /*resource*/, std::int32_t /*x*/,
                 std::int32_t /*y*/, std::int32_t /*width*/, std::int32_t /*height*/) noexcept {
    // Regions are bookkeeping this desk keeps nowhere; adding to or
    // subtracting from a forgotten region is the same silence.
}

const struct wl_region_interface kRegionTable = {
    .destroy = region_destroy,
    .add = region_noop,
    .subtract = region_noop,
};

void compositor_create_surface(wl_client* client,
                               wl_resource* compositor_resource, // NOLINT(misc-const-correctness)
                               std::uint32_t id) noexcept {
    auto* book = static_cast<SurfaceBook*>(wl_resource_get_user_data(compositor_resource));
    wl_resource* resource = wl_resource_create(client, &wl_surface_interface,
                                               wl_resource_get_version(compositor_resource), id);
    if (resource == nullptr) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* surface = new (std::nothrow) Surface(resource, book);
    if (surface == nullptr || !book->add(surface)) {
        delete surface;
        wl_resource_destroy(resource);
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kSurfaceTable, surface, &surface_destroyed);
}

void compositor_create_region(wl_client* client,
                              wl_resource* compositor_resource, // NOLINT(misc-const-correctness)
                              std::uint32_t id) noexcept {
    wl_resource* resource = wl_resource_create(client, &wl_region_interface,
                                               wl_resource_get_version(compositor_resource), id);
    if (resource == nullptr) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kRegionTable, nullptr, nullptr);
}

const struct wl_compositor_interface kCompositorTable = {
    .create_surface = compositor_create_surface,
    .create_region = compositor_create_region,
    .release = nullptr, // beyond wl_compositor v4
};

} // namespace

bool SurfaceBook::add(Surface* surface) noexcept {
    if (count_ >= slots_.size()) {
        return false;
    }
    slots_[count_++] = surface;
    return true;
}

void SurfaceBook::remove(Surface* surface) noexcept {
    for (std::size_t i = 0; i < count_; ++i) {
        if (slots_[i] == surface) {
            slots_[i] = slots_[count_ - 1];
            --count_;
            return;
        }
    }
}

Surface* SurfaceBook::at(std::size_t index) const noexcept {
    return index < count_ ? slots_[index] : nullptr;
}

Surface::Surface(wl_resource* resource, SurfaceBook* book) noexcept
    : resource_{resource}, book_{book} {
    wl_list_init(&pending_callbacks_);
    wl_list_init(&ready_callbacks_);
}

Surface::~Surface() {
    // The role hears the death before the book does: its notice is the
    // shell's cue to stop reading this surface.
    if (destroy_hook_ != nullptr) {
        destroy_hook_(*this, role_context_);
    }
    discard_callbacks(pending_callbacks_);
    discard_callbacks(ready_callbacks_);
    release_buffer();
    if (pending_buffer_ != nullptr) {
        pending_buffer_->unref();
    }
    book_->remove(this);
}

Surface::Frame Surface::frame() const noexcept {
    return Frame{
        .view = view_,
        .damage = damage_,
        .epoch = epoch_,
    };
}

bool Surface::needs_frame() const noexcept {
    return awaiting_release_ != nullptr || wl_list_empty(&ready_callbacks_) == 0;
}

void Surface::end_frame(std::uint32_t frame_ms) noexcept {
    while (wl_list_empty(&ready_callbacks_) == 0) {
        wl_resource* callback = wl_resource_from_link(ready_callbacks_.next);
        wl_callback_send_done(callback, frame_ms);
        wl_resource_destroy(callback);
    }
    release_buffer();
}

void Surface::release_buffer() noexcept {
    if (awaiting_release_ == nullptr) {
        return;
    }
    if (awaiting_release_->resource != nullptr) {
        wl_buffer_send_release(awaiting_release_->resource);
    }
    awaiting_release_->unref();
    awaiting_release_ = nullptr;
}

bool Surface::attach_role(CommitHook on_commit, DestroyHook on_destroy, void* context) noexcept {
    if (commit_hook_ != nullptr) {
        return false; // one role per surface, the shell chapter's own rule
    }
    commit_hook_ = on_commit;
    destroy_hook_ = on_destroy;
    role_context_ = context;
    return true;
}

void Surface::detach_role(const void* context) noexcept {
    if (role_context_ == context) {
        commit_hook_ = nullptr;
        destroy_hook_ = nullptr;
        role_context_ = nullptr;
    }
}

void Surface::handle_attach(wl_resource* buffer) noexcept {
    // A stranger's buffer resource is a guest mixing servers; the honest
    // answer is to drop the attach, which the next commit shows as "no
    // content" instead of a read from a mapping we never owned.
    if (buffer != nullptr && shm_buffer_from_resource(buffer) == nullptr) {
        return;
    }
    ShmBuffer* next = buffer != nullptr ? shm_buffer_from_resource(buffer) : nullptr;
    if (next != nullptr) {
        next->ref();
    }
    if (pending_buffer_ != nullptr) {
        pending_buffer_->unref();
    }
    pending_buffer_ = next;
    pending_attached_ = true;
}

void Surface::handle_damage(visor::base::RectI area) noexcept {
    area = bounded_damage(area);
    if (!pending_damaged_ || area.is_empty()) {
        pending_damage_ = area;
        pending_damaged_ = true;
    } else if (!pending_damage_.is_empty()) {
        pending_damage_ = visor::base::bounding_box(pending_damage_, area);
    }
}

void Surface::callback_gone(wl_resource* resource) noexcept {
    auto* owner = static_cast<Surface*>(wl_resource_get_user_data(resource));
    --owner->callback_count_;
    wl_list_remove(wl_resource_get_link(resource));
}

void Surface::handle_frame_request(wl_client* client, std::uint32_t id) noexcept {
    // Bound outstanding resources without sending a spurious done before commit.
    constexpr std::size_t callback_limit = 256;
    if (callback_count_ >= callback_limit) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource* callback = wl_resource_create(client, &wl_callback_interface, 1, id);
    if (callback == nullptr) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(callback, nullptr, this, &callback_gone);
    wl_list_insert(pending_callbacks_.prev, wl_resource_get_link(callback));
    ++callback_count_;
}

bool Surface::capture(const ShmBuffer& buffer) noexcept {
    const auto width = static_cast<std::size_t>(buffer.width);
    const auto height = static_cast<std::size_t>(buffer.height);
    if (buffer.width > kMaxExtent || buffer.height > kMaxExtent || width * height > kMaxPixels) {
        wl_resource_post_error(resource_, WL_SURFACE_ERROR_INVALID_SIZE,
                               "surface exceeds snapshot budget");
        return false;
    }
    const bool resized = view_.width != buffer.width || view_.height != buffer.height;
    const visor::base::RectI bounds{.pos = {}, .size = {.w = buffer.width, .h = buffer.height}};
    const bool full = resized || buffer.has_alpha != view_.has_alpha || pending_damage_.is_empty();
    const auto area = full ? bounds : visor::base::intersect(bounds, pending_damage_);
    if (resized) {
        auto* image = new (std::nothrow) std::uint32_t[width * height];
        if (image == nullptr) {
            wl_resource_post_no_memory(resource_);
            return false;
        }
        pixels_.reset(image);
    }
    if (!area.is_empty() && !read_region(buffer, pixels_.get(), area)) {
        view_ = {};
        wl_resource_post_error(resource_, WL_SURFACE_ERROR_INVALID_SIZE, "cannot read shm buffer");
        return false;
    }
    view_ = {
        .words = pixels_.get(),
        .width = buffer.width,
        .height = buffer.height,
        .stride_words = width,
        .has_alpha = buffer.has_alpha,
    };
    damage_ = area;
    ++epoch_;
    return true;
}

void Surface::handle_commit() noexcept {
    if (pending_attached_) {
        if (pending_buffer_ == nullptr) {
            pixels_.reset();
            view_ = {};
            damage_ = {};
        } else if (!capture(*pending_buffer_)) {
            return;
        }
        if (awaiting_release_ != nullptr && awaiting_release_ == pending_buffer_) {
            // Two commits of the same buffer before present owe one release.
            awaiting_release_->unref();
        } else {
            release_buffer();
        }
        awaiting_release_ = pending_buffer_;
        pending_buffer_ = nullptr;
        pending_attached_ = false;
    }
    pending_damage_ = {};
    pending_damaged_ = false;
    wl_list_insert_list(ready_callbacks_.prev, &pending_callbacks_);
    wl_list_init(&pending_callbacks_);
    // The role's tail runs last: it reads the flipped state, the same
    // state the desk will read between rounds.
    if (commit_hook_ != nullptr) {
        commit_hook_(*this, role_context_);
    }
}

Surface* surface_from_resource(wl_resource* resource) noexcept {
    if (resource == nullptr ||
        wl_resource_instance_of(resource, &wl_surface_interface, &kSurfaceTable) == 0) {
        return nullptr;
    }
    return static_cast<Surface*>(wl_resource_get_user_data(resource));
}

void bind_compositor(wl_client* client, void* data, std::uint32_t version,
                     std::uint32_t id) noexcept {
    wl_resource* resource =
        wl_resource_create(client, &wl_compositor_interface, static_cast<int>(version), id);
    if (resource == nullptr) {
        wl_client_post_no_memory(client);
        return;
    }
    // The book travels as the resource's user data: create_surface reaches
    // it without the handlers needing to know the server object at all.
    wl_resource_set_implementation(resource, &kCompositorTable, data, nullptr);
}

} // namespace vesper::wayland
