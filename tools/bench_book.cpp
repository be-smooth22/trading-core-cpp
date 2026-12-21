// Matching-engine latency: N seeded gateway orders, each timed individually
// with the arm64 virtual counter (1 GHz on Apple M-series => 1 ns resolution).
//   bench_book [--orders 10000000] [--seed 7] [--runs 3] [--csv results/book_hist.csv] [--json results/book.json]
// The macOS clock ticks every 41.67 ns, so a single fast operation often
// reads as 0 ticks. We therefore report three views of the same stream:
//   per-op   : every order timed individually (exact tail, quantized p50)
//   block-16 : 16 consecutive orders per timer read, divided by 16
//              (2.6 ns resolution median; tails are averaged, so look at
//              per-op for p99/p99.9)
//   bulk     : no per-op timer at all, total time / orders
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

struct RunResult { tc::Histogram h; tc::Histogram by_kind[5]; tc::Histogram block; uint64_t fills = 0; double bulk_ns_per_op = 0; uint64_t resting = 0; };
constexpr size_t kBlock = 16;

enum class Mode { PerOp, Block, Bulk };
static RunResult run_once(uint64_t orders, uint64_t seed, Mode mode) {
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
    if (mode == Mode::Block) {
      for (size_t i = 0; i + kBlock <= n; i += kBlock) {
        const uint64_t t0 = tc::cycle_now();
        for (size_t j = 0; j < kBlock; ++j) { apply(book, chunk[i + j]); fills += book.fills.size(); book.fills.clear(); }
        const uint64_t t1 = tc::cycle_now();
        R.block.record(uint64_t(tc::cycles_to_ns(t1 - t0) / kBlock));
      }
    } else if (mode == Mode::PerOp) {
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
  if (mode == Mode::Bulk) R.bulk_ns_per_op = total_ns / double(orders);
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
  std::printf("platform=%s pin=%s clock=%s tick=%.2f ns\n", tc::platform_name(), pin.how.c_str(), tc::clock_name(), tc::clock_tick_ns());

  // timer overhead: back-to-back reads
  tc::Histogram ovh;
  for (int i = 0; i < 1'000'000; ++i) { const uint64_t a = tc::cycle_now(); const uint64_t b = tc::cycle_now(); ovh.record(uint64_t(tc::cycles_to_ns(b - a))); }
  std::printf("timer overhead: p50=%llu ns p99=%llu ns\n", (unsigned long long)ovh.percentile(50), (unsigned long long)ovh.percentile(99));

  std::vector<RunResult> rs;
  for (int r = 0; r < runs; ++r) {
    rs.push_back(run_once(orders, seed, Mode::PerOp));
    const auto& R = rs.back();
    std::printf("run %d (timed): n=%llu p50=%llu p90=%llu p99=%llu p99.9=%llu p99.99=%llu max=%llu mean=%.1f ns fills=%llu resting=%llu\n",
                r + 1, (unsigned long long)R.h.count(), (unsigned long long)R.h.percentile(50), (unsigned long long)R.h.percentile(90),
                (unsigned long long)R.h.percentile(99), (unsigned long long)R.h.percentile(99.9), (unsigned long long)R.h.percentile(99.99),
                (unsigned long long)R.h.max(), R.h.mean(), (unsigned long long)R.fills, (unsigned long long)R.resting);
  }
  std::vector<tc::Histogram> blocks;
  for (int r = 0; r < runs; ++r) {
    blocks.push_back(run_once(orders, seed, Mode::Block).block);
    const auto& B = blocks.back();
    std::printf("run %d (block-%zu avg): p50=%llu p90=%llu p99=%llu p99.9=%llu mean=%.1f ns/order\n", r + 1, kBlock, (unsigned long long)B.percentile(50),
                (unsigned long long)B.percentile(90), (unsigned long long)B.percentile(99), (unsigned long long)B.percentile(99.9), B.mean());
  }
  std::sort(blocks.begin(), blocks.end(), [](const tc::Histogram& a, const tc::Histogram& b) { return a.percentile(50) < b.percentile(50); });
  const tc::Histogram& MB = blocks[blocks.size() / 2];
  std::vector<double> bulk;
  for (int r = 0; r < runs; ++r) { bulk.push_back(run_once(orders, seed, Mode::Bulk).bulk_ns_per_op); std::printf("run %d (bulk, no per-op timer): %.1f ns/op\n", r + 1, bulk.back()); }
  std::sort(bulk.begin(), bulk.end());
  // median run by p99
  std::sort(rs.begin(), rs.end(), [](const RunResult& a, const RunResult& b) { return a.h.percentile(99) < b.h.percentile(99); });
  const RunResult& M = rs[rs.size() / 2];
  std::printf("MEDIAN-RUN per-order latency: p50=%llu ns (quantized to %.2f ns ticks)  p99=%llu ns  p99.9=%llu ns\n",
              (unsigned long long)M.h.percentile(50), tc::clock_tick_ns(), (unsigned long long)M.h.percentile(99), (unsigned long long)M.h.percentile(99.9));
  std::printf("MEDIAN-RUN block-%zu latency : p50=%llu ns  p99=%llu ns  p99.9=%llu ns per order (averaged over %zu-order blocks)\n", kBlock,
              (unsigned long long)MB.percentile(50), (unsigned long long)MB.percentile(99), (unsigned long long)MB.percentile(99.9), kBlock);
  std::printf("MEDIAN-RUN bulk              : %.1f ns/op = %.1f M orders/s\n", bulk[bulk.size() / 2], 1e3 / bulk[bulk.size() / 2]);
  static const char* kinds[] = {"limit", "market", "cancel", "delete", "replace"};
  for (int k = 0; k < 5; ++k)
    std::printf("  %-8s n=%-9llu p50=%4llu p99=%4llu p99.9=%5llu ns\n", kinds[k], (unsigned long long)M.by_kind[k].count(),
                (unsigned long long)M.by_kind[k].percentile(50), (unsigned long long)M.by_kind[k].percentile(99), (unsigned long long)M.by_kind[k].percentile(99.9));
  if (!csv.empty()) { M.h.write_csv(csv); MB.write_csv(csv.substr(0, csv.rfind('.')) + "_block16.csv"); }
  if (!json.empty()) {
    std::FILE* f = std::fopen(json.c_str(), "w");
    if (f) {
      std::fprintf(f, "{\"orders\":%llu,\"seed\":%llu,\"runs\":%d,\"timer_overhead_p50_ns\":%llu,\"bulk_ns_per_op_median\":%.2f,\"clock_tick_ns\":%.2f,\"per_op\":%s,\"block16\":%s,\"by_kind\":[",
                   (unsigned long long)orders, (unsigned long long)seed, runs, (unsigned long long)ovh.percentile(50), bulk[bulk.size() / 2], tc::clock_tick_ns(),
                   M.h.summary_json("per_op").c_str(), MB.summary_json("block16").c_str());
      for (int k = 0; k < 5; ++k) std::fprintf(f, "%s%s", k ? "," : "", M.by_kind[k].summary_json(kinds[k]).c_str());
      std::fprintf(f, "],\"fills\":%llu,\"resting_at_end\":%llu,\"runs_p99\":[", (unsigned long long)M.fills, (unsigned long long)M.resting);
      for (size_t i = 0; i < rs.size(); ++i) std::fprintf(f, "%s%llu", i ? "," : "", (unsigned long long)rs[i].h.percentile(99));
      std::fprintf(f, "]}\n"); std::fclose(f);
    }
  }
  return 0;
}
