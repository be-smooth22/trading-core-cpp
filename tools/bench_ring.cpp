// SPSC ring: false-sharing (adjacent head/tail) vs cache-line padded.
//   bench_ring [--iters 2000000] [--runs 5] [--json results/ring.json]
// Two threads. Measures (a) one-way streaming throughput and (b) ping-pong
// round-trip latency percentiles (per-iteration cntvct timing).
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "tc/affinity.hpp"
#include "tc/clock.hpp"
#include "tc/hist.hpp"
#include "tc/ring.hpp"

template <bool Padded>
struct Result { double throughput_mops; tc::Histogram rtt; };

template <bool Padded>
static Result<Padded> run(uint64_t iters, uint64_t stream_items) {
  using Ring = tc::SpscRing<uint64_t, 1024, Padded>;
  auto* a = new Ring(); auto* b = new Ring();
  Result<Padded> R{};

  // (a) streaming throughput: producer pushes stream_items, consumer pops.
  {
    std::atomic<bool> go{false};
    std::thread cons([&] {
      tc::pin_this_thread(1);
      while (!go.load()) {}
      uint64_t v, n = 0;
      while (n < stream_items) { if (a->try_pop(v)) ++n; }
    });
    tc::pin_this_thread(0);
    go.store(true);
    const uint64_t t0 = tc::wall_ns();
    for (uint64_t i = 0; i < stream_items; ++i) while (!a->try_push(i)) {}
    cons.join();
    const double s = double(tc::wall_ns() - t0) / 1e9;
    R.throughput_mops = double(stream_items) / s / 1e6;
  }
  // (b) ping-pong RTT: a: ping -> pong, b: pong -> ping.
  {
    std::atomic<bool> go{false}, stop{false};
    std::thread pong([&] {
      tc::pin_this_thread(1);
      while (!go.load()) {}
      uint64_t v;
      while (!stop.load(std::memory_order_relaxed)) { if (a->try_pop(v)) { while (!b->try_push(v)) {} } }
    });
    go.store(true);
    uint64_t v;
    for (uint64_t i = 0; i < iters; ++i) {
      const uint64_t t0 = tc::cycle_now();
      while (!a->try_push(i)) {}
      while (!b->try_pop(v)) {}
      const uint64_t t1 = tc::cycle_now();
      if (i >= iters / 10) R.rtt.record(uint64_t(tc::cycles_to_ns(t1 - t0)));   // skip warm-up
    }
    stop.store(true); pong.join();
  }
  delete a; delete b;
  return R;
}

int main(int argc, char** argv) {
  uint64_t iters = 2'000'000, stream = 20'000'000; int runs = 5; std::string json;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--iters") && i + 1 < argc) iters = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--stream") && i + 1 < argc) stream = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--runs") && i + 1 < argc) runs = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--json") && i + 1 < argc) json = argv[++i];
  }
  std::printf("sizeof(unpadded ring idx block)=%zu  sizeof(padded)=%zu  cache line assumed=%zu\n",
              sizeof(tc::SpscRing<uint64_t, 1024, false>) - 1024 * 8, sizeof(tc::SpscRing<uint64_t, 1024, true>) - 1024 * 8, tc::kCacheLine);
  std::vector<Result<false>> U; std::vector<Result<true>> P;
  for (int r = 0; r < runs; ++r) {
    U.push_back(run<false>(iters, stream));
    P.push_back(run<true>(iters, stream));
    std::printf("run %d  unpadded: %.1f Mops/s rtt p50=%llu p99=%llu p99.9=%llu | padded: %.1f Mops/s rtt p50=%llu p99=%llu p99.9=%llu\n", r + 1,
                U.back().throughput_mops, (unsigned long long)U.back().rtt.percentile(50), (unsigned long long)U.back().rtt.percentile(99), (unsigned long long)U.back().rtt.percentile(99.9),
                P.back().throughput_mops, (unsigned long long)P.back().rtt.percentile(50), (unsigned long long)P.back().rtt.percentile(99), (unsigned long long)P.back().rtt.percentile(99.9));
  }
  auto med = [](auto& v, auto key) { std::sort(v.begin(), v.end(), [&](auto& a, auto& b) { return key(a) < key(b); }); return key(v[v.size() / 2]); };
  const double ut = med(U, [](auto& r) { return r.throughput_mops; }), pt = med(P, [](auto& r) { return r.throughput_mops; });
  const double up99 = med(U, [](auto& r) { return double(r.rtt.percentile(99)); }), pp99 = med(P, [](auto& r) { return double(r.rtt.percentile(99)); });
  const double up50 = med(U, [](auto& r) { return double(r.rtt.percentile(50)); }), pp50 = med(P, [](auto& r) { return double(r.rtt.percentile(50)); });
  const double up999 = med(U, [](auto& r) { return double(r.rtt.percentile(99.9)); }), pp999 = med(P, [](auto& r) { return double(r.rtt.percentile(99.9)); });
  std::printf("MEDIAN  unpadded: %.1f Mops/s, rtt p50 %.0f p99 %.0f p99.9 %.0f ns\n", ut, up50, up99, up999);
  std::printf("MEDIAN  padded  : %.1f Mops/s, rtt p50 %.0f p99 %.0f p99.9 %.0f ns\n", pt, pp50, pp99, pp999);
  std::printf("GAIN    throughput x%.2f   p50 x%.2f   p99 x%.2f   p99.9 x%.2f\n", pt / ut, up50 / pp50, up99 / pp99, up999 / pp999);
  if (!json.empty()) {
    std::FILE* f = std::fopen(json.c_str(), "w");
    if (f) {
      std::fprintf(f, "{\"iters\":%llu,\"stream_items\":%llu,\"runs\":%d,\"unpadded\":{\"mops\":%.2f,\"rtt_p50_ns\":%.0f,\"rtt_p99_ns\":%.0f,\"rtt_p999_ns\":%.0f},"
                      "\"padded\":{\"mops\":%.2f,\"rtt_p50_ns\":%.0f,\"rtt_p99_ns\":%.0f,\"rtt_p999_ns\":%.0f},\"gain\":{\"throughput\":%.3f,\"p50\":%.3f,\"p99\":%.3f,\"p999\":%.3f}}\n",
                   (unsigned long long)iters, (unsigned long long)stream, runs, ut, up50, up99, up999, pt, pp50, pp99, pp999, pt / ut, up50 / pp50, up99 / pp99, up999 / pp999);
      std::fclose(f);
    }
  }
  return 0;
}
