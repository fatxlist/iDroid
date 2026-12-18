// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

// The producer list can change while a CPU lock waits without surface_lock_.
// Own the snapshot and avoid a heap allocation for a short list of writers.
class SurfaceWrites {
 public:
  using Writer = std::pair<uint64_t, uint64_t>;
  explicit SurfaceWrites(const std::vector<Writer>& source) : count_(source.size()) {
    if (count_ <= local_.size())
      std::copy(source.begin(), source.end(), local_.begin());
    else
      overflow_ = source;
  }
  bool empty() const { return count_ == 0; }
  const Writer* begin() const { return count_ <= local_.size() ? local_.data() : overflow_.data(); }
  const Writer* end() const { return begin() + count_; }

 private:
  std::array<Writer, 4> local_;
  std::vector<Writer> overflow_;
  std::size_t count_;
};
