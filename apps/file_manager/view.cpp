#include "file_manager/view.hpp"

#include "file_manager/browser.hpp"
#include "fonts/han16.hpp"
#include "fonts/term_font.hpp"
#include "input/keymap.hpp"
#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#if __has_include("visor/base/text/utf8.hpp")
#    include "visor/base/text/utf8.hpp"
#else
#    include "visor/ui/widgets/base/text/utf8.hpp"
#endif
#include "visor/bindings/events/key_words.hpp"
#include "visor/bindings/events/modifiers.hpp"
#include "visor/canvas/color.hpp"
#include "visor/draw/mono_font.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/text.hpp"
#include "visor/ui/theme.hpp"
#include "visor/ui/widgets/textbox/textbox.hpp"
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
#    include "visor/ui/widgets/context_menu/context_menu.hpp"
#    include <array>
#endif

#include <linux/input-event-codes.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace vesper::files {
namespace {

using visor::base::PointI;
using visor::base::RectI;
using visor::canvas::Ink;
using visor::ui::Painter;

constexpr auto kPaper = Ink::from_rgb(0xfffbf1);
constexpr auto kInk = Ink::from_rgb(0x2b2620);
constexpr auto kMuted = Ink::from_rgb(0x726752);
constexpr auto kGold = Ink::from_rgb(0xc98a2d);
constexpr auto kSand = Ink::from_rgb(0xf2ecdc);
constexpr auto kLine = Ink::from_rgb(0xd8ceb9);
constexpr auto kFocus = Ink::from_rgb(0xf9dfa6);
constexpr auto kError = Ink::from_rgb(0x9d392b);
constexpr auto kGreen = Ink::from_rgb(0x28695a);
constexpr visor::ui::CornerRadius kRadius{
    .top_left = 5,
    .top_right = 5,
    .bottom_right = 5,
    .bottom_left = 5,
};
constexpr int kTop = 74;
constexpr int kFooter = 36;
constexpr auto kFont = [] {
    auto font = fonts::term_font::kTermFont;
    font.fallback = &fonts::kHan16;
    return font;
}();

constexpr RectI box(int x, int y, int w, int h) {
    return {.pos = {x, y}, .size = {.w = w, .h = h}};
}

constexpr auto kUp = box(10, 10, 46, 30);
constexpr auto kRefresh = box(62, 10, 68, 30);

std::uint64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Newlines in a filename must not fabricate another row. A missing glyph
// stays visible instead of silently disappearing from the displayed name.
std::string label(std::string_view value) {
    std::string result;
    for (std::size_t pos = 0; pos < value.size();) {
        const auto begin = pos;
        const auto code = visor::base::text::decode_utf8_next(value, pos);
        if (code && kFont.resolve(*code, nullptr) != nullptr) {
            result += value.substr(begin, pos - begin);
        } else {
            result += '?';
        }
    }
    return result;
}

void text(const Painter& painter, RectI area, std::string_view value, Ink color = kInk,
          bool tail = false) {
    const int width = tail ? visor::draw::measure_text(kFont, value, 1).w : 0;
    const int baseline = area.pos.y + ((area.size.h - 14) / 2);
    if (width > area.size.w) {
        visor::ui::draw_text_clipped(painter, area, {area.pos.x, baseline}, kFont, "...", kMuted,
                                     1);
        area.pos.x += 21;
        area.size.w -= 21;
    }
    const PointI at{area.pos.x + std::min(0, area.size.w - width), baseline};
    visor::ui::draw_text_clipped(painter, area, at, kFont, value, color, 1);
}

void icon(const Painter& painter, PointI at, Kind kind) {
    const int x = at.x;
    const int y = at.y;
    if (kind == Kind::Folder) {
        painter.fill(box(x, y, 7, 3), kGold);
        painter.fill(box(x, y + 2, 16, 11), kGold);
        painter.fill(box(x + 1, y + 4, 14, 8), Ink::from_rgb(0xf2c36b));
    } else if (kind == Kind::Program) {
        painter.fill(box(x, y, 16, 13), kGreen);
        for (int i = 0; i < 5; ++i) {
            painter.fill(box(x + 6 + i, y + 2 + i, 1, 9 - (2 * i)), kPaper);
        }
    } else {
        painter.fill(box(x + 2, y, 11, 14), kind == Kind::Unavailable ? kError : kMuted);
        painter.fill(box(x + 3, y + 1, 9, 12), kPaper);
        painter.fill(box(x + 5, y + 5, 5, 1), kMuted);
        painter.fill(box(x + 5, y + 8, 5, 1), kMuted);
    }
}

std::string detail(const Entry& entry) {
    switch (entry.kind) {
        case Kind::Folder:
            return "Folder";
        case Kind::Program:
            return "Program";
        case Kind::File:
            return entry.size < 1024 ? std::format("{} B", entry.size)
                                     : std::format("{} KiB", entry.size / 1024);
        case Kind::Special:
            return "Device / IPC";
        case Kind::Unavailable:
            return "Unavailable";
    }
    return {};
}

} // namespace

