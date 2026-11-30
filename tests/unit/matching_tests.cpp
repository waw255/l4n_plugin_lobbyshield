#include "core/matching.h"
#include <cassert>
#include <iostream>

using namespace lobbyscreening;

int main() {
    MatchSession session;
    MatchSettings settings;
    assert(settings.candidate_seconds==30);
    { MatchSession automatic; assert(automatic.start(settings) && automatic.offer(123,1000,true)); assert(automatic.phase()==MatchPhase::Connecting && automatic.remaining_candidate_ms(1000)==0); }
    settings.candidate_seconds=8;
    MatchObservation unknown;
    assert(session.start(settings));
    assert(session.offer(100, 1000));
    assert(session.remaining_candidate_ms(1000) == 8000);
    assert(session.update(8999, unknown) == MatchEvent::None);
    assert(session.update(9000, unknown) == MatchEvent::CandidateExpired);
    assert(!session.offer(100, 38999));
    assert(session.offer(100, 39000));
    assert(session.connect(39001));
    assert(session.update(59001, unknown) == MatchEvent::NeedsDecision);
    session.fail();
    assert(session.blacklisted(100));
    session.disconnected(true);
    assert(!session.offer(100, 100000));
    assert(session.offer(101, 100000));
    assert(session.connect(100001));
    MatchObservation loading{ConnectionState::Loading, true};
    assert(session.update(100002, loading) == MatchEvent::None);
    assert(session.update(130002, loading) == MatchEvent::NeedsDisconnect);
    session.disconnected(true);
    assert(session.offer(102, 130003));
    assert(session.connect(130004));
    MatchObservation playing{ConnectionState::Playing, true, true, 250.0, 0.0, 0.0};
    assert(session.update(130005, playing) == MatchEvent::None);
    assert(session.update(140005, playing) == MatchEvent::NeedsDisconnect);
    session.disconnected(true);
    assert(session.offer(103, 140006));
    assert(session.connect(140007));
    playing.ping_ms = 50;
    playing.loss = .4;
    assert(session.update(140008, playing) == MatchEvent::None);
    assert(session.update(150008, playing) == MatchEvent::NeedsDisconnect);
    session.disconnected(true);
    assert(session.offer(104, 150009));
    assert(session.connect(150010));
    playing.loss = std::nullopt; playing.ping_ms.reset();
    assert(session.update(150011, playing) == MatchEvent::None);
    assert(session.update(160011, playing) == MatchEvent::NeedsDecision);
    session.continue_playing();
    assert(session.phase() == MatchPhase::Complete);
    assert(session.start(settings));
    assert(session.offer(100, 200000));
    assert(session.connect(200001));
    playing.loss = 0; playing.ping_ms=50;
    assert(session.update(200002, playing) == MatchEvent::None);
    assert(session.update(210002, playing) == MatchEvent::Accepted);
    // Independent ten-second timers: alternating bad ping and bad loss is not continuous failure of either.
    assert(session.start(settings));
    assert(session.offer(105, 300000) && session.connect(300001));
    playing.ping_ms = 250;
    assert(session.update(300002, playing) == MatchEvent::None);
    playing.ping_ms = 50;
    playing.loss = .4;
    assert(session.update(305002, playing) == MatchEvent::None);
    playing.ping_ms = 250;
    playing.loss = 0;
    assert(session.update(310002, playing) == MatchEvent::None);
    assert(session.update(320002, playing) == MatchEvent::NeedsDisconnect);
    session.disconnected(true);
    // Known-disconnected connection timeout can retry without issuing a disconnect command.
    assert(session.offer(106, 330000) && session.connect(330001));
    MatchObservation disconnected;
    disconnected.connection = ConnectionState::Disconnected;
    disconnected.no_active_connection = true;
    assert(session.update(330002, disconnected) == MatchEvent::None);
    assert(session.update(350001, disconnected) == MatchEvent::NeedsDisconnect);
    session.disconnected(true);
    // A target that stops sending data must not stay in assessment forever.
    assert(session.offer(107, 360000) && session.connect(360001));
    playing.ping_ms = 50;
    assert(session.update(360002, playing) == MatchEvent::None);
    playing.received_data = false;
    assert(session.update(361002, playing) == MatchEvent::None);
    playing.timing_out = true;
    assert(session.update(365002, playing) == MatchEvent::None); // A four-second receive warning is not a disconnect timeout.
    assert(session.update(391002, playing) == MatchEvent::NeedsDisconnect);
    session.disconnected(true);
    assert(session.offer(108, 400000) && session.connect(400001));
    playing.received_data = true;
    playing.timing_out = false;
    playing.ping_ms = 250;
    playing.loss.reset();
    assert(session.update(400002, playing) == MatchEvent::None);
    assert(session.update(410002, playing) == MatchEvent::NeedsDisconnect); // Unknown loss never blocks a known ping failure.
    session.disconnected(true);
    assert(session.offer(109, 420000) && session.connect(420001));
    playing.received_data = false;
    assert(session.update(420002, playing) == MatchEvent::None);
    assert(session.phase() == MatchPhase::Loading); // Signon complete without new packets still waits for game data.
    assert(session.update(450002, playing) == MatchEvent::NeedsDisconnect);
    session.disconnected(true);
    assert(session.offer(110, 500000) && session.connect(500001));
    MatchObservation lobby_wait;
    lobby_wait.target_confirmed = true;
    lobby_wait.lobby_waiting = true;
    assert(session.update(500002, lobby_wait) == MatchEvent::None && session.phase() == MatchPhase::InLobby);
    assert(session.update(900000, lobby_wait) == MatchEvent::None && !session.blacklisted(110));
    assert(session.update(900001, loading) == MatchEvent::None && session.phase() == MatchPhase::Loading);
    assert(session.phase_duration_ms() == 30000 && session.remaining_phase_ms(901001) == 29000);
    playing.received_data = true; playing.ping_ms = 50; playing.loss = 0;
    assert(session.update(901002, playing) == MatchEvent::None && session.phase() == MatchPhase::Assessing);
    assert(session.phase_duration_ms() == 10000 && session.remaining_phase_ms(906002) == 5000);
    assert(session.update(911002, playing) == MatchEvent::Accepted);
    assert(session.start(settings) && session.offer(111, 920000) && session.connect(920001));
    assert(session.update(920002, lobby_wait) == MatchEvent::None);
    assert(session.update(940002, unknown) == MatchEvent::NeedsDecision); // Lost lobby identity cannot wait forever.
    session.stop(); assert(session.start(settings) && session.offer(112,950000,true));
    playing.choke=.6; playing.loss=0; playing.ping_ms=50;
    assert(session.update(950001,playing)==MatchEvent::None);
    assert(session.update(960001,playing)==MatchEvent::NeedsDisconnect);
    session.stop(); assert(session.start(settings));
    const std::vector<std::uint64_t> order{30,10,40,20};
    assert(session.offer_next(order,1000000) && session.lobby()==30);
    assert(session.skip() && session.blacklisted(30));
    assert(session.offer_next(order,1000001) && session.lobby()==10);
    assert(session.prioritize(30,1000002) && session.phase()==MatchPhase::Connecting && session.blacklisted(30));
    assert(!session.prioritize(20,1000003)); // A transport must be stopped before replacing its target.
    session.fail(); session.disconnected(true);
    assert(session.offer_next(order,1000004) && session.lobby()==40); // 10 remains in cooldown; 30 remains blacklisted.
    assert(session.prioritize(20,1000005)); session.fail(); session.disconnected(true);
    assert(!session.offer(20,2000000));
    assert(session.offer_next(order,2000001) && session.lobby()==10);
    assert(session.prioritize(10,2000002));
    assert(session.interrupt()); session.disconnected(false); session.confirm_disconnected();
    assert(session.phase()==MatchPhase::Searching && !session.blacklisted(10) && session.blacklisted(30) && session.blacklisted(20));
    std::cout << "Matching countdown, automatic join, independent ping/loss/choke timers and retry state machine passed\n";
}
