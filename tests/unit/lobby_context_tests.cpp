#include "game/lobby_context.h"
#include <cassert>
#include <iostream>
using namespace lobbyscreening;
int main() {
    LobbyContextTracker tracker; GameConnectionSnapshot g;
    g.available=g.native_available=true; g.sampled_ms=1000; g.signon=0;
    assert(tracker.update(g,0,{},false,1000).stage==LobbyStage::None);
    g.native_session=123; g.identity.native_lobby=456; g.native_state=2;
    auto c=tracker.update(g,456,false,false,1000); assert(c.has_lobby() && c.role==LobbyRole::Member && !c.host());
    g.sampled_ms=1100; g.native_host=true;
    c=tracker.update(g,456,true,false,1100); assert(c.role_changed && c.host());
    g.sampled_ms=1200; g.native_host=false;
    c=tracker.update(g,456,false,true,1200); assert(c.role_changed && c.role==LobbyRole::Member);
    c=tracker.update(g,456,true,true,1200); assert(c.role==LobbyRole::Unknown); // Conflicting permission evidence.
    g.native_host=true; g.sampled_ms=1300; tracker.update(g,456,true,true,1300);
    g.native_game_started=true; g.native_state=5; g.identity.server={0x01020304,27015};
    g.ping_ms=20; g.received_bytes=0; g.signon=1; g.sampled_ms=1400;
    c=tracker.update(g,456,true,true,1400);
    assert(c.stage==LobbyStage::Waiting && c.host()); // Cached IP, ping and Start are not admission.
    g.native_host=false; g.sampled_ms=1500;
    c=tracker.update(g,456,false,true,1500);
    assert(c.role_changed && c.role==LobbyRole::Member); // Keep syncing roles until the server responds.
    g.native_host=true; g.sampled_ms=1600;
    assert(tracker.update(g,456,true,true,1600).role_changed);
    g.identity.channel=789; g.identity.created=1; g.received_bytes=128; g.sampled_ms=1700;
    c=tracker.update(g,456,true,true,1700,ServerEndpoint{0x05060708,27015});
    assert(c.stage==LobbyStage::Waiting); // A different server cannot satisfy this attempt.
    c=tracker.update(g,456,true,true,1700,g.identity.server);
    assert(c.stage==LobbyStage::Admitting && c.host() && g.map.empty() && g.signon==1);
    g.native_host=false; g.signon=3; g.sampled_ms=1800;
    c=tracker.update(g,456,false,true,1800,g.identity.server);
    assert(c.host() && c.stage==LobbyStage::Admitting && !c.role_changed); // Loading retains the admitted role.
    g.signon=6; g.sampled_ms=1900;
    assert(tracker.update(g,456,false,true,1900).stage==LobbyStage::Admitting);
    c=tracker.update(g,0,{},true,3000); assert(!c.fresh && c.stage==LobbyStage::Admitting);
    g.sampled_ms=3100; g.signon=0; g.identity.channel=0;
    c=tracker.update(g,456,false,true,3100);
    assert(c.stage==LobbyStage::Abnormal); // Disconnect ends admission even if the native ID remains.
    assert(tracker.update(g,456,false,true,3100).stage==LobbyStage::Abnormal); // Repainting the same sample cannot imply recovery.
    g.native_game_started=false; g.native_state=2; g.sampled_ms=3200;
    c=tracker.update(g,456,false,true,3200);
    assert(c.stage==LobbyStage::Waiting && c.role==LobbyRole::Member); // Recovery reconfirms permission.
    g.native_session=0; g.identity.native_lobby=0;
    c=tracker.update(g,456,true,true,3200); assert(c.stage==LobbyStage::Abnormal && !c.has_lobby());
    c=tracker.update(g,0,{},false,3200); assert(c.stage==LobbyStage::None);
    g.native_session=234; g.identity.native_lobby=567; g.native_host=true;
    g.identity.channel=456; g.identity.server={}; g.loopback=true; g.signon=1; g.sampled_ms=3300;
    c=tracker.update(g,567,true,true,3300); assert(c.host() && c.stage==LobbyStage::Waiting);
    g.signon=2; g.sampled_ms=3400;
    c=tracker.update(g,567,true,true,3400);
    assert(c.host() && c.stage==LobbyStage::Admitting && g.map.empty()); // Local admission begins at native map loading.
    LobbyContextTracker failed_search;
    g.native_state=2; g.native_game_started=false; g.signon=0; g.loopback=false;
    g.identity.channel=0; g.sampled_ms=3500;
    assert(failed_search.update(g,567,true,true,3500).stage==LobbyStage::Waiting);
    g.native_search_failed=true; g.sampled_ms=3600;
    assert(failed_search.update(g,567,true,true,3600).stage==LobbyStage::Abnormal);
    assert(failed_search.update(g,567,true,true,4300).stage==LobbyStage::Abnormal); // Sampling gaps do not erase the failure.
    g.native_search_failed=false; g.sampled_ms=4400;
    assert(failed_search.update(g,567,true,true,4400).stage==LobbyStage::Waiting); // Native cancellation restored this lobby.
    std::cout<<"Response-driven admission, pre-response roles, loading, recovery and stale samples passed\n";
}
