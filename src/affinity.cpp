#include "tc/affinity.hpp"

#include <pthread.h>
#include <sys/mman.h>

#include <cstdlib>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <mach/thread_act.h>
#include <sys/qos.h>
#endif
#if defined(__linux__)
#include <sched.h>
#if TC_HAVE_NUMA
#include <numa.h>
#endif
#endif

namespace tc {

PinResult pin_this_thread(int cpu, int numa_node) {
#if defined(__linux__)
  cpu_set_t set; CPU_ZERO(&set); CPU_SET(cpu, &set);
  const int rc = pthread_setaffinity_np(pthread_self(), sizeof set, &set);
  std::string how = rc == 0 ? "pthread_setaffinity_np" : "pthread_setaffinity_np failed";
#if TC_HAVE_NUMA
  if (numa_node >= 0 && numa_available() >= 0) { numa_set_preferred(numa_node); how += "+numa_set_preferred"; }
#else
  (void)numa_node;
#endif
  return {rc == 0, how};
#elif defined(__APPLE__)
  (void)numa_node;
  // Affinity tag: threads with the same tag are scheduled to share an L2 (hint only).
  thread_affinity_policy_data_t pol{cpu + 1};
  const kern_return_t kr = thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_AFFINITY_POLICY,
                                             reinterpret_cast<thread_policy_t>(&pol), THREAD_AFFINITY_POLICY_COUNT);
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
  return {false, kr == KERN_SUCCESS ? "macOS affinity tag + QOS_CLASS_USER_INTERACTIVE (hint, not a pin)"
                                    : "macOS: affinity tag unsupported on Apple Silicon; QOS_CLASS_USER_INTERACTIVE only"};
#else
  (void)cpu; (void)numa_node;
  return {false, "unsupported platform"};
#endif
}

void* alloc_arena(size_t bytes, bool* huge_requested) {
  constexpr size_t kHuge = 2u << 20;
  bytes = (bytes + kHuge - 1) & ~(kHuge - 1);
  void* p = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED) return nullptr;
  bool huge = false;
#if defined(__linux__) && defined(MADV_HUGEPAGE)
  huge = ::madvise(p, bytes, MADV_HUGEPAGE) == 0;
#endif
  if (huge_requested) *huge_requested = huge;
  return p;
}
void free_arena(void* p, size_t bytes) {
  constexpr size_t kHuge = 2u << 20;
  bytes = (bytes + kHuge - 1) & ~(kHuge - 1);
  if (p) ::munmap(p, bytes);
}

const char* platform_name() {
#if defined(__APPLE__)
  return "macOS";
#elif defined(__linux__)
  return "Linux";
#else
  return "other";
#endif
}

}  // namespace tc
