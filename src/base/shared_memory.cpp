#include "base/shared_memory.hpp"

#include <sys/mman.h>
#include <unistd.h>

#include <cstddef>
#include <utility>

namespace vesper::base {

SharedMemory::~SharedMemory() {
    reset();
}

void SharedMemory::reset() noexcept {
    if (bytes_ != 0) {
        ::munmap(data_, bytes_);
        data_ = nullptr;
        bytes_ = 0;
    }
}

void* SharedMemory::data() const noexcept {
    return data_;
}

int SharedMemory::create(const char* name, std::size_t bytes) noexcept {
    if (bytes == 0 || !std::in_range<off_t>(bytes)) {
        return -1;
    }
    const int fd = ::memfd_create(name, MFD_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    void* next = MAP_FAILED;
    if (::ftruncate(fd, static_cast<off_t>(bytes)) == 0) {
        next = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    }
    if (next == MAP_FAILED) {
        ::close(fd);
        return -1;
    }
    reset();
    data_ = next;
    bytes_ = bytes;
    return fd;
}

} // namespace vesper::base
