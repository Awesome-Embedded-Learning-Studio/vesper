#include "panel.hpp"

#include "vesper-shell-v1-client-protocol.h"

#include "fonts/han16.hpp"
#include "fonts/title_font.hpp"
#include "icons/desktop_icons.hpp"
#include "ui/paint_pixels.hpp"
#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#if __has_include("visor/base/text/utf8.hpp")
#    include "visor/base/text/utf8.hpp"
#else
#    include "visor/ui/widgets/base/text/utf8.hpp"
#endif
#include "visor/canvas/color.hpp"
#include "visor/canvas/pixel_traits.hpp"
#include "visor/draw/mono_font.hpp"
#include "visor/ui/canvas_painter.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/text.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vesper::panel {
namespace {

using visor::base::PointI;
using visor::base::RectI;
using visor::canvas::Ink;
using visor::ui::Painter;
using Kind = Command::Kind;

constexpr Ink kGround = Ink::from_rgb(0x29251f);
constexpr Ink kTile = Ink::from_rgb(0x3f3930);
constexpr Ink kPaper = Ink::from_rgb(0xf7efdc);
constexpr Ink kMuted = Ink::from_rgb(0xb8ab94);
constexpr Ink kAmber = Ink::from_rgb(0xf2b653);
constexpr Ink kRim = Ink::from_rgb(0x6b5c49);
constexpr int kPagingWidth = 56;
constexpr int kButtonGap = 6;
constexpr auto kFont = [] {
    auto font = fonts::title::kTitleFont;
    font.fallback = &fonts::kHan16;
    return font;
}();

// Paint directly into the released shm buffer. The canvas's only transparent
// pixels are the cleared margins around the dock's rounded corners.
struct Canvas {
    using Traits = visor::canvas::Xrgb8888Traits;
    using Pixel = Traits::Pixel;
    static constexpr int kWidth = 16384;
    static constexpr int kHeight = 64;
    std::span<Pixel> pixels;
    int stride;

    [[nodiscard]] std::size_t offset(PointI at) const noexcept {
        if (at.x < 0 || at.x >= stride || at.y < 0 || at.y >= kHeight) {
            return pixels.size();
        }
        return (static_cast<std::size_t>(at.y) * stride) + at.x;
    }

    [[nodiscard]] Pixel get(PointI at) const noexcept {
        const auto index = offset(at);
        return index < pixels.size() ? pixels[index] : Pixel{};
    }

