#pragma once

#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vesper::panel {

enum class Style : std::uint8_t { Taskbar, Dock };

struct Window {
    std::uint32_t id;
    std::string title;
    std::string app_id;
    std::uint32_t flags;
    bool operator==(const Window&) const = default;
};

struct Command {
    enum class Kind : std::uint8_t {
        None,
        Apps,
        Back,
        Tray,
        History,
        Previous,
        Next,
        Launch,
        Act,
        Replace,
    };
    Kind kind = Kind::None;
    std::uint32_t value = 0;
    std::uint32_t window = 0;
    bool operator==(const Command&) const = default;
};

class Panel {
  public:
    explicit Panel(Style style) noexcept;
    [[nodiscard]] int height() const noexcept;
    [[nodiscard]] int width(int output_width) const noexcept;
    [[nodiscard]] bool menu_open() const noexcept;
    void dismiss() noexcept;

    // Publish complete snapshots only. The client reuses the old vector for
    // the next reset/window/done batch.
    bool publish(std::vector<Window>& pending);
    void notice(std::string_view message, std::string_view clock);
    void draw(std::span<std::uint32_t> pixels, int width, std::string_view clock);
    [[nodiscard]] Command click(visor::base::PointI at, std::uint32_t button);

  private:
    enum class Page : std::uint8_t { Tasks, Applications, Minimized, Notices, Actions };
    struct Target {
        visor::base::RectI bounds;
        Command command;
    };

    Style style_;
    Page page_ = Page::Tasks;
    std::size_t offset_ = 0;
    std::uint32_t selected_ = 0;
    std::vector<Window> windows_;
    std::deque<std::string> notices_;
    std::size_t unread_ = 0;
    // Hit test exactly the frame last submitted, even if a newer window
    // snapshot is waiting for a free wl_buffer.
    std::vector<Target> targets_;
};

int run(Style style);

} // namespace vesper::panel
