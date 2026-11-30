#include "core/matching.h"
#include <cmath>
#include <algorithm>

namespace lobbyscreening {
namespace {
bool elapsed(std::uint64_t now, std::uint64_t start, int seconds) {
    return now >= start && now - start >= static_cast<std::uint64_t>(seconds) * 1000;
}
}

bool MatchSession::start(const MatchSettings& settings) {
    if (!valid_match_settings(settings) || active()) return false;
    settings_ = settings;
    phase_ = MatchPhase::Searching;
    lobby_ = 0;
    started_ = 0;
    order_anchor_ = 0;
    good_since_.reset();
    high_ping_since_.reset();
    high_loss_since_.reset();
    high_choke_since_.reset();
    no_data_since_.reset();
    last_offered_.clear();
    failed_.clear();
    return true;
}

void MatchSession::stop() {
    phase_ = MatchPhase::Idle;
    lobby_ = 0;
    order_anchor_ = 0;
    good_since_.reset();
    high_ping_since_.reset();
    high_loss_since_.reset();
    high_choke_since_.reset();
    no_data_since_.reset();
    last_offered_.clear();
    failed_.clear();
}

bool MatchSession::offer(std::uint64_t lobby, std::uint64_t now, bool auto_join) {
    if (phase_ != MatchPhase::Searching || !lobby || failed_.count(lobby)) return false;
    for (auto entry = last_offered_.begin(); entry != last_offered_.end();) {
        if (elapsed(now, entry->second, settings_.cooldown_seconds)) entry = last_offered_.erase(entry);
        else ++entry;
    }
    const auto previous = last_offered_.find(lobby);
    if (previous != last_offered_.end()) return false;
    lobby_ = lobby;
    order_anchor_ = lobby;
    last_offered_[lobby] = now;
    started_ = now;
    phase_ = MatchPhase::Candidate;
    if (auto_join) return connect(now);
    return true;
}

bool MatchSession::offer_next(const std::vector<std::uint64_t>& order,std::uint64_t now,bool auto_join) {
    if(phase_!=MatchPhase::Searching || order.empty()) return false;
    const auto previous=std::find(order.begin(),order.end(),order_anchor_);
    const auto start=previous==order.end()?0:static_cast<std::size_t>(previous-order.begin()+1)%order.size();
    for(std::size_t i=0;i<order.size();++i) if(offer(order[(start+i)%order.size()],now,auto_join)) return true;
    return false;
}
bool MatchSession::prioritize(std::uint64_t lobby,std::uint64_t now) {
    if(!lobby || (phase_!=MatchPhase::Searching && phase_!=MatchPhase::Candidate)) return false;
    // This one explicit attempt bypasses eligibility without erasing the
    // session blacklist or cooldowns used by subsequent automatic candidates.
    lobby_=lobby; order_anchor_=lobby; last_offered_[lobby]=now;
    started_=now; phase_=MatchPhase::Candidate;
    return connect(now);
}
bool MatchSession::skip() {
    if(phase_!=MatchPhase::Candidate || !lobby_) return false;
    failed_.insert(lobby_); lobby_=0; phase_=MatchPhase::Searching; return true;
}
bool MatchSession::interrupt() {
    if(!active() || !lobby_) return false;
    phase_=MatchPhase::Disconnecting;
    good_since_.reset(); high_ping_since_.reset(); high_loss_since_.reset(); high_choke_since_.reset(); no_data_since_.reset();
    return true;
}

bool MatchSession::connect(std::uint64_t now) {
    if (phase_ != MatchPhase::Candidate || elapsed(now, started_, settings_.candidate_seconds)) return false;
    phase_ = MatchPhase::Connecting;
    started_ = now;
    good_since_.reset();
    high_ping_since_.reset();
    high_loss_since_.reset();
    high_choke_since_.reset();
    no_data_since_.reset();
    return true;
}

std::uint64_t MatchSession::remaining_candidate_ms(std::uint64_t now) const {
    if (phase_ != MatchPhase::Candidate) return 0;
    const auto duration = static_cast<std::uint64_t>(settings_.candidate_seconds) * 1000;
    return now < started_ ? duration : now - started_ >= duration ? 0 : duration - (now - started_);
}

std::uint64_t MatchSession::phase_duration_ms() const {
    switch (phase_) {
    case MatchPhase::Candidate: return settings_.candidate_seconds * 1000ULL;
    case MatchPhase::Connecting: case MatchPhase::InLobby: return settings_.connect_seconds * 1000ULL;
    case MatchPhase::Loading: return settings_.loading_seconds * 1000ULL;
    case MatchPhase::Assessing: return (no_data_since_ ? settings_.loading_seconds : settings_.quality_seconds) * 1000ULL;
    default: return 0;
    }
}

std::uint64_t MatchSession::remaining_phase_ms(std::uint64_t now) const {
    auto start = started_;
    if (phase_ == MatchPhase::Assessing) {
        if (no_data_since_) start = *no_data_since_;
        else if (high_ping_since_ || high_loss_since_ || high_choke_since_) {
            start = now;
            for (const auto& since : {high_ping_since_, high_loss_since_, high_choke_since_}) if (since) start = (std::min)(start,*since);
        }
        else if (good_since_) start = *good_since_;
    }
    const auto duration = phase_duration_ms();
    return now < start ? duration : now - start >= duration ? 0 : duration - (now - start);
}

void MatchSession::fail() {
    if (!active() || !lobby_) return;
    failed_.insert(lobby_);
    phase_ = MatchPhase::Disconnecting;
    good_since_.reset();
    high_ping_since_.reset();
    high_loss_since_.reset();
    high_choke_since_.reset();
}

void MatchSession::disconnected(bool confirmed) {
    if (phase_ != MatchPhase::Disconnecting) return;
    if (!confirmed) { phase_ = MatchPhase::NeedsDecision; return; }
    phase_ = MatchPhase::Searching;
    lobby_ = 0;
}

void MatchSession::confirm_disconnected() {
    if (phase_ == MatchPhase::NeedsDecision) {
        phase_ = MatchPhase::Searching;
        lobby_ = 0;
    }
}

void MatchSession::continue_playing() {
    if (phase_ == MatchPhase::NeedsDecision) phase_ = MatchPhase::Complete;
}

MatchEvent MatchSession::update(std::uint64_t now, const MatchObservation& observation) {
    if (phase_ == MatchPhase::Candidate && elapsed(now, started_, settings_.candidate_seconds)) {
        last_offered_[lobby_] = now;
        phase_ = MatchPhase::Searching;
        lobby_ = 0;
        return MatchEvent::CandidateExpired;
    }
    if ((phase_ == MatchPhase::Connecting || phase_ == MatchPhase::InLobby) && observation.target_confirmed && observation.lobby_waiting) {
        phase_ = MatchPhase::InLobby;
        started_ = now; // Waiting for the host to start is not a failed server connection.
        return MatchEvent::None;
    }
    if (phase_ == MatchPhase::InLobby && observation.target_confirmed &&
        (observation.connection == ConnectionState::Loading || observation.connection == ConnectionState::Playing)) {
        phase_ = MatchPhase::Loading;
        started_ = now;
    }
    if (phase_ == MatchPhase::Connecting || phase_ == MatchPhase::InLobby || phase_ == MatchPhase::Loading) {
        if (observation.target_confirmed && observation.connection == ConnectionState::Playing && observation.received_data) {
            phase_ = MatchPhase::Assessing;
            started_ = now;
        } else if (phase_ == MatchPhase::Connecting && observation.target_confirmed &&
                   (observation.connection == ConnectionState::Loading || observation.connection == ConnectionState::Playing)) {
            phase_ = MatchPhase::Loading;
            started_ = now;
        } else if (observation.target_confirmed && observation.connection == ConnectionState::Disconnected) {
            fail();
            return MatchEvent::NeedsDisconnect;
        } else if (elapsed(now, started_, phase_ == MatchPhase::Loading ? settings_.loading_seconds : settings_.connect_seconds)) {
            if ((!observation.target_confirmed && !observation.no_active_connection) || observation.connection == ConnectionState::Unknown) {
                phase_ = MatchPhase::NeedsDecision;
                return MatchEvent::NeedsDecision;
            }
            fail();
            return MatchEvent::NeedsDisconnect;
        }
    }
    if (phase_ != MatchPhase::Assessing) return MatchEvent::None;
    if (!observation.target_confirmed || observation.connection == ConnectionState::Unknown) {
        phase_ = MatchPhase::NeedsDecision;
        return MatchEvent::NeedsDecision;
    }
    if (observation.connection == ConnectionState::Disconnected) {
        fail();
        return MatchEvent::NeedsDisconnect;
    }
    if (observation.connection != ConnectionState::Playing || !observation.received_data || observation.timing_out) {
        good_since_.reset();
        high_ping_since_.reset();
        high_loss_since_.reset();
        high_choke_since_.reset();
        if (!no_data_since_) no_data_since_ = now;
        if (elapsed(now, *no_data_since_, settings_.loading_seconds)) {
            fail();
            return MatchEvent::NeedsDisconnect;
        }
        return MatchEvent::None;
    }
    no_data_since_.reset();
    const bool ping_valid = observation.ping_ms && std::isfinite(*observation.ping_ms) && *observation.ping_ms >= 0;
    const bool loss_valid = observation.loss && std::isfinite(*observation.loss) && *observation.loss >= 0 && *observation.loss <= 1;
    const bool choke_valid = observation.choke && std::isfinite(*observation.choke) && *observation.choke >= 0 && *observation.choke <= 1;
    const bool ping_bad = ping_valid && *observation.ping_ms > settings_.max_ping_ms;
    const bool loss_bad = loss_valid && *observation.loss * 100 > settings_.max_loss_percent;
    const bool choke_bad = choke_valid && *observation.choke * 100 > settings_.max_choke_percent;
    const auto track = [now](bool bad, std::optional<std::uint64_t>& since) { if (!bad) since.reset(); else if (!since) since = now; };
    track(ping_bad,high_ping_since_); track(loss_bad,high_loss_since_); track(choke_bad,high_choke_since_);
    if (ping_bad || loss_bad || choke_bad) {
        good_since_.reset();
        for (const auto& since : {high_ping_since_, high_loss_since_, high_choke_since_}) if (since && elapsed(now,*since,settings_.quality_seconds)) {
            fail(); return MatchEvent::NeedsDisconnect;
        }
    } else if (!ping_valid) {
        good_since_.reset();
        if (elapsed(now,started_,settings_.quality_seconds)) { phase_ = MatchPhase::NeedsDecision; return MatchEvent::NeedsDecision; }
    } else {
        if (!good_since_) good_since_ = now;
        if (elapsed(now,*good_since_,settings_.quality_seconds)) { phase_ = MatchPhase::Complete; return MatchEvent::Accepted; }
    }
    return MatchEvent::None;
}

}
