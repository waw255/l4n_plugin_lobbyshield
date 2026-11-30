#include "core/hosting.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
using namespace lobbyscreening;

MatchObservation playing(double ping=40,double loss=.01,double choke=.01) {
    MatchObservation o; o.target_confirmed=true; o.received_data=true; o.connection=ConnectionState::Playing;
    o.server_responded=true;
    o.ping_ms=ping; o.loss=loss; o.choke=choke; return o;
}
QualityVerdict observe_window(HostingQuality& quality,MatchObservation o,std::uint64_t start=1000) {
    QualityVerdict result=QualityVerdict::Pending;
    for(std::uint64_t t=0;t<=10000;t+=250) { o.sampled_ms=start+t; result=quality.update(o,start+t); }
    return result;
}
int main() {
    MatchSettings settings; HostingQuality quality;
    quality.start(settings,1000);
    assert(observe_window(quality,playing())==QualityVerdict::Passed);
    quality.start(settings,1000);
    assert(observe_window(quality,playing(400))==QualityVerdict::Passed); // One of three is allowed.
    quality.start(settings,1000);
    assert(observe_window(quality,playing(400,.4))==QualityVerdict::Failed);
    auto two=playing(); two.choke.reset(); quality.start(settings,1000);
    assert(observe_window(quality,two)==QualityVerdict::Passed && quality.valid_metrics()==2);
    two.loss=.4; quality.start(settings,1000);
    assert(observe_window(quality,two)==QualityVerdict::Failed && quality.bad_metrics()==1);
    two.loss.reset(); quality.start(settings,1000);
    assert(observe_window(quality,two)==QualityVerdict::Insufficient);
    quality.start(settings,1000);
    for(std::uint64_t t=0;t<=10000;t+=250) {
        auto o=playing(); o.sampled_ms=1000+t; if(t==9500) { o.ping_ms=4000; o.loss=1.; o.choke=1.; }
        const auto verdict=quality.update(o,1000+t);
        if(t==10000) assert(verdict==QualityVerdict::Passed);
    }
    quality.start(settings,1000);
    for(std::uint64_t t=0;t<=10000;t+=250) {
        auto o=t<5000?playing(1000,.8,.8):playing();
        o.sampled_ms=1000+t;
        const auto verdict=quality.update(o,1000+t);
        if(t==10000) { assert(verdict==QualityVerdict::Passed); assert(*quality.metrics()[0].smoothed<120); }
    }
    quality.start(settings,1000);
    for(std::uint64_t t=0;t<=10000;t+=50) {
        auto o=playing(); o.sampled_ms=1000; // Repainting the same snapshot cannot create coverage.
        const auto verdict=quality.update(o,1000+t);
        if(t==10000) assert(verdict==QualityVerdict::Insufficient);
    }
    quality.start(settings,1000);
    for(std::uint64_t t=0;t<=10000;t+=250) {
        auto o=playing(); o.sampled_ms=1000+t; if(t>7000) { o.ping_ms=NAN; o.loss.reset(); o.choke=2; }
        const auto verdict=quality.update(o,1000+t);
        if(t==10000) assert(verdict==QualityVerdict::Insufficient);
    }

    HostServerMatch task;
    assert(task.start_native(1000,20,30)); task.set_server_type("official");
    assert(task.requesting(1000)); task.started(1001);
    assert(task.phase()==HostMatchPhase::NativeSearch && !task.timed_phase() && !task.expired(9999999));
    assert(task.actions()==std::vector<HostTaskAction>{HostTaskAction::CancelSearch});
    assert(task.bind_target(100,10000000) && !task.expired(10019999) && task.expired(10020000));
    assert(!task.admitted() && task.actions()==std::vector<HostTaskAction>{HostTaskAction::CancelSearch}); // Knowing an IP does not prove a response.
    task.blacklist_target("failed"); task.cancel_attempt(10020000); task.cancelled(10020001,true);
    assert(task.advance(10021000) && task.blacklisted(100) && !task.timed_phase());
    assert(!task.bind_target(100,10022000));
    task.stop(); assert(!task.blacklisted(100));

    assert(task.start({100,200,100},1000,20,30) && task.count()==2);
    assert(task.requesting(1000)); task.started(1500); task.retry(5000); task.requesting(6000); task.started(7000);
    assert(task.expired(21000)); // Success/retry calls never reset this target's deadline.
    assert(task.actions()==std::vector<HostTaskAction>({HostTaskAction::CancelSearch,HostTaskAction::Skip}));
    task.blacklist_target("timeout"); task.cancelled(21000,true); assert(task.advance(22000) && task.target()==200 && task.blacklisted(100));
    task.requesting(22000); task.started(22001);
    auto loading=playing(); loading.connection=ConnectionState::Loading; loading.received_data=false;
    task.observe(loading,23000); task.retry(24000); task.requesting(24500); task.started(25000);
    assert(task.phase()==HostMatchPhase::Loading && task.remaining_ms(30000)==23000 && task.expired(53000));
    task.blacklist_target("load timeout"); task.cancelled(53000,true);
    assert(!task.advance(54000) && task.phase()==HostMatchPhase::Exhausted && !task.blacklisted(100) && task.failures().size()==2);

    assert(task.start_native(1000,20,30,true)); task.set_quality(settings); task.requesting(1000); task.started(1001);
    assert(task.actions()==std::vector<HostTaskAction>{HostTaskAction::CancelPlugin});
    assert(task.expired(21000));
    auto local=playing(); local.ping_ms.reset(); local.loss.reset(); local.choke.reset();
    assert(task.observe(local,20000)==MatchEvent::Accepted && !task.active()); // Local quality is skipped.
    assert(task.start_native(1000,20,30,true)); task.requesting(1000); task.cancelled(21000,true);
    assert(!task.advance(21001) && task.phase()==HostMatchPhase::Failed);

    assert(task.start({100,200},1000,20,30)); task.set_server_type("dedicated"); task.set_quality(settings);
    task.requesting(1000); task.started(1001);
    for(std::uint64_t t=0;t<=10000;t+=250) {
        auto o=playing(); o.sampled_ms=2000+t;
        const auto event=task.observe(o,2000+t);
        if(t==0) assert(task.actions()==std::vector<HostTaskAction>({HostTaskAction::Close,HostTaskAction::Switch,HostTaskAction::DisconnectAndStop,HostTaskAction::StopOnly}));
        if(t==10000) assert(event==MatchEvent::Accepted && !task.active());
    }
    const auto complete_generation=task.generation(); task.stop(); assert(task.generation()!=complete_generation);
    assert(task.start({100},1000,20,30)); task.set_quality(settings); task.set_server_type("official");
    for(std::uint64_t t=0;t<=10000;t+=250) {
        auto o=playing(); o.sampled_ms=1000+t; o.loss.reset(); o.choke.reset();
        const auto event=task.observe(o,1000+t);
        if(t==10000) assert(event==MatchEvent::NeedsDecision && task.active() && !task.expired(9999999));
    }
    const auto actions=task.actions(); assert(std::find(actions.begin(),actions.end(),HostTaskAction::Switch)!=actions.end()); // Missing quality data also offers native re-search.
    task.accept(); assert(task.phase()==HostMatchPhase::Complete);
    assert(task.start({100},1000,20,30)); task.set_quality(settings); task.observe(playing(),1000);
    auto lost=playing(); lost.received_data=false;
    assert(task.observe(lost,2000)==MatchEvent::None && task.observe(lost,5000)==MatchEvent::NeedsDisconnect);
    lost.connection=ConnectionState::Disconnected;
    assert(task.observe(lost,5001)==MatchEvent::NeedsDisconnect);
    task.stop();
    assert(task.start({100,200},1000,20,30));
    task.requesting(1000); task.cancelled(2000,true); assert(task.advance(2000));
    task.recovering(2000); task.recovering(9000); // Repeated create attempts share one recovery deadline.
    assert(task.phase()==HostMatchPhase::Waiting && !task.recovery_expired(31999) && task.recovery_expired(32000));
    task.retry(32001); assert(task.requesting(32001)); task.started(33000);
    assert(!task.recovery_expired(999999) && !task.expired(52000) && task.expired(52001));
    task.stop();
    assert(task.start({100},1000,20,30)); task.set_quality(settings);
    for(std::uint64_t t=0;t<10000;t+=250) {
        auto o=playing(); o.sampled_ms=1000+t; o.loss.reset(); o.choke.reset();
        assert(task.observe(o,1000+t)==MatchEvent::None);
    }
    auto gap=playing(); gap.received_data=false;
    assert(task.observe(gap,11000)==MatchEvent::NeedsDecision); // A short packet gap is not a failed quality vote.
    assert(task.observe(gap,12000)==MatchEvent::None);
    gap.target_confirmed=false; gap.connection=ConnectionState::Disconnected;
    assert(task.observe(gap,12001)==MatchEvent::None); // Unknown ownership stays non-destructive.
    gap.target_confirmed=true;
    assert(task.observe(gap,12002)==MatchEvent::NeedsDisconnect); // Manual choice still monitors real disconnects.
    gap.connection=ConnectionState::Playing;
    assert(task.observe(gap,14000)==MatchEvent::NeedsDisconnect); // Sustained no-packet failure is independent.
    task.needs_decision(HostDecision::Ownership);
    const auto safe=task.actions();
    assert(safe==std::vector<HostTaskAction>({HostTaskAction::Close,HostTaskAction::StopOnly}));
    assert(task.observe(gap,99999)==MatchEvent::None); // Uncertain ownership cannot become an automatic disconnect.
    task.stop(); assert(task.start({100},1000,20,30));
    auto stalled=playing(); stalled.received_data=false;
    assert(task.observe(stalled,2000)==MatchEvent::None && task.observe(stalled,5000)==MatchEvent::NeedsDisconnect);
    quality.start(settings,1000); assert(observe_window(quality,playing())==QualityVerdict::Passed);
    const auto samples=quality.metrics()[0].samples; const auto smooth=quality.metrics()[0].smoothed;
    auto too_late=playing(9999,1,1); too_late.sampled_ms=12000;
    assert(quality.update(too_late,12000)==QualityVerdict::Passed && quality.metrics()[0].samples==samples && quality.metrics()[0].smoothed==smooth);
    quality.start(settings,1000);
    for(std::uint64_t t=0;t<10000;t+=250) { auto o=playing(); o.sampled_ms=1000+t; quality.update(o,1000+t); }
    too_late.sampled_ms=15000;
    assert(quality.update(too_late,15000)==QualityVerdict::Passed); // A delayed repaint cannot consume a post-window spike.
    task.stop(); assert(task.start_native(1000,20,30,true)); task.requesting(1000); task.started(1001);
    task.recovering(5000); task.retry(6000); task.requesting(7000); task.started(7001);
    assert(task.remaining_ms(20000)==1000 && task.observe(local,21000)==MatchEvent::NeedsDisconnect);
    task.stop(); assert(task.start({100,200},1000,20,30)); task.requesting(1000);
    auto generation=task.generation(); task.cancel_attempt(2000); assert(task.generation()!=generation);
    generation=task.generation(); task.cancel_attempt(2200); assert(task.generation()==generation); // Repeated cancellation is the same operation.
    task.cancelled(2300,true); assert(task.advance(2400) && task.generation()!=generation);
    generation=task.generation(); task.needs_decision(); assert(task.generation()!=generation);
    generation=task.generation(); task.needs_decision(); task.retry(5000);
    assert(task.generation()==generation && task.phase()==HostMatchPhase::NeedsDecision); // Late retries cannot unpause ownership.
    task.stop(); assert(task.start({100},1000,20,30)); task.requesting(1000);
    MatchObservation unknown;
    assert(task.observe(unknown,21000)==MatchEvent::NeedsDecision && task.decision()==HostDecision::Ownership);
    // Every server type uses the same action policy in both UI surfaces.
    for(const std::string type:{"official","local","dedicated","group"}) {
        task.stop();
        if(type=="official" || type=="local" || type=="dedicated") assert(task.start_native(1000,20,30,type=="local"));
        else assert(task.start({100},1000,20,30));
        task.set_server_type(type); task.set_quality(settings); task.requesting(1000); task.started(1001);
        assert(task.actions()==(type=="local"?std::vector<HostTaskAction>{HostTaskAction::CancelPlugin}:
            type=="group"?std::vector<HostTaskAction>{HostTaskAction::CancelSearch,HostTaskAction::Skip}:
            std::vector<HostTaskAction>{HostTaskAction::CancelSearch}));
        auto p=playing(); p.sampled_ms=2000; task.observe(p,2000);
        if(type=="local") assert(!task.active() && task.actions().empty());
        else {
            auto expected=std::vector<HostTaskAction>{HostTaskAction::Close};
            if(type!="official") expected.push_back(HostTaskAction::Switch);
            expected.push_back(HostTaskAction::DisconnectAndStop); expected.push_back(HostTaskAction::StopOnly);
            assert(task.actions()==expected);
        }
    }
    // Both native-best and an explicitly selected best queue must switch their
    // buttons on admission, without starting the quality clock or declaring success.
    for(int variant=0;variant<5;++variant) {
        task.stop(); const bool local_server=variant==1,finite=variant>=3;
        if(finite) assert(task.start({100,200},1000,20,30));
        else assert(task.start_native(1000,20,30,local_server));
        task.set_server_type(variant==0?"official":local_server?"local":variant==4?"group":"dedicated");
        task.set_quality(settings); task.requesting(1000); task.started(1001);
        if(!finite && !local_server) assert(task.bind_target(100,1100));
        const auto waiting=task.actions();
        auto attempt=playing(); attempt.connection=ConnectionState::Connecting;
        attempt.server_responded=false; attempt.received_data=false;
        assert(task.observe(attempt,1200)==MatchEvent::None && !task.admitted() && !task.entered_game() && task.actions()==waiting);
        attempt.server_responded=true;
        assert(task.observe(attempt,1300)==MatchEvent::None);
        assert(task.admitted()!=local_server && !task.entered_game()); // Local needs native loading, not a loopback packet.
        attempt.connection=ConnectionState::Loading;
        assert(task.observe(attempt,2000)==MatchEvent::None && task.admitted() && !task.entered_game());
        const auto admitted_actions=task.actions();
        assert(admitted_actions==(local_server?std::vector<HostTaskAction>{HostTaskAction::Close,HostTaskAction::CancelPlugin}:
            variant==0?std::vector<HostTaskAction>{HostTaskAction::Close,HostTaskAction::DisconnectAndStop,HostTaskAction::StopOnly}:
            std::vector<HostTaskAction>{HostTaskAction::Close,HostTaskAction::Switch,HostTaskAction::DisconnectAndStop,HostTaskAction::StopOnly}));
        assert(task.phase()==HostMatchPhase::Loading && task.quality().metrics()[0].samples==0);
        assert(task.observe(MatchObservation{},2100)==MatchEvent::None && task.admitted() && task.actions()==admitted_actions);
        assert(task.remaining_ms(3000)==29000); // The loading deadline is still anchored to the first loading sample.
        task.recovering(4000);
        assert(!task.admitted() && !task.entered_game() && task.actions()==waiting);
        task.retry(5000); task.requesting(5000); task.started(5001);
        assert(task.remaining_ms(6000)==26000); // A state/name change does not restart a deadline.
    }
    task.stop(); assert(task.start({100},1000,20,30)); task.set_quality(settings); task.requesting(1000); task.started(1001);
    auto reply=playing(); reply.connection=ConnectionState::Connecting; reply.received_data=false;
    assert(task.observe(reply,2000)==MatchEvent::None && task.admitted());
    task.needs_decision();
    assert(task.actions()==std::vector<HostTaskAction>({HostTaskAction::Close,HostTaskAction::StopOnly}));
    quality.start(settings,1000);
    for(std::uint64_t t=0;t<=10000;t+=250) {
        auto o=playing(); o.sampled_ms=1000+t;
        if(t%1000) { o.loss.reset(); o.choke.reset(); }
        const auto verdict=quality.update(o,1000+t);
        if(t==10000) assert(verdict==QualityVerdict::Insufficient); // Recent data alone is not half-window coverage.
    }
    std::cout<<"Hosting deadlines, fixed queues, action policy and robust quality windows passed\n";
}
