#include "file_manager/programs.hpp"

#include <fcntl.h>
#include <linux/close_range.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace vesper::files {
namespace {

std::string reason(int error) {
    return std::error_code{error, std::generic_category()}.message();
}

// Construct the child's environment before fork. Its Wayland connection must
// be to the published socket, not to this client's inherited socketpair.
std::vector<char*> environment(std::string& display) {
    std::vector<char*> env;
    for (char* const* it = ::environ; *it != nullptr; ++it) {
        const std::string_view word{*it};
        if (!word.starts_with("WAYLAND_SOCKET=") && !word.starts_with("WAYLAND_DISPLAY=") &&
            !word.starts_with("QT_QPA_PLATFORM=") &&
            !word.starts_with("QT_WAYLAND_DISABLE_WINDOWDECORATION=")) {
            env.push_back(*it);
        }
    }
    static auto platform = std::to_array("QT_QPA_PLATFORM=wayland");
    static auto decorations = std::to_array("QT_WAYLAND_DISABLE_WINDOWDECORATION=1");
    env.insert(env.end(), {display.data(), platform.data(), decorations.data(), nullptr});
    return env;
}

} // namespace

bool Programs::empty() const noexcept {
    return children_.empty();
}

Programs::~Programs() {
    for (const auto& child : children_) {
        if (child.status_fd != -1) {
            ::close(child.status_fd);
        }
    }
}

std::expected<pid_t, std::string> Programs::start(const std::filesystem::path& path) {
    struct stat info{};
    if (::stat(path.c_str(), &info) != 0) {
        return std::unexpected(reason(errno));
    }
    if (!path.is_absolute() || !S_ISREG(info.st_mode)) {
        return std::unexpected("Choose a local regular file");
    }
    if (::access(path.c_str(), X_OK) != 0) {
        return std::unexpected(reason(errno));
    }
    const char* socket = std::getenv("VESPER_DISPLAY");
    if (socket == nullptr || *socket == '\0') {
        return std::unexpected("No VESPER_DISPLAY for a new window");
    }
    std::string display = std::string{"WAYLAND_DISPLAY="} + socket;
    auto env = environment(display);
    auto program = path.string();
    const auto directory = path.parent_path();
    std::array<char*, 2> argv{program.data(), nullptr};
    std::array<int, 2> pipe{};
    if (::pipe2(pipe.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
        return std::unexpected(reason(errno));
    }
    const pid_t pid = ::fork();
    if (pid == 0) {
        // EOF reports exec success. On failure a single atomic write carries
        // errno so even a bad interpreter or an invalid image has a diagnosis.
        ::close(pipe[0]);
        if (::setsid() != -1 && ::chdir(directory.c_str()) == 0 &&
            ::close_range(3, ~0U, CLOSE_RANGE_CLOEXEC) == 0) {
            ::execve(program.c_str(), argv.data(), env.data());
        }
        const int error = errno;
        while (::write(pipe[1], &error, sizeof(error)) < 0 && errno == EINTR) {
        }
        ::_exit(127);
    }
    const int error = errno;
    ::close(pipe[1]);
    if (pid < 0) {
        ::close(pipe[0]);
        return std::unexpected(reason(error));
    }
    children_.push_back({.pid = pid, .status_fd = pipe[0], .name = path.filename().native()});
    latest_ = pid;
    return pid;
}

std::optional<Notice> Programs::poll() {
    std::optional<Notice> notice;
    for (auto it = children_.begin(); it != children_.end();) {
        if (it->status_fd != -1) {
            int error = 0;
            const auto bytes = ::read(it->status_fd, &error, sizeof(error));
            if (bytes < 0 && (errno == EAGAIN || errno == EINTR)) {
                ++it;
                continue;
            }
            if (bytes < 0) {
                error = errno;
            }
            ::close(it->status_fd);
            it->status_fd = -1;
            if (it->pid == latest_) {
                if (error != 0) {
                    notice = Notice{.text = reason(error) + ": " + it->name, .error = true};
                    latest_ = -1;
                } else {
                    notice = Notice{.text = "Started " + it->name};
                }
            }
        }
        // NOLINTBEGIN(misc-include-cleaner) -- glibc exposes wait macros via sys/wait.h.
        int status = 0;
        const pid_t result = ::waitpid(it->pid, &status, WNOHANG);
        if (result == 0 || (result < 0 && errno == EINTR)) {
            ++it;
            continue;
        }
        if (result == latest_ && result > 0 && status != 0) {
            const auto text = WIFSIGNALED(status)
                                  ? std::format("Signal {}", WTERMSIG(status))
                                  : std::format("Exit code {}", WEXITSTATUS(status));
            notice = Notice{.text = text + ": " + it->name, .error = true};
        }
        // NOLINTEND(misc-include-cleaner)
        it = children_.erase(it);
    }
    return notice;
}

} // namespace vesper::files