const visor::ui::Theme& theme() noexcept {
    static constexpr visor::ui::Theme palette{
        .background = kPaper,
        .foreground = kInk,
        .muted = kMuted,
        .accent = kFocus,
        .on_accent = kInk,
        .border = kLine,
        .disabled = kMuted,
    };
    return palette;
}

#if !__has_include("visor/ui/widgets/list_view/list_view.hpp")
int ListView::selected() const noexcept {
    return selected_;
}

int ListView::scroll_offset() const noexcept {
    return offset_;
}

void ListView::set_bounds(RectI bounds) {
    area_ = bounds;
    set_scroll_offset(offset_);
    select(selected_);
}

void ListView::set_rows(std::span<const ViewRow> rows) {
    rows_ = rows;
    selected_ = -1;
    offset_ = 0;
}

void ListView::set_scroll_offset(int offset) {
    offset_ = std::clamp(offset, 0,
                         std::max(0, (static_cast<int>(rows_.size()) * kRowHeight) - area_.size.h));
}

void ListView::select(int index) {
    selected_ = index;
    if (index >= 0) {
        const int y = index * kRowHeight;
        set_scroll_offset(std::clamp(offset_, y + kRowHeight - area_.size.h, y));
    }
}

int ListView::row_at(PointI point) const {
    if (!area_.contains(point) ||
        (point.x >= area_.pos.x + area_.size.w - 8 && !thumb_bounds().is_empty())) {
        return -1;
    }
    const int row = (point.y - area_.pos.y + offset_) / kRowHeight;
    return std::cmp_less(row, rows_.size()) ? row : -1;
}

RectI ListView::thumb_bounds() const noexcept {
    const int count = static_cast<int>(rows_.size());
    const int visible = area_.size.h / kRowHeight;
    if (count <= visible) {
        return {};
    }
    const int height = std::max(8, area_.size.h * visible / count);
    const int first = offset_ / kRowHeight;
    const int y =
        static_cast<int>(std::int64_t{first} * (area_.size.h - height) / (count - visible));
    return box(area_.pos.x + area_.size.w - 8, area_.pos.y + y, 8, height);
}

void ListView::draw(const Painter& painter) const {
    const int count = static_cast<int>(rows_.size());
    const int visible = area_.size.h / kRowHeight;
    const int first = offset_ / kRowHeight;
    for (int i = first; i < std::min(count, first + visible); ++i) {
        const auto row = box(area_.pos.x, area_.pos.y + ((i - first) * kRowHeight),
                             area_.size.w - (count > visible ? 8 : 0), kRowHeight);
        if (i == selected_) {
            painter.fill(row, kFocus);
        }
        text(painter, row, rows_[i].text);
    }
    if (count > visible) {
        painter.fill(thumb_bounds(), kMuted);
    }
}
#endif

