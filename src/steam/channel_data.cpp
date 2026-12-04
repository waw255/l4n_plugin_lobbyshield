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
  status_ = "服务器数据获取已停止。";
  ++revision_;
}
void ChannelDataService::clear() {
  stop();
  metadata_lobby_ = 0;
  lobby_refresh_.reset();
  records_.clear();
  attempted_.clear();
  admitted_.clear();
  received_ = failed_ = 0;
  ++revision_;
}
void ChannelDataService::restart(bool enabled) {
  clear();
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
    if (id != current_ && (!record || !record->received))
      attempted_.erase(id);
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
  admitted_.insert(id);
  server_refresh_.reset();
  status_ = "已安排刷新所选大厅的服务器数据。";
  return true;
}
bool ChannelDataService::refresh_lobby(std::uint64_t id, std::string &error) {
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
  // erase known data. A new explicit search/clear resets the entire cache.
  if (!armed_)
    return;
  queue_.clear();
  std::set<std::uint64_t> unique;
  for (auto id : ids)
    if (id && !attempted_.count(id) && unique.insert(id).second) {
      queue_.push_back(id);
      admitted_.insert(id);
    }
}
void ChannelDataService::retain(const Catalog &catalog) {
  for (auto it = records_.begin(); it != records_.end();)
    if (!catalog.records().count(it->first))
      it = records_.erase(it);
    else
      ++it;
}
void ChannelDataService::tick(const ProbeEnvironment &environment) {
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
  client_.tick();
  if (current_ && !client_.busy()) {
    const auto *r = client_.fetch_result(current_);
    if (r) {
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
      } else {
        if (previous) {
          if (previous->received)
            --received_;
          else
            --failed_;
        }
        if (d.received)
          ++received_;
        else
          ++failed_;
      }
      d.revision = ++revision_;
      if (manual_active_) {
        server_refresh_ = ChannelServerRefresh{current_, success, outcome};
        status_ = outcome;
      }
      records_[current_] = std::move(d);
    }
    current_ = 0;
    manual_active_ = false;
  }
  if ((!armed_ && !manual_) || client_.busy())
    return;
  if (queue_.empty() && !manual_) {
    status_ = "本次候选已处理，等待新的搜索结果。";
    return;
  }
  const auto block = probe_join_block(environment);
  if (!block.empty()) {
    status_ = block;
    return;
  }
  const bool manual = manual_ != 0;
  const auto id = manual ? manual_ : queue_.front();
  if (!manual)
    queue_.pop_front();
  queue_.erase(std::remove(queue_.begin(), queue_.end(), id), queue_.end());
  manual_ = 0;
  attempted_.insert(id);
  if (!client_.fetch({id}, environment, status_)) {
    if (manual)
      server_refresh_ =
          ChannelServerRefresh{id, false, "刷新服务器失败：" + status_};
    else
      armed_ = false;
    return;
  }
  current_ = id;
  manual_active_ = manual;
  status_ = "正在获取服务器加入数据；停止搜索后仍会继续。";
}
ChannelDataService &channel_data() {
  static ChannelDataService service;
  return service;
}
} // namespace lobbyscreening
