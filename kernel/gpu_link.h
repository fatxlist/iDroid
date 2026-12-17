// SPDX-License-Identifier: GPL-3.0-or-later

// The link between ikernel and the GPU's host process (--gpu SOCKET): a guest process's calls
// on reims-vgpu's accelerator client, carried as they are to the process that holds the device
// and does the accelerator kext's part for it (the control ring, the region's blocks, the
// queues' wakes). Plain C++ with no header of ikernel's, so the host builds it too.
//
// A SOCK_SEQPACKET unix socket, one request and one reply a packet, little-endian. A guest
// process holds as many connections as it has calls in flight: its first opens its client
// (kOpen), the others join it (kAttach). The client lives until one of its connections ends,
// which is the process's close of it, or its death.
#pragma once
#include <atomic>
#include <climits>
#include <cstdint>
#include <cstring>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

namespace idroid::gpulink {

inline constexpr uint32_t kMagic = 0x4b4c4749;  // "IGLK"
inline constexpr uint32_t kScalars = 16;
inline constexpr uint32_t kStructMax = 64 * 1024;

enum Op : uint32_t {
  // The device, before any client: the reply's bytes are a device record (kernel/gpu.cpp).
  kHello = 1,
  // A new client. The reply carries its number and key, and the region's file as SCM_RIGHTS.
  kOpen = 2,
  // This connection is `client`'s too, where `key` is its key.
  kAttach = 3,
  // A call of the client's: `selector`, the scalars in, the struct in after the request.
  kMethod = 4,

  // Shared events across processes, as reims-vgpu's kext carries them: a port of the kext's
  // (its 'RGSE' user client) that a process opens for an event of its own, which names the
  // event device-wide (Export) and of which any process that holds the port makes an event of
  // its own (Import). The port is ikernel's; its name is the host's.
  //
  // A new port: out[0] its name, which no other port has. Of no client.
  kEventPort = 5,
  // The port's Export, a call of the client's: in[0] the port's name, then the context, the
  // event's id and the listen queue's, as the kext's selector 10 takes them; out[0] the
  // device's status.
  kEventExport = 6,
  // The port's Import, a call of the client's: in as Export's (the kext's selector 11);
  // out[0] the device's status, out[1] the event's value.
  kEventImport = 7,
  // No process holds the port in[0] names. Of no client.
  kEventUnname = 8,

  // The display's part in a swap, which a phone's framebuffer driver does with the events its
  // swap names: it waits for one to reach a value before it shows the swap's surface, and
  // sets one once the surface is off the glass. Of no client; the host holds the events.
  //
  // Returns once the event of port in[0] is at least in[1], or after in[2] milliseconds
  // (kIOReturnTimeout): out[0] its value.
  kEventWait = 9,
  // Sets the event of port in[0] to in[1].
  kEventSignal = 10,
  // Shows the surface in[0] names (an IOSurface's id, as the textures made of it name it) on
  // the display, from the GPU's own picture of it, with no copy (kernel/display_link.h).
  // kIOReturnUnsupported where nothing takes the host's pictures now: the caller shows the
  // surface's pages itself. out[0] is 1 where the picture is in the display's own buffer as
  // the call returns (the host's window drew it, a copy on the GPU, ordered before any work
  // on the surface that comes after): the display reads the surface no more, so it may be
  // drawn into again at once, while this picture is still on the screen. in[1], where nonzero,
  // is when the compositor gave the swap (its SwapEnd, CLOCK_MONOTONIC nanoseconds) and in[2]
  // the panel's refresh period in nanoseconds: the host times its part of the frame, the swap
  // to the window's picture of it, against the refresh (gpu/host/frame_hint.hpp). in[3], where
  // nonzero, is the swap's id: kShown names the swap by it once its picture is on the screen.
  // in[4], where nonzero, is the time the screen is not to show the picture before
  // (CLOCK_MONOTONIC nanoseconds, kernel/frame_pace.h): the host sends it on with the frame
  // (kernel/display_link.h's 'IDTM').
  kPresent = 11,

  // Surfaces in place: the GPU works on an IOSurface's own pages (reims-vgpu's surface blocks,
  // cached), which then are bytes of one file of the host's, the surface RAM, that ikernel
  // allocates every surface from. A surface block's call (kMethod, the kext's selector 0x109 in
  // its six-input form) then carries two inputs more: in[6] the offset of the surface's pixels
  // in the surface RAM and in[7] their length, both whole 16 KiB pages.
  //
  // The surface RAM: out[0] its size in bytes, the file as SCM_RIGHTS. kIOReturnUnsupported
  // where the device uses no surface in place. Of no client.
  kSurfaceRam = 12,
  // A CPU's lock of the surface in[0] (an IOSurface's id), in[1] nonzero for one that only
  // reads: returns once the surface's pages hold what the GPU drew, and has the GPU read them
  // again after a lock that writes. Of no client; at once for a surface with no block.
  kSurfaceLock = 13,
  // The surface in[0] is gone from every process: returns once no block names its pages, so
  // they may be another surface's. kIOReturnTimeout where one still does. Of no client.
  kSurfaceGone = 14,