#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
void View::Overlay::on_draw(const Painter& /*painter*/) const noexcept {}
#endif

View::View()
    : places_{places()},
#if __has_include("visor/ui/widgets/list_view/list_view.hpp")
      list_{{}, kFont, kRowHeight},
#endif
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
      menu_{popup_, kFont},
#endif
      editor_{{}, kFont} {
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
    static_cast<void>(overlay_.add_child(&popup_));
    menu_.set_on_activate(
        [](visor::ui::ContextMenu&, std::size_t index, void* context) {
            auto& self = *static_cast<View*>(context);
            if (index == 0) {
                self.navigate(self.browser_.reveal(self.list_.selected()));
            } else if (index == 1) {
                self.activate();
            } else {
                self.reload();
            }
        },
        this);
#endif
    resize(size_);
    navigate(browser_.visit(initial_directory()));
}

int View::side() const noexcept {
    return size_.w >= 510 ? 138 : 0;
}

int View::page() const noexcept {
    return std::max(1, (size_.h - kTop - kFooter) / kRowHeight);
}

RectI View::address() const noexcept {
    return box(138, 10, size_.w - 234, 30);
}

void View::resize(visor::base::SizeI size) {
    size_ = size;
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
    overlay_.set_bounds({.size = size});
    popup_.set_bounds({.size = size});
    menu_.relayout(1);
#endif
    editor_.set_bounds(address());
    list_.set_bounds(box(side() + 6, kTop, size_.w - side() - 12, page() * kRowHeight));
    first_place_ = std::min(first_place_, std::max(0, static_cast<int>(places_.size()) - page()));
    cancel_press();
}

void View::navigate(Browser::Result result) {
    cancel_press();
    if (!result) {
        notice_ = {.text = "Cannot open: " + result.error().message(), .error = true};
        return;
    }
    editor_.set_focused(false);
    list_.set_rows({});
    rows_.clear();
    labels_.clear();
    labels_.reserve(browser_.entries().size());
    for (const auto& entry : browser_.entries()) {
        labels_.push_back("    " + label(entry.name));
        rows_.push_back({.text = labels_.back()});
    }
    list_.set_rows(rows_);
    list_.set_scroll_offset(0);
    select(*result);
}

void View::select(int row) {
    list_.select(row);
    const auto* item = browser_.at(row);
    notice_ = {};
    if (item == nullptr) {
        notice_.text = "Double-click or Enter to open  |  Ctrl+L for a path";
    } else {
        notice_.text = item->kind == Kind::Program ? "Enter to run: " : "";
        notice_.text += label(item->name);
    }
}

void View::reload() {
    places_ = places();
    first_place_ = 0;
    navigate(browser_.refresh(list_.selected()));
}

void View::activate() {
    const auto* item = browser_.at(list_.selected());
    if (item == nullptr) {
        return;
    }
    const auto path = browser_.directory() / item->name;
    if (item->kind == Kind::Folder || item->kind == Kind::Unavailable) {
        navigate(browser_.visit(path));
    } else if (item->kind == Kind::Program) {
        auto child = programs_.start(path);
        if (!child) {
            notice_ = {.text = "Cannot start: " + child.error(), .error = true};
            return;
        }
        pending_.reset();
        starting_until_ = now_ms() + 800;
        notice_ = {.text = "Starting " + label(item->name) + "..."};
    } else {
        notice_ = {
            .text = item->kind == Kind::File ? "Not executable: check file permissions"
                                             : "Only regular executable files can run",
            .error = true,
        };
    }
}

bool View::busy() const noexcept {
    return !programs_.empty() || pending_.has_value();
}

bool View::tick() {
    if (auto result = programs_.poll()) {
        pending_ = std::move(result);
    }
    if (!pending_ || (!pending_->error && now_ms() < starting_until_)) {
        return false;
    }
    notice_ = std::move(*pending_);
    pending_.reset();
    return true;
}

