#pragma once
// Low-overhead timestamps for latency measurement.
//
// What we learned on the dev machine (Apple M5 Pro, macOS 26): cntvct_el0
// advertises cntfrq_el0 = 1 GHz but barely advances from user space and can
// step backwards (the OS virtualizes it), so it is NOT usable for timing here.
// Default on macOS is therefore mach_absolute_time() (timebase 125/3 => one
// tick = 41.67 ns, ~10 ns per read). Per-op latencies are quantized to that
// tick; the benchmarks say so and also report un-instrumented bulk ns/op.
// Linux arm64 uses cntvct_el0 (1 ns on most server parts); x86 uses rdtsc via
// steady_clock. Define TC_FORCE_CNTVCT=1 to use the raw register on macOS.
#include <chrono>
#include <cstdint>

#if defined(__APPLE__)
#include <mach/mach_time.h>
#endif

namespace tc {

#if defined(__aarch64__) && (defined(__linux__) || TC_FORCE_CNTVCT)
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
inline double cycles_to_ns(uint64_t c) noexcept { return double(c) * 1e9 / double(cycle_freq()); }
inline const char* clock_name() noexcept { return "cntvct_el0"; }
#elif defined(__APPLE__)
inline uint64_t cycle_now() noexcept { return mach_absolute_time(); }
inline mach_timebase_info_data_t timebase() noexcept { mach_timebase_info_data_t tb; mach_timebase_info(&tb); return tb; }
inline uint64_t cycle_freq() noexcept { static const mach_timebase_info_data_t tb = timebase(); return 1'000'000'000ULL * tb.denom / tb.numer; }
inline double cycles_to_ns(uint64_t c) noexcept { static const mach_timebase_info_data_t tb = timebase(); return double(c) * tb.numer / tb.denom; }
inline const char* clock_name() noexcept { return "mach_absolute_time"; }
#else
inline uint64_t cycle_now() noexcept { return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()); }
inline uint64_t cycle_freq() noexcept { return 1'000'000'000ULL; }
inline double cycles_to_ns(uint64_t c) noexcept { return double(c); }
inline const char* clock_name() noexcept { return "steady_clock"; }
#endif

// Smallest non-zero step the clock can report, in ns (41.67 on Apple Silicon).
inline double clock_tick_ns() noexcept { return 1e9 / double(cycle_freq()); }

inline uint64_t wall_ns() noexcept {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

}  // namespace tc
