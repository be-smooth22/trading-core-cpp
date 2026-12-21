#include <gtest/gtest.h>

#include <thread>

#include "tc/ring.hpp"

template <bool P>
static void run_ring() {
  auto r = std::make_unique<tc::SpscRing<uint64_t, 64, P>>();
  uint64_t v = 0;
  EXPECT_FALSE(r->try_pop(v));
  for (uint64_t i = 0; i < 64; ++i) EXPECT_TRUE(r->try_push(i));
  EXPECT_FALSE(r->try_push(99));   // full
  for (uint64_t i = 0; i < 64; ++i) { EXPECT_TRUE(r->try_pop(v)); EXPECT_EQ(v, i); }
  EXPECT_FALSE(r->try_pop(v));
  // two threads, 1M items, order preserved
  constexpr uint64_t N = 1'000'000;
  std::thread prod([&] { for (uint64_t i = 0; i < N; ++i) while (!r->try_push(i)) {} });
  uint64_t expect = 0; bool ok = true;
  while (expect < N) { if (r->try_pop(v)) { ok &= (v == expect); ++expect; } }
  prod.join();
  EXPECT_TRUE(ok);
}

TEST(Ring, Unpadded) { run_ring<false>(); }
TEST(Ring, Padded) { run_ring<true>(); }

TEST(Ring, PaddedLayoutSeparatesIndices) {
  using U = tc::SpscRing<uint64_t, 1024, false>; using P = tc::SpscRing<uint64_t, 1024, true>;
  EXPECT_LT(sizeof(U) - 1024 * 8, 64u);                 // head/tail/cached fit in one line (that's the bug)
  EXPECT_GE(sizeof(P) - 1024 * 8, 4 * tc::kCacheLine);   // each index on its own line
  EXPECT_EQ(alignof(P), tc::kCacheLine);
}
