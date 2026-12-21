#pragma once
// NASDAQ TotalView-ITCH 5.0 style binary messages: zero-copy views over the
// packet/file buffer (big-endian fields decoded on access, nothing copied),
// a MoldUDP64 framing parser, and a tiny encoder used by the generator/tests.
//
// Layouts follow the ITCH 5.0 spec (type, stock locate, tracking number,
// 48-bit ns-since-midnight timestamp, then message-specific fields).
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace tc::itch {

// ---- big-endian loads (compile to a single ldr + rev on arm64) -----------
inline uint16_t be16(const uint8_t* p) noexcept { uint16_t v; std::memcpy(&v, p, 2); return __builtin_bswap16(v); }
inline uint32_t be32(const uint8_t* p) noexcept { uint32_t v; std::memcpy(&v, p, 4); return __builtin_bswap32(v); }
inline uint64_t be64(const uint8_t* p) noexcept { uint64_t v; std::memcpy(&v, p, 8); return __builtin_bswap64(v); }
inline uint64_t be48(const uint8_t* p) noexcept {
  return (uint64_t(be16(p)) << 32) | be32(p + 2);
}
inline void put16(uint8_t* p, uint16_t v) noexcept { v = __builtin_bswap16(v); std::memcpy(p, &v, 2); }
inline void put32(uint8_t* p, uint32_t v) noexcept { v = __builtin_bswap32(v); std::memcpy(p, &v, 4); }
inline void put64(uint8_t* p, uint64_t v) noexcept { v = __builtin_bswap64(v); std::memcpy(p, &v, 8); }
inline void put48(uint8_t* p, uint64_t v) noexcept { put16(p, uint16_t(v >> 32)); put32(p + 2, uint32_t(v)); }

// ---- message types and their fixed lengths (ITCH 5.0) ---------------------
enum class Type : char {
  SystemEvent = 'S', StockDirectory = 'R', TradingAction = 'H', RegSho = 'Y',
  MarketParticipant = 'L', MwcbDecline = 'V', MwcbStatus = 'W', IpoQuoting = 'K',
  Luld = 'J', Add = 'A', AddMpid = 'F', Execute = 'E', ExecutePrice = 'C',
  Cancel = 'X', Delete = 'D', Replace = 'U', Trade = 'P', CrossTrade = 'Q',
  BrokenTrade = 'B', Noii = 'I', Rpii = 'N', DirectListing = 'O',
};

// 0 == unknown type. Index by the raw type byte.
struct LengthTable {
  uint8_t v[256] = {};
  constexpr LengthTable() {
    v['S'] = 12; v['R'] = 39; v['H'] = 25; v['Y'] = 20; v['L'] = 26; v['V'] = 35; v['W'] = 12; v['K'] = 28;
    v['J'] = 35; v['A'] = 36; v['F'] = 40; v['E'] = 31; v['C'] = 36; v['X'] = 23; v['D'] = 19; v['U'] = 35;
    v['P'] = 44; v['Q'] = 40; v['B'] = 19; v['I'] = 50; v['N'] = 20; v['O'] = 48;
  }
};
inline constexpr LengthTable kLength{};
inline constexpr size_t length_of(uint8_t type) noexcept { return kLength.v[type]; }

// ---- zero-copy views ------------------------------------------------------
// Every view is a pointer into the caller's buffer. Fields are decoded lazily.
struct Header {
  const uint8_t* p;
  char type() const noexcept { return char(p[0]); }
  uint16_t stock_locate() const noexcept { return be16(p + 1); }
  uint16_t tracking() const noexcept { return be16(p + 3); }
  uint64_t timestamp_ns() const noexcept { return be48(p + 5); }
};
struct SystemEventView : Header {            // 'S', 12 bytes
  char event_code() const noexcept { return char(p[11]); }
};
struct StockDirectoryView : Header {         // 'R', 39 bytes
  std::string_view stock() const noexcept { return {reinterpret_cast<const char*>(p + 11), 8}; }
  char market_category() const noexcept { return char(p[19]); }
  uint32_t round_lot() const noexcept { return be32(p + 22); }
};
struct AddView : Header {                    // 'A' 36 bytes / 'F' 40 bytes
  uint64_t order_ref() const noexcept { return be64(p + 11); }
  char side() const noexcept { return char(p[19]); }            // 'B' / 'S'
  uint32_t shares() const noexcept { return be32(p + 20); }
  std::string_view stock() const noexcept { return {reinterpret_cast<const char*>(p + 24), 8}; }
  uint32_t price() const noexcept { return be32(p + 32); }      // 4 implied decimals
  std::string_view mpid() const noexcept { return {reinterpret_cast<const char*>(p + 36), 4}; }  // 'F' only
};
struct ExecuteView : Header {                // 'E' 31 bytes
  uint64_t order_ref() const noexcept { return be64(p + 11); }
  uint32_t shares() const noexcept { return be32(p + 19); }
  uint64_t match_number() const noexcept { return be64(p + 23); }
};
struct ExecutePriceView : ExecuteView {      // 'C' 36 bytes
  char printable() const noexcept { return char(p[31]); }
  uint32_t price() const noexcept { return be32(p + 32); }
};
struct CancelView : Header {                 // 'X' 23 bytes
  uint64_t order_ref() const noexcept { return be64(p + 11); }
  uint32_t shares() const noexcept { return be32(p + 19); }
};
struct DeleteView : Header {                 // 'D' 19 bytes
  uint64_t order_ref() const noexcept { return be64(p + 11); }
};
struct ReplaceView : Header {                // 'U' 35 bytes
  uint64_t old_order_ref() const noexcept { return be64(p + 11); }
  uint64_t new_order_ref() const noexcept { return be64(p + 19); }
  uint32_t shares() const noexcept { return be32(p + 27); }
  uint32_t price() const noexcept { return be32(p + 31); }
};
struct TradeView : Header {                  // 'P' 44 bytes (non-displayable)
  uint64_t order_ref() const noexcept { return be64(p + 11); }
  char side() const noexcept { return char(p[19]); }
  uint32_t shares() const noexcept { return be32(p + 20); }
  std::string_view stock() const noexcept { return {reinterpret_cast<const char*>(p + 24), 8}; }
  uint32_t price() const noexcept { return be32(p + 32); }
  uint64_t match_number() const noexcept { return be64(p + 36); }
};

// ---- decoder ---------------------------------------------------------------
// Visitor concept: on_system_event / on_stock_directory / on_add / on_execute /
// on_execute_price / on_cancel / on_delete / on_replace / on_trade / on_other.
// Returns the message length consumed, or 0 if `len` is too short / unknown.
template <class V>
inline size_t decode_one(const uint8_t* p, size_t len, V& v) noexcept {
  if (len == 0) return 0;
  const size_t n = length_of(p[0]);
  if (n == 0 || n > len) return 0;
  switch (p[0]) {
    case 'A': case 'F': v.on_add(AddView{p}); break;
    case 'D': v.on_delete(DeleteView{p}); break;
    case 'X': v.on_cancel(CancelView{p}); break;
    case 'U': v.on_replace(ReplaceView{p}); break;
    case 'E': v.on_execute(ExecuteView{p}); break;
    case 'C': v.on_execute_price(ExecutePriceView{p}); break;
    case 'P': v.on_trade(TradeView{p}); break;
    case 'S': v.on_system_event(SystemEventView{p}); break;
    case 'R': v.on_stock_directory(StockDirectoryView{p}); break;
    default:  v.on_other(Header{p}); break;
  }
  return n;
}

// File framing used by the NASDAQ sample files: each message is prefixed by a
// 2-byte big-endian length. Returns bytes consumed; stops at a partial tail.
template <class V>
inline size_t decode_file_stream(const uint8_t* buf, size_t len, V& v, uint64_t* msgs = nullptr) noexcept {
  size_t off = 0; uint64_t n = 0;
  while (off + 2 <= len) {
    const size_t mlen = be16(buf + off);
    if (off + 2 + mlen > len) break;
    decode_one(buf + off + 2, mlen, v);
    off += 2 + mlen; ++n;
  }
  if (msgs) *msgs = n;
  return off;
}

// ---- MoldUDP64 framing -----------------------------------------------------
// packet = session[10] | sequence u64 | count u16 | count * (len u16 | msg)
// count == 0xFFFF marks end-of-session, count == 0 is a heartbeat.
struct MoldHeader {
  static constexpr size_t kSize = 20;
  const uint8_t* p;
  std::string_view session() const noexcept { return {reinterpret_cast<const char*>(p), 10}; }
  uint64_t sequence() const noexcept { return be64(p + 10); }
  uint16_t count() const noexcept { return be16(p + 18); }
};
// Walks a MoldUDP64 packet; calls fn(seq, msg_ptr, msg_len) per message.
// Returns the number of messages visited (0 for heartbeat / malformed).
template <class Fn>
inline uint32_t for_each_mold_message(const uint8_t* pkt, size_t len, Fn&& fn) noexcept {
  if (len < MoldHeader::kSize) return 0;
  MoldHeader h{pkt};
  const uint16_t cnt = h.count();
  if (cnt == 0 || cnt == 0xFFFF) return 0;
  uint64_t seq = h.sequence();
  size_t off = MoldHeader::kSize; uint32_t n = 0;
  for (uint16_t i = 0; i < cnt && off + 2 <= len; ++i) {
    const size_t mlen = be16(pkt + off);
    if (off + 2 + mlen > len) break;
    fn(seq + i, pkt + off + 2, mlen);
    off += 2 + mlen; ++n;
  }
  return n;
}
inline void write_mold_header(uint8_t* p, std::string_view session, uint64_t seq, uint16_t count) noexcept {
  std::memset(p, ' ', 10);
  std::memcpy(p, session.data(), session.size() < 10 ? session.size() : 10);
  put64(p + 10, seq); put16(p + 18, count);
}

// ---- encoder (generator + tests) -------------------------------------------
struct Encoder {
  uint8_t* out;
  size_t cap;
  size_t len = 0;

  uint8_t* begin(char type, uint16_t locate, uint16_t tracking, uint64_t ts) noexcept {
    const size_t n = length_of(uint8_t(type));
    if (len + 2 + n > cap) return nullptr;
    uint8_t* m = out + len + 2;
    put16(out + len, uint16_t(n));
    m[0] = uint8_t(type); put16(m + 1, locate); put16(m + 3, tracking); put48(m + 5, ts);
    len += 2 + n;
    return m;
  }
  bool system_event(uint16_t loc, uint64_t ts, char code) noexcept {
    uint8_t* m = begin('S', loc, 0, ts); if (!m) return false; m[11] = uint8_t(code); return true;
  }
  bool stock_directory(uint16_t loc, uint64_t ts, std::string_view stock) noexcept {
    uint8_t* m = begin('R', loc, 0, ts); if (!m) return false;
    std::memset(m + 11, ' ', 28); std::memcpy(m + 11, stock.data(), stock.size() < 8 ? stock.size() : 8);
    m[19] = 'Q'; m[20] = 'N'; put32(m + 22, 100); m[26] = 'N'; m[27] = 'C'; m[28] = 'N'; m[29] = 'N';
    m[30] = ' '; m[31] = 'N'; m[32] = 'N'; m[33] = 'N'; m[34] = 'N'; put32(m + 35, 1); return true;
  }
  bool add(uint16_t loc, uint64_t ts, uint64_t ref, char side, uint32_t shares, std::string_view stock, uint32_t price) noexcept {
    uint8_t* m = begin('A', loc, 0, ts); if (!m) return false;
    put64(m + 11, ref); m[19] = uint8_t(side); put32(m + 20, shares);
    std::memset(m + 24, ' ', 8); std::memcpy(m + 24, stock.data(), stock.size() < 8 ? stock.size() : 8);
    put32(m + 32, price); return true;
  }
  bool execute(uint16_t loc, uint64_t ts, uint64_t ref, uint32_t shares, uint64_t match) noexcept {
    uint8_t* m = begin('E', loc, 0, ts); if (!m) return false;
    put64(m + 11, ref); put32(m + 19, shares); put64(m + 23, match); return true;
  }
  bool cancel(uint16_t loc, uint64_t ts, uint64_t ref, uint32_t shares) noexcept {
    uint8_t* m = begin('X', loc, 0, ts); if (!m) return false;
    put64(m + 11, ref); put32(m + 19, shares); return true;
  }
  bool del(uint16_t loc, uint64_t ts, uint64_t ref) noexcept {
    uint8_t* m = begin('D', loc, 0, ts); if (!m) return false; put64(m + 11, ref); return true;
  }
  bool replace(uint16_t loc, uint64_t ts, uint64_t old_ref, uint64_t new_ref, uint32_t shares, uint32_t price) noexcept {
    uint8_t* m = begin('U', loc, 0, ts); if (!m) return false;
    put64(m + 11, old_ref); put64(m + 19, new_ref); put32(m + 27, shares); put32(m + 31, price); return true;
  }
  bool trade(uint16_t loc, uint64_t ts, char side, uint32_t shares, std::string_view stock, uint32_t price, uint64_t match) noexcept {
    uint8_t* m = begin('P', loc, 0, ts); if (!m) return false;
    put64(m + 11, 0); m[19] = uint8_t(side); put32(m + 20, shares);
    std::memset(m + 24, ' ', 8); std::memcpy(m + 24, stock.data(), stock.size() < 8 ? stock.size() : 8);
    put32(m + 32, price); put64(m + 36, match); return true;
  }
};

// A visitor that ignores everything; derive from it and override what you need.
struct NullVisitor {
  void on_system_event(SystemEventView) noexcept {}
  void on_stock_directory(StockDirectoryView) noexcept {}
  void on_add(AddView) noexcept {}
  void on_execute(ExecuteView) noexcept {}
  void on_execute_price(ExecutePriceView) noexcept {}
  void on_cancel(CancelView) noexcept {}
  void on_delete(DeleteView) noexcept {}
  void on_replace(ReplaceView) noexcept {}
  void on_trade(TradeView) noexcept {}
  void on_other(Header) noexcept {}
};

const char* type_name(char t) noexcept;

}  // namespace tc::itch
