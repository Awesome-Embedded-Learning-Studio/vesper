#include "base/shared_memory.hpp"
#include "cases.hpp"
#include "testing.hpp"

#include <fcntl.h>
#include <unistd.h>

void run_shared_memory_tests() {
    vesper::base::SharedMemory memory;
    VESPER_CHECK(memory.data() == nullptr);
    const int fd = memory.create("test", 64);
    VESPER_CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    VESPER_CHECK_EQ(::fcntl(fd, F_GETFD), FD_CLOEXEC);
    auto* pixels = static_cast<char*>(memory.data());
    pixels[63] = 'X';
    char shared = 0;
    VESPER_CHECK_EQ(::pread(fd, &shared, 1, 63), 1);
    VESPER_CHECK_EQ(shared, 'X');
    VESPER_CHECK_EQ(::close(fd), 0);
    VESPER_CHECK_EQ(memory.create("empty", 0), -1);
    VESPER_CHECK_EQ(memory.data(), pixels);
    VESPER_CHECK_EQ(pixels[63], 'X');
    const int next = memory.create("resize", 128);
    VESPER_CHECK(next >= 0);
    if (next >= 0) {
        VESPER_CHECK_EQ(::close(next), 0);
        VESPER_CHECK_EQ(static_cast<char*>(memory.data())[63], 0);
    }
}
