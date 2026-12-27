#include "cases.hpp"
#include "file_manager/browser.hpp"
#include "file_manager/programs.hpp"
#include "testing.hpp"

#include <stdlib.h> // NOLINT(modernize-deprecated-headers) -- POSIX setenv and mkdtemp
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

namespace fs = std::filesystem;
using vesper::files::Browser;
using vesper::files::Kind;
using vesper::files::Programs;

class Variable {
  public:
    Variable(const char* name, const char* value) : name_{name} {
        if (const auto* old = std::getenv(name)) {
            saved_ = old;
        }
        VESPER_CHECK_EQ(::setenv(name, value, 1), 0);
    }
    ~Variable() {
        if (saved_) {
            ::setenv(name_, saved_->c_str(), 1);
        } else {
            ::unsetenv(name_);
        }
    }
    Variable(const Variable&) = delete;
    Variable& operator=(const Variable&) = delete;

  private:
    const char* name_;
    std::optional<std::string> saved_;
};

void write_file(const fs::path& file, std::string_view text, mode_t mode) {
    std::ofstream stream{file};
    stream << text;
    stream.close();
    VESPER_CHECK(stream.good());
    VESPER_CHECK_EQ(::chmod(file.c_str(), mode), 0);
}

void navigation(const fs::path& root) {
    const Variable home{"VESPER_FILES_ROOT", root.c_str()};
    const auto locations = vesper::files::places();
    VESPER_CHECK(locations.size() >= 2);
    VESPER_CHECK_EQ(locations.front().path, root);
    VESPER_CHECK_EQ(locations[1].path, "/");
    Browser browser;
    VESPER_CHECK(browser.visit(vesper::files::initial_directory()) == -1);
    VESPER_CHECK(browser.at(-1) == nullptr);
    VESPER_CHECK(browser.at(5) == nullptr);
    VESPER_CHECK(!browser.reveal(-1));
    VESPER_CHECK_EQ(browser.entries().size(), 5U);
    if (browser.entries().size() != 5) {
        return;
    }
    VESPER_CHECK_EQ(browser.at(0)->kind, Kind::Folder);
    VESPER_CHECK_EQ(browser.at(0)->name, "sub folder");
    VESPER_CHECK_EQ(browser.at(1)->kind, Kind::Program);
    VESPER_CHECK(browser.at(1)->link);
    VESPER_CHECK_EQ(browser.at(2)->kind, Kind::Unavailable);
    VESPER_CHECK_EQ(browser.at(3)->kind, Kind::File);
    VESPER_CHECK_EQ(browser.at(3)->size, 5U);
    VESPER_CHECK_EQ(browser.at(4)->kind, Kind::Special);
    VESPER_CHECK(!browser.visit("missing"));
    VESPER_CHECK(!browser.visit("broken"));
    VESPER_CHECK(!browser.reveal(2));
    VESPER_CHECK_EQ(browser.directory(), root);
    VESPER_CHECK_EQ(browser.entries().size(), 5U);

    // Opening a file path and revealing a symlink locate the same entry.
    // Neither operation may execute the program.
    VESPER_CHECK(browser.reveal(1) == 0);
    VESPER_CHECK_EQ(browser.directory(), root / "sub folder");
    VESPER_CHECK(browser.parent() == 0);
    VESPER_CHECK_EQ(browser.directory(), root);
    VESPER_CHECK(browser.visit("sub folder/a $(echo bad)") == 0);
    VESPER_CHECK(browser.refresh(0) == 0);
    std::error_code error;
    VESPER_CHECK(!fs::exists(root / "sub folder/ran", error));
    VESPER_CHECK(browser.visit("../") == -1);
    VESPER_CHECK_EQ(browser.directory(), root);
    VESPER_CHECK(browser.parent().has_value()); // the default directory is not a sandbox
    VESPER_CHECK_EQ(browser.directory(), root.parent_path());
}

