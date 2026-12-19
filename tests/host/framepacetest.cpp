// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of the display's pace (kernel/frame_pace.h): how many refreshes after the one it
// asked for a swap's picture is shown, as the frames' way to the screen gets longer and shorter.
//   scripts/test-host.sh
#include <cstdint>
#include <cstdio>

#include "../../kernel/frame_pace.h"

namespace {

int failures;

void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

using idroid::FramePace;

constexpr uint64_t kMs = 1000000;
constexpr uint64_t k60 = 1000000000ull / 60, k120 = 1000000000ull / 120;
constexpr uint64_t kLead = 10 * kMs;

struct Stream {
  FramePace pace;
  uint64_t period, beat = 1000000000ull;
  uint32_t swap = 0;

  uint64_t issue() {
    beat += period;
    return pace.not_before(++swap, beat + period + kLead, beat, kLead, period);
  }
  void frame(bool late, bool spare = true) {
    const auto target = issue() + period / 4;
    pace.returned(swap, beat + (spare ? period / 2 : period));
    pace.shown(swap, target + late * period);
  }
};
}  // namespace

int main() {
  check(FramePace::most(k60) == 1 && FramePace::most(k120) == 1, "refresh caps");
  check(FramePace::most(1000000000ull / 90) == 1, "90 Hz cap");
  check(FramePace::most(1000000000ull / 30) == 0, "no extra delay at 30 Hz");
  FramePace pace;
  check(!pace.not_before(1, k60, 1, kLead, 0) && !pace.not_before(2, 0, 1, kLead, k60),
        "unknown timings");
  for (auto period : {k60, k120}) {
    Stream s{{}, period};
    auto first = s.issue();
    check(first == s.beat + period + kLead - period / 4, "quarter refresh tolerance");
    s.pace.shown(s.swap, first + 8 * period);
    for (int i = 0; i < 20; ++i) s.frame(false);
    check(!s.pace.later(), "one long stall does not add latency");
    for (int i = 0; i < 2; ++i) s.frame(true);
    check(!s.pace.later(), "two misses are insufficient");
    s.frame(true);
    check(s.pace.later() == 1, "three misses add a refresh");
    for (int i = 0; i < 32; ++i) s.frame(false, false);
    check(s.pace.later() == 1, "borderline delivery keeps depth");
    for (int i = 0; i < 15; ++i) s.frame(false);
    check(s.pace.later() == 1, "wait for sustained headroom");
    s.frame(false);
    check(!s.pace.later(), "recover after sixteen early replies");
    for (int i = 0; i < 30; ++i) s.frame(true);
    check(s.pace.later() == FramePace::most(period), "overload respects cap");
    s.beat += 100 * kMs;
    s.issue();
    check(s.pace.later() == 1, "short pause keeps depth without spare votes");
    s.beat += 250 * kMs;
    s.issue();
    check(!s.pace.later(), "new gesture starts without a stale refresh");
    for (int i = 0; i < 3; ++i) s.frame(true);
    s.beat += 150 * period;
    s.issue();
    check(!s.pace.later(), "idle resets depth");
    for (int i = 0; i < 3; ++i) s.frame(true);
    s.period = period == k60 ? k120 : k60;
    s.issue();
    check(!s.pace.later(), "refresh change resets depth");
    for (int i = 0; i < 40; ++i) {
      auto target = s.issue();
      s.pace.shown(s.swap - 32, target + s.period);
      s.pace.shown(s.swap, 0);
    }
    check(!s.pace.later(), "stale and missing feedback ignored");
  }
  printf("%s\n", failures ? "FAILED" : "done");
  return failures ? 1 : 0;
}
