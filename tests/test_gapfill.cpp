#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "tc/gapfill.hpp"

using namespace tc;

namespace {
struct Sink {
  std::vector<uint64_t> applied; std::vector<std::pair<uint64_t, uint64_t>> retx; int snaps = 0; uint64_t snap_seq = 0; std::string snap_payload;
  void apply(uint64_t seq, const uint8_t*, size_t) { applied.push_back(seq); }
  void request_retransmit(uint64_t from, uint64_t count) { retx.emplace_back(from, count); }
  void request_snapshot() { ++snaps; }
  void apply_snapshot(uint64_t last_seq, const uint8_t* d, size_t n) { snap_seq = last_seq; snap_payload.assign(reinterpret_cast<const char*>(d), n); }
};
const uint8_t kMsg[4] = {'A', 0, 0, 0};
}  // namespace

TEST(GapFill, InOrderStaysSynced) {
  Sink s; SequenceTracker<Sink> t(s, 8);
  for (uint64_t i = 1; i <= 5; ++i) t.on_message(i, kMsg, 4);
  EXPECT_EQ(t.state(), SyncState::Synced); EXPECT_EQ(s.applied.size(), 5u); EXPECT_EQ(t.next_seq(), 6u);
  t.on_message(3, kMsg, 4);   // duplicate
  EXPECT_EQ(t.stats().duplicates, 1u); EXPECT_EQ(s.applied.size(), 5u);
}

TEST(GapFill, SmallGapRetransmitThenDrainInOrder) {
  Sink s; SequenceTracker<Sink> t(s, 8);
  t.on_message(1, kMsg, 4); t.on_message(2, kMsg, 4);
  t.on_message(5, kMsg, 4);   // hole [3,5)
  EXPECT_EQ(t.state(), SyncState::GapFill);
  ASSERT_EQ(s.retx.size(), 1u); EXPECT_EQ(s.retx[0], std::make_pair(uint64_t(3), uint64_t(2)));
  t.on_message(6, kMsg, 4);   // live keeps coming, buffered
  EXPECT_EQ(t.buffered(), 2u); EXPECT_EQ(s.retx.size(), 1u);   // no second request for the same hole
  t.on_message(4, kMsg, 4);   // retransmit arrives out of order
  EXPECT_EQ(t.state(), SyncState::GapFill);
  t.on_message(3, kMsg, 4);
  EXPECT_EQ(t.state(), SyncState::Synced);
  EXPECT_EQ(s.applied, (std::vector<uint64_t>{1, 2, 3, 4, 5, 6}));
  EXPECT_EQ(t.stats().gaps, 1u); EXPECT_EQ(t.stats().buffered_peak, 3u);
}

TEST(GapFill, SecondGapWhileRecoveringIsRequestedToo) {
  Sink s; SequenceTracker<Sink> t(s, 8);
  t.on_message(1, kMsg, 4);
  t.on_message(3, kMsg, 4);   // hole [2,3)
  t.on_message(6, kMsg, 4);   // another hole [4,6) while in GapFill
  ASSERT_EQ(s.retx.size(), 2u);
  EXPECT_EQ(s.retx[1], std::make_pair(uint64_t(4), uint64_t(2)));
  t.on_message(2, kMsg, 4); t.on_message(4, kMsg, 4); t.on_message(5, kMsg, 4);
  EXPECT_EQ(t.state(), SyncState::Synced);
  EXPECT_EQ(s.applied, (std::vector<uint64_t>{1, 2, 3, 4, 5, 6}));
}

TEST(GapFill, BigGapSnapshotRecovery) {
  Sink s; SequenceTracker<Sink> t(s, 8);
  t.on_message(1, kMsg, 4);
  t.on_message(100, kMsg, 4);   // hole of 98 > 8 -> snapshot
  EXPECT_EQ(t.state(), SyncState::SnapshotWait); EXPECT_EQ(s.snaps, 1); EXPECT_TRUE(s.retx.empty());
  t.on_message(101, kMsg, 4); t.on_message(102, kMsg, 4);
  EXPECT_EQ(t.buffered(), 3u);
  const char* snap = "book-at-101";
  t.on_snapshot(101, reinterpret_cast<const uint8_t*>(snap), 11);   // covers 100 and 101 -> drop them, apply 102
  EXPECT_EQ(s.snap_seq, 101u); EXPECT_EQ(s.snap_payload, "book-at-101");
  EXPECT_EQ(t.state(), SyncState::Synced);
  EXPECT_EQ(s.applied, (std::vector<uint64_t>{1, 102}));
  EXPECT_EQ(t.stats().dropped_by_snapshot, 2u);
  EXPECT_EQ(t.next_seq(), 103u);
  t.on_snapshot(50, nullptr, 0);   // unsolicited: ignored
  EXPECT_EQ(s.snap_seq, 101u);
}

TEST(GapFill, SnapshotLeavingAHoleFallsBackToGapFill) {
  Sink s; SequenceTracker<Sink> t(s, 8);
  t.on_message(1, kMsg, 4);
  t.on_message(100, kMsg, 4); t.on_message(103, kMsg, 4);   // hole [2,100) and [101,103)
  t.on_snapshot(99, nullptr, 0);                            // snapshot stops right before 100
  EXPECT_EQ(s.applied, (std::vector<uint64_t>{1, 100}));
  EXPECT_EQ(t.state(), SyncState::GapFill);
  ASSERT_EQ(s.retx.size(), 1u); EXPECT_EQ(s.retx[0], std::make_pair(uint64_t(101), uint64_t(2)));
  t.on_message(101, kMsg, 4); t.on_message(102, kMsg, 4);
  EXPECT_EQ(t.state(), SyncState::Synced); EXPECT_EQ(s.applied.back(), 103u);
}