void wait_for_exit(Programs& programs, pid_t child, bool expect_error) {
    std::optional<vesper::files::Notice> last;
    for (int i = 0; i < 500 && !programs.empty(); ++i) {
        if (auto notice = programs.poll()) {
            last = std::move(notice);
        }
        if (!programs.empty()) {
            ::usleep(2000);
        }
    }
    VESPER_CHECK(programs.empty());
    VESPER_CHECK(last.has_value());
    if (last) {
        VESPER_CHECK_EQ(last->error, expect_error);
    }
    // NOLINTNEXTLINE(misc-include-cleaner) -- glibc's WNOHANG comes from sys/wait.h.
    VESPER_CHECK_EQ(::waitpid(child, nullptr, WNOHANG), -1);
    VESPER_CHECK_EQ(errno, ECHILD);
}

void launches(const fs::path& root) {
    const Variable display{"VESPER_DISPLAY", "vesper-test"};
    const Variable outer{"WAYLAND_DISPLAY", "outer"};
    const Variable socket{"WAYLAND_SOCKET", "77"};
    const Variable platform{"QT_QPA_PLATFORM", "xcb"};
    const Variable decoration{"QT_WAYLAND_DISABLE_WINDOWDECORATION", "0"};
    Programs programs;
    VESPER_CHECK(!programs.start(root));
    VESPER_CHECK(!programs.start(root / "plain"));
    VESPER_CHECK(!programs.start(root / "special"));
    VESPER_CHECK(!programs.start(root / "broken"));
    const auto program = root / "sub folder/a $(echo bad)";
    {
        const Variable missing{"VESPER_DISPLAY", ""};
        VESPER_CHECK(!programs.start(program));
    }
    const auto started = programs.start(program);
    VESPER_CHECK(started.has_value());
    if (started) {
        wait_for_exit(programs, *started, false);
    }
    std::error_code error;
    VESPER_CHECK(fs::exists(root / "sub folder/ran", error));
    VESPER_CHECK_EQ(std::string_view{std::getenv("WAYLAND_DISPLAY")}, "outer");
    VESPER_CHECK_EQ(std::string_view{std::getenv("WAYLAND_SOCKET")}, "77");

    // No shell fallback for an invalid executable image, even if its text
    // happens to be valid shell syntax.
    write_file(root / "bad", "echo unexpected > shell-ran\n", 0700);
    const auto bad = programs.start(root / "bad");
    VESPER_CHECK(bad.has_value());
    if (bad) {
        wait_for_exit(programs, *bad, true);
    }
    VESPER_CHECK(!fs::exists(root / "shell-ran", error));
}

} // namespace

void run_file_manager_tests() {
    std::error_code error;
    auto pattern = (fs::current_path(error) / "vesper-files-XXXXXX").string();
    if (error || ::mkdtemp(pattern.data()) == nullptr) {
        VESPER_CHECK(false);
        return;
    }
    const fs::path root{pattern};
    VESPER_CHECK(fs::create_directory(root / "sub folder", error));
    write_file(root / "sub folder/a $(echo bad)",
               "#!/bin/sh\n"
               "test \"${WAYLAND_SOCKET+set}\" != set &&\n"
               "test \"$WAYLAND_DISPLAY\" = vesper-test &&\n"
               "test \"$QT_QPA_PLATFORM\" = wayland &&\n"
               "test \"$QT_WAYLAND_DISABLE_WINDOWDECORATION\" = 1 &&\n"
               "test \"$#\" = 0 && echo ok > ran\n",
               0700);
    fs::create_symlink("sub folder/a $(echo bad)", root / "alias", error);
    VESPER_CHECK(!error);
    fs::create_symlink("missing", root / "broken", error);
    VESPER_CHECK(!error);
    write_file(root / "plain", "hello", 0600);
    VESPER_CHECK_EQ(::mkfifo((root / "special").c_str(), 0700), 0);
    navigation(root);
    launches(root);
    fs::remove_all(root, error);
    VESPER_CHECK(!error);
}
