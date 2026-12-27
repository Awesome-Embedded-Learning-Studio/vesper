#pragma once

#include <sys/types.h>

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace vesper::files {

struct Notice {
    std::string text;
    bool error = false;
};

/// Only reaps our own children, and never waits for or terminates them on close.
class Programs {
  public:
    Programs() = default;
    Programs(const Programs&) = delete;
    Programs& operator=(const Programs&) = delete;
    ~Programs();

    [[nodiscard]] std::expected<pid_t, std::string> start(const std::filesystem::path& path);
    [[nodiscard]] std::optional<Notice> poll();
    [[nodiscard]] bool empty() const noexcept;

  private:
    struct Child {
        pid_t pid;
        int status_fd;
        std::string name;
    };
    std::vector<Child> children_;
    pid_t latest_ = -1;
};

} // namespace vesper::files
