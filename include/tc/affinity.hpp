#pragma once
// Thread placement and memory placement helpers.
//   Linux (UNTESTED here): pthread_setaffinity_np pinning, optional libnuma
//   node binding, madvise(MADV_HUGEPAGE) on large arenas.
//   macOS: there is no user-space CPU pinning on Apple Silicon; we do the
//   best-effort equivalents: THREAD_AFFINITY_POLICY tag (a scheduler hint to
//   keep tagged threads on shared L2) and QOS_CLASS_USER_INTERACTIVE so the
//   thread lands on performance cores. Huge pages: mmap() only.
#include <cstddef>
#include <string>

namespace tc {

struct PinResult { bool pinned; std::string how; };

// Pin the calling thread to `cpu` (Linux) / tag it with affinity set `cpu` and
// raise QoS (macOS). numa_node < 0 = don't bind memory.
PinResult pin_this_thread(int cpu, int numa_node = -1);

// Large arena allocation: 2 MiB aligned, MADV_HUGEPAGE on Linux.
void* alloc_arena(size_t bytes, bool* huge_requested);
void free_arena(void* p, size_t bytes);

const char* platform_name();

}  // namespace tc
