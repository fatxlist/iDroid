// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>

namespace idroid {

// The guest requests a refresh. Keep a steady number of extra refreshes when
// delivery repeatedly misses it. A reduction costs a picture, so demand more
// evidence to reduce than to raise. All calls are under the frame-info lock.
// Times are CLOCK_MONOTONIC nanoseconds. Zero denotes a missing timestamp.
class FramePace {
 public:
  static constexpr uint64_t kWayNs = 2 * (1000000000ull / 60);
  // Do not queue two or three extra refreshes after a burst of late
  // pictures. At 120 Hz those delays alone cost 16.7 or 25 ms.
  static constexpr uint32_t kDeepest = 1;
  // After a pause, start the next interaction at minimum latency. A
  // refresh-count timeout kept an old depth for up to two seconds at 60 Hz.
  static constexpr uint64_t kIdleNs = 250000000;

  static uint32_t most(uint64_t period) {
    if (!period) return 0;
    const uint64_t whole = (kWayNs + period / 8) / period;
    return whole < 2 ? 0 : static_cast<uint32_t>(std::min<uint64_t>(whole - 1, kDeepest));
  }

  // Retain the target as it was at issue. Feedback can arrive several swaps
  // later, after a phase change, or after a different queue depth was chosen.
  uint64_t not_before(uint32_t swap, uint64_t asked, uint64_t given, uint64_t lead, uint64_t period) {
    if (!period || !asked || !lead) return 0;
    if (period != period_ || given < given_ || given - given_ >= kIdleNs) {
      *this = {};
      period_ = period;
    } else if (given - given_ >= 4 * period) {
      // A gap is a cheap opportunity to step down, but only if several
      // preceding frames had room. Idling alone says nothing about load.
      if (later_ && spare_ >= 4) --later_;
      clear_votes();
      for (auto& f : pending_) f = {};
    }
    given_ = given;
    pending_[swap % kSlots] = {swap, later_, asked, given, lead, 0};
    const uint64_t target = asked + later_ * period;
    return target > period / 4 ? target - period / 4 : 0;
  }

  // The host reply can prove headroom for recovery. It cannot prove a miss.
  void returned(uint32_t swap, uint64_t now) {
    auto& f = pending_[swap % kSlots];
    if (f.swap == swap && f.asked) f.reply = now;
  }

  void shown(uint32_t swap, uint64_t glass) {
    auto& slot = pending_[swap % kSlots];
    if (!slot.asked || slot.swap != swap) return;
    const Pending f = slot;
    slot = {};
    if (!glass || glass <= last_ || glass < f.given || glass - f.given > 16 * period_) return;
    last_ = glass;
    if (f.kept != later_) return;  // in flight before the last step

    const int64_t period = period_;
    const int64_t target = f.asked + later_ * period_;
    const bool late = int64_t(glass) > target + period / 2;
    // Require a margin beyond a full refresh before removing it. An
    // unreported or reordered host reply is never evidence of spare time.
    const bool spare = f.reply >= f.given && f.reply <= glass &&
        target - int64_t(f.lead) - int64_t(f.reply) >= period + period / 8;
    votes_ = ((votes_ << 1) | unsigned(late)) & 0x3fu;
    spare_ = !late && spare ? std::min(spare_ + 1, 16u) : 0;
    if (later_ < most(period_) && __builtin_popcount(votes_) >= 3) {
      ++later_;
      clear_votes();
    } else if (later_ && spare_ >= 16) {
      --later_;
      clear_votes();
    }
  }

  uint32_t later() const { return later_; }

 private:
  void clear_votes() { votes_ = spare_ = 0; }
  struct Pending {
    uint32_t swap, kept;
    uint64_t asked, given, lead, reply;
  };
  static constexpr unsigned kSlots = 32;
  Pending pending_[kSlots]{};
  uint64_t period_ = 0, given_ = 0, last_ = 0;

  uint32_t later_ = 0, votes_ = 0, spare_ = 0;
};

}  // namespace idroid
