#include "cases.hpp"
#include "protocol/lane.hpp"
#include "protocol/wayland/surface.hpp"
#include "testing.hpp"

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include <wayland-util.h>

#include <cstdint>
#include <limits>

namespace {

using vesper::testing::Lane;
using vesper::wayland::Surface;

/// One lane standing on shm ground with a compositor bound: the shape every
/// surface judgment starts from.
class SurfaceLane {
  public:
    SurfaceLane() {
        if (!lane.up) {
            return;
        }
        ok = lane.client.survey_globals(lane.server) && lane.client.bind_shm() &&
             lane.client.bind_compositor() && lane.client.make_pool(64UZ * 32U * 4U) &&
             lane.client.settle(lane.server);
    }

    bool ok = false;
    Lane lane;
};

// The dusk-gold block: the desk's own amber, the color the map judgment
// looks for once surfaces land on the canvas.
constexpr std::uint32_t kAmber = 0xffc9'8a2dU;

void fill(std::uint32_t* words, int count, std::uint32_t value) noexcept {
    for (int i = 0; i < count; ++i) {
        words[i] = value;
    }
}

void run_commit_tests() {
    SurfaceLane surface_lane;
    VESPER_CHECK(surface_lane.ok);
    Lane& lane = surface_lane.lane;

    const wl_surface* surface = lane.client.make_surface();
    VESPER_CHECK(surface != nullptr);
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.server.surface_count(), 1);

    // A surface with nothing committed reads as empty, epoch zero.
    Surface::Frame frame = lane.server.surface_frame(0);
    VESPER_CHECK(frame.view.words == nullptr);
    VESPER_CHECK_EQ(frame.epoch, 0U);

    // The amber block goes in whole: fill, attach, damage, commit.
    wl_buffer* buffer = lane.client.make_buffer(0, 64, 32, 64, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);
    fill(lane.client.pool_words(), 64 * 32, kAmber);
    lane.client.attach(buffer);
    lane.client.damage(0, 0, 64, 32);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));

    // The committed pixels must match the client's drawing, word for word.
    frame = lane.server.surface_frame(0);
    VESPER_CHECK(frame.view.words != nullptr);
    VESPER_CHECK_EQ(frame.view.width, 64);
    VESPER_CHECK_EQ(frame.view.height, 32);
    VESPER_CHECK_EQ(frame.view.stride_words, 64UZ);
    VESPER_CHECK_EQ(frame.epoch, 1U);
    VESPER_CHECK_EQ(frame.view.words[0], kAmber);
    VESPER_CHECK_EQ(frame.view.words[(31UZ * 64UZ) + 31UZ], kAmber);

    // Wait for release before reusing the same buffer.
    lane.server.end_frame();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.release_count(), 1);
    lane.client.pool_words()[5] = 0xffff'ffffU;
    lane.client.attach(buffer);
    lane.client.damage(5, 0, 1, 1);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    frame = lane.server.surface_frame(0);
    VESPER_CHECK_EQ(frame.epoch, 2U);
    VESPER_CHECK_EQ(frame.view.words[5], 0xffff'ffffU);
    // The damage the guest reported is the damage the desk reads, grown to
    // cover the union when more arrives.
    VESPER_CHECK_EQ(frame.damage.pos.x, 5);
    VESPER_CHECK_EQ(frame.damage.size.w, 1);
}

void run_release_tests() {
    SurfaceLane surface_lane;
    VESPER_CHECK(surface_lane.ok);
    Lane& lane = surface_lane.lane;

    const wl_surface* surface = lane.client.make_surface();
    VESPER_CHECK(surface != nullptr);
    wl_buffer* first = lane.client.make_buffer(0, 32, 32, 64, WL_SHM_FORMAT_XRGB8888);
    wl_buffer* second = lane.client.make_buffer(32UZ * 32UZ, 32, 32, 32, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(first != nullptr);
    VESPER_CHECK(second != nullptr);

    // The held buffer earns no release word; retiring one earns exactly one.
    lane.client.attach(first);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    lane.server.flush_clients();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.release_count(), 0);

    lane.client.attach(second);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    lane.server.flush_clients();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.release_count(), 1);

    // Re-committing the very buffer just retired holds it again: the desk's
    // word for it arrives when the next one replaces it.
    lane.client.attach(first);
    lane.client.commit();
    lane.client.attach(second);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    lane.server.flush_clients();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.release_count(), 3);
}

