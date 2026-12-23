#include "core/debug_log.h"
#include <algorithm>

namespace lobbyscreening {
void DebugLog::configure(bool enabled, std::size_t limit) {
  enabled_.store(enabled);
  std::lock_guard<std::mutex> lock(mutex_);
  const auto new_limit =
      (std::clamp)(limit, std::size_t{100}, std::size_t{10000});
  if (new_limit != limit_ || !enabled)
    ++generation_;
  limit_ = new_limit;
  while (lines_.size() > limit_)
    lines_.pop_front();
  if (!enabled)
    lines_.clear();
  ++revision_;
}
void DebugLog::append(const std::string &message) {
  if (!enabled_.load())
    return;
  std::lock_guard<std::mutex> lock(mutex_);
  if (!enabled_.load())
    return;
  // One logical line per entry, bounded even for unexpectedly large messages.
  std::size_t at = 0;
  do {
    const auto end = message.find('\n', at);
    auto line = message.substr(
        at,
        (std::min)(end == std::string::npos ? message.size() - at : end - at,
                   std::size_t{4096}));
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (!line.empty()) {
      lines_.push_back(std::move(line));
      ++next_line_;
      if (lines_.size() > limit_)
        lines_.pop_front();
    }
    if (end == std::string::npos)
      break;
    at = end + 1;
  } while (at < message.size());
  ++revision_;
}
std::vector<std::string> DebugLog::snapshot() const { return view().lines; }
void DebugLog::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  lines_.clear();
  ++generation_;
  ++revision_;
}
DebugLogSnapshot DebugLog::view() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return {{lines_.begin(), lines_.end()},
          next_line_ - lines_.size(),
          generation_,
          revision_.load()};
}
DebugLog &debug_log() {
  static DebugLog instance;
  return instance;
}
} // namespace lobbyscreening
