// Matching-engine latency: N seeded gateway orders, each timed individually
// with the arm64 virtual counter (1 GHz on Apple M-series => 1 ns resolution).
//   bench_book [--orders 10000000] [--seed 7] [--runs 3] [--csv results/book_hist.csv] [--json results/book.json]
// Also reports the un-instrumented bulk throughput (same stream, no per-op
// timer) and the timer's own overhead so the two can be compared.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "tc/affinity.hpp"
#include "tc/book.hpp"
#include "tc/clock.hpp"
#include "tc/engine.hpp"
#include "tc/hist.hpp"
#include "tc/ordergen.hpp"

static inline tc::Status apply(tc::Book& b, const tc::OrderCmd& c) noexcept {
  switch (c.kind) {
    case tc::OrderKind::Limit:   return b.add_limit(c.id, tc::Side(c.side), c.price, c.qty);
    case tc::OrderKind::Market:  return b.add_market(c.id, tc::Side(c.side), c.qty);
    case tc::OrderKind::Cancel:  return b.cancel(c.id, c.qty);
    case tc::OrderKind::Delete:  return b.remove(c.id);
    case tc::OrderKind::Replace: return b.replace(c.id, c.id2, c.price, c.qty);
  }
  return tc::Status::Rejected;
}

struct RunResult { tc::Histogram h; tc::Histogram by_kind[5]; uint64_t fills = 0; double bulk_ns_per_op = 0; uint64_t resting = 0; };

static RunResult run_once(uint64_t orders, uint64_t seed, bool timed) {
  RunResult R;
  tc::OrderGen::Config gc; gc.seed = seed;
  tc::OrderGen gen(gc);
  tc::Book book(1u << 20);
  constexpr size_t kChunk = 1 << 20;
  std::vector<tc::OrderCmd> chunk(kChunk);
  uint64_t done = 0, fills = 0; double total_ns = 0;
  while (done < orders) {
    const size_t n = size_t(std::min<uint64_t>(kChunk, orders - done));
    for (size_t i = 0; i < n; ++i) chunk[i] = gen.next();
    if (timed) {
      for (size_t i = 0; i < n; ++i) {
        const tc::OrderCmd& c = chunk[i];
        const uint64_t t0 = tc::cycle_now();
        apply(book, c);
        const uint64_t t1 = tc::cycle_now();
        const uint64_t ns = uint64_t(tc::cycles_to_ns(t1 - t0));
        R.h.record(ns); R.by_kind[uint8_t(c.kind)].record(ns);
        fills += book.fills.size(); book.fills.clear();
      }
    } else {
      const uint64_t t0 = tc::wall_ns();
      for (size_t i = 0; i < n; ++i) { apply(book, chunk[i]); fills += book.fills.size(); book.fills.clear(); }
      total_ns += double(tc::wall_ns() - t0);
    }
    done += n;
  }
  R.fills = fills; R.resting = book.order_count();
  if (!timed) R.bulk_ns_per_op = total_ns / double(orders);
  return R;
}

int main(int argc, char** argv) {
  uint64_t orders = 10'000'000, seed = 7; int runs = 3; std::string csv, json;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--orders") && i + 1 < argc) orders = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--runs") && i + 1 < argc) runs = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--csv") && i + 1 < argc) csv = argv[++i];
    else if (!std::strcmp(argv[i], "--json") && i + 1 < argc) json = argv[++i];
  }
  auto pin = tc::pin_this_thread(0);
  std::printf("platform=%s pin=%s counter=%llu Hz\n", tc::platform_name(), pin.how.c_str(), (unsigned long long)tc::cycle_freq());

  // timer overhead: back-to-back reads
  tc::Histogram ovh;
  for (int i = 0; i < 1'000'000; ++i) { const uint64_t a = tc::cycle_now(); const uint64_t b = tc::cycle_now(); ovh.record(uint64_t(tc::cycles_to_ns(b - a))); }
  std::printf("timer overhead: p50=%llu ns p99=%llu ns\n", (unsigned long long)ovh.percentile(50), (unsigned long long)ovh.percentile(99));

  std::vector<RunResult> rs;
  for (int r = 0; r < runs; ++r) {
    rs.push_back(run_once(orders, seed, true));
    const auto& R = rs.back();
    std::printf("run %d (timed): n=%llu p50=%llu p90=%llu p99=%llu p99.9=%llu p99.99=%llu max=%llu mean=%.1f ns fills=%llu resting=%llu\n",
                r + 1, (unsigned long long)R.h.count(), (unsigned long long)R.h.percentile(50), (unsigned long long)R.h.percentile(90),
                (unsigned long long)R.h.percentile(99), (unsigned long long)R.h.percentile(99.9), (unsigned long long)R.h.percentile(99.99),
                (unsigned long long)R.h.max(), R.h.mean(), (unsigned long long)R.fills, (unsigned long long)R.resting);
  }
  std::vector<double> bulk;
  for (int r = 0; r < runs; ++r) { bulk.push_back(run_once(orders, seed, false).bulk_ns_per_op); std::printf("run %d (bulk, no per-op timer): %.1f ns/op\n", r + 1, bulk.back()); }
  std::sort(bulk.begin(), bulk.end());
  // median run by p99
  std::sort(rs.begin(), rs.end(), [](const RunResult& a, const RunResult& b) { return a.h.percentile(99) < b.h.percentile(99); });
  const RunResult& M = rs[rs.size() / 2];
  std::printf("MEDIAN-RUN per-order latency: p50=%llu ns  p99=%llu ns  p99.9=%llu ns  (bulk median %.1f ns/op = %.1f M orders/s)\n",
              (unsigned long long)M.h.percentile(50), (unsigned long long)M.h.percentile(99), (unsigned long long)M.h.percentile(99.9),
              bulk[bulk.size() / 2], 1e3 / bulk[bulk.size() / 2]);
  static const char* kinds[] = {"limit", "market", "cancel", "delete", "replace"};
  for (int k = 0; k < 5; ++k)
    std::printf("  %-8s n=%-9llu p50=%4llu p99=%4llu p99.9=%5llu ns\n", kinds[k], (unsigned long long)M.by_kind[k].count(),
                (unsigned long long)M.by_kind[k].percentile(50), (unsigned long long)M.by_kind[k].percentile(99), (unsigned long long)M.by_kind[k].percentile(99.9));
  if (!csv.empty()) M.h.write_csv(csv);
  if (!json.empty()) {
    std::FILE* f = std::fopen(json.c_str(), "w");
    if (f) {
      std::fprintf(f, "{\"orders\":%llu,\"seed\":%llu,\"runs\":%d,\"timer_overhead_p50_ns\":%llu,\"bulk_ns_per_op_median\":%.2f,\"all\":%s,\"by_kind\":[",
                   (unsigned long long)orders, (unsigned long long)seed, runs, (unsigned long long)ovh.percentile(50), bulk[bulk.size() / 2], M.h.summary_json("all").c_str());
      for (int k = 0; k < 5; ++k) std::fprintf(f, "%s%s", k ? "," : "", M.by_kind[k].summary_json(kinds[k]).c_str());
      std::fprintf(f, "],\"fills\":%llu,\"resting_at_end\":%llu,\"runs_p99\":[", (unsigned long long)M.fills, (unsigned long long)M.resting);
      for (size_t i = 0; i < rs.size(); ++i) std::fprintf(f, "%s%llu", i ? "," : "", (unsigned long long)rs[i].h.percentile(99));
      std::fprintf(f, "]}\n"); std::fclose(f);
    }
  }
  return 0;
}
