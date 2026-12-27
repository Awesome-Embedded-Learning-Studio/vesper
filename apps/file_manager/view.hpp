#pragma once

#include "file_manager/browser.hpp"
#include "file_manager/programs.hpp"

#include "visor/base/geometry/point.hpp"
#include "visor/base/geometry/rect.hpp"
#include "visor/base/geometry/size.hpp"
#include "visor/bindings/events/modifiers.hpp"
#include "visor/ui/painter.hpp"
#include "visor/ui/theme.hpp"
#include "visor/ui/widgets/textbox/textbox.hpp"

#if __has_include("visor/ui/widgets/list_view/list_view.hpp")
#    include "visor/ui/widgets/list_view/list_view.hpp"
#endif
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
#    include "visor/ui/popup_layer.hpp"
#    include "visor/ui/widgets/context_menu/context_menu.hpp"
#    include "visor/ui/widgets/widget.hpp"
#endif

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vesper::files {

inline constexpr visor::base::SizeI kInitialSize{.w = 640, .h = 400};
inline constexpr int kRowHeight = 28;
[[nodiscard]] const visor::ui::Theme& theme() noexcept;

#if __has_include("visor/ui/widgets/list_view/list_view.hpp")
using visor::ui::ListView;
using visor::ui::ViewRow;
#else
// The pinned Visor predates ListView. Keep the compatibility surface local to
// this app; no changes to the borrowed library or its widget ABI are required.
struct ViewRow {
    std::string_view text;
};

class ListView {
  public:
    void set_bounds(visor::base::RectI bounds);
    void set_rows(std::span<const ViewRow> rows);
    void select(int index);
    void set_scroll_offset(int offset);
    [[nodiscard]] int selected() const noexcept;
    [[nodiscard]] int scroll_offset() const noexcept;
    [[nodiscard]] int row_at(visor::base::PointI point) const;
    [[nodiscard]] visor::base::RectI thumb_bounds() const noexcept;
    void draw(const visor::ui::Painter& painter) const;

  private:
    visor::base::RectI area_{};
    std::span<const ViewRow> rows_;
    int selected_ = -1;
    int offset_ = 0;
};
#endif

class View {
  public:
    View();
    void resize(visor::base::SizeI size);
    void key(std::uint32_t code, visor::host::Modifiers modifiers);
    void button(visor::base::PointI point, bool primary, bool pressed, std::uint32_t time);
    void wheel(visor::base::PointI point, int steps);
    bool drag(visor::base::PointI point);
    void cancel_press() noexcept;
    void blur() noexcept;
    bool tick();
    [[nodiscard]] bool busy() const noexcept;
    void draw(const visor::ui::Painter& painter) const;

  private:
    void navigate(Browser::Result result);
    void activate();
    void edit_path();
    void reload();
    void select(int row);
    void scroll_to(int first);
    void draw_rows(const visor::ui::Painter& painter) const;
    [[nodiscard]] int page() const noexcept;
    [[nodiscard]] int side() const noexcept;
    [[nodiscard]] visor::base::RectI address() const noexcept;

    Browser browser_;
    Programs programs_;
    std::vector<Place> places_;
    int first_place_ = 0;
    visor::base::SizeI size_ = kInitialSize;
    std::vector<std::string> labels_;
    std::vector<ViewRow> rows_;
    ListView list_;
#if __has_include("visor/ui/widgets/context_menu/context_menu.hpp")
    struct Overlay final : visor::ui::Widget {
        using Widget::Widget;

      protected:
        void on_draw(const visor::ui::Painter& painter) const noexcept override;
    } overlay_{{}};
    visor::ui::PopupLayer popup_{{}};
    visor::ui::ContextMenu menu_;
#endif
    visor::ui::TextBox editor_;
    bool overflow_ = false;
    std::optional<visor::base::PointI> press_;
    int grab_ = -1;
    int previous_ = -1;
    visor::base::PointI previous_pos_;
    std::uint32_t previous_time_ = 0;
    Notice notice_;
    std::uint64_t starting_until_ = 0;
    std::optional<Notice> pending_;
};

} // namespace vesper::files
