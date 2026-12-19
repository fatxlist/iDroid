// SPDX-License-Identifier: GPL-3.0-or-later

// Guest threads: pthreads (bsdthread_create/terminate) and the workqueue
// (workq_kernreturn), each a host thread running guest code natively.
#pragma once
#include <fcntl.h>
#include <cstdint>
#include <ucontext.h>

#include "trap.h"

namespace idroid::threads {

struct GuestRegs {
  uint64_t x[8];
  uint64_t sp, pc, x18;
};

// Values from bsdthread_register.
struct Registration {
  uint64_t thread_start, wqthread, pthread_size;
  uint64_t dispatchqueue_offset;
  uint32_t tsd_offset;
  uint32_t mach_thread_self_offset;  // the kernel stores the thread port in this TSD slot
};
extern Registration g_reg;

// arm_thread_state64 (mach/arm/_structs.h): x0..x28, fp, lr, sp, pc, cpsr, flags.
struct GuestState {
  uint64_t x[29];
  uint64_t fp, lr, sp, pc;
  uint32_t cpsr, flags;
};
static_assert(sizeof(GuestState) == 68 * 4, "ARM_THREAD_STATE64_COUNT words");

// Publishes a guest thread's port before returning, or returns a host pthread error.
// `suspended`: the thread waits for thread_resume before it runs guest code (PTHREAD_START_SUSPENDED).
// `initial_qos`: XNU THREAD_QOS_* class (0..6) decoded from bsdthread_create flags.
int spawn(const GuestRegs& r, uint32_t thread_port, bool suspended = false, uint8_t initial_qos = 0);
// thread_create_running: a thread of no pthread, starting at the state given (TSD base 0, as
// XNU leaves TPIDRRO_EL0 of a thread it makes). Same contract as spawn.
int spawn_state(const GuestState& st, uint32_t thread_port);

trap::Sys bsdthread_create(trap::Ctx& c, const uint64_t* a);
trap::Sys bsdthread_terminate(trap::Ctx& c, const uint64_t* a);
trap::Sys workq_kernreturn(trap::Ctx& c, const uint64_t* a);

// In a forked child (single host thread): rebuild locks and forget the parent's
// workqueue and thread slots.
void reset_after_fork();
// On execve (where sibling host threads are not stopped yet): forget the old image's
// workqueue under lock without reconstructing scheduling locks or recycling live slots.
void reset_on_exec();
// exec: other guest threads of the process end.
void kill_others();

// iOS's quality of service as host niceness and E-core affinity (--no-qos-nice: off).
extern bool g_qos_nice;
// True when host niceness or E-core affinity pinning is enabled (set once in qos_nice_init).
extern bool g_qos_sched_active;
// Per-thread cached process bg_clamp state (-1 unknown/needs sync, 0 unclamped, 1 clamped).
extern constinit thread_local int8_t t_applied_bg_clamp;
// main: the niceness the process started with and RLIMIT_NICE ceiling.
void qos_nice_init();
// The calling thread's niceness/affinity for XNU thread QoS `qos` (1 maintenance .. 6 user
// interactive; 0: none, the process's own).
void qos_nice_apply(uint32_t qos);
// The calling thread is background (setpriority PRIO_DARWIN_THREAD, PRIO_DARWIN_BG) or not.
void qos_nice_background(bool background);
bool qos_nice_is_background();
// Re-evaluate scheduling for the calling thread or all live threads in this process.
void qos_nice_refresh();
void qos_nice_refresh_process();
// Slow path for cross-process bg_clamp transitions; prefer qos_nice_sync_process_clamp().
void qos_nice_sync_process_clamp_slow();
// Fast-path trap check when caller already verified g_qos_sched_active.
inline void qos_nice_sync_process_clamp_active(bool bg_clamp) {
  const int8_t cur = bg_clamp ? 1 : 0;
  if (__builtin_expect(t_applied_bg_clamp != cur, 0)) qos_nice_sync_process_clamp_slow();
}
// Fast-path trap check: skips all work when host QoS scheduling is inactive, and only enters
// the slow path when process bg_clamp changed cross-process.
inline void qos_nice_sync_process_clamp(bool bg_clamp) {
  if (!g_qos_sched_active) return;
  qos_nice_sync_process_clamp_active(bg_clamp);
}
// Record/reset the main thread's port and scheduling state on exec or fork.
void qos_nice_on_exec(uint32_t thread_port, const char* path);
void qos_nice_register_port(uint32_t thread_port);

// Darwin bsdthread_ctl QoS and override handlers (kernel/bsd.cpp).
uint32_t bsdthread_ctl_get_qos(uint32_t kport);
void bsdthread_ctl_qos_override_start(uint32_t kport, uint64_t pthread_priority, uint64_t resource);
void bsdthread_ctl_qos_override_end(uint32_t kport, uint64_t resource);
void bsdthread_ctl_set_self(uint64_t pthread_priority, uint64_t flags);
void bsdthread_ctl_qos_override_reset();
void bsdthread_ctl_qos_override_dispatch(uint32_t kport, uint64_t pthread_priority);

// The workqueue kqueue has deliverable events: make sure a worker will collect them.
void kevent_request(bool manager);
// A workloop has events or a thread request: make sure a thread will serve it.
void workloop_request(uint64_t id, int32_t qos);

// Active constrained-worker tracking (installed by threads.cpp; null in standalone host
// unit tests that link shm/kevent/bsd modules without threads.cpp). Entering a blocking
// host wait on a constrained worker releases its runnable concurrency slot and wakes a
// queued constrained request so capping runnable workers near ncpu cannot deadlock.
inline thread_local bool t_constrained_worker = false;
inline void (*g_blocking_enter)(bool*) = nullptr;
inline void (*g_blocking_leave)(bool) = nullptr;

// Returns true iff this constrained worker's descriptor may block (checks O_NONBLOCK only
// on constrained workers so non-constrained threads pay zero fcntl overhead).
inline bool fd_may_block(int fd) {
  if (__builtin_expect(!t_constrained_worker || g_blocking_enter == nullptr, 1)) return false;
  const int fl = fcntl(fd, F_GETFL);
  return fl >= 0 && !(fl & O_NONBLOCK);
}

struct BlockingGuard {
  bool active = false;
  explicit BlockingGuard(bool may_block = true) {
    if (__builtin_expect(may_block && t_constrained_worker && g_blocking_enter != nullptr, 0))
      g_blocking_enter(&active);
  }
  ~BlockingGuard() {
    if (__builtin_expect(active && g_blocking_leave != nullptr, 0))
      g_blocking_leave(active);
  }
  BlockingGuard(const BlockingGuard&) = delete;
  BlockingGuard& operator=(const BlockingGuard&) = delete;
};

// Test hooks for deterministic workqueue concurrency and error-path testing.
extern int g_max_active_constrained_override;  // 0 = host ncpu
extern int g_fail_worker_create_count;         // >0: simulate create_host_thread failure
int active_constrained_count();
int worker_count();

}  // namespace idroid::threads
