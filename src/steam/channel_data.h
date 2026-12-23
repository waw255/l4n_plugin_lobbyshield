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
  bool unavailable = false;
  ServerEndpoint endpoint;
  // ReplyJoinData's session snapshot, not Steam's advertised lobby count.
  std::optional<int> players, slots;
  std::vector<ChannelServerMember> members;
  FilterFields fields;
  std::string status, timestamp, refresh_error;
  std::uint64_t revision = 0;
  // A cached accepted reply may lack an address or outlive a failed refresh.
  // Keep that snapshot, but do not present it as a current server result.
  bool has_current_address() const {
    return received && !unavailable && refresh_error.empty() &&
           endpoint.valid();
  }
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
// Channel-catalog lifetime cache, separate from transport's small observer
// cache. Only layer-two candidates enter this queue; layer-four rules never
// feed it.
class ChannelDataService {
public:
  using Clock = ProbeController::Clock;
  explicit ChannelDataService(Clock clock = nullptr)
      : client_(clock), metadata_(clock), clock_(clock) {}
  void set_profile_reader(ProbeController::ProfileReader reader) {
    client_.set_profile_reader(reader);
  }
  void restart(bool enabled, bool retain_data = false);
  void enable(bool enabled);
  void resume(const std::vector<std::uint64_t> &ids);
  bool refresh_server(std::uint64_t id, const ProbeEnvironment &environment,
                      std::string &error);
  bool refresh_lobby(std::uint64_t id, std::string &error);
  bool refreshing_lobby() const { return metadata_.working(); }
  bool refreshing_server(std::uint64_t id) const {
    return id && (current_ == id || manual_ == id || retry_lobby_ == id);
  }
  std::optional<ChannelLobbyRefresh> take_lobby_refresh();
  std::optional<ChannelServerRefresh> take_server_refresh();
  void stop();
  void clear();
  void candidates(const std::vector<std::uint64_t> &ids);
  void retain(const Catalog &catalog);
  void tick(const ProbeEnvironment &environment);
  bool busy() const { return client_.busy() || retry_lobby_; }
  bool fetching() const {
    return busy() || manual_ ||
           (armed_ &&
            (!queue_.empty() || retry_lobby_ || !retry_pending_.empty()));
  }
  bool working() const { return fetching() || metadata_.working(); }
  bool armed() const { return armed_; }
  std::size_t total() const { return admitted_.size(); }
  std::size_t received() const { return received_; }
  std::size_t failed() const { return failed_; }
  std::uint64_t revision() const { return revision_; }
  const std::string &status() const { return status_; }
  std::uint64_t cooldown_remaining_ms() const {
    const auto time = now();
    return cooldown_until_ > time ? cooldown_until_ - time : 0;
  }
  unsigned cooldown_seconds() const { return cooldown_seconds_; }
  void set_rate_limit_threshold(unsigned count);
  unsigned consecutive_rate_limits() const { return consecutive_rate_limits_; }
  unsigned rate_limit_threshold() const { return rate_limit_threshold_; }
  void set_attempt_limit(unsigned count);
  unsigned attempt_limit() const { return attempt_limit_; }
  const ChannelServerData *data(std::uint64_t id) const;
  bool excluded(std::uint64_t id) const {
    const auto *value = data(id);
    return value && value->unavailable;
  }

private:
  ProbeController client_, metadata_;
  Clock clock_;
  std::uint64_t now() const;
  void store_result(std::uint64_t id, ChannelServerData value);
  void fail(std::uint64_t id, const std::string &reason);
  void exclude(std::uint64_t id, const std::string &reason);
  void reset_retry();
  bool attempts_available(std::uint64_t id) const;
  bool armed_ = false, manual_active_ = false;
  std::uint64_t current_ = 0, revision_ = 0, manual_ = 0, metadata_lobby_ = 0;
  std::optional<ChannelLobbyRefresh> lobby_refresh_;
  std::optional<ChannelServerRefresh> server_refresh_;
  std::size_t received_ = 0, failed_ = 0;
  std::set<std::uint64_t> attempted_, admitted_;
  std::deque<std::uint64_t> queue_;
  // Each explicit search/resume grants a bounded attempt budget per lobby.
  // Retry preflights consume a slot too, so metadata timeouts cannot loop.
  unsigned attempt_limit_ = 2;
  std::map<std::uint64_t, unsigned> attempt_counts_;
  // Retry after the first pass, checking metadata before each short join.
  std::set<std::uint64_t> candidates_, retry_pending_;
  std::deque<std::uint64_t> retry_queue_;
  std::uint64_t retry_lobby_ = 0, next_retry_ms_ = 0;
  bool retry_checked_ = false;
  // Account-level streaks and cooldown survive stop/new search. Result 15
  // never becomes a per-lobby failure; only the configured streak pauses joins.
  std::uint64_t cooldown_until_ = 0, next_join_ms_ = 0;
  unsigned cooldown_seconds_ = 0, throttle_level_ = 0, recovered_joins_ = 0;
  unsigned rate_limit_threshold_ = 50, consecutive_rate_limits_ = 0;
  std::map<std::uint64_t, std::size_t> observations_, excluded_observations_;
  std::map<std::uint64_t, ChannelServerData> records_;
  std::string status_ = "尚未获取服务器数据。";
};
ChannelDataService &channel_data();
} // namespace lobbyscreening