  // One wait, one present and one release, in order. in[0..2] as kPresent,
  // in[3..5] as kEventWait and in[6..7] as kEventSignal; in[8..9], where given, as
  // kPresent's in[3..4]. out[0] is SwapResult.
  // An older host returns kIOReturnUnsupported before touching any event.
  kSwap = 15,
  // The swaps the screen has shown, which a phone's framebuffer driver tells the compositor of
  // (its frame info, kernel/iokit.cpp): returns once the app that shows the display's pictures
  // has said so of one (kernel/display_link.h's 'IDPT'), or after in[0] milliseconds. out[0] is
  // how many swaps follow (0 after the wait), kShownMax at most, three scalars each, oldest
  // first: the id its present gave (kPresent's in[3]), when its picture was on the glass
  // (CLOCK_MONOTONIC nanoseconds), and how long before that the screen's compositor took the
  // picture (nanoseconds, 0 where it is not known). A swap is told of once, to whoever asks
  // first; one whose picture never reached the glass, never. kIOReturnUnsupported where nothing
  // shows the host's pictures. Of no client.
  kShown = 16,

  // The calling process's thread in[0] (a host thread id) carries iOS's frames: the
  // compositor's render thread, or the main thread of a process spawned as an app. The host
  // puts it under the frame's performance hint with the threads of its own that carry the frame
  // (gpu/host/frame_hint.hpp). kIOReturnBadArgument where the thread is not the caller's. Of no
  // client.
  kFrameThread = 17,