void run_frame_callback_tests() {
    SurfaceLane surface_lane;
    VESPER_CHECK(surface_lane.ok);
    Lane& lane = surface_lane.lane;
    const wl_surface* surface = lane.client.make_surface();
    VESPER_CHECK(surface != nullptr);

    // A parked callback waits for the desk's own presentation word: the
    // settle round carries words but fires no debts, end_frame fires them
    // all.
    lane.client.request_frame();
    lane.client.request_frame();
    lane.client.request_frame();
    lane.client.attach(nullptr);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.frame_done_count(), 0);
    lane.server.set_frame_time_ms(42);
    lane.server.end_frame();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.frame_done_count(), 3);

    // A null attach commit retires the content: the desk reads nothing
    // held, and the epoch holds still (nothing new arrived, only something
    // left).
    const Surface::Frame retired = lane.server.surface_frame(0);
    VESPER_CHECK(retired.view.words == nullptr);
    VESPER_CHECK_EQ(retired.epoch, 0U);
}

void run_pending_callback_tests() {
    SurfaceLane surface_lane;
    VESPER_CHECK(surface_lane.ok);
    Lane& lane = surface_lane.lane;
    VESPER_CHECK(lane.client.make_surface() != nullptr);

    // A presentation can fall between frame and commit. Even a burst of
    // requests must wait, and the next batch must not fire with the first.
    constexpr int batch = 12;
    for (int i = 0; i < batch; ++i) {
        lane.client.request_frame();
    }
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.frame_done_count(), 0);
    lane.server.end_frame();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.frame_done_count(), 0);
    lane.client.commit();
    lane.client.request_frame();
    VESPER_CHECK(lane.client.settle(lane.server));
    lane.server.end_frame();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.frame_done_count(), batch);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    lane.server.end_frame();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.client.frame_done_count(), batch + 1);
}

void run_padded_buffer_tests() {
    SurfaceLane surface_lane;
    VESPER_CHECK(surface_lane.ok);
    Lane& lane = surface_lane.lane;
    VESPER_CHECK(lane.client.make_surface() != nullptr);
    // An offset, padded rows, and a final row with no trailing padding.
    constexpr auto offset = (64UZ * 32U) - 11U;
    wl_buffer* buffer = lane.client.make_buffer(offset, 3, 2, 8, WL_SHM_FORMAT_ARGB8888);
    VESPER_CHECK(buffer != nullptr);
    lane.client.pool_words()[offset] = kAmber;
    lane.client.pool_words()[offset + 10] = 0x8040'1000U;
    lane.client.attach(buffer);
    lane.client.damage(0, 0, 1, 1);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    const auto frame = lane.server.surface_frame(0);
    VESPER_CHECK(frame.view.has_alpha);
    VESPER_CHECK_EQ(frame.view.words[0], kAmber);
    VESPER_CHECK_EQ(frame.view.words[frame.view.stride_words + 2], 0x8040'1000U);
    lane.server.end_frame();
    VESPER_CHECK(lane.client.settle(lane.server));
    lane.client.pool_words()[offset] = 0;
    lane.client.pool_words()[offset + 10] = kAmber;
    lane.client.attach(buffer);
    lane.client.damage(2, 1, std::numeric_limits<int>::max(), 1);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    const auto changed = lane.server.surface_frame(0);
    VESPER_CHECK_EQ(changed.damage.size.w, 1);
    VESPER_CHECK_EQ(changed.view.words[0], kAmber);
    VESPER_CHECK_EQ(changed.view.words[changed.view.stride_words + 2], kAmber);
}

void run_pool_lifetime_tests() {
    SurfaceLane surface_lane;
    VESPER_CHECK(surface_lane.ok);
    Lane& lane = surface_lane.lane;
    VESPER_CHECK(lane.client.make_surface() != nullptr);
    wl_buffer* buffer = lane.client.make_buffer(0, 64, 32, 64, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(buffer != nullptr);
    VESPER_CHECK(lane.client.settle(lane.server));

    // A buffer created before growth must still be readable after it.
    VESPER_CHECK(lane.client.resize_pool(64UZ * 64U * 4U));
    lane.client.pool_words()[2047] = kAmber;
    lane.client.attach(buffer);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.server.surface_frame(0).view.words[2047], kAmber);
    lane.server.end_frame();
    VESPER_CHECK(lane.client.settle(lane.server));

    // Truncate the file after queuing commit. The following resize request
    // hasn't reached the server when it reads this buffer, so metadata alone
    // cannot protect the compositor from a truncated last row.
    lane.client.attach(buffer);
    lane.client.commit();
    VESPER_CHECK(lane.client.resize_pool(4096));
    VESPER_CHECK(!lane.client.settle(lane.server));
    const wl_interface* interface = nullptr;
    std::uint32_t id = 0;
    const auto error = wl_display_get_protocol_error(lane.client.display(), &interface, &id);
    VESPER_CHECK_EQ(interface, &wl_surface_interface);
    VESPER_CHECK_EQ(error, WL_SURFACE_ERROR_INVALID_SIZE);
}

void run_destroy_tests() {
    SurfaceLane surface_lane;
    VESPER_CHECK(surface_lane.ok);
    Lane& lane = surface_lane.lane;

    const wl_surface* surface = lane.client.make_surface();
    VESPER_CHECK(surface != nullptr);
    wl_buffer* held = lane.client.make_buffer(0, 32, 32, 32, WL_SHM_FORMAT_XRGB8888);
    VESPER_CHECK(held != nullptr);
    lane.client.attach(held);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.server.surface_count(), 1);

    // The surface's own goodbye releases what it held and strikes the book.
    static_cast<void>(surface);
    lane.client.retire_surface();
    VESPER_CHECK(lane.client.settle(lane.server));
    lane.server.flush_clients();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.server.surface_count(), 0);
    VESPER_CHECK_EQ(lane.client.release_count(), 1);
}

