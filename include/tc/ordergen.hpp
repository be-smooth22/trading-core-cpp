#pragma once
// Seeded gateway-order generator for the matching engine benchmark / replay:
// a mix of passive limits near the touch, aggressive (crossing) limits,
// market orders, partial cancels, deletes and replaces, all referencing real
// live orders. Keeps the book around a slowly drifting mid.
#include <cstdint>
#include <random>
#include <vector>

#include "tc/eventlog.hpp"

namespace tc {

class OrderGen {
 public:
  struct Config {
    uint64_t seed = 7;
    uint64_t first_id = 1ULL << 40;
    uint32_t mid = 100'000;
    uint32_t depth = 20;          // passive orders within `depth` ticks of mid
    uint32_t max_live = 1u << 17;
    // per-mille mix
    uint32_t p_limit = 480, p_cross = 80, p_market = 20, p_cancel = 120, p_delete = 220 /* rest = replace */;
  };
  explicit OrderGen(Config c) : cfg_(c), rng_(c.seed), next_id_(c.first_id) { live_.reserve(c.max_live); }

  OrderCmd next() {
    OrderCmd c{}; const uint32_t r = rng_() % 1000;
    if ((rng_() & 63) == 0) cfg_.mid += (rng_() % 3) - 1;
    const bool buy = rng_() & 1;
    if (live_.size() < 64 || r < cfg_.p_limit || live_.size() < cfg_.max_live / 8) {   // passive limit
      c.kind = OrderKind::Limit; c.side = buy ? 0 : 1; c.id = next_id_++;
      const uint32_t off = 1 + rng_() % cfg_.depth;
      c.price = buy ? cfg_.mid - off : cfg_.mid + off; c.qty = lot();
      track(c.id);
      return c;
    }
    uint32_t t = cfg_.p_limit;
    if (r < (t += cfg_.p_cross)) {           // aggressive limit crossing a few levels
      c.kind = OrderKind::Limit; c.side = buy ? 0 : 1; c.id = next_id_++;
      const uint32_t off = rng_() % 3;
      c.price = buy ? cfg_.mid + off : cfg_.mid - off; c.qty = lot() * (1 + rng_() % 3);
      track(c.id);
      return c;
    }
    if (r < (t += cfg_.p_market)) { c.kind = OrderKind::Market; c.side = buy ? 0 : 1; c.id = next_id_++; c.qty = lot(); return c; }
    if (r < (t += cfg_.p_cancel)) { c.kind = OrderKind::Cancel; c.id = pick(); c.qty = Qty42OrHalf(); return c; }
    if (r < (t += cfg_.p_delete)) { c.kind = OrderKind::Delete; c.id = take(); return c; }
    c.kind = OrderKind::Replace; c.id = take(); c.id2 = next_id_++; track(c.id2);
    const uint32_t off = 1 + rng_() % cfg_.depth; c.price = buy ? cfg_.mid - off : cfg_.mid + off; c.qty = lot();
    return c;
  }

 private:
  uint32_t lot() { static const uint32_t lots[] = {100, 100, 200, 300, 500, 142, 42, 42}; return lots[rng_() % 8]; }
  uint32_t Qty42OrHalf() { return (rng_() & 3) ? 50 : 42; }
  void track(uint64_t id) { if (live_.size() < cfg_.max_live) live_.push_back(id); }
  uint64_t pick() { return live_[rng_() % live_.size()]; }
  uint64_t take() { const size_t i = rng_() % live_.size(); const uint64_t id = live_[i]; live_[i] = live_.back(); live_.pop_back(); return id; }

  Config cfg_;
  std::mt19937_64 rng_;
  std::vector<uint64_t> live_;
  uint64_t next_id_;
};

}  // namespace tc