void View::edit_path() {
    editor_.set_text({});
    editor_.set_focused(true);
    overflow_ = false;
    notice_ = {.text = "Enter a path to open or locate  |  Esc to cancel"};
}

void View::key(std::uint32_t code, visor::host::Modifiers modifiers) {
    cancel_press();
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
    if (menu_.is_open()) {
        menu_.on_key_down(code, modifiers);
        return;
    }
#endif
    const auto* selected = browser_.at(list_.selected());
    if (modifiers.ctrl && code == KEY_L) {
        edit_path();
    } else if (editor_.focused()) {
        if (code == KEY_ESC) {
            editor_.set_focused(false);
            select(list_.selected());
        } else if (code == visor::host::kKeyEnter) {
            if (!overflow_) {
                navigate(browser_.visit(editor_.text()));
            }
        } else {
            const auto typed =
                code == KEY_SPACE
                    ? visor::host::kCharSpace
                    : input::text_code_for(static_cast<std::uint16_t>(code), modifiers.shift);
            if (typed >= 32 && typed <= 126 &&
                editor_.text().size() == visor::ui::kTextBoxCapacity) {
                overflow_ = true;
                notice_ = {
                    .text = "Path too long. Backspace to edit or Esc to cancel",
                    .error = true,
                };
            } else {
                editor_.on_key_down(typed, modifiers);
                if (code == KEY_BACKSPACE) {
                    overflow_ = false;
                    notice_ = {};
                }
            }
        }
    } else if (code == KEY_BACKSPACE || code == visor::host::kKeyLeft ||
               (modifiers.alt && code == visor::host::kKeyUp)) {
        navigate(browser_.parent());
    } else if (code == KEY_F5) {
        reload();
    } else if (code == visor::host::kKeyEnter || code == KEY_KPENTER ||
               (code == visor::host::kKeyRight && selected != nullptr &&
                selected->kind == Kind::Folder)) {
        activate();
    } else if (modifiers.ctrl && code == KEY_O) {
        navigate(browser_.reveal(list_.selected()));
    } else if (!rows_.empty()) {
        const int last = static_cast<int>(rows_.size()) - 1;
        const int row = list_.selected();
        if (code == visor::host::kKeyDown || code == visor::host::kKeyUp) {
            const int first = list_.scroll_offset() / kRowHeight;
            const int next = row + (code == visor::host::kKeyDown ? 1 : -1);
            select(row < 0 ? first : std::clamp(next, 0, last));
        } else if (code == KEY_HOME || code == KEY_END) {
            select(code == KEY_HOME ? 0 : last);
        } else if (code == KEY_PAGEUP || code == KEY_PAGEDOWN) {
            select(std::clamp(row + (code == KEY_PAGEUP ? -page() : page()), 0, last));
        }
    }
}

void View::blur() noexcept {
    cancel_press();
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
    static_cast<void>(popup_.close());
#endif
}

void View::cancel_press() noexcept {
    previous_ = -1;
    grab_ = -1;
    press_.reset();
}

void View::scroll_to(int first) {
    list_.set_scroll_offset(first * kRowHeight);
    const int top = list_.scroll_offset() / kRowHeight;
    const int row = list_.selected();
    // Never leave an off-screen program armed for Enter.
    if (row >= 0 && (row < top || row >= top + page())) {
        select(-1);
    }
}

bool View::drag(PointI point) {
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
    if (menu_.is_open()) {
        const int old = menu_.highlighted();
        menu_.on_pointer_move(point);
        return menu_.highlighted() != old;
    }
#endif
    if (grab_ < 0) {
        return false;
    }
    const auto thumb = list_.thumb_bounds();
    const int travel = (page() * kRowHeight) - thumb.size.h;
    const int y = std::clamp(point.y - kTop - grab_, 0, travel);
    if (travel <= 0 || y == thumb.pos.y - kTop) {
        return false;
    }
    const int range = static_cast<int>(rows_.size()) - page();
    scroll_to(static_cast<int>(((std::int64_t{y} * range) + (travel / 2)) / travel));
    return true;
}

