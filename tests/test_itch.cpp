#include <gtest/gtest.h>

#include <vector>

#include "tc/gen.hpp"
#include "tc/itch.hpp"

using namespace tc::itch;

namespace {
struct Rec : NullVisitor {
  std::vector<char> types; uint64_t last_ref = 0; uint32_t last_price = 0, last_shares = 0; char last_side = 0; std::string last_stock;
  void on_add(AddView m) noexcept { types.push_back(m.type()); last_ref = m.order_ref(); last_price = m.price(); last_shares = m.shares(); last_side = m.side(); last_stock = std::string(m.stock()); }
  void on_delete(DeleteView m) noexcept { types.push_back('D'); last_ref = m.order_ref(); }
  void on_cancel(CancelView m) noexcept { types.push_back('X'); last_ref = m.order_ref(); last_shares = m.shares(); }
  void on_replace(ReplaceView m) noexcept { types.push_back('U'); last_ref = m.new_order_ref(); last_price = m.price(); last_shares = m.shares(); }
  void on_execute(ExecuteView m) noexcept { types.push_back('E'); last_ref = m.order_ref(); last_shares = m.shares(); }
  void on_trade(TradeView m) noexcept { types.push_back('P'); last_price = m.price(); }
  void on_system_event(SystemEventView m) noexcept { types.push_back('S'); last_side = m.event_code(); }
  void on_stock_directory(StockDirectoryView m) noexcept { types.push_back('R'); last_stock = std::string(m.stock()); }
  void on_other(Header m) noexcept { types.push_back(m.type()); }
};
}  // namespace

TEST(Itch, BigEndianHelpers) {
  uint8_t b[8]; put64(b, 0x0102030405060708ULL);
  EXPECT_EQ(b[0], 1); EXPECT_EQ(b[7], 8);
  EXPECT_EQ(be64(b), 0x0102030405060708ULL);
  EXPECT_EQ(be32(b), 0x01020304u); EXPECT_EQ(be16(b), 0x0102u);
  put48(b, 0x112233445566ULL); EXPECT_EQ(be48(b), 0x112233445566ULL);
}

TEST(Itch, EncodeDecodeRoundTripIsZeroCopy) {
  std::vector<uint8_t> buf(1024);
  Encoder e{buf.data(), buf.size()};
  ASSERT_TRUE(e.add(7, 123456789012ULL, 0xABCDEF0123ULL, 'S', 300, "AAPL", 1'234'560));
  Rec r; uint64_t n = 0;
  const size_t used = decode_file_stream(buf.data(), e.len, r, &n);
  EXPECT_EQ(used, e.len); EXPECT_EQ(n, 1u);
  ASSERT_EQ(r.types.size(), 1u); EXPECT_EQ(r.types[0], 'A');
  EXPECT_EQ(r.last_ref, 0xABCDEF0123ULL); EXPECT_EQ(r.last_side, 'S'); EXPECT_EQ(r.last_shares, 300u);
  EXPECT_EQ(r.last_price, 1'234'560u); EXPECT_EQ(r.last_stock, "AAPL    ");
  // the view points into the buffer: no copy happened
  AddView v{buf.data() + 2};
  EXPECT_EQ(v.p, buf.data() + 2);
  EXPECT_EQ(v.timestamp_ns(), 123456789012ULL); EXPECT_EQ(v.stock_locate(), 7);
}

TEST(Itch, AllMessageTypesAndLengths) {
  std::vector<uint8_t> buf(4096);
  Encoder e{buf.data(), buf.size()};
  e.system_event(0, 1, 'O'); e.stock_directory(1, 2, "MSFT"); e.add(1, 3, 1, 'B', 100, "MSFT", 1000);
  e.execute(1, 4, 1, 50, 9); e.cancel(1, 5, 1, 10); e.replace(1, 6, 1, 2, 40, 1001); e.del(1, 7, 2); e.trade(1, 8, 'B', 100, "MSFT", 1000, 10);
  Rec r; uint64_t n = 0; decode_file_stream(buf.data(), e.len, r, &n);
  EXPECT_EQ(n, 8u);
  EXPECT_EQ(std::string(r.types.begin(), r.types.end()), "SRAEXUDP");
  EXPECT_EQ(length_of('A'), 36u); EXPECT_EQ(length_of('F'), 40u); EXPECT_EQ(length_of('U'), 35u); EXPECT_EQ(length_of('Z'), 0u);
}

TEST(Itch, PartialTailIsNotConsumed) {
  std::vector<uint8_t> buf(1024);
  Encoder e{buf.data(), buf.size()};
  e.add(1, 3, 1, 'B', 100, "MSFT", 1000); e.del(1, 7, 1);
  Rec r; uint64_t n = 0;
  const size_t used = decode_file_stream(buf.data(), e.len - 5, r, &n);   // cut the last message
  EXPECT_EQ(n, 1u); EXPECT_EQ(used, 2u + 36u);
  EXPECT_EQ(decode_one(buf.data() + 2, 10, r), 0u);   // too short
}

TEST(Itch, MoldUdp64Framing) {
  std::vector<uint8_t> pkt(512);
  write_mold_header(pkt.data(), "SESSION1", 1000, 2);
  Encoder e{pkt.data() + MoldHeader::kSize, pkt.size() - MoldHeader::kSize};
  e.add(1, 3, 11, 'B', 100, "MSFT", 1000); e.del(1, 7, 11);
  std::vector<uint64_t> seqs; std::vector<char> types;
  const uint32_t n = for_each_mold_message(pkt.data(), MoldHeader::kSize + e.len, [&](uint64_t s, const uint8_t* m, size_t) { seqs.push_back(s); types.push_back(char(m[0])); });
  EXPECT_EQ(n, 2u); EXPECT_EQ(seqs, (std::vector<uint64_t>{1000, 1001})); EXPECT_EQ(types, (std::vector<char>{'A', 'D'}));
  EXPECT_EQ(MoldHeader{pkt.data()}.session().substr(0, 8), "SESSION1");
  write_mold_header(pkt.data(), "S", 5, 0);   // heartbeat
  EXPECT_EQ(for_each_mold_message(pkt.data(), MoldHeader::kSize, [](uint64_t, const uint8_t*, size_t) {}), 0u);
}

TEST(Itch, GeneratorIsSeededAndDecodes) {
  auto make = [](uint64_t seed) {
    std::vector<uint8_t> buf(1 << 16);
    tc::ItchGenerator::Config c; c.seed = seed; c.symbols = 4; tc::ItchGenerator g(c);
    Encoder e{buf.data(), buf.size()}; g.preamble(e);
    for (int i = 0; i < 500; ++i) g.next(e);
    buf.resize(e.len); return buf;
  };
  const auto a = make(1), b = make(1), c = make(2);
  EXPECT_EQ(a, b); EXPECT_NE(a, c);
  Rec r; uint64_t n = 0; decode_file_stream(a.data(), a.size(), r, &n);
  EXPECT_EQ(n, 500u + 4 + 2);
}