    [[nodiscard]] bool set(PointI at, Pixel pixel) const noexcept {
        const auto index = offset(at);
        if (index >= pixels.size()) {
            return false;
        }
        pixels[index] = pixel;
        return true;
    }
};

enum class Icon : std::uint8_t { None, Apps, Window, Terminal, Files, Tray, Bell };

struct Item {
    std::string_view label;
    Command command;
    Icon icon = Icon::None;
    bool active = false;
    bool minimized = false;
};

RectI box(int x, int y, int width, int height) noexcept {
    return {.pos = {x, y}, .size = {.w = width, .h = height}};
}

void tile(const Painter& painter, RectI area, Ink ink, std::uint8_t radius) noexcept {
    painter.fill_rounded(
        area, ink,
        {.top_left = radius, .top_right = radius, .bottom_right = radius, .bottom_left = radius});
}

void text(const Painter& painter, RectI area, std::string_view label, Ink ink) noexcept {
    if (area.is_empty()) {
        return;
    }
    const int width = visor::draw::measure_text(kFont, label, 1).w;
    const int x = area.pos.x + std::max(0, (area.size.w - width) / 2);
    const int y = area.pos.y + ((area.size.h - static_cast<int>(kFont.line_height)) / 2);
    visor::ui::draw_text_clipped(painter, area, {x, y}, kFont, label, ink, 1);
}

void icon(const Painter& painter, Icon art, int x, int y, Ink ink) noexcept {
    const PointI origin{x - 12, y - 12};
    switch (art) {
        case Icon::Apps:
            for (const int dx : {-8, 1}) {
                for (const int dy : {-8, 1}) {
                    tile(painter, box(x + dx, y + dy, 7, 7), ink, 2);
                }
            }
            break;
        case Icon::Files:
            tile(painter, box(x - 10, y - 8, 9, 7), ink, 2);
            tile(painter, box(x - 10, y - 5, 20, 13), ink, 2);
            painter.fill(box(x - 8, y - 2, 16, 1), kGround);
            break;
        case Icon::Window:
            desktop::paint_mask(painter, origin, examples::kWindowFrameArt, ink);
            desktop::paint_mask(painter, origin, examples::kWindowContentArt, kPaper);
            break;
        case Icon::Terminal:
            desktop::paint_mask(painter, origin, examples::kTermBodyArt, kPaper);
            desktop::paint_mask(painter, origin, examples::kTermGoldArt, ink);
            break;
        case Icon::Tray:
            painter.fill(box(x - 9, y + 6, 18, 2), ink);
            painter.fill(box(x - 9, y + 1, 2, 5), ink);
            painter.fill(box(x + 7, y + 1, 2, 5), ink);
            painter.fill(box(x - 1, y - 8, 2, 9), ink);
            for (int i = 0; i < 5; ++i) {
                painter.fill(box(x - 5 + i, y - 3 + i, 2, 2), ink);
                painter.fill(box(x + 3 - i, y - 3 + i, 2, 2), ink);
            }
            break;
        case Icon::Bell:
            tile(painter, box(x - 2, y - 9, 4, 3), ink, 1);
            tile(painter, box(x - 6, y - 7, 12, 12), ink, 6);
            painter.fill(box(x - 6, y - 1, 12, 6), ink);
            painter.fill(box(x - 8, y + 4, 16, 2), ink);
            tile(painter, box(x - 2, y + 7, 4, 2), ink, 1);
            break;
        case Icon::None:
            break;
    }
}

void button(const Painter& painter, RectI area, const Item& item, bool stacked) noexcept {
    const auto [x, y] = area.pos;
    const auto [w, h] = area.size;
    const bool apps = item.icon == Icon::Apps;
    tile(painter, area, apps ? kAmber : kTile, stacked ? 10 : 6);
    if (item.active) {
        tile(painter, box(x + 10, y + h - 3, w - 20, 3), kAmber, 1);
    } else if (item.minimized) {
        painter.fill(box(x + (w / 2) - 5, y + h - 3, 10, 1), kMuted);
    }
    const Ink foreground = apps ? kGround : kPaper;
    const Ink highlight = apps ? kGround : kAmber;
    const Ink label = item.minimized ? kMuted : foreground;
    const Ink accent = item.minimized ? kMuted : highlight;
    if (item.icon == Icon::None) {
        text(painter, area, item.label, label);
    } else if (stacked) {
        icon(painter, item.icon, x + (w / 2), y + 16, accent);
        text(painter, box(x + 4, y + 28, w - 8, 19), item.label, label);
    } else if (w < 60) {
        icon(painter, item.icon, x + (w / 2), y + (h / 2), accent);
    } else {
        icon(painter, item.icon, x + 18, y + (h / 2), accent);
        text(painter, box(x + 32, y, w - 40, h), item.label, label);
    }
}

Item task(const Window& window) {
    const bool minimized = (window.flags & VESPER_SHELL_V1_FLAGS_MINIMIZED) != 0;
    const bool active = !minimized && (window.flags & VESPER_SHELL_V1_FLAGS_FOCUSED) != 0;
    const auto action = active ? VESPER_SHELL_V1_ACTION_MINIMIZE : VESPER_SHELL_V1_ACTION_ACTIVATE;
    std::string_view title = window.title.empty() ? window.app_id : window.title;
    if (title.empty()) {
        title = "Untitled";
    }
    Icon art = Icon::Window;
    if (title == "Terminal" || window.app_id.ends_with("terminal")) {
        art = Icon::Terminal;
    } else if (title == "Files" || window.app_id.ends_with("files")) {
        art = Icon::Files;
    }
    return {
        .label = title,
        .command = {.kind = Kind::Act, .value = action, .window = window.id},
        .icon = art,
        .active = active,
        .minimized = minimized,
    };
}

// The surface is only one line high. Split long notices at glyph boundaries
// so the history arrows can reach the entire message, not just its prefix.
void notice_pages(std::vector<Item>& items, std::string_view message, int width) {
    std::size_t start = 0;
    std::size_t cursor = 0;
    int used = 0;
    while (cursor < message.size()) {
        const auto before = cursor;
        const auto code = visor::base::text::decode_utf8_next(message, cursor);
        if (!code) {
            break;
        }
        const auto* glyph = kFont.resolve(*code, nullptr);
        const int advance = glyph != nullptr ? static_cast<int>(glyph->advance) : 0;
        if (*code == '\n' || used + advance > width) {
            if (before > start) {
                items.push_back({.label = message.substr(start, before - start), .command = {}});
            }
            start = *code == '\n' ? cursor : before;
            used = 0;
        }
        used += advance;
    }
    if (start < message.size()) {
        items.push_back({.label = message.substr(start), .command = {}});
    }
}

} // namespace

