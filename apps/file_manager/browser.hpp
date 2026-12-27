#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace vesper::files {

enum class Kind : std::uint8_t { Folder, Program, File, Special, Unavailable };

struct Entry {
    std::string name;
    Kind kind = Kind::Unavailable;
    std::uintmax_t size = 0;
    bool link = false;
};

struct Place {
    std::string label;
    std::filesystem::path path;
};

[[nodiscard]] std::filesystem::path initial_directory();
[[nodiscard]] std::vector<Place> places();

/// Navigation never runs a file. A file path opens its containing directory and
/// returns the row to highlight. A failed read leaves the previous listing intact.
class Browser {
  public:
    using Result = std::expected<int, std::error_code>;
    [[nodiscard]] Result visit(const std::filesystem::path& path);
    [[nodiscard]] Result parent();
    [[nodiscard]] Result reveal(int row);
    [[nodiscard]] Result refresh(int row);
    [[nodiscard]] const std::filesystem::path& directory() const noexcept;
    [[nodiscard]] const std::vector<Entry>& entries() const noexcept;
    [[nodiscard]] const Entry* at(int row) const noexcept;

  private:
    [[nodiscard]] Result load(const std::filesystem::path& path, std::string_view highlight);
    std::filesystem::path directory_;
    std::vector<Entry> entries_;
};

} // namespace vesper::files
