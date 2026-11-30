#pragma once
#include "core/matching.h"
#include <array>
#include <deque>
#include <set>

namespace lobbyscreening {

enum class QualityVerdict { Pending, Passed, Failed, Insufficient };
struct QualityMetric {
    std::deque<double> recent;
    std::optional<double> smoothed;
    std::uint64_t last = 0;
    std::size_t samples = 0;
};

// A fixed observation window. Median rejects single-frame spikes; EMA returns
// to the new steady value quickly. Missing samples never become zeroes.
class HostingQuality {
public:
    void start(const MatchSettings& settings, std::uint64_t now);
    QualityVerdict update(const MatchObservation& observation, std::uint64_t now);
    const std::array<QualityMetric,3>& metrics() const { return metrics_; }
    int valid_metrics() const { return valid_; }
    int bad_metrics() const { return bad_; }
private:
    MatchSettings settings_;
    std::array<QualityMetric,3> metrics_;
    std::uint64_t started_ = 0, next_sample_ = 0, last_sample_ = ~0ULL;
    int valid_ = 0, bad_ = 0;
    QualityVerdict verdict_ = QualityVerdict::Pending;
};

enum class HostMatchPhase { Idle, Preparing, Starting, NativeSearch, Connecting, Loading, Assessing, Cancelling, Waiting, NeedsDecision, Complete, Exhausted, Failed };
enum class HostTaskAction { CancelPlugin, CancelSearch, Skip, Close, Switch, DisconnectAndStop, StopOnly, ContinuePlaying };
enum class HostDecision { None, Ownership, Quality };
const char* host_action_name(HostTaskAction action);
const char* host_phase_name(HostMatchPhase phase);

// No engine calls here. The render-side driver serializes the requested effects
// through game-thread bridges. A generation invalidates late command results.
class HostServerMatch {
public:
    bool start(const std::vector<std::uint64_t>& ordered, std::uint64_t now, int connect_seconds, int loading_seconds);
    bool start_native(std::uint64_t now, int connect_seconds, int loading_seconds, bool local = false);
    void set_quality(const std::optional<MatchSettings>& settings);
    void set_server_type(std::string type) { server_type_ = std::move(type); }
    bool requesting(std::uint64_t now);
    void started(std::uint64_t now);
    void retry(std::uint64_t now);
    void recovering(std::uint64_t now);
    bool recovery_expired(std::uint64_t now) const;
    bool bind_target(std::uint64_t key, std::uint64_t now);
    MatchEvent observe(const MatchObservation& observation, std::uint64_t now);
    void observe(bool target, bool loading, bool playing, bool received, std::uint64_t now);
    void blacklist_target(const std::string& reason);
    bool blacklisted(std::uint64_t key) const { return failed_.count(key) != 0; }
    void accept();
    void stop();
    void fail(const std::string& reason);
    bool native_start() const { return native_start_; }
    bool local() const { return local_; }
    bool admitted() const { return admitted_; }
    bool entered_game() const { return entered_game_; }
    bool timed_phase() const;
    bool active() const;
    HostMatchPhase phase() const { return phase_; }
    std::uint64_t target() const;
    std::size_t index() const { return index_; }
    std::size_t count() const { return queue_.size(); }
    std::uint64_t generation() const { return generation_; }
    std::uint64_t remaining_ms(std::uint64_t now) const;
    std::uint64_t duration_ms() const;
    bool expired(std::uint64_t now) const;
    void cancel_attempt(std::uint64_t now);
    void cancelled(std::uint64_t now, bool continue_queue);
    bool advance(std::uint64_t now);
    void needs_decision(HostDecision reason = HostDecision::Ownership);
    HostDecision decision() const { return decision_; }
    std::vector<HostTaskAction> actions() const;
    const std::vector<std::string>& failures() const { return failures_; }
    const HostingQuality& quality() const { return quality_; }
private:
    void finish(HostMatchPhase phase);
    void reset_target(std::uint64_t now);
    std::vector<std::uint64_t> queue_;
    std::set<std::uint64_t> failed_;
    std::vector<std::string> failures_;
    std::size_t index_ = 0;
    HostMatchPhase phase_ = HostMatchPhase::Idle;
    std::uint64_t phase_started_ = 0, generation_ = 0, dynamic_target_ = 0;
    std::optional<std::uint64_t> connection_started_, loading_started_, no_data_since_;
    int connect_seconds_ = 20, loading_seconds_ = 30;
    bool native_start_ = false, local_ = false, admitted_ = false, entered_game_ = false;
    std::string server_type_;
    HostDecision decision_ = HostDecision::None;
    std::optional<MatchSettings> quality_settings_;
    HostingQuality quality_;
};
}