Panel::Panel(Style style) noexcept : style_{style} {}

int Panel::height() const noexcept {
    return style_ == Style::Dock ? 64 : 44;
}

bool Panel::menu_open() const noexcept {
    return page_ != Page::Tasks;
}

void Panel::dismiss() noexcept {
    page_ = Page::Tasks;
    offset_ = 0;
}

int Panel::width(int output_width) const noexcept {
    return std::clamp(output_width, 0, style_ == Style::Dock ? 608 : Canvas::kWidth);
}

bool Panel::publish(std::vector<Window>& pending) {
    // Raising a window must not move its task button under the pointer.
    std::ranges::sort(pending, {}, &Window::id);
    if (pending == windows_) {
        return false;
    }
    windows_.swap(pending);
    if (page_ == Page::Actions && !std::ranges::contains(windows_, selected_, &Window::id)) {
        dismiss();
    }
    return true;
}

void Panel::notice(std::string_view message, std::string_view clock) {
    constexpr std::size_t history_limit = 32;
    notices_.push_front(std::string{clock}.append("  ").append(message));
    if (notices_.size() > history_limit) {
        notices_.pop_back();
    }
    if (page_ == Page::Notices) {
        offset_ = 0;
    } else {
        unread_ = std::min(unread_ + 1, notices_.size());
    }
}

