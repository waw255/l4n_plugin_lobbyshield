#include "steam/channel_data.h"
#include <algorithm>
#include <charconv>

namespace lobbyscreening {
namespace {
template <class T> bool unsigned_value(const std::string &text, T &value) {
  if (text.empty())
    return false;
  const auto parsed =
      std::from_chars(text.data(), text.data() + text.size(), value);
  return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}
void read_member_snapshot(ChannelServerData &data) {
  std::map<std::pair<unsigned, unsigned>, ChannelServerMember> players;
  for (const auto &field : data.fields) {
    std::string path = field.first;
    for (auto &ch : path)
      if (ch >= 'A' && ch <= 'Z')
        ch += 'a' - 'A';
    if (path == "settings/members/numplayers" ||
        path == "settings/members/numslots") {
      unsigned value = 0;
      if (unsigned_value(field.second, value) && value <= 100000)
        (path == "settings/members/numplayers" ? data.players : data.slots) =
            static_cast<int>(value);
      continue;
    }
    constexpr char prefix[] = "settings/members/machine";
    if (path.compare(0, sizeof(prefix) - 1, prefix) != 0)
      continue;
    const auto machine_end = path.find('/', sizeof(prefix) - 1);
    if (machine_end == std::string::npos ||
        path.compare(machine_end, 7, "/player") != 0)
      continue;
    const auto player_end = path.find('/', machine_end + 7);
    if (player_end == std::string::npos)
      continue;
    unsigned machine = 0, player = 0;
    if (!unsigned_value(
            path.substr(sizeof(prefix) - 1, machine_end - (sizeof(prefix) - 1)),
            machine) ||
        !unsigned_value(
            path.substr(machine_end + 7, player_end - machine_end - 7), player))
      continue;
    const auto key = path.substr(player_end + 1);
    if (key != "name" && key != "xuid")
      continue;
    auto &member = players[{machine, player}];
    if (key == "name")
      member.name = field.second;
    else {
      std::uint64_t id = 0;
      if (unsigned_value(field.second, id))
        member.steam_id = id;
    }
  }
  std::set<std::uint64_t> known;
  for (auto &item : players) {
    auto &member = item.second;
    if ((member.steam_id || !member.name.empty()) &&
        (!member.steam_id || known.insert(member.steam_id).second))
      data.members.push_back(std::move(member));
  }
}
} // namespace
std::uint64_t ChannelDataService::now() const {
  return clock_ ? clock_() : GetTickCount64();
}
void ChannelDataService::set_rate_limit_threshold(unsigned count) {
  rate_limit_threshold_ = (std::clamp)(count, 1u, 10000u);
}
bool ChannelDataService::attempts_available(std::uint64_t id) const {
  const auto found = attempt_counts_.find(id);
  return found == attempt_counts_.end() || found->second < attempt_limit_;
}
void ChannelDataService::set_attempt_limit(unsigned count) {
  count = (std::clamp)(count, 1u, 10000u);
  if (count == attempt_limit_)
    return;
  attempt_limit_ = count;
  for (auto it = retry_pending_.begin(); it != retry_pending_.end();)
    if (!attempts_available(*it))
      it = retry_pending_.erase(it);
    else
      ++it;
  queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
                              [&](auto id) { return !attempts_available(id); }),
               queue_.end());
  if (armed_)
    for (auto id : candidates_) {
      const auto *value = data(id);
      if (attempted_.count(id) && attempts_available(id) &&
          (!value || (!value->received && !value->unavailable)))
        retry_pending_.insert(id);
    }
  ++revision_;
}
void ChannelDataService::store_result(std::uint64_t id,
                                      ChannelServerData value) {
  const auto *previous = data(id);
  if (previous && !previous->unavailable) {
    if (previous->received)
      --received_;
    else
      --failed_;
  }
  if (!value.unavailable) {
    if (value.received)
      ++received_;
    else
      ++failed_;
    admitted_.insert(id);
  } else
    admitted_.erase(id);
  value.revision = ++revision_;
  records_[id] = std::move(value);
  if (records_[id].received || records_[id].unavailable ||
      !attempts_available(id))
    retry_pending_.erase(id);
  else if (armed_ && candidates_.count(id))
    retry_pending_.insert(id);
}
void ChannelDataService::fail(std::uint64_t id, const std::string &reason) {
  ChannelServerData value;
  if (const auto *previous = data(id); previous && previous->received)
    value = *previous;
  else
    value.status = reason;
  if (const auto *previous = data(id); previous && previous->unavailable)
    value.unavailable = true;
  value.refresh_error = reason;
  store_result(id, std::move(value));
}
void ChannelDataService::exclude(std::uint64_t id, const std::string &reason) {
  ChannelServerData value;
  if (const auto *previous = data(id))
    value = *previous;
  value.unavailable = true;
  value.refresh_error = reason;
  store_result(id, std::move(value));
  admitted_.erase(id);
  excluded_observations_[id] = observations_[id];
  retry_pending_.erase(id);
}
void ChannelDataService::reset_retry() {
  if (retry_lobby_)
    metadata_.cancel_data_request();
  retry_lobby_ = next_retry_ms_ = 0;
  retry_checked_ = false;
  retry_queue_.clear();
  retry_pending_.clear();
}
void ChannelDataService::stop() {
  armed_ = false;
  queue_.clear();
  manual_ = 0;
  manual_active_ = false;
  server_refresh_.reset();
  if (current_)
    attempted_.erase(
        current_); // Explicit re-enable may retry the cancelled item.
  current_ = 0;
  client_.stop_fetch();
  reset_retry();
  metadata_lobby_ = 0;
  metadata_.cancel_data_request();
  lobby_refresh_.reset();
  status_ = "服务器数据获取已停止。";
  ++revision_;
}
void ChannelDataService::clear() {
  stop();
  metadata_lobby_ = 0;
  metadata_.cancel_data_request();
  lobby_refresh_.reset();
  records_.clear();
  attempted_.clear();
  attempt_counts_.clear();
  admitted_.clear();
  candidates_.clear();
  observations_.clear();
  excluded_observations_.clear();
  received_ = failed_ = 0;
  ++revision_;
}
void ChannelDataService::restart(bool enabled, bool retain_data) {
  if (!retain_data)
    clear();
  else {
    // Cancel the previous transport generation, but keep the catalog's valid
    // snapshots while this search obtains fresh replies for its candidates.
    stop();
    metadata_lobby_ = 0;
    metadata_.cancel_data_request();
    lobby_refresh_.reset();
    attempted_.clear();
    attempt_counts_.clear();
  }
  armed_ = enabled;
  status_ = enabled ? "等待通过本地筛选的大厅。" : "尚未启用服务器数据获取。";
}
void ChannelDataService::enable(bool enabled) {
  if (enabled) {
    armed_ = true;
    status_ = "等待通过本地筛选的大厅。";
  } else
    stop();
}
void ChannelDataService::resume(const std::vector<std::uint64_t> &ids) {
  for (auto id : ids) {
    const auto *record = data(id);
    if (id != current_ && (!record || !record->received)) {
      attempted_.erase(id);
      attempt_counts_.erase(id);
    }
  }
  enable(true);
  candidates(ids);
}
bool ChannelDataService::refresh_server(std::uint64_t id,
                                        const ProbeEnvironment &environment,
                                        std::string &error) {
  error = probe_join_block(environment);
  if (!error.empty())
    return false;
  if (!id) {
    error = "请先选择大厅。";
    return false;
  }
  if (refreshing_server(id)) {
    error = "此大厅正在获取服务器数据。";
    return false;
  }
  if (manual_) {
    error = "请等待上一条服务器刷新请求。";
    return false;
  }
  manual_ = id;
  // A user-requested refresh starts a fresh bounded attempt for this lobby.
  attempt_counts_.erase(id);
  admitted_.insert(id);
  server_refresh_.reset();
  status_ = "已安排刷新所选大厅的服务器数据。";
  return true;
}
bool ChannelDataService::refresh_lobby(std::uint64_t id, std::string &error) {
  if (retry_lobby_) {
    error = "正在确认重试大厅是否仍可访问，请稍候。";
    return false;
  }
  if (!metadata_.request_data(id, error))
    return false;
  metadata_lobby_ = id;
  lobby_refresh_.reset();
  return true;
}
std::optional<ChannelLobbyRefresh> ChannelDataService::take_lobby_refresh() {
  auto result = std::move(lobby_refresh_);
  lobby_refresh_.reset();
  return result;
}
std::optional<ChannelServerRefresh> ChannelDataService::take_server_refresh() {
  auto result = std::move(server_refresh_);
  server_refresh_.reset();
  return result;
}
const ChannelServerData *ChannelDataService::data(std::uint64_t id) const {
  auto it = records_.find(id);
  return it == records_.end() ? nullptr : &it->second;
}
void ChannelDataService::candidates(const std::vector<std::uint64_t> &ids) {
  // Results live exactly as long as the catalog; filtering itself does not
  // erase known data. Only explicit clearing/config reset discards the cache.
  candidates_ = {ids.begin(), ids.end()};
  for (auto it = retry_pending_.begin(); it != retry_pending_.end();)
    if (!candidates_.count(*it))
      it = retry_pending_.erase(it);
    else
      ++it;
  if (!armed_)
    return;
  queue_.clear();
  std::set<std::uint64_t> unique;
  for (auto id : ids)
    if (id && !excluded(id) && !attempted_.count(id) &&
        attempts_available(id) && unique.insert(id).second) {
      queue_.push_back(id);
      admitted_.insert(id);
    }
  for (auto id : candidates_)
    if (const auto *value = data(id); value && !value->received &&
                                      !value->unavailable &&
                                      attempts_available(id))
      retry_pending_.insert(id);
}
void ChannelDataService::retain(const Catalog &catalog) {
  for (auto it = records_.begin(); it != records_.end();)
    if (!catalog.records().count(it->first)) {
      if (!it->second.unavailable) {
        if (it->second.received)
          --received_;
        else
          --failed_;
      }
      admitted_.erase(it->first);
      attempted_.erase(it->first);
      attempt_counts_.erase(it->first);
      retry_pending_.erase(it->first);
      excluded_observations_.erase(it->first);
      observations_.erase(it->first);
      it = records_.erase(it);
    } else
      ++it;
  for (const auto &item : catalog.records()) {
    observations_[item.first] = item.second.observations;
    const auto excluded_at = excluded_observations_.find(item.first);
    if (excluded_at != excluded_observations_.end() &&
        item.second.observations > excluded_at->second) {
      auto value = records_.at(item.first);
      value.unavailable = false;
      store_result(item.first, std::move(value));
      attempted_.erase(item.first);
      excluded_observations_.erase(excluded_at);
    }
  }
}
void ChannelDataService::tick(const ProbeEnvironment &environment) {
  bool refreshed_retry = false;
  metadata_.tick();
  if (metadata_lobby_) {
    const auto *record = metadata_.data(metadata_lobby_);
    if (record && !record->query_pending) {
      lobby_refresh_ = ChannelLobbyRefresh{metadata_lobby_, std::nullopt,
                                           record->query_status};
      if (record->metadata_received)
        lobby_refresh_->lobby = record->lobby;
      metadata_lobby_ = 0;
    }
  }
  if (retry_lobby_ && !retry_checked_) {
    const auto *record = metadata_.data(retry_lobby_);
    if (record && !record->query_pending) {
      const auto id = retry_lobby_;
      if (record->metadata_received) {
        lobby_refresh_ =
            ChannelLobbyRefresh{id, record->lobby, "重试前大厅信息已刷新。"};
        retry_checked_ = true;
        refreshed_retry = true;
      } else {
        if (record->query_replied)
          exclude(id, "大厅已失效或无法访问，已从列表排除。");
        else
          fail(id, "重试前刷新大厅失败：" + record->query_status);
        retry_lobby_ = 0;
      }
    }
  }
  client_.tick();
  // Count only real admission results. Successful admission clears the streak
  // immediately, even while its ReplyJoinData handshake is still pending.
  if (current_ && client_.enter_received() && client_.enter_response() != 15)
    consecutive_rate_limits_ = 0;
  if (current_ && !client_.busy()) {
    const auto *r = client_.fetch_result(current_);
    if (r && r->phase == ProbeFetchPhase::RateLimited) {
      const bool wait = ++consecutive_rate_limits_ >= rate_limit_threshold_;
      if (wait) {
        consecutive_rate_limits_ = 0;
        throttle_level_ = (std::min)(throttle_level_ + 1, 3u);
        recovered_joins_ = 0;
        cooldown_seconds_ = 30u << (throttle_level_ - 1);
        cooldown_until_ = now() + cooldown_seconds_ * 1000;
        next_join_ms_ = cooldown_until_;
      }
      // Preserve cached replies. Below the threshold, rotate automatic work;
      // at the threshold, retry this target first after the global pause.
      const bool retry = attempts_available(current_);
      if (manual_active_ && retry)
        manual_ = current_;
      else if (!manual_active_ && retry) {
        attempted_.erase(current_);
        if (wait)
          queue_.push_front(current_);
        else
          queue_.push_back(current_);
      }
      if (!retry) {
        retry_pending_.erase(current_);
        diagnostic("此大厅本轮获取已达 " + std::to_string(attempt_limit_) +
                   " 次，已跳过。");
        if (manual_active_)
          server_refresh_ = ChannelServerRefresh{
              current_, false,
              "服务器获取已达本轮次数上限，已跳过（结果码 15）。"};
      }
      diagnostic(
          wait ? "Steam 连续入厅限流达到 " +
                     std::to_string(rate_limit_threshold_) + " 次，暂停 " +
                     std::to_string(cooldown_seconds_) + " 秒。"
               : "Steam 入厅结果码 15，连续 " +
                     std::to_string(consecutive_rate_limits_) + "/" +
                     std::to_string(rate_limit_threshold_) + " 次，继续获取。");
      current_ = 0;
      manual_active_ = false;
    } else if (r) {
      if (throttle_level_ && client_.enter_received() &&
          client_.enter_response() == 1) {
        if (++recovered_joins_ >= 10) {
          --throttle_level_;
          recovered_joins_ = 0;
        }
      }
      ChannelServerData d;
      d.received =
          r->phase == ProbeFetchPhase::Received && r->snapshot.session.accepted;
      d.endpoint = {r->snapshot.session.server.ip,
                    r->snapshot.session.server.port};
      d.fields = r->snapshot.session.fields;
      d.status = r->status;
      d.timestamp = r->snapshot.session.timestamp;
      if (d.received)
        read_member_snapshot(d);
      const auto *previous = data(current_);
      const bool retained = !d.received && previous && previous->received;
      const std::string outcome =
          d.received ? "服务器数据已刷新。"
                     : "刷新服务器失败：" + d.status +
                           (retained ? " 已保留上次有效数据。" : "");
      const bool success = d.received;
      if (retained) {
        // A rejected or missing new reply cannot invalidate an earlier valid
        // snapshot. In particular it must not hide a previously visible row.
        const auto failure = d.status;
        d = *previous;
        d.refresh_error = failure;
      } else if (!d.received)
        d.refresh_error = d.status;
      if (!success && previous && previous->unavailable)
        d.unavailable = true;
      if (manual_active_) {
        server_refresh_ = ChannelServerRefresh{current_, success, outcome};
        status_ = outcome;
      }
      store_result(current_, std::move(d));
      if (success)
        excluded_observations_.erase(current_);
      if (!success && client_.enter_received() && client_.enter_response() == 2)
        exclude(current_, "Steam 确认大厅不存在，已从列表排除。");
    }
    current_ = 0;
    manual_active_ = false;
  }
  if ((!armed_ && !manual_) || client_.busy())
    return;
  if (const auto remaining = cooldown_remaining_ms()) {
    status_ = "Steam 入厅过于频繁，暂停取数；还有 " +
              std::to_string((remaining + 999) / 1000) + " 秒继续。";
    return;
  }
  // Let the UI/controller consume refreshed metadata and reapply local filters
  // before admitting this retry. The transport never overrides that candidate
  // set.
  if (retry_lobby_ && (!retry_checked_ || refreshed_retry) && !manual_)
    return;
  const auto block = probe_join_block(environment);
  if (!block.empty()) {
    status_ = block;
    return;
  }
  const bool manual = manual_ != 0;
  if (now() < next_join_ms_) {
    status_ = "正在间隔入厅，稍后继续获取。";
    return;
  }
  std::uint64_t id = manual_;
  bool reserved_retry = false;
  if (!manual) {
    if (retry_lobby_ && retry_checked_) {
      id = retry_lobby_;
      reserved_retry = true;
      retry_lobby_ = 0;
      retry_checked_ = false;
      if (!candidates_.count(id) || excluded(id))
        return;
    } else if (!queue_.empty()) {
      id = queue_.front();
      queue_.pop_front();
    } else {
      if (retry_pending_.empty()) {
        status_ = "服务器数据获取完成，等待新的搜索结果。";
        return;
      }
      if (retry_queue_.empty()) {
        retry_queue_.assign(retry_pending_.begin(), retry_pending_.end());
        next_retry_ms_ = now() + 1000;
        status_ = "本轮仍有 " + std::to_string(retry_pending_.size()) +
                  " 个大厅未取得服务器数据，准备刷新大厅后重试。";
      }
      if (now() < next_retry_ms_ || metadata_.working())
        return;
      id = retry_queue_.front();
      retry_queue_.pop_front();
      if (!retry_pending_.count(id) || !candidates_.count(id) || excluded(id) ||
          !attempts_available(id))
        return;
      std::string error;
      // Reserve the retry now, including an unavailable/timed-out preflight.
      ++attempt_counts_[id];
      if (metadata_.request_data(id, error)) {
        retry_lobby_ = id;
        retry_checked_ = false;
        status_ = "重试前正在刷新大厅，确认是否仍可访问。";
      } else
        fail(id, "重试前刷新大厅失败：" + error);
      return;
    }
  }
  if (!reserved_retry && !attempts_available(id)) {
    manual_ = 0;
    retry_pending_.erase(id);
    return;
  }
  queue_.erase(std::remove(queue_.begin(), queue_.end(), id), queue_.end());
  manual_ = 0;
  attempted_.insert(id);
  if (!reserved_retry)
    ++attempt_counts_[id];
  if (!client_.fetch({id}, environment, status_)) {
    fail(id, status_);
    if (manual)
      server_refresh_ =
          ChannelServerRefresh{id, false, "刷新服务器失败：" + status_};
    return;
  }
  current_ = id;
  // Only throttle recovery changes short-join pacing, never search intervals.
  if (throttle_level_)
    next_join_ms_ = now() + (1000u << (throttle_level_ - 1));
  manual_active_ = manual;
  status_ = consecutive_rate_limits_
                ? "Steam 入厅结果码 15，连续 " +
                      std::to_string(consecutive_rate_limits_) + "/" +
                      std::to_string(rate_limit_threshold_) + " 次，继续获取。"
                : "正在获取服务器加入数据；停止搜索后仍会继续。";
}
ChannelDataService &channel_data() {
  static ChannelDataService service;
  return service;
}
} // namespace lobbyscreening
