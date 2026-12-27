#include "file_manager/browser.hpp"

#include <mntent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace vesper::files {
namespace fs = std::filesystem;
namespace {

Entry describe(const fs::path& path) {
    Entry entry{.name = path.filename().native()};
    struct stat info{};
    if (::lstat(path.c_str(), &info) != 0) {
        return entry;
    }
    entry.link = S_ISLNK(info.st_mode);
    if (entry.link && ::stat(path.c_str(), &info) != 0) {
        return entry;
    }
    if (S_ISDIR(info.st_mode)) {
        entry.kind = Kind::Folder;
    } else if (S_ISREG(info.st_mode)) {
        entry.size = static_cast<std::uintmax_t>(info.st_size);
        entry.kind = ::access(path.c_str(), X_OK) == 0 ? Kind::Program : Kind::File;
    } else {
        entry.kind = Kind::Special;
    }
    return entry;
}

} // namespace

fs::path initial_directory() {
    for (const auto* name : {"VESPER_FILES_ROOT", "HOME"}) {
        if (const char* value = std::getenv(name); value != nullptr && *value != '\0') {
            std::error_code error;
            const auto folder = fs::absolute(value, error);
            return error ? fs::path{value} : folder.lexically_normal();
        }
    }
    return "/";
}

std::vector<Place> places() {
    std::vector<Place> result{
        {.label = "Home", .path = initial_directory()},
        {.label = "Filesystem", .path = "/"},
    };
    // getmntent_r decodes escaped spaces and backslashes in mount points.
    auto* mounts = ::setmntent("/proc/self/mounts", "r");
    if (mounts == nullptr) {
        return result;
    }
    std::array<char, 8192> line{};
    mntent mount{};
    while (::getmntent_r(mounts, &mount, line.data(), line.size()) != nullptr) {
        const std::string_view path{mount.mnt_dir};
        const std::string_view source{mount.mnt_fsname};
        // Internal WSL overlays and per-package loop images are not user drives.
        // They remain accessible through the normal directory tree.
        if (path == "/mnt/wsl" || path.starts_with("/mnt/wsl/") || path == "/mnt/wslg" ||
            path.starts_with("/mnt/wslg/") || path.starts_with("/usr/") ||
            path.starts_with("/snap/")) {
            continue;
        }
        if (!source.starts_with("/dev/") && !path.starts_with("/run/media/") &&
            !path.starts_with("/media/") && !path.starts_with("/mnt/")) {
            continue;
        }
        const fs::path folder{path};
        std::error_code error;
        if (std::ranges::find(result, folder, &Place::path) == result.end() &&
            fs::is_directory(folder, error) && ::access(folder.c_str(), R_OK | X_OK) == 0) {
            const bool drive = source.size() >= 2 && source[1] == ':';
            result.push_back({
                .label = drive ? std::string{source.substr(0, 2)} : folder.filename().native(),
                .path = folder,
            });
        }
    }
    ::endmntent(mounts);
    return result;
}

const fs::path& Browser::directory() const noexcept {
    return directory_;
}

const std::vector<Entry>& Browser::entries() const noexcept {
    return entries_;
}

const Entry* Browser::at(int row) const noexcept {
    return row >= 0 && std::cmp_less(row, entries_.size()) ? &entries_[row] : nullptr;
}

Browser::Result Browser::load(const fs::path& path, std::string_view highlight) {
    if (::access(path.c_str(), R_OK | X_OK) != 0) {
        return std::unexpected(std::error_code{errno, std::generic_category()});
    }
    std::error_code error;
    std::vector<Entry> next;
    for (fs::directory_iterator item{path, error}; !error && item != fs::directory_iterator{};
         item.increment(error)) {
        next.push_back(describe(item->path()));
    }
    if (error) {
        return std::unexpected(error);
    }
    std::ranges::sort(next, [](const Entry& a, const Entry& b) {
        if ((a.kind == Kind::Folder) != (b.kind == Kind::Folder)) {
            return a.kind == Kind::Folder;
        }
        return a.name < b.name;
    });
    const auto found = std::ranges::find(next, highlight, &Entry::name);
    const int selected = found == next.end() ? -1 : static_cast<int>(found - next.begin());
    directory_ = path;
    entries_ = std::move(next);
    return selected;
}

Browser::Result Browser::visit(const fs::path& path) {
    if (path.empty()) {
        return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    }
    std::error_code error;
    auto target = fs::absolute(directory_ / path, error).lexically_normal();
    if (error) {
        return std::unexpected(error);
    }
    if (target != target.root_path() && !target.has_filename()) {
        target = target.parent_path();
    }
    const auto status = fs::status(target, error);
    if (error) {
        return std::unexpected(error);
    }
    if (fs::is_directory(status)) {
        return load(target, {});
    }
    return load(target.parent_path(), target.filename().native());
}

Browser::Result Browser::parent() {
    return load(directory_.parent_path(), directory_.filename().native());
}

Browser::Result Browser::refresh(int row) {
    const auto* entry = at(row);
    return load(directory_, entry == nullptr ? std::string_view{} : std::string_view{entry->name});
}

Browser::Result Browser::reveal(int row) {
    const auto* entry = at(row);
    if (entry == nullptr) {
        return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    }
    std::error_code error;
    const auto target = fs::canonical(directory_ / entry->name, error);
    if (error) {
        return std::unexpected(error);
    }
    return load(target.parent_path(), target.filename().native());
}

} // namespace vesper::files
