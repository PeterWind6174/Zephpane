#pragma once
#include <arpa/inet.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace zeph {
// BGRA F/M, NV12 n/N and P010 p/P are inline/shared plane packets,
// followed by big-endian track, width, height and per-process serial.
inline constexpr size_t frameHeaderBytes = 1 + 4 * sizeof(uint32_t);
// Each proxy inherits only its own anonymous mapping. A single writer posts
// a frame header through the pipe, then waits for the copy acknowledgement.
// The recipient must own the displayed pixels before it sends frameRead.
class FrameMemory {
  int descriptor = -1;
  void *memory = MAP_FAILED;

public:
  static constexpr size_t capacity = 16777216u * 4;
  struct Picture {
    uint32_t track{}, width{}, height{}, serial{};
    const uint8_t *pixels{};
    size_t length{};
    bool video{}, pq{};
  };
  // The returned view borrows either the pipe packet or the shared slot.
  // A readable header with invalid pixels still permits a negative receipt.
  Picture picture(const uint8_t *packet, size_t length) const {
    if (!packet || length < frameHeaderBytes)
      return {};
    const bool mapped = packet[0] == 'M' || packet[0] == 'N' || packet[0] == 'P';
    if (!mapped && packet[0] != 'F' && packet[0] != 'n' && packet[0] != 'p')
      return {};
    uint32_t h[4];
    std::memcpy(h, packet + 1, sizeof(h));
    Picture p{ntohl(h[0]), ntohl(h[1]), ntohl(h[2]), ntohl(h[3])};
    const auto count = uint64_t(p.width) * p.height;
    if (!p.track || !p.serial || !count || count > capacity / 4)
      return p;
    p.video = packet[0] != 'F' && packet[0] != 'M';
    p.pq = packet[0] == 'P' || packet[0] == 'p';
    if (p.video && ((p.width | p.height) & 1))
      return p;
    const auto bytes = p.video ? count * 3 / (p.pq ? 1 : 2) : count * 4;
    if (mapped && length == frameHeaderBytes)
      p.pixels = data();
    else if (!mapped && length - frameHeaderBytes == bytes)
      p.pixels = packet + frameHeaderBytes;
    if (p.pixels)
      p.length = size_t(bytes);
    return p;
  }
  FrameMemory() = default;
  FrameMemory(const FrameMemory &) = delete;
  FrameMemory &operator=(const FrameMemory &) = delete;
  ~FrameMemory() {
    if (memory != MAP_FAILED)
      munmap(memory, capacity);
    closeDescriptor();
  }
  void closeDescriptor() {
    if (descriptor >= 0)
      close(descriptor);
    descriptor = -1;
  }
  bool create() {
    if (descriptor >= 0 || data())
      return false;
    char key[30]{};
    std::snprintf(key, sizeof(key), "/zpf-%08x%08x%08x", arc4random(),
                  arc4random(), arc4random());
    descriptor = shm_open(key, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (descriptor < 0)
      return false;
    if (shm_unlink(key) || fcntl(descriptor, F_SETFD, FD_CLOEXEC) < 0 ||
        ftruncate(descriptor, capacity)) {
      closeDescriptor();
      return false;
    }
    memory = mmap(nullptr, capacity, PROT_READ | PROT_WRITE, MAP_SHARED,
                  descriptor, 0);
    if (!data())
      closeDescriptor();
    return data() != nullptr;
  }
  bool receive(int fd) {
    if (fd < 3 || data())
      return false;
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size != capacity || st.st_uid != geteuid())
      return false;
    memory = mmap(nullptr, capacity, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    return data() != nullptr;
  }
  int fd() const { return descriptor; }
  uint8_t *data() const {
    return memory == MAP_FAILED ? nullptr : static_cast<uint8_t *>(memory);
  }
};
} // namespace zeph
