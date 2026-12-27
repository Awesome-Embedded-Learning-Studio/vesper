#pragma once

#include <cstddef>

namespace vesper::base {

// Owns a writable shared mapping, independent of the descriptor handed to a peer.
class SharedMemory {
  public:
    SharedMemory() = default;
    SharedMemory(const SharedMemory&) = delete;
    SharedMemory& operator=(const SharedMemory&) = delete;
    ~SharedMemory();

    // On success the caller owns the returned FD and must close it after sharing.
    // On failure return -1 and keep the previous mapping intact.
    [[nodiscard]] int create(const char* name, std::size_t bytes) noexcept;
    [[nodiscard]] void* data() const noexcept;

  private:
    void* data_ = nullptr;
    std::size_t bytes_ = 0;
    void reset() noexcept;
};

} // namespace vesper::base
