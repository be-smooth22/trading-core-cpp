// Property-based tests (RapidCheck) on order-book invariants.
#include <gtest/gtest.h>
#include <rapidcheck.h>
#include <rapidcheck/gtest.h>

#include <map>
#include <vector>

#include "tc/book.hpp"

using namespace tc;

namespace {
struct Cmd { uint8_t kind; uint8_t side; uint32_t price; uint32_t qty; uint32_t ref; };
}  // namespace

namespace rc {
template <> struct Arbitrary<Cmd> {
  static Gen<Cmd> arbitrary() {
    return gen::build<Cmd>(
        gen::set(&Cmd::kind, gen::inRange<uint8_t>(0, 5)),      // 0 limit,1 market,2 cancel,3 delete,4 replace
        gen::set(&Cmd::side, gen::inRange<uint8_t>(0, 2)),
        gen::set(&Cmd::price, gen::inRange<uint32_t>(90, 111)),  // tight band -> lots of crossing
        gen::set(&Cmd::qty, gen::inRange<uint32_t>(1, 300)),
        gen::set(&Cmd::ref, gen::inRange<uint32_t>(0, 64)));
  }
};
}  // namespace rc

namespace {
// Runs a command list against the book, tracking ids and the "ground truth" of total traded qty per side.
struct Harness {
  Book book{1u << 12};
  std::vector<OrderId> ids;
  OrderId next = 1;
  uint64_t traded_buy = 0, traded_sell = 0;
  std::map<OrderId, uint64_t> filled_by_id;

  void step(const Cmd& c) {
    const Side s = Side(c.side);
    switch (c.kind) {
      case 0: book.add_limit(next, s, c.price, c.qty); ids.push_back(next++); break;
      case 1: book.add_market(next++, s, c.qty); break;
      case 2: if (!ids.empty()) book.cancel(ids[c.ref % ids.size()], c.qty); break;
      case 3: if (!ids.empty()) book.remove(ids[c.ref % ids.size()]); break;
      default: if (!ids.empty()) { book.replace(ids[c.ref % ids.size()], next, c.price, c.qty); ids.push_back(next++); } break;
    }
    for (const Fill& f : book.fills) {
      RC_ASSERT(f.qty > 0);
      RC_ASSERT(f.price >= 90u && f.price <= 110u);
      if (f.taker_side == Side::Buy) traded_buy += f.qty; else traded_sell += f.qty;
      filled_by_id[f.taker] += f.qty; filled_by_id[f.maker] += f.qty;
    }
    book.fills.clear();
  }
};
}  // namespace

RC_GTEST_PROP(BookProps, InvariantsHoldAfterEveryCommand, (const std::vector<Cmd>& cmds)) {
  Harness h;
  for (const Cmd& c : cmds) {
    h.step(c);
    const char* bad = h.book.check_invariants();   // best bid < best ask, level qty == sum, counts, links, id map
    RC_ASSERT_FALSE(bad != nullptr);
  }
}

RC_GTEST_PROP(BookProps, NoResidualCrossAndNoNegativeQty, (const std::vector<Cmd>& cmds)) {
  Harness h;
  for (const Cmd& c : cmds) {
    h.step(c);
    if (h.book.has_bid() && h.book.has_ask()) RC_ASSERT(h.book.best_bid() < h.book.best_ask());
    for (OrderId id : h.ids) if (const Order* o = h.book.find(id)) RC_ASSERT(o->qty > 0);
  }
}

RC_GTEST_PROP(BookProps, TotalFilledMatchesBothSides, (const std::vector<Cmd>& cmds)) {
  // every fill has one buyer and one seller: taker-side sums must equal the
  // maker-side sums, i.e. sum over fills of qty counted once per side.
  Harness h; uint64_t sum_fill_qty = 0, sum_maker_side = 0;
  for (const Cmd& c : cmds) {
    const uint64_t before = h.traded_buy + h.traded_sell;
    h.step(c);
    sum_fill_qty += (h.traded_buy + h.traded_sell) - before;
  }
  for (auto& [id, q] : h.filled_by_id) sum_maker_side += q;
  RC_ASSERT(sum_maker_side == 2 * sum_fill_qty);   // each fill credited to exactly two ids
}

RC_GTEST_PROP(BookProps, CancelAfterFillIsIdempotentAndNotFound, (const std::vector<Cmd>& cmds)) {
  Harness h;
  for (const Cmd& c : cmds) h.step(c);
  for (OrderId id : h.ids) {
    if (h.book.find(id)) continue;                                // still resting: skip
    RC_ASSERT(h.book.cancel(id, 1) == Status::NotFound);         // gone (filled/deleted): cancel is a no-op
    RC_ASSERT(h.book.remove(id) == Status::NotFound);
  }
  RC_ASSERT(h.book.check_invariants() == nullptr);
}

RC_GTEST_PROP(BookProps, LevelQtyEqualsSumOfOrders, (const std::vector<Cmd>& cmds)) {
  Harness h;
  for (const Cmd& c : cmds) h.step(c);
  for (int s = 0; s < 2; ++s)
    for (uint32_t p = 85; p < 116; ++p) {
      const Level& L = h.book.level(Side(s), p);
      uint64_t q = 0; uint32_t n = 0;
      for (uint32_t ix = L.head; ix != kNil; ix = h.book.at(ix).next) { q += h.book.at(ix).qty; ++n; }
      RC_ASSERT(q == L.qty); RC_ASSERT(n == L.count);
    }
}
