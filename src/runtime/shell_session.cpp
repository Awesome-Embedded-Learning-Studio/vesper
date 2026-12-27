#include "runtime/shell_session.hpp"

#include "compositor/scene/scene.hpp"
#include "protocol/wayland/panel_channel.hpp"
#include "protocol/wayland/server.hpp"
#include "protocol/wayland/shell.hpp"
#include "protocol/wayland/surface.hpp"
#include "runtime/guest_spawn.hpp"
#include "vesper-shell-v1-server-protocol.h"
#include "visor/base/geometry/rect.hpp"
#include "visor/bindings/events.hpp"
#include "visor/bindings/events/key_words.hpp"
#include "visor/bindings/events/pointer_words.hpp"
#include "visor/bindings/host.hpp"
#include "visor/ui/dirty_regions.hpp"
#include "wm/window_manager.hpp"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <variant>
#include <wayland-server-core.h>

namespace vesper::runtime {

void ShellSession::open(std::uint32_t program) noexcept {
    launch(program);
}

visor::base::RectI ShellSession::work_area() const noexcept {
    return work_;
}

namespace {

using visor::base::RectI;
using wm::WindowAction;

std::uint32_t flags_for(const wm::WindowInfo& info) noexcept {
    std::uint32_t flags = 0;
    if (info.focused) {
        flags |= VESPER_SHELL_V1_FLAGS_FOCUSED;
    }
    if (info.minimized) {
        flags |= VESPER_SHELL_V1_FLAGS_MINIMIZED;
    }
    if (info.maximized) {
        flags |= VESPER_SHELL_V1_FLAGS_MAXIMIZED;
    }
    if (info.fullscreen) {
        flags |= VESPER_SHELL_V1_FLAGS_FULLSCREEN;
    }
    return flags;
}

template <std::size_t N>
void copy_text(std::array<char, N>& dest, std::string_view text) noexcept {
    const auto length = std::min(text.size(), N - 1);
    std::ranges::copy(text.substr(0, length), dest.begin());
    dest[length] = '\0';
}

} // namespace

ShellSession::ShellSession(wayland::Server& server, wm::WindowManager& windows,
                           visor::ui::DirtyRegions& dirty, visor::host::HostTable host,
                           RectI output, Programs programs) noexcept
    : server_{server}, windows_{windows}, dirty_{dirty}, host_{host}, output_{output},
      work_{output}, programs_{programs} {}

ShellSession::~ShellSession() {
    server_.panel().authorize(nullptr, nullptr, {});
}

void ShellSession::replace() noexcept {
    switch_requested_ = true;
}

bool ShellSession::start(bool dock) noexcept {
    auto& next = shells_[dock ? 1 : 0];
    const char* path = dock ? programs_.dock : programs_.panel;
    if (!next.launch(server_, host_, path, {})) {
        return false;
    }
    // The new peer has not had a registry dispatch yet. Disconnect the
    // previous peer and its panel surface before granting the new role.
    shells_[dock ? 0 : 1].retire();
    server_.panel().authorize(next.client(), this, output_);
    dock_ = dock;
    return true;
}

bool ShellSession::activate(const GuestSpawn& program) const noexcept {
    if (program.client() == nullptr) {
        return false;
    }
    for (int i = 0; i < server_.shell_surface_count(); ++i) {
        const auto* shell = server_.shell_surface(i);
        if (shell != nullptr && shell->surface() != nullptr &&
            wl_resource_get_client(shell->surface()->resource()) == program.client() &&
            windows_.act(windows_.id_of(shell), WindowAction::Activate)) {
            return true;
        }
    }
    return false;
}

void ShellSession::launch(std::uint32_t program) noexcept {
    if (program >= apps_.size()) {
        return;
    }
    auto& app = apps_[program];
    const bool files = program == VESPER_SHELL_V1_PROGRAM_FILES;
    if (activate(app)) {
        return;
    }
    if (app.client() != nullptr || app.alive()) {
        server_.panel().notice("Application already starting");
        return;
    }
    if (windows_.window_count() == wm::WindowManager::kWindowCapacity) {
        server_.panel().notice("Close a window before starting another application");
        return;
    }
    const char* path = files ? programs_.files : programs_.terminal;
    if (!app.launch(server_, host_, path, {}, programs_.display)) {
        server_.panel().notice(files ? "Cannot start Files" : "Cannot start Terminal");
        return;
    }
    server_.panel().notice(files ? "Starting Files" : "Starting Terminal");
}

void ShellSession::action(std::uint32_t id, std::uint32_t operation) noexcept {
    static constexpr std::array actions{
        WindowAction::Activate,  WindowAction::Minimize,   WindowAction::Maximize,
        WindowAction::Restore,   WindowAction::Fullscreen, WindowAction::SnapLeft,
        WindowAction::SnapRight, WindowAction::Close,
    };
    if (operation < actions.size()) {
        static_cast<void>(windows_.act(id, actions[operation]));
    }
}

void ShellSession::panel_changed(RectI bounds, RectI work) noexcept {
    if (bounds != bounds_) {
        dirty_.push(bounds_);
        bounds_ = bounds;
        press_ = 0;
    }
    dirty_.push(bounds_);
    if (work != work_) {
        work_ = work;
        windows_.set_work_area(work);
    }
}

void ShellSession::publish() noexcept {
    auto& channel = server_.panel();
    bool changed = channel.needs_snapshot();
    bool fullscreen = false;
    std::size_t count = 0;
    while (const auto info = windows_.window_at(count)) {
        fullscreen |= info->focused && info->fullscreen;
        auto& entry = entries_[count++];
        const auto flags = flags_for(*info);
        if (info->id != entry.id || flags != entry.flags || info->title != entry.title.data() ||
            info->app_id != entry.app_id.data()) {
            entry.id = info->id;
            entry.flags = flags;
            copy_text(entry.title, info->title);
            copy_text(entry.app_id, info->app_id);
            changed = true;
        }
    }
    if (fullscreen != hidden_) {
        dirty_.push(bounds_);
        hidden_ = fullscreen;
        press_ = 0;
        channel.dismiss();
    }
    if (changed || count != count_) {
        count_ = count;
        channel.begin_snapshot();
        for (std::size_t i = 0; i < count_; ++i) {
            const auto& entry = entries_[i];
            channel.window(entry.id, entry.title.data(), entry.app_id.data(), entry.flags);
        }
        channel.end_snapshot();
    }
}

void ShellSession::sync() noexcept {
    for (const auto& app : apps_) {
        static_cast<void>(app.alive());
    }
    for (const auto& shell : shells_) {
        static_cast<void>(shell.alive());
    }
    if (switch_requested_) {
        switch_requested_ = false;
        if (!start(!dock_)) {
            server_.panel().notice("Cannot start the other panel");
        }
    }
    if (server_.panel().bound()) {
        publish();
    }
}

std::optional<compositor::Layer> ShellSession::image() const noexcept {
    const auto view = server_.panel().frame().view;
    if (hidden_ || bounds_.is_empty() || view.words == nullptr) {
        return std::nullopt;
    }
    return compositor::Layer{
        .bounds = bounds_,
        .content =
            compositor::ImageView{
                .words = view.words,
                .stride_words = view.stride_words,
                .has_alpha = view.has_alpha,
            },
    };
}

bool ShellSession::filter(const visor::host::Event& event) noexcept {
    if (const auto* key = std::get_if<visor::host::KeyUp>(&event);
        key != nullptr && key->code == KEY_ESC && escape_held_) {
        escape_held_ = false;
        return true;
    }
    if (hidden_ || bounds_.is_empty()) {
        return false;
    }
    auto& channel = server_.panel();
    if (const auto* key = std::get_if<visor::host::KeyDown>(&event);
        key != nullptr && key->code == KEY_ESC && (channel.menu_open() || escape_held_)) {
        escape_held_ = true;
        channel.dismiss();
        return true;
    }
    if (const auto* down = std::get_if<visor::host::PointerDown>(&event)) {
        if (press_ != 0) {
            return true;
        }
        dismissing_ = !bounds_.contains(down->pos);
        if (dismissing_) {
            if (!channel.menu_open()) {
                return false;
            }
            channel.dismiss();
        }
        press_ = down->button;
        return true;
    }
    if (const auto* up = std::get_if<visor::host::PointerUp>(&event)) {
        if (press_ == 0 || up->button != press_) {
            return press_ != 0;
        }
        press_ = 0;
        if (dismissing_) {
            return true;
        }
#ifdef VESPER_VISOR_AUX_INPUT
        constexpr auto secondary = visor::host::kPointerSecondary;
#else
        constexpr auto secondary = 2U; // The original Wayland host numbered right before middle.
#endif
        if (bounds_.contains(up->pos) && (up->button == 1 || up->button == secondary)) {
            server_.panel().click({up->pos.x - bounds_.pos.x, up->pos.y - bounds_.pos.y},
                                  up->button == 1 ? 1U : 3U);
        }
        return true;
    }
    if (const auto* move = std::get_if<visor::host::PointerMove>(&event)) {
        return press_ != 0 || bounds_.contains(move->pos);
    }
    if (const auto* wheel = std::get_if<visor::host::PointerWheel>(&event)) {
        return press_ != 0 || bounds_.contains(wheel->pos);
    }
    return false;
}

} // namespace vesper::runtime