void Panel::draw(std::span<std::uint32_t> pixels, int width, std::string_view clock) {
    const bool dock = style_ == Style::Dock;
    const int h = height();
    const RectI bounds = box(0, 0, width, h);
    Canvas canvas{.pixels = pixels, .stride = width};
    const visor::ui::CanvasPainter<Canvas> painter{canvas, bounds};
    if (dock) {
        std::ranges::fill(pixels, 0U);
        tile(painter, bounds, kRim, 15);
        tile(painter, box(1, 1, width - 2, h - 2), kGround, 14);
    } else {
        painter.fill(bounds, kGround);
        painter.fill(box(0, 0, width, 1), kRim);
    }

    targets_.clear();
    const auto add = [&](int x, int w, const Item& item) {
        const RectI area = box(x, 6, w, h - 12);
        button(painter, area, item, dock);
        if (item.command.kind != Kind::None) {
            targets_.push_back({.bounds = area, .command = item.command});
        }
    };
    const bool compact = width < 400;
    const int start = compact ? 54 : 96;
    int end = width - 8;
    const bool home = page_ == Page::Tasks;
    add(8, start - 16,
        home ? Item{.label = "Apps", .command = {.kind = Kind::Apps}, .icon = Icon::Apps}
             : Item{.label = "Back", .command = {.kind = Kind::Back}});
    std::vector<Item> items;
    int minimum = 90;
    int preferred = 112;
    if (home || page_ == Page::Minimized) {
        std::size_t minimized = 0;
        for (const auto& window : windows_) {
            const Item item = task(window);
            if (item.minimized) {
                ++minimized;
            }
            if (home || item.minimized) {
                items.push_back(item);
            }
        }
        minimum = dock ? 70 : 100;
        preferred = dock ? 88 : 160;
        if (home) {
            const int step = compact ? 44 : 58;
            end = width - (compact ? 96 : 182);
            const auto counter = [&](int x, Icon art, Kind kind, std::size_t count) {
                const RectI area = box(x, 6, step - 4, h - 12);
                targets_.push_back({.bounds = area, .command = {.kind = kind}});
                icon(painter, art, x + 13, h / 2, count > 0 ? kAmber : kMuted);
                text(painter, box(x + 24, 6, step - 28, h - 12), std::to_string(count), kPaper);
            };
            painter.fill(box(end, 12, 1, h - 24), kRim);
            counter(end + 6, Icon::Tray, Kind::Tray, minimized);
            counter(end + 6 + step, Icon::Bell, Kind::History, unread_);
            if (!compact) {
                text(painter, box(width - 58, 0, 50, h), clock, kPaper);
            }
        }
    }
    if (page_ == Page::Applications || (home && items.empty())) {
        items = {
            {
                .label = "Files",
                .command = {.kind = Kind::Launch, .value = VESPER_SHELL_V1_PROGRAM_FILES},
                .icon = Icon::Files,
            },
            {
                .label = "Terminal",
                .command = {.kind = Kind::Launch, .value = VESPER_SHELL_V1_PROGRAM_TERMINAL},
                .icon = Icon::Terminal,
            },
        };
        if (!home) {
            items.push_back(
                {.label = dock ? "Use taskbar" : "Use dock", .command = {.kind = Kind::Replace}});
        }
    } else if (page_ == Page::Actions) {
        const auto action = [&](std::string_view name, vesper_shell_v1_action code) {
            items.push_back({
                .label = name,
                .command = {.kind = Kind::Act, .value = code, .window = selected_},
            });
        };
        action("Activate", VESPER_SHELL_V1_ACTION_ACTIVATE);
        action("Minimize", VESPER_SHELL_V1_ACTION_MINIMIZE);
        action("Maximize", VESPER_SHELL_V1_ACTION_MAXIMIZE);
        action("Restore", VESPER_SHELL_V1_ACTION_RESTORE);
        action("Fullscreen", VESPER_SHELL_V1_ACTION_FULLSCREEN);
        action("Tile left", VESPER_SHELL_V1_ACTION_SNAP_LEFT);
        action("Tile right", VESPER_SHELL_V1_ACTION_SNAP_RIGHT);
        action("Close", VESPER_SHELL_V1_ACTION_CLOSE);
    } else if (page_ == Page::Notices) {
        for (const auto& notice : notices_) {
            notice_pages(items, notice, end - start - kPagingWidth - kButtonGap);
        }
        minimum = preferred = end - start;
    }
    if (items.empty()) {
        const auto* message = page_ == Page::Notices ? "No notifications" : "No minimized windows";
        text(painter, box(start, 0, end - start, h), message, kMuted);
        return;
    }

    const int count = static_cast<int>(items.size());
    int available = end - start;
    const bool paged = count > 1 && count > available / minimum;
    if (paged) {
        available -= kPagingWidth;
    }
    const int capacity = std::clamp(available / minimum, 1, count);
    const auto pages = static_cast<std::size_t>((count + capacity - 1) / capacity);
    offset_ = std::min(offset_, pages - 1);
    const int step = std::min(preferred, available / capacity);
    const std::size_t first = offset_ * static_cast<std::size_t>(capacity);
    const auto visible = std::min(static_cast<std::size_t>(capacity), items.size() - first);
    for (std::size_t i = 0; i < visible; ++i) {
        add(start + (static_cast<int>(i) * step), step - kButtonGap, items[first + i]);
    }
    if (paged) {
        if (offset_ > 0) {
            add(end - kPagingWidth, 24, {.label = "<", .command = {.kind = Kind::Previous}});
        }
        if (offset_ + 1 < pages) {
            add(end - 28, 24, {.label = ">", .command = {.kind = Kind::Next}});
        }
    } else if (home && unread_ > 0 && available - (count * step) >= 120) {
        const int x = start + (count * step);
        const RectI preview = box(x, 6, end - x - 6, h - 12);
        text(painter, preview, notices_.front(), kAmber);
        targets_.push_back({.bounds = preview, .command = {.kind = Kind::History}});
    }
}

Command Panel::click(PointI at, std::uint32_t button) {
    const auto hit = std::ranges::find_if(
        targets_, [&](const Target& target) { return target.bounds.contains(at); });
    if (hit == targets_.end()) {
        return {};
    }
    const Command command = hit->command;
    if (button == 3 && command.kind == Kind::Act && page_ != Page::Actions &&
        std::ranges::contains(windows_, command.window, &Window::id)) {
        selected_ = command.window;
        page_ = Page::Actions;
        offset_ = 0;
        return {};
    }
    if (button != 1) {
        return {};
    }
    if (page_ == Page::Tasks && command.kind == Kind::Act) {
        return command; // Keep the clicked task on the current page.
    }
    switch (command.kind) {
        case Kind::Previous:
            if (offset_ > 0) {
                --offset_;
            }
            return {};
        case Kind::Next:
            ++offset_;
            return {};
        case Kind::Tray:
            page_ = Page::Minimized;
            break;
        case Kind::History:
            unread_ = 0;
            page_ = Page::Notices;
            break;
        case Kind::Apps:
            page_ = Page::Applications;
            break;
        default:
            dismiss();
            return command;
    }
    offset_ = 0;
    return {};
}

} // namespace vesper::panel
