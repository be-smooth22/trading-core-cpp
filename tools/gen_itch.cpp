// Synthetic ITCH 5.0 stream generator (file framing: u16 length prefix).
//   gen_itch --out stream.itch --msgs 20000000 --symbols 256 --seed 42
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "tc/gen.hpp"

int main(int argc, char** argv) {
  std::string out = "stream.itch"; uint64_t msgs = 10'000'000; tc::ItchGenerator::Config cfg;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
    else if (!std::strcmp(argv[i], "--msgs") && i + 1 < argc) msgs = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--symbols") && i + 1 < argc) cfg.symbols = uint32_t(std::strtoul(argv[++i], nullptr, 10));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) cfg.seed = std::strtoull(argv[++i], nullptr, 10);
    else { std::fprintf(stderr, "usage: gen_itch [--out f] [--msgs n] [--symbols n] [--seed n]\n"); return 2; }
  }
  std::FILE* f = std::fopen(out.c_str(), "wb");
  if (!f) { std::perror("fopen"); return 1; }
  std::vector<uint8_t> buf(1 << 20);
  tc::ItchGenerator gen(cfg);
  tc::itch::Encoder enc{buf.data(), buf.size()};
  gen.preamble(enc);
  uint64_t done = 0, bytes = 0;
  while (done < msgs) {
    if (!gen.next(enc)) { std::fwrite(buf.data(), 1, enc.len, f); bytes += enc.len; enc.len = 0; continue; }
    ++done;
  }
  std::fwrite(buf.data(), 1, enc.len, f); bytes += enc.len;
  std::fclose(f);
  std::printf("{\"file\":\"%s\",\"messages\":%llu,\"bytes\":%llu,\"symbols\":%u,\"seed\":%llu,\"live_orders_at_end\":%zu}\n",
              out.c_str(), (unsigned long long)done, (unsigned long long)bytes, cfg.symbols, (unsigned long long)cfg.seed, gen.live_orders());
  return 0;
}
