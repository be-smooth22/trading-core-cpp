// Decoder throughput on a length-prefixed ITCH file (real NASDAQ sample or gen_itch output).
//   bench_decoder stream.itch [--runs 5] [--json results/decoder.json]
// The whole file is mmap'd; every message is decoded with the zero-copy views
// and every field of the order messages is folded into a checksum so the
// compiler cannot elide the work. Reports median msgs/s and MB/s.
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "tc/clock.hpp"
#include "tc/itch.hpp"

struct CountingVisitor : tc::itch::NullVisitor {
  uint64_t by_type[256] = {};
  uint64_t sum = 0;
  void on_add(tc::itch::AddView m) noexcept { ++by_type[uint8_t(m.type())]; sum += m.order_ref() + m.shares() + m.price() + uint8_t(m.side()) + m.timestamp_ns() + m.stock_locate(); }
  void on_delete(tc::itch::DeleteView m) noexcept { ++by_type['D']; sum += m.order_ref() + m.timestamp_ns(); }
  void on_cancel(tc::itch::CancelView m) noexcept { ++by_type['X']; sum += m.order_ref() + m.shares(); }
  void on_replace(tc::itch::ReplaceView m) noexcept { ++by_type['U']; sum += m.old_order_ref() + m.new_order_ref() + m.shares() + m.price(); }
  void on_execute(tc::itch::ExecuteView m) noexcept { ++by_type['E']; sum += m.order_ref() + m.shares() + m.match_number(); }
  void on_execute_price(tc::itch::ExecutePriceView m) noexcept { ++by_type['C']; sum += m.order_ref() + m.shares() + m.price(); }
  void on_trade(tc::itch::TradeView m) noexcept { ++by_type['P']; sum += m.shares() + m.price() + m.match_number(); }
  void on_system_event(tc::itch::SystemEventView m) noexcept { ++by_type['S']; sum += uint8_t(m.event_code()); }
  void on_stock_directory(tc::itch::StockDirectoryView m) noexcept { ++by_type['R']; sum += m.round_lot(); }
  void on_other(tc::itch::Header m) noexcept { ++by_type[uint8_t(m.type())]; sum += m.timestamp_ns(); }
};

int main(int argc, char** argv) {
  if (argc < 2) { std::fprintf(stderr, "usage: bench_decoder file.itch [--runs n] [--json out]\n"); return 2; }
  std::string path = argv[1], json; int runs = 5;
  for (int i = 2; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--runs") && i + 1 < argc) runs = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--json") && i + 1 < argc) json = argv[++i];
  }
  int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0) { std::perror("open"); return 1; }
  struct stat st{}; ::fstat(fd, &st);
  const size_t len = size_t(st.st_size);
  auto* base = static_cast<const uint8_t*>(::mmap(nullptr, len, PROT_READ, MAP_PRIVATE, fd, 0));
  if (base == MAP_FAILED) { std::perror("mmap"); return 1; }
  ::madvise(const_cast<uint8_t*>(base), len, MADV_SEQUENTIAL | MADV_WILLNEED);

  std::vector<double> secs; uint64_t msgs = 0, consumed = 0; CountingVisitor last;
  for (int r = 0; r < runs + 1; ++r) {            // first run warms the page cache, not counted
    CountingVisitor v;
    const uint64_t t0 = tc::wall_ns();
    consumed = tc::itch::decode_file_stream(base, len, v, &msgs);
    const uint64_t t1 = tc::wall_ns();
    if (r > 0) secs.push_back(double(t1 - t0) / 1e9);
    last = v;
  }
  std::sort(secs.begin(), secs.end());
  const double med = secs[secs.size() / 2];
  const double mps = double(msgs) / med, mbps = double(consumed) / med / 1e6;
  std::printf("file=%s bytes=%zu consumed=%llu messages=%llu runs=%d\n", path.c_str(), len, (unsigned long long)consumed, (unsigned long long)msgs, runs);
  std::printf("median %.3f s  ->  %.1f M msgs/s, %.0f MB/s  (best %.3f s, worst %.3f s) checksum=%llx\n",
              med, mps / 1e6, mbps, secs.front(), secs.back(), (unsigned long long)last.sum);
  std::printf("by type:");
  for (int t = 0; t < 256; ++t) if (last.by_type[t]) std::printf(" %c=%llu", t, (unsigned long long)last.by_type[t]);
  std::printf("\n");
  if (!json.empty()) {
    std::FILE* f = std::fopen(json.c_str(), "w");
    if (f) {
      std::fprintf(f, "{\"file\":\"%s\",\"bytes\":%zu,\"messages\":%llu,\"runs\":%d,\"median_s\":%.4f,\"best_s\":%.4f,\"worst_s\":%.4f,"
                      "\"msgs_per_s\":%.0f,\"mb_per_s\":%.0f,\"by_type\":{", path.c_str(), len, (unsigned long long)msgs, runs, med, secs.front(), secs.back(), mps, mbps);
      bool first = true;
      for (int t = 0; t < 256; ++t) if (last.by_type[t]) { std::fprintf(f, "%s\"%c\":%llu", first ? "" : ",", t, (unsigned long long)last.by_type[t]); first = false; }
      std::fprintf(f, "}}\n"); std::fclose(f);
    }
  }
  ::munmap(const_cast<uint8_t*>(base), len); ::close(fd);
  return 0;
}
