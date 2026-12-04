#pragma once
#include "core/type_filter.h"
#include "game/game_connection.h"
#include "steam/lobby_probe.h"
#include <set>

namespace lobbyscreening {
struct ChannelServerMember {
  std::uint64_t steam_id = 0;
  std::string name;
};
struct ChannelServerData {
  bool received = false;
  ServerEndpoint endpoint;
  // ReplyJoinData's session snapshot, not Steam's advertised lobby count.
  std::optional<int> players, slots;
  std::vector<ChannelServerMember> members;
  FilterFields fields;
  std::string status, timestamp, refresh_error;
  std::uint64_t revision = 0;
};
struct ChannelLobbyRefresh {
  std::uint64_t id = 0;
  std::optional<Lobby> lobby;
  std::string message;
};
struct ChannelServerRefresh {
  std::uint64_t id = 0;
  bool success = false;
  std::string message;
};
// Search-session lifetime cache, separate from transport's small observer
// cache. Only layer-two candidates enter this queue; layer-four rules never
// feed it.
class ChannelDataService {
public:
  using Clock = ProbeController::Clock;
  explicit ChannelDataService(Clock clock = nullptr)
      : client_(clock), metadata_(clock) {}
  void set_profile_reader(ProbeController::ProfileReader reader) {
    client_.set_profile_reader(reader);
  }
  void restart(bool enabled);
  void enable(bool enabled);
  void resume(const std::vector<std::uint64_t> &ids);
  bool refresh_server(std::uint64_t id, const ProbeEnvironment &environment,
                      std::string &error);
  bool refresh_lobby(std::uint64_t id, std::string &error);
  bool refreshing_lobby() const { return metadata_.working(); }
  bool refreshing_server(std::uint64_t id) const {
    return id && (current_ == id || manual_ == id);
  }
  std::optional<ChannelLobbyRefresh> take_lobby_refresh();
  std::optional<ChannelServerRefresh> take_server_refresh();
  void stop();
  void clear();
  void candidates(const std::vector<std::uint64_t> &ids);
  void retain(const Catalog &catalog);
  void tick(const ProbeEnvironment &environment);
  bool busy() const { return client_.busy(); }
  bool fetching() const {
    return busy() || manual_ || (armed_ && !queue_.empty());
  }
  bool working() const { return fetching() || metadata_.working(); }
  bool armed() const { return armed_; }
  std::size_t total() const { return admitted_.size(); }
  std::size_t received() const { return received_; }
  std::size_t failed() const { return failed_; }
  std::uint64_t revision() const { return revision_; }
  const std::string &status() const { return status_; }
  const ChannelServerData *data(std::uint64_t id) const;

private:
  ProbeController client_, metadata_;
  bool armed_ = false, manual_active_ = false;
  std::uint64_t current_ = 0, revision_ = 0, manual_ = 0, metadata_lobby_ = 0;
  std::optional<ChannelLobbyRefresh> lobby_refresh_;
  std::optional<ChannelServerRefresh> server_refresh_;
  std::size_t received_ = 0, failed_ = 0;
  std::set<std::uint64_t> attempted_, admitted_;
  std::deque<std::uint64_t> queue_;
  std::map<std::uint64_t, ChannelServerData> records_;
  std::string status_ = "尚未获取服务器数据。";
};
ChannelDataService &channel_data();
} // namespace lobbyscreening
