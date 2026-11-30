#pragma once
#include "storage/config.h"
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <vector>

namespace lobbyscreening {

enum class MatchPhase { Idle, Searching, Candidate, Connecting, InLobby, Loading, Assessing, NeedsDecision, Disconnecting, Complete };
enum class ConnectionState { Unknown, Connecting, Loading, Playing, Disconnected };
enum class MatchEvent { None, CandidateExpired, NeedsDecision, NeedsDisconnect, Accepted };

struct MatchObservation {
    ConnectionState connection = ConnectionState::Unknown;
    bool target_confirmed = false;
    bool received_data = false;
    std::optional<double> ping_ms;
    std::optional<double> loss;
    std::optional<double> choke;
    bool no_active_connection = false;
    bool timing_out = false;
    bool lobby_waiting = false;
    std::uint64_t sampled_ms = 0;
    // Target identity alone is not a server reply. This can be true before
    // the map name or playable game data becomes available.
    bool server_responded = false;
};

// 纯状态机：只接收时间和连接证据，不调用 Steam 或游戏命令。
// 黑名单与候选冷却仅在本次匹配有效；连接、断开由界面控制器执行。
class MatchSession {
public:
    bool start(const MatchSettings& settings);
    void stop();
    bool offer(std::uint64_t lobby, std::uint64_t now, bool auto_join = false);
    bool offer_next(const std::vector<std::uint64_t>& order,std::uint64_t now,bool auto_join=false);
    bool prioritize(std::uint64_t lobby,std::uint64_t now);
    bool skip();
    bool interrupt();
    bool connect(std::uint64_t now);
    MatchEvent update(std::uint64_t now, const MatchObservation& observation);
    void fail();
    void disconnected(bool confirmed);
    void confirm_disconnected();
    void continue_playing();
    MatchPhase phase() const { return phase_; }
    bool active() const { return phase_ != MatchPhase::Idle && phase_ != MatchPhase::Complete; }
    std::uint64_t lobby() const { return lobby_; }
    std::uint64_t remaining_candidate_ms(std::uint64_t now) const;
    std::uint64_t phase_duration_ms() const;
    std::uint64_t remaining_phase_ms(std::uint64_t now) const;
    bool blacklisted(std::uint64_t lobby) const { return failed_.count(lobby) != 0; }
private:
    MatchSettings settings_;
    MatchPhase phase_ = MatchPhase::Idle;
    std::uint64_t lobby_ = 0;
    std::uint64_t started_ = 0;
    std::uint64_t order_anchor_ = 0;
    std::optional<std::uint64_t> good_since_;
    std::optional<std::uint64_t> high_ping_since_;
    std::optional<std::uint64_t> high_loss_since_, high_choke_since_;
    std::optional<std::uint64_t> no_data_since_;
    std::map<std::uint64_t, std::uint64_t> last_offered_;
    std::set<std::uint64_t> failed_;
};

}
