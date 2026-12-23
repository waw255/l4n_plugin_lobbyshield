#include "core/entry_check.h"
#include <cassert>
#include <iostream>
using namespace lobbyscreening;
EntryObservation game(std::uint64_t now,double ping=40,double loss=.01,double choke=.01) {
    EntryObservation o; o.lobby_entered=true; o.game.target_confirmed=o.game.received_data=o.game.server_responded=true;
    o.game.connection=ConnectionState::Playing; o.game.sampled_ms=now;
    o.game.ping_ms=ping; o.game.loss=loss; o.game.choke=choke; return o;
}
int main() {
    MatchSettings settings; settings.connect_seconds=settings.loading_seconds=settings.quality_seconds=1;
    EntryCheck check;
    assert(!check.start(0,settings) && check.start(100,settings));
    assert(check.phase()==EntryPhase::Lobby && !check.can_leave() && !check.can_skip());
    EntryObservation absent; absent.lobby_absent=true;
    for(int i=0;i<100;++i) {
        absent.game.sampled_ms=1000000ULL*i; check.update(absent);
        assert(check.active() && check.phase()==EntryPhase::Lobby && !check.can_leave() && !check.can_skip());
    }
    EntryObservation room; room.lobby_entered=true;
    check.update(room); assert(check.phase()==EntryPhase::Map && check.can_leave() && check.can_skip());
    for(int i=0;i<100;++i) {
        room.game.sampled_ms=1000000ULL*i; check.update(room);
        assert(check.phase()==EntryPhase::Map && check.can_leave() && check.can_skip());
    }
    auto loading=game(3000); loading.game.connection=ConnectionState::Loading; loading.game.received_data=false;
    check.update(loading); assert(check.phase()==EntryPhase::Map);
    check.update(game(4000)); assert(check.phase()==EntryPhase::Quality);
    for(std::uint64_t now=10000;now<=100000000;now+=1000000) {
        check.update(game(now)); assert(check.phase()==EntryPhase::Quality && check.busy() && check.can_leave() && check.can_skip());
    }
    for(bool missing:{false,true}) {
        auto observation=game(200000000,500,.6,.6);
        if(missing) { observation.game.loss.reset(); observation.game.choke.reset(); }
        check.update(observation); assert(check.phase()==EntryPhase::Quality && check.active());
    }
    auto unknown=game(200000001); unknown.lobby_entered=false; unknown.game.target_confirmed=false;
    check.update(unknown); check.update({});
    assert(check.phase()==EntryPhase::Quality && check.can_leave() && check.can_skip()); // Missing samples preserve known membership.
    auto timing_out=game(200000002); timing_out.game.timing_out=true;
    check.update(timing_out); assert(check.phase()==EntryPhase::Quality && check.busy()); // Informational only, no timed failure.
    check.update(absent);
    assert(check.phase()==EntryPhase::Cancelled && !check.busy() && !check.can_leave() && !check.can_skip());
    check.update(game(300000000)); assert(check.phase()==EntryPhase::Cancelled && !check.present()); // Late evidence cannot restart an ended attempt.
    assert(check.start(200,settings) && check.lobby()==200 && check.phase()==EntryPhase::Lobby);
    check.update(room); check.skip();
    assert(check.phase()==EntryPhase::Skipped && !check.busy() && check.can_leave() && !check.can_skip());
    check.update(absent); assert(check.phase()==EntryPhase::Cancelled && !check.can_leave()); // Still follows membership after skipping.
    check.start(100,settings); check.update(room); check.leave();
    check.update({}); assert(check.phase()==EntryPhase::Leaving && check.busy() && !check.can_leave() && !check.can_skip());
    EntryObservation left; left.lobby_left=true; check.update(left);
    assert(check.phase()==EntryPhase::Cancelled && !check.busy());
    check.start(100,settings); check.fail("Steam 拒绝加入");
    check.update(absent); assert(check.phase()==EntryPhase::Failed && !check.can_leave() && !check.can_skip());
    check.start(100,settings); check.update(room); auto disconnected=game(300000001);
    disconnected.game.connection=ConnectionState::Disconnected;
    check.update(disconnected); assert(check.phase()==EntryPhase::Cancelled && !check.can_leave() && !check.can_skip());
    // Same ID and a different ID both start a fresh explicit attempt.
    check.start(100,settings); check.update(room); check.start(100,settings);
    assert(check.phase()==EntryPhase::Lobby && !check.present());
    check.start(200,settings); assert(check.lobby()==200 && !check.can_skip());
    check.start(300,settings,true);check.update(room,100);check.update(game(200),200);
    assert(check.phase()==EntryPhase::Quality && check.remaining_close_ms(200)==10000);
    check.update(game(500,500,.6,.6),500);assert(check.remaining_close_ms(500)==9700);
    check.update({},10199);assert(check.phase()==EntryPhase::Quality);
    check.update({},10200);assert(check.phase()==EntryPhase::Complete && !check.busy());
    check.update(game(20000),20000);assert(check.phase()==EntryPhase::Complete);
    check.stop();assert(check.phase()==EntryPhase::Complete && !check.can_leave());
    check.start(300,settings);check.update(room);check.stop();
    assert(check.phase()==EntryPhase::Cancelled && !check.busy() && !check.can_leave() && !check.can_skip());
    check.update(game(20001));assert(check.phase()==EntryPhase::Cancelled && !check.present());
    check.start(300,settings);check.update(room);check.skip();check.stop();
    assert(check.phase()==EntryPhase::Skipped && !check.can_leave() && !check.can_skip());
    check.start(300,settings,true);check.update(room,100);check.update(game(200),200);
    check.update(absent,300);assert(check.phase()==EntryPhase::Cancelled && !check.busy());
    std::cout<<"Untimed admission, membership, restart, skip and one-shot ten-second completion passed\n";
}
