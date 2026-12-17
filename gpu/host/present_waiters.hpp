// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

// The caller holds present_lock_ from posting until wait, and during complete.
// A waiter stays on its owner's stack. The flat list may relocate during a wait.
class PresentWaiters {
 public:
  enum class State : uint8_t { kPending, kDrawn, kRefused };
  PresentWaiters() { pending_.reserve(8); }

  State wait(std::unique_lock<std::mutex>& lock, uint64_t seqno, std::chrono::milliseconds timeout) {
    Entry entry(seqno);
    pending_.push_back(&entry);
    entry.changed.wait_for(lock, timeout, [&] { return entry.state != State::kPending; });
    for (auto& slot : pending_) {
      if (slot != &entry) continue;
      slot = pending_.back();
      pending_.pop_back();
      break;
    }
    return entry.state;
  }

  void complete(uint64_t seqno, State state) {
    for (Entry* entry : pending_) {
      if (entry->seqno != seqno) continue;
      entry->state = state;
      entry->changed.notify_one();
      return;
    }
  }

 private:
  struct Entry {
    explicit Entry(uint64_t seq) : seqno(seq) {}
    uint64_t seqno;
    State state = State::kPending;
    std::condition_variable changed;
  };
  std::vector<Entry*> pending_;
};