void run_destroyed_buffer_tests() {
    SurfaceLane surface_lane;
    VESPER_CHECK(surface_lane.ok);
    Lane& lane = surface_lane.lane;
    VESPER_CHECK(lane.client.make_surface() != nullptr);
    wl_buffer* buffer = lane.client.make_buffer(0, 32, 32, 32, WL_SHM_FORMAT_XRGB8888);
    fill(lane.client.pool_words(), 32 * 32, kAmber);
    lane.client.attach(buffer);
    // Destroying the protocol object before commit must keep its pixels alive.
    lane.client.retire_buffer(buffer);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.server.surface_frame(0).view.words[0], kAmber);
    lane.server.end_frame();
    // A commit without attach retains the current buffer.
    lane.client.damage(0, 0, 1, 1);
    lane.client.commit();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.server.surface_frame(0).view.words[0], kAmber);
    lane.client.retire_surface();
    VESPER_CHECK(lane.client.settle(lane.server));
    VESPER_CHECK_EQ(lane.server.surface_count(), 0);
}

void run_disconnect_callback_tests() {
    SurfaceLane surface_lane;
    VESPER_CHECK(surface_lane.ok);
    Lane& lane = surface_lane.lane;
    wl_surface* surface = lane.client.make_surface();
    VESPER_CHECK(surface != nullptr);
    wl_callback* callback = wl_surface_frame(surface);
    lane.client.commit();
    wl_callback* pending = wl_surface_frame(surface);
    VESPER_CHECK(lane.client.settle(lane.server));
    // Both committed and uncommitted callbacks outlive their local proxies.
    wl_callback_destroy(callback);
    wl_callback_destroy(pending);
    lane.client.disconnect();
    VESPER_CHECK(lane.server.dispatch(0));
    lane.server.end_frame();
    VESPER_CHECK_EQ(lane.server.surface_count(), 0);
}

} // namespace

void run_compositor_surface_tests() {
    run_commit_tests();
    run_release_tests();
    run_frame_callback_tests();
    run_pending_callback_tests();
    run_padded_buffer_tests();
    run_pool_lifetime_tests();
    run_destroy_tests();
    run_destroyed_buffer_tests();
    run_disconnect_callback_tests();
}