void View::wheel(PointI point, int steps) {
    cancel_press();
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
    if (menu_.is_open()) {
        return;
    }
#endif
    steps = std::clamp(steps, -page(), page());
    if (point.x < side()) {
        first_place_ = std::clamp(first_place_ + steps, 0,
                                  std::max(0, static_cast<int>(places_.size()) - page()));
    } else {
        scroll_to((list_.scroll_offset() / kRowHeight) + steps);
    }
}

void View::button(PointI point, bool primary, bool pressed, std::uint32_t time) {
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
    if (menu_.is_open()) {
        if (pressed && (!primary || !menu_.bounds().contains(point))) {
            static_cast<void>(popup_.close());
        } else if (primary && pressed) {
            menu_.on_pointer_down(point, {});
        } else if (primary) {
            menu_.on_pointer_up(point);
        }
        return;
    }
#endif
    if (grab_ >= 0 && !pressed) {
        drag(point);
        cancel_press();
        return;
    }
    const int row = list_.row_at(point);
    if (pressed) {
        editor_.set_focused(false);
        const auto thumb = list_.thumb_bounds();
        if (primary && !thumb.is_empty() &&
            box(thumb.pos.x, kTop, thumb.size.w, page() * kRowHeight).contains(point)) {
            cancel_press();
            if (thumb.contains(point)) {
                grab_ = point.y - thumb.pos.y;
            } else {
                wheel(point, point.y < thumb.pos.y ? -page() : page());
            }
            return;
        }
        if (row != -1) {
            select(row);
        }
        if (!primary) {
            cancel_press();
            if (row != -1) {
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
                using Item = visor::ui::ContextMenu::Item;
                // The menu borrows the captions. Default to locating the file,
                // never to running an executable when the user presses Enter.
                static constexpr std::array items{
                    Item{.label = "Open location"},
                    Item{.label = "Open / Run"},
                    Item{.label = "Refresh"},
                };
                static_cast<void>(menu_.open(point, items));
#else
                navigate(browser_.reveal(row));
#endif
            }
        } else {
            press_ = point;
        }
        return;
    }
    if (!primary || !press_) {
        return;
    }
    const auto close = [&](PointI other) {
        return std::abs(point.x - other.x) <= 5 && std::abs(point.y - other.y) <= 5;
    };
    if (!close(*press_) || list_.row_at(*press_) != row) {
        cancel_press();
        return;
    }
    press_.reset();
    if (row != -1) {
        if (row == previous_ && time - previous_time_ <= 400 && close(previous_pos_)) {
            previous_ = -1;
            activate();
        } else {
            previous_ = row;
            previous_pos_ = point;
            previous_time_ = time;
        }
        return;
    }
    previous_ = -1;
    if (kUp.contains(point)) {
        navigate(browser_.parent());
    } else if (kRefresh.contains(point)) {
        reload();
    } else if (address().contains(point)) {
        edit_path();
    } else if (box(size_.w - 88, 10, 78, 30).contains(point) && list_.selected() >= 0) {
        navigate(browser_.reveal(list_.selected()));
    } else if (box(0, kTop, side(), page() * kRowHeight).contains(point)) {
        const int index = first_place_ + ((point.y - kTop) / kRowHeight);
        if (std::cmp_less(index, places_.size())) {
            navigate(browser_.visit(places_[index].path));
        }
    }
}

