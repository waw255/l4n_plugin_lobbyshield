#pragma once
#include "core/matching.h"

namespace lobbyscreening {
enum class EntryPhase { Idle, Lobby, Map, Quality, Failed, Skipped, Leaving, Cancelled };
struct EntryObservation {
    bool lobby_entered = false, lobby_left = false, lobby_absent = false;
    MatchObservation game;
};

// One explicitly selected channel lobby. Never searches for another candidate.
// Engine effects and late-response generations belong to the overlay driver.
class EntryCheck {
public:
    bool start(std::uint64_t lobby,const MatchSettings& settings);
    void update(const EntryObservation& observation);
    void fail(std::string reason);
    void skip();
    void leave();
    bool active() const;
    bool busy() const { return active() || phase_==EntryPhase::Leaving; }
    bool present() const { return present_; }
    bool can_leave() const { return present_ && phase_!=EntryPhase::Leaving && phase_!=EntryPhase::Cancelled; }
    bool can_skip() const { return present_ && (active() || phase_==EntryPhase::Failed); }
    std::uint64_t lobby() const { return lobby_; }
    EntryPhase phase() const { return phase_; }
    const std::string& message() const { return message_; }
private:
    EntryPhase phase_ = EntryPhase::Idle;
    MatchSettings settings_;
    std::uint64_t lobby_=0;
    bool present_=false;
    std::string message_;
};
}
