#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace lobbyscreening {
struct DebugLogSnapshot {
  std::vector<std::string> lines;
  // Monotonic line identity survives ring-buffer trimming and duplicate text.
  std::uint64_t first_line = 0, generation = 0, revision = 0;
};
// Bounded, session-only log. Disabled logging does not allocate or write files.
class DebugLog {
public:
  void configure(bool enabled, std::size_t limit);
  bool enabled() const { return enabled_.load(); }
  void append(const std::string &message);
  void clear();
  std::vector<std::string> snapshot() const;
  DebugLogSnapshot view() const;
  std::uint64_t revision() const { return revision_.load(); }

private:
  std::atomic<bool> enabled_{false};
  std::atomic<std::uint64_t> revision_{0};
  mutable std::mutex mutex_;
  std::size_t limit_ = 1500;
  std::deque<std::string> lines_;
  std::uint64_t next_line_ = 0, generation_ = 0;
};
DebugLog &debug_log();
} // namespace lobbyscreening
