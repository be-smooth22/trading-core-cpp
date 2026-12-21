#pragma once
// MoldUDP64 sequence tracking + recovery state machine.
//
//   Synced ──hole <= max_gapfill──> GapFill      (retransmit requested, live msgs buffered)
//   Synced ──hole  > max_gapfill──> SnapshotWait (snapshot requested, live msgs buffered)
//   GapFill ──retransmits close the hole──> Synced (buffer drained in order)
//   SnapshotWait ──snapshot(last_seq S)──> drop buffered <= S, drain, Synced
//                                          (or GapFill if a hole remains past S)
// New holes discovered while recovering are requested too (watermark
// `requested_upto_`), so overlapping gaps never deadlock.
//
// Sink interface:
//   void apply(uint64_t seq, const uint8_t* msg, size_t len);
//   void request_retransmit(uint64_t from_seq, uint64_t count);
//   void request_snapshot();
//   void apply_snapshot(uint64_t last_seq, const uint8_t* data, size_t len);
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace tc {

enum class SyncState : uint8_t { Synced, GapFill, SnapshotWait };

struct GapStats {
  uint64_t applied = 0, duplicates = 0, gaps = 0, retransmit_requests = 0,
           snapshot_requests = 0, snapshots_applied = 0, buffered_peak = 0, dropped_by_snapshot = 0;
};

template <class Sink>
class SequenceTracker {
 public:
  explicit SequenceTracker(Sink& sink, uint64_t max_gapfill = 64, uint64_t first_seq = 1)
      : sink_(sink), max_gapfill_(max_gapfill), next_(first_seq), requested_upto_(first_seq) {}

  SyncState state() const noexcept { return state_; }
  uint64_t next_seq() const noexcept { return next_; }
  const GapStats& stats() const noexcept { return stats_; }
  size_t buffered() const noexcept { return buffer_.size(); }

  // Live or retransmitted message with sequence `seq`.
  void on_message(uint64_t seq, const uint8_t* msg, size_t len) {
    if (seq < next_) { ++stats_.duplicates; return; }
    if (seq == next_) {
      sink_.apply(seq, msg, len); ++stats_.applied; ++next_;
    } else {
      if (!buffer_.emplace(seq, std::vector<uint8_t>(msg, msg + len)).second) { ++stats_.duplicates; return; }
      stats_.buffered_peak = std::max<uint64_t>(stats_.buffered_peak, buffer_.size());
    }
    reconcile();
  }

  // Snapshot covering everything up to and including last_seq.
  void on_snapshot(uint64_t last_seq, const uint8_t* data, size_t len) {
    if (state_ != SyncState::SnapshotWait) return;  // stale / unsolicited
    sink_.apply_snapshot(last_seq, data, len); ++stats_.snapshots_applied;
    if (last_seq + 1 > next_) next_ = last_seq + 1;
    for (auto it = buffer_.begin(); it != buffer_.end() && it->first < next_;) { it = buffer_.erase(it); ++stats_.dropped_by_snapshot; }
    state_ = SyncState::Synced;
    requested_upto_ = next_;   // re-evaluate every hole after the snapshot point
    reconcile();
  }

 private:
  // Drain what is now contiguous, then request whatever holes are new.
  void reconcile() {
    for (auto it = buffer_.begin(); it != buffer_.end() && it->first == next_;) {
      sink_.apply(it->first, it->second.data(), it->second.size()); ++stats_.applied; ++next_;
      it = buffer_.erase(it);
    }
    if (buffer_.empty()) {
      if (state_ == SyncState::GapFill) state_ = SyncState::Synced;  // SnapshotWait stays until the snapshot lands
      return;
    }
    if (state_ == SyncState::SnapshotWait) return;     // just buffer until the snapshot arrives
    const uint64_t last = buffer_.rbegin()->first;
    if (last <= requested_upto_) return;                // every hole below `last` was already requested
    // collect the holes in [max(next_, requested_upto_), last) that are not buffered
    uint64_t cursor = std::max(next_, requested_upto_), missing = 0;
    holes_.clear();
    for (auto it = buffer_.lower_bound(cursor); it != buffer_.end(); ++it) {
      if (it->first > cursor) { holes_.emplace_back(cursor, it->first - cursor); missing += it->first - cursor; }
      cursor = it->first + 1;
    }
    requested_upto_ = last;
    if (missing == 0) return;
    ++stats_.gaps;
    if (missing > max_gapfill_) {
      state_ = SyncState::SnapshotWait; sink_.request_snapshot(); ++stats_.snapshot_requests;
      return;
    }
    state_ = SyncState::GapFill;
    for (auto [from, count] : holes_) { sink_.request_retransmit(from, count); ++stats_.retransmit_requests; }
  }

  Sink& sink_;
  uint64_t max_gapfill_;
  uint64_t next_;
  uint64_t requested_upto_;
  SyncState state_ = SyncState::Synced;
  std::map<uint64_t, std::vector<uint8_t>> buffer_;  // only touched during recovery
  std::vector<std::pair<uint64_t, uint64_t>> holes_;
  GapStats stats_;
};

}  // namespace tc