void View::draw_rows(const Painter& painter) const {
    list_.draw(painter);
    const int first = list_.scroll_offset() / kRowHeight;
    const int right = size_.w - 116;
    if (rows_.empty()) {
        text(painter, box(side() + 20, kTop + 12, size_.w - side() - 24, 28),
             browser_.directory().empty() ? "Choose a location to browse" : "This folder is empty",
             kMuted);
    }
    for (int i = first; i < first + page() && std::cmp_less(i, rows_.size()); ++i) {
        const auto& item = browser_.entries()[i];
        const int y = kTop + ((i - first) * kRowHeight);
        const bool selected = i == list_.selected();
        icon(painter, {side() + 12, y + 7}, item.kind);
        if (item.link) {
            text(painter, box(side() + 9, y + 11, 10, 14), "@", kInk);
        }
        painter.fill(box(right - 6, y, 108, kRowHeight), selected ? kFocus : kPaper);
        text(painter, box(right, y, 94, kRowHeight), detail(item),
             item.kind == Kind::Program ? kGreen : kMuted);
        if (selected) {
            painter.fill(box(side() + 6, y + 3, 3, 22), kGold);
        }
    }
}

void View::draw(const Painter& painter) const {
    painter.fill({.size = size_}, kPaper);
    painter.fill(box(0, 0, size_.w, 50), kInk);
    const auto action = [&](RectI area, std::string_view title, bool enabled) {
        const auto color = press_ && area.contains(*press_) ? kGold : kSand;
        painter.fill_rounded(area, enabled ? color : kMuted, kRadius);
        text(painter,
             box(area.pos.x + ((area.size.w - (static_cast<int>(title.size()) * 7)) / 2),
                 area.pos.y, area.size.w, area.size.h),
             title, enabled ? kInk : kSand);
    };
    action(kUp, "Up", browser_.directory() != "/");
    action(kRefresh, "Refresh", true);
    action(box(size_.w - 88, 10, 78, 30), "Locate", list_.selected() >= 0);
    if (editor_.focused()) {
        editor_.draw(painter);
    } else {
        painter.fill_rounded(address(), kPaper, kRadius);
        text(painter, box(146, 10, address().size.w - 16, 30), label(browser_.directory().native()),
             kInk, true);
    }
    painter.fill(box(0, 50, side(), size_.h - 50), kSand);
    if (side() > 0) {
        text(painter, box(14, 50, 110, 24), "LOCATIONS", kMuted);
        for (int i = first_place_; i < first_place_ + page() && std::cmp_less(i, places_.size());
             ++i) {
            const auto& place = places_[i];
            const int y = kTop + ((i - first_place_) * kRowHeight);
            if (place.path == browser_.directory()) {
                painter.fill_rounded(box(6, y + 1, side() - 12, 26), kFocus, kRadius);
            }
            painter.fill(box(14, y + 9, 12, 10), kMuted);
            painter.fill(box(15, y + 10, 10, 5), kPaper);
            painter.fill(box(21, y + 16, 3, 2), kGold);
            text(painter, box(34, y, side() - 44, kRowHeight), label(place.label));
        }
        painter.fill(box(side() - 1, 50, 1, size_.h - 50), kLine);
    }
    text(painter, box(side() + 14, 50, 100, 24), "NAME", kMuted);
    text(painter, box(size_.w - 116, 50, 100, 24), "KIND / SIZE", kMuted);
    painter.fill(box(side(), kTop - 1, size_.w - side(), 1), kLine);
    draw_rows(painter);
    const int bottom = size_.h - kFooter;
    painter.fill(box(0, bottom, size_.w, kFooter), notice_.error ? Ink::from_rgb(0xf9e0d8) : kSand);
    painter.fill(box(0, bottom, size_.w, 1), kLine);
    text(painter, box(14, bottom, 100, kFooter),
         rows_.size() == 1 ? "1 item" : std::format("{} items", rows_.size()), kMuted);
    text(painter, box(116, bottom, size_.w - 124, kFooter), label(notice_.text),
         notice_.error ? kError : kInk);
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
    overlay_.draw(painter);
#endif
}

} // namespace vesper::files