  // Upgrade this SOCK_SEQPACKET connection to a shared-memory futex channel (ShmChannel):
  // out[0] = sizeof(ShmChannel), with the memfd passed via SCM_RIGHTS. After a successful
  // reply, all subsequent requests on this connection run lock-free over the shared mapping.
  // Returns kIOReturnUnsupported on older hosts.
  kShmChannel = 18,
};
inline constexpr uint32_t kShownMax = 5;

enum class SwapResult : uint64_t {
  Separate,    // use the three individual requests
  WaitFailed,  // the render wait failed
  Panel,       // waited, host declined the picture
  Held,        // host still needs the surface
  Copied,      // caller must send the release
  Released,    // host sent the release after copying
};

// The host may release a surface only once the window has its own copy.
template <class Wait, class Present, class Signal>
SwapResult run_swap(Wait wait, Present present, Signal signal, bool ordered_copy = false) {
  // A device that queues the copy behind all writers supplies the ordering itself.
  // The CPU panel still needs the producer event if the device declines the picture.
  if (!ordered_copy && !wait()) return SwapResult::WaitFailed;
  uint64_t copied = 0;
  if (!present(&copied)) {
    if (ordered_copy && !wait()) return SwapResult::WaitFailed;
    return SwapResult::Panel;
  }
  if (!copied) return SwapResult::Held;
  return signal() ? SwapResult::Released : SwapResult::Copied;
}

struct Request {
  uint32_t magic;
  uint32_t op;
  uint64_t client;
  uint64_t key;
  uint32_t selector;
  uint32_t scalars_in;
  uint32_t scalars_out;     // how many the caller asks for
  uint32_t struct_in_size;  // the bytes after this
  uint64_t struct_out_max;
  uint64_t in[kScalars];
};

struct Reply {
  int32_t result;  // an IOReturn
  uint32_t scalars_out;
  uint32_t struct_out_size;  // the bytes after this
  uint32_t reserved;
  uint64_t client;
  uint64_t key;
  // A block of the region the client now holds, to map at its window's base + the offset;
  // a size of 0 is none.
  uint64_t map_offset;
  uint64_t map_size;
  uint64_t out[kScalars];
};

inline constexpr uint32_t kShmMagic = 0x4d485347u;  // "GSHM"
inline constexpr uint32_t kShmVersion = 1u;
inline constexpr uint32_t kShmClosedBit = 1u << 31;
inline constexpr uint32_t kShmSeqMask = 0x7fffffffu;

struct ShmChannel {
  alignas(64) uint32_t magic;
  uint32_t version;
  alignas(64) std::atomic<uint32_t> req_seq;
  std::atomic<uint32_t> host_waiting;
  alignas(64) std::atomic<uint32_t> rep_seq;
  std::atomic<uint32_t> client_waiting;
  alignas(64) Request req;
  Reply rep;
  uint8_t in_buf[kStructMax];
  uint8_t out_buf[kStructMax];
};
static_assert(std::atomic<uint32_t>::is_always_lock_free);

inline void shm_cpu_relax() {
#if defined(__aarch64__)
  asm volatile("yield" ::: "memory");
#elif defined(__x86_64__)
  asm volatile("pause" ::: "memory");
#endif
}

inline void shm_futex_wait(std::atomic<uint32_t>* addr, uint32_t expected, uint32_t timeout_ms) {
  timespec ts{};
  if (timeout_ms > 0) {
    ts.tv_sec = static_cast<time_t>(timeout_ms / 1000);
    ts.tv_nsec = static_cast<long>(timeout_ms % 1000) * 1000000L;
  }
  syscall(SYS_futex, addr, FUTEX_WAIT, expected, timeout_ms ? &ts : nullptr, nullptr, 0);
}

inline void shm_futex_wake(std::atomic<uint32_t>* addr, int count) {
  syscall(SYS_futex, addr, FUTEX_WAKE, count, nullptr, nullptr, 0);
}

inline void shm_init(ShmChannel* ch) {
  memset(ch, 0, sizeof *ch);
  ch->magic = kShmMagic;
  ch->version = kShmVersion;
  std::atomic_thread_fence(std::memory_order_release);
}

inline void shm_close(ShmChannel* ch) {
  ch->req_seq.fetch_or(kShmClosedBit, std::memory_order_seq_cst);
  shm_futex_wake(&ch->req_seq, INT_MAX);
  ch->rep_seq.fetch_or(kShmClosedBit, std::memory_order_seq_cst);
  shm_futex_wake(&ch->rep_seq, INT_MAX);
}

inline uint32_t shm_next_seq(uint32_t seq) {
  uint32_t n = (seq + 1) & kShmSeqMask;
  return n ? n : 1u;
}

template <class OnBytes>
inline bool shm_client_exchange(ShmChannel* ch, uint32_t& seq, const Request& rq, const void* struct_in,
                                Reply& rp, OnBytes on_bytes) {
  if (rq.struct_in_size > kStructMax) return false;
  ch->req = rq;
  if (rq.struct_in_size) memcpy(ch->in_buf, struct_in, rq.struct_in_size);
  uint32_t expected = seq;
  const uint32_t next = shm_next_seq(seq);
  if (!ch->req_seq.compare_exchange_strong(expected, next, std::memory_order_seq_cst,
                                           std::memory_order_acquire))
    return false;
  if (ch->host_waiting.load(std::memory_order_seq_cst)) shm_futex_wake(&ch->req_seq, 1);
  for (int i = 0; i < 128; ++i) {
    if (ch->rep_seq.load(std::memory_order_acquire) != seq) break;
    shm_cpu_relax();
  }
  for (;;) {
    uint32_t cur = ch->rep_seq.load(std::memory_order_acquire);
    if (cur != seq) {
      if ((cur & kShmClosedBit) || cur != next) return false;
      break;
    }
    ch->client_waiting.store(1, std::memory_order_seq_cst);
    cur = ch->rep_seq.load(std::memory_order_seq_cst);
    if (cur == seq) shm_futex_wait(&ch->rep_seq, cur, 0);
    ch->client_waiting.store(0, std::memory_order_relaxed);
  }
  seq = next;
  rp = ch->rep;
  if (rp.scalars_out > kScalars || rp.struct_out_size > kStructMax) {
    shm_close(ch);
    return false;
  }
  on_bytes(ch->out_buf, rp.struct_out_size);
  return true;
}

template <class ShouldStop>
inline bool shm_host_wait(ShmChannel* ch, uint32_t seen_seq, uint32_t poll_ms, ShouldStop should_stop,
                          uint32_t* next_seq) {
  for (int i = 0; i < 256; ++i) {
    uint32_t cur = ch->req_seq.load(std::memory_order_acquire);
    if (cur != seen_seq) {
      if (cur & kShmClosedBit) return false;
      *next_seq = cur;
      return true;
    }
    shm_cpu_relax();
  }
  for (;;) {
    uint32_t cur = ch->req_seq.load(std::memory_order_acquire);
    if (cur != seen_seq) {
      if (cur & kShmClosedBit) return false;
      *next_seq = cur;
      return true;
    }
    if (should_stop()) return false;
    ch->host_waiting.store(1, std::memory_order_seq_cst);
    cur = ch->req_seq.load(std::memory_order_seq_cst);
    if (cur == seen_seq && !should_stop()) shm_futex_wait(&ch->req_seq, cur, poll_ms);
    ch->host_waiting.store(0, std::memory_order_relaxed);
  }
}

inline bool shm_host_reply(ShmChannel* ch, uint32_t seen_seq, uint32_t next_seq, const Reply& rp,
                           const void* struct_out, uint32_t struct_out_size) {
  if (struct_out_size > kStructMax) return false;
  ch->rep = rp;
  if (struct_out_size) memcpy(ch->out_buf, struct_out, struct_out_size);
  uint32_t expected = seen_seq;
  if (!ch->rep_seq.compare_exchange_strong(expected, next_seq, std::memory_order_seq_cst,
                                           std::memory_order_acquire))
    return false;
  if (ch->client_waiting.load(std::memory_order_seq_cst)) shm_futex_wake(&ch->rep_seq, 1);
  return true;
}

}  // namespace idroid::gpulink
