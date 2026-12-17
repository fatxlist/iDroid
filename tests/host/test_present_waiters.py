# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the Pixel host's flat wait list through growth, refusal and late replies."""
from pathlib import Path
import subprocess
import tempfile
import unittest


class PresentWaitersTest(unittest.TestCase):
    def test_present_sequences(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'waiters'
            subprocess.run(['c++', '-std=c++17', '-pthread', '-x', 'c++', '-',
                            '-I', str(Path(__file__).resolve().parents[2] / 'gpu/host'),
                            '-o', binary], input=r"""
#include "present_waiters.hpp"
#include <cassert>
#include <thread>
using namespace std::chrono_literals;
int main() {
  using State = PresentWaiters::State;
  PresentWaiters waits;
  std::mutex lock;
  std::condition_variable ready;
  int arrived = 0;
  std::vector<std::thread> threads;
  for (int i = 0; i < 16; ++i) {
    threads.emplace_back([&, i] {
      std::unique_lock<std::mutex> hold(lock);
      ++arrived;
      ready.notify_one();
      assert(waits.wait(hold, i, 5s) == (i % 2 ? State::kDrawn : State::kRefused));
    });
  }
  {
    std::unique_lock<std::mutex> hold(lock);
    ready.wait(hold, [&] { return arrived == 16; });
    for (int i = 15; i >= 0; --i)
      waits.complete(i, i % 2 ? State::kDrawn : State::kRefused);
  }
  for (auto& t : threads) t.join();
  std::unique_lock<std::mutex> hold(lock);
  assert(waits.wait(hold, 17, 1ms) == State::kPending);
  waits.complete(17, State::kDrawn);
  assert(waits.wait(hold, 17, 1ms) == State::kPending);
}
""", text=True, check=True)
            subprocess.run([binary], check=True, timeout=15)
