#pragma once
// Single-producer / single-consumer lock-free ring buffer.
//
// Two layouts behind one algorithm so the false-sharing effect can be measured:
//   Padded = false : head, tail and the producer/consumer cached copies sit in
//                    one struct, adjacent -> they share a cache line, and every
//                    push by the producer invalidates the line the consumer
//                    spins on (and vice versa).
//   Padded = true  : each index on its own 128-byte line (Apple M-series L2
//                    line / x86 adjacent-line prefetch pair).
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>

namespace tc {

constexpr size_t kCacheLine = 128;

template <class T, size_t CapPow2, bool Padded>
class SpscRing {
  static_assert((CapPow2 & (CapPow2 - 1)) == 0, "capacity must be a power of two");
  struct Unpadded {
    std::atomic<uint64_t> head{0};   // producer writes
    uint64_t cached_tail{0};         // producer's view of tail
    std::atomic<uint64_t> tail{0};   // consumer writes
    uint64_t cached_head{0};         // consumer's view of head
  };
  struct PaddedIdx {
    alignas(kCacheLine) std::atomic<uint64_t> head{0};
    alignas(kCacheLine) uint64_t cached_tail{0};
    alignas(kCacheLine) std::atomic<uint64_t> tail{0};
    alignas(kCacheLine) uint64_t cached_head{0};
    char _tail_pad[kCacheLine - sizeof(uint64_t)];
  };
  using Idx = std::conditional_t<Padded, PaddedIdx, Unpadded>;

 public:
  static constexpr size_t capacity = CapPow2;

  bool try_push(const T& v) noexcept {
    const uint64_t h = idx_.head.load(std::memory_order_relaxed);
    if (h - idx_.cached_tail >= CapPow2) {
      idx_.cached_tail = idx_.tail.load(std::memory_order_acquire);
      if (h - idx_.cached_tail >= CapPow2) return false;
    }
    buf_[h & (CapPow2 - 1)] = v;
    idx_.head.store(h + 1, std::memory_order_release);
    return true;
  }
  bool try_pop(T& out) noexcept {
    const uint64_t t = idx_.tail.load(std::memory_order_relaxed);
    if (t == idx_.cached_head) {
      idx_.cached_head = idx_.head.load(std::memory_order_acquire);
      if (t == idx_.cached_head) return false;
    }
    out = buf_[t & (CapPow2 - 1)];
    idx_.tail.store(t + 1, std::memory_order_release);
    return true;
  }
  size_t size_approx() const noexcept {
    return idx_.head.load(std::memory_order_acquire) - idx_.tail.load(std::memory_order_acquire);
  }

 private:
  Idx idx_;
  T buf_[CapPow2];
};

}  // namespace tc
