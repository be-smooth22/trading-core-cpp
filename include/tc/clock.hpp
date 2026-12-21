#pragma once
// Low-overhead timestamps. On arm64 we read the virtual counter directly
// (cntvct_el0; on Apple M-series cntfrq_el0 == 1 GHz, i.e. 1 ns per tick).
// Elsewhere we fall back to std::chrono::steady_clock.
#include <chrono>
#include <cstdint>

namespace tc {

#if defined(__aarch64__)
inline uint64_t cycle_now() noexcept {
  uint64_t v;
  asm volatile("isb; mrs %0, cntvct_el0" : "=r"(v)::"memory");
  return v;
}
inline uint64_t cycle_freq() noexcept {
  uint64_t f;
  asm volatile("mrs %0, cntfrq_el0" : "=r"(f));
  return f;
}
#else
inline uint64_t cycle_now() noexcept {
  return static_cast<uint64_t>(
      std::chrono::steady_clock::now().time_since_epoch().count());
}
inline uint64_t cycle_freq() noexcept { return 1'000'000'000ULL; }
#endif

inline double cycles_to_ns(uint64_t c) noexcept {
  return static_cast<double>(c) * 1e9 / static_cast<double>(cycle_freq());
}

inline uint64_t wall_ns() noexcept {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}

}  // namespace tc
