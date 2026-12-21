#pragma once
// UDP packet receiver abstraction with two backends:
//   * KqueueReceiver  (macOS / BSD): non-blocking socket + kqueue readiness,
//     then a recvfrom() drain loop into a preallocated packet arena. This is
//     the backend tested on the dev machine.
//   * IoUringReceiver (Linux + liburing): multishot recv with a provided-buffer
//     ring, so the kernel fills our registered buffers with no per-packet
//     syscall; completions are drained in batches. Written against the liburing
//     2.4+ API; UNTESTED here (the dev machine is macOS). Guarded by
//     TC_HAVE_LIBURING.
//   * On Linux without liburing, a recvmmsg()+poll backend is used.
// Handlers get a (ptr,len) view into the receiver's own buffer: zero copy
// between the kernel-filled buffer and the ITCH decoder.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace tc {

struct PacketView { const uint8_t* data; size_t len; };
using PacketHandler = std::function<void(PacketView)>;

struct ReceiverConfig {
  std::string bind_ip = "127.0.0.1";
  uint16_t port = 0;              // 0 = ephemeral; see bound_port()
  uint32_t buffer_count = 1024;   // packets in flight
  uint32_t buffer_size = 2048;    // >= MTU
  uint32_t rcvbuf_bytes = 8 << 20;
};

class UdpReceiver {
 public:
  virtual ~UdpReceiver() = default;
  // Blocks up to timeout_ms, delivers every packet available, returns how many.
  virtual int poll(const PacketHandler& h, int timeout_ms) = 0;
  virtual uint16_t bound_port() const = 0;
  virtual const char* backend_name() const = 0;
  virtual uint64_t packets() const = 0;

  // Picks io_uring on Linux when available, else kqueue (macOS/BSD) or recvmmsg.
  static std::unique_ptr<UdpReceiver> create(const ReceiverConfig& cfg);
};

// Minimal blocking sender used by tests / feed_demo.
class UdpSender {
 public:
  UdpSender(const std::string& ip, uint16_t port);
  ~UdpSender();
  bool send(const uint8_t* data, size_t len) noexcept;
 private:
  int fd_ = -1;
};

}  // namespace tc
