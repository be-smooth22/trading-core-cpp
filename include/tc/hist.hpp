#pragma once
// Fixed-bucket latency histogram (1 ns buckets up to `kLinear`, then log2
// sub-buckets) with percentile queries and CSV/JSON dump. No allocation after
// construction; recording is a couple of instructions.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace tc {

class Histogram {
 public:
  static constexpr uint32_t kLinear = 4096;   // 1 ns resolution below 4096 ns
  static constexpr uint32_t kLogBuckets = 32 * 16;  // 16 sub-buckets per power of two

  Histogram() : lin_(kLinear, 0), log_(kLogBuckets, 0) {}

  void record(uint64_t ns) noexcept {
    ++count_;
    sum_ += ns;
    if (ns > max_) max_ = ns;
    if (ns < kLinear) {
      ++lin_[ns];
    } else {
      const uint32_t e = 63 - __builtin_clzll(ns);              // floor(log2)
      const uint32_t sub = (ns >> (e - 4)) & 15;                // 4 mantissa bits
      ++log_[std::min<uint32_t>(e * 16 + sub, kLogBuckets - 1)];
    }
  }
  uint64_t count() const noexcept { return count_; }
  uint64_t max() const noexcept { return max_; }
  double mean() const noexcept { return count_ ? double(sum_) / double(count_) : 0.0; }

  // value at percentile p in [0,100]
  uint64_t percentile(double p) const noexcept {
    if (count_ == 0) return 0;
    uint64_t target = static_cast<uint64_t>(std::ceil(p / 100.0 * double(count_)));
    if (target == 0) target = 1;
    uint64_t acc = 0;
    for (uint32_t i = 0; i < kLinear; ++i) {
      acc += lin_[i];
      if (acc >= target) return i;
    }
    for (uint32_t b = 0; b < kLogBuckets; ++b) {
      acc += log_[b];
      if (acc >= target) {
        const uint32_t e = b / 16, sub = b % 16;
        return (1ULL << e) | (uint64_t(sub) << (e - 4));  // bucket lower bound
      }
    }
    return max_;
  }

  void merge(const Histogram& o) noexcept {
    for (size_t i = 0; i < lin_.size(); ++i) lin_[i] += o.lin_[i];
    for (size_t i = 0; i < log_.size(); ++i) log_[i] += o.log_[i];
    count_ += o.count_; sum_ += o.sum_; max_ = std::max(max_, o.max_);
  }

  // Compact CSV: lower_bound_ns,count (only non-empty buckets)
  void write_csv(const std::string& path) const {
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return;
    std::fprintf(f, "lower_ns,count\n");
    for (uint32_t i = 0; i < kLinear; ++i)
      if (lin_[i]) std::fprintf(f, "%u,%llu\n", i, (unsigned long long)lin_[i]);
    for (uint32_t b = 0; b < kLogBuckets; ++b)
      if (log_[b]) {
        const uint32_t e = b / 16, sub = b % 16;
        std::fprintf(f, "%llu,%llu\n",
                     (unsigned long long)((1ULL << e) | (uint64_t(sub) << (e - 4))),
                     (unsigned long long)log_[b]);
      }
    std::fclose(f);
  }

  std::string summary_json(const char* name) const {
    char buf[512];
    std::snprintf(buf, sizeof buf,
        "{\"name\":\"%s\",\"count\":%llu,\"mean_ns\":%.1f,\"p50_ns\":%llu,\"p90_ns\":%llu,"
        "\"p99_ns\":%llu,\"p999_ns\":%llu,\"p9999_ns\":%llu,\"max_ns\":%llu}",
        name, (unsigned long long)count_, mean(),
        (unsigned long long)percentile(50), (unsigned long long)percentile(90),
        (unsigned long long)percentile(99), (unsigned long long)percentile(99.9),
        (unsigned long long)percentile(99.99), (unsigned long long)max_);
    return buf;
  }

 private:
  std::vector<uint64_t> lin_, log_;
  uint64_t count_ = 0, sum_ = 0, max_ = 0;
};

}  // namespace tc
