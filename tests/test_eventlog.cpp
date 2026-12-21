#include <gtest/gtest.h>

#include <cstdio>
#include <string>

#include "tc/engine.hpp"
#include "tc/eventlog.hpp"
#include "tc/gen.hpp"
#include "tc/ordergen.hpp"

using namespace tc;

namespace {
struct RunOut { uint64_t digest, events, fills; long long failed_at; };

// record N mixed events to `path` (write-ahead) and run the engine over them
RunOut record(const std::string& path, uint64_t n, bool bug, uint64_t check_every) {
  EventLogWriter log(path, 5);
  Engine e(1u << 16); e.set_bug_injection(bug);
  OrderGen::Config oc; oc.seed = 5; oc.max_live = 4096; OrderGen og(oc);
  ItchGenerator::Config ic; ic.seed = 9; ic.symbols = 1; ic.max_live_orders = 2048; ItchGenerator ig(ic);
  std::vector<uint8_t> buf(128); long long failed = -1;
  for (uint64_t i = 0; i < n; ++i) {
    const uint64_t ts = 1000 + i * 7;
    if (i % 3 == 0) {
      itch::Encoder enc{buf.data(), buf.size()}; ig.next(enc);
      const uint16_t len = itch::be16(buf.data());
      log.append_feed(ts, buf.data() + 2, len); e.apply(Record{EventType::Feed, ts, buf.data() + 2, len});
    } else if (i % 101 == 0) {
      log.append_tick(ts); e.apply(Record{EventType::Tick, ts, nullptr, 0});
    } else {
      const OrderCmd c = og.next();
      log.append_order(ts, c); e.apply(Record{EventType::Order, ts, reinterpret_cast<const uint8_t*>(&c), sizeof c});
    }
    if (failed < 0 && check_every && (i + 1) % check_every == 0 && e.check_invariants()) failed = (long long)(i + 1);
  }
  log.flush();
  return {e.digest(), e.events(), e.fills(), failed};
}
RunOut replay(const std::string& path, bool bug, uint64_t check_every) {
  EventLogReader log(path);
  Engine e(1u << 16); e.set_bug_injection(bug);
  long long failed = -1; uint64_t i = 0;
  log.for_each([&](const Record& r) { e.apply(r); ++i; if (failed < 0 && check_every && i % check_every == 0 && e.check_invariants()) failed = (long long)i; });
  return {e.digest(), e.events(), e.fills(), failed};
}
}  // namespace

TEST(EventLog, ReplayIsBitExact) {
  const std::string p = "/tmp/tc_test_log.bin";
  const RunOut a = record(p, 50'000, false, 500);
  const RunOut b = replay(p, false, 500);
  EXPECT_EQ(a.events, 50'000u); EXPECT_EQ(a.events, b.events);
  EXPECT_EQ(a.fills, b.fills); EXPECT_GT(a.fills, 0u);
  EXPECT_EQ(a.digest, b.digest);
  EXPECT_EQ(a.failed_at, -1); EXPECT_EQ(b.failed_at, -1);
  EventLogReader r(p); EXPECT_EQ(r.header().seed, 5u);
  std::remove(p.c_str());
}

TEST(EventLog, InjectedBugReproducesAtSameIndex) {
  const std::string p = "/tmp/tc_test_log_bug.bin";
  const RunOut a = record(p, 50'000, true, 100);
  ASSERT_GT(a.failed_at, 0) << "the injected bug never triggered";
  const RunOut b = replay(p, true, 100);
  EXPECT_EQ(b.failed_at, a.failed_at);
  EXPECT_EQ(b.digest, a.digest);
  const RunOut c = replay(p, false, 100);   // same log, bug fixed -> clean
  EXPECT_EQ(c.failed_at, -1);
  EXPECT_NE(c.digest, a.digest);
  std::remove(p.c_str());
}

TEST(EventLog, BadMagicRejected) {
  const std::string p = "/tmp/tc_test_bad.bin";
  std::FILE* f = std::fopen(p.c_str(), "wb"); std::fputs("not a log, not at all, really not", f); std::fclose(f);
  EXPECT_THROW(EventLogReader r(p), std::runtime_error);
  std::remove(p.c_str());
}
