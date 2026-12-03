#include "game/game_connection.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

using namespace lobbyscreening;

namespace {
constexpr std::uintptr_t engine = 0x10000000, client = 0x20000000, channel = 0x30000000;
constexpr std::uintptr_t matchmaking = 0x40000000;
constexpr std::uintptr_t game_ui = 0x50000000;
struct Memory {
    std::vector<unsigned char> image = std::vector<unsigned char>(0x740000);
    std::vector<unsigned char> state = std::vector<unsigned char>(0x2000);
    std::vector<unsigned char> network = std::vector<unsigned char>(0x4500);
    std::vector<unsigned char> match_image = std::vector<unsigned char>(0x8a000);
    std::vector<unsigned char> ui_image = std::vector<unsigned char>(0x263000);
    bool read(std::uintptr_t address, void* output, std::size_t size) const {
        for (const auto& region : {std::make_pair(engine, &image), std::make_pair(client, &state), std::make_pair(channel, &network), std::make_pair(matchmaking, &match_image),std::make_pair(game_ui,&ui_image)}) {
            if (address >= region.first && address - region.first <= region.second->size() && size <= region.second->size() - (address - region.first)) {
                std::memcpy(output, region.second->data() + address - region.first, size);
                return true;
            }
        }
        return false;
    }
    template<typename T> void write(std::uintptr_t address, T value) {
        for (const auto& region : {std::make_pair(engine, &image), std::make_pair(client, &state), std::make_pair(channel, &network), std::make_pair(matchmaking, &match_image),std::make_pair(game_ui,&ui_image)}) {
            if (address >= region.first && address - region.first + sizeof(value) <= region.second->size()) {
                std::memcpy(region.second->data() + address - region.first, &value, sizeof(value));
                return;
            }
        }
        assert(false);
    }
};
GameConnectionSnapshot playing(std::uint64_t now, std::uintptr_t pointer = channel) {
    GameConnectionSnapshot result;
    result.available = true;
    result.sampled_ms = now;
    result.signon = 6;
    result.identity = {pointer, 100, {0x01020304, 27015}};
    result.received_bytes = 1000;
    result.ping_ms = 50;
    result.map = "c1m1_hotel";
    return result;
}
}

int main() {
    Memory memory;
    const GameMemoryReader read = [&](std::uintptr_t address, void* output, std::size_t size) { return memory.read(address, output, size); };
    assert(!validate_engine_layout(read, engine));
    assert(!read_game_connection(read, engine, 1000).available);
    memory.write<std::uint32_t>(engine + 0x4268ec, client);
    auto idle = read_game_connection(read, engine, 1000);
    assert(idle.available && idle.disconnected());
    memory.write<std::uint32_t>(client + 8 + 0x10, channel);
    memory.write<int>(client + 8 + 0x68, 6);
    assert(!read_game_connection(read, engine, 1000).available); // Wrong network vtable.
    memory.write<std::uint32_t>(channel, engine + 0x390f5c);
    constexpr auto demo_player = client + 0x1000;
    memory.write<std::uint32_t>(engine + 0x4ef2f0, demo_player);
    memory.write<std::uint32_t>(demo_player, engine + 0x35b544);
    memory.write<int>(channel + 0x98, 3);
    memory.write<std::uint32_t>(channel + 0x9c, 0x04030201);
    memory.write<std::uint16_t>(channel + 0xa0, 0x8769); // 27015 in network byte order.
    memory.write<double>(engine + 0x6b2b48, 100);
    memory.write<double>(channel + 0xa8, 80);
    memory.write<float>(channel + 0xa4, 99.5f);
    memory.write<float>(channel + 0x568, 0.25f);
    memory.write<float>(channel + 0x564, 0.125f);
    memory.write<float>(channel + 0x1e2c + 0x55c, 0.125f);
    memory.write<float>(channel + 0x1e2c + 0x560, 0.0625f);
    memory.write<std::uint32_t>(channel + 0x1e2c + 0x570, 4096);
    memory.write<float>(channel + 0x4230, 0.03125f);
    memory.write<float>(channel + 0x4234, 0.00125f);
    memory.write<float>(channel + 0x554, 2048);
    memory.write<float>(channel + 0x558, 30);
    memory.write<float>(channel + 0x1e2c + 0x554, 4096);
    memory.write<float>(channel + 0x1e2c + 0x558, 60);
    std::memcpy(memory.state.data() + 8 + 0xe0, "c1m1_hotel", 11);
    auto live = read_game_connection(read, engine, 2000);
    assert(live.available && !live.disconnected() && live.signon == 6);
    assert(live.identity.server.ip == 0x01020304 && live.identity.server.port == 27015);
    assert(endpoint_text(live.identity.server) == "1.2.3.4:27015");
    assert(live.ping_ms == 250 && live.average_ping_ms == 125 && live.loss == 0.125 && live.choke == 0.0625);
    assert(live.received_bytes == 4096 && live.seconds_since_received == 0.5 && live.server_frame_ms == 31.25);
    assert(live.outgoing_kbps == 2 && live.incoming_kbps == 4 && live.outgoing_packets == 30 && live.incoming_packets == 60);
    assert(live.server_frame_var_ms && std::abs(*live.server_frame_var_ms - 1.25) < .0001);
    assert(live.map == "c1m1_hotel" && !live.timing_out);
    memory.write<unsigned char>(channel + 0x30, 1); // This byte is not CNetChan::IsPlayback.
    assert(!read_game_connection(read, engine, 2001).playback);
    memory.write<unsigned char>(demo_player + 0x5d0, 1);
    assert(read_game_connection(read, engine, 2002).playback);
    memory.write<unsigned char>(demo_player + 0x5d0, 0);
    memory.write<float>(channel + 0x568, std::numeric_limits<float>::quiet_NaN());
    memory.write<float>(channel + 0x1e2c + 0x55c, 1.5f);
    memory.write<float>(channel + 0xa4, 95);
    live = read_game_connection(read, engine, 2100);
    assert(live.available && !live.ping_ms && !live.loss && live.timing_out);
    memory.write<float>(channel + 0x4208, -1);
    assert(!read_game_connection(read, engine, 2101).timing_out);
    memory.write<int>(client + 8 + 0x68, 7);
    assert(!read_game_connection(read, engine, 2200).available);

    assert(!read_native_session(read, matchmaking).available);
    // Pregame settings remain usable without a readable gameplay network channel.
    GameConnectionSnapshot pregame;
    pregame.sampled_ms = 1000;
    pregame.native_available = true;
    pregame.native_host = true;
    pregame.native_state = 2;
    pregame.native_session = 123;
    pregame.identity.native_lobby = 456;
    assert(!pregame.fresh(1100) && native_host_lobby_ready(pregame, 456, 1100));
    assert(!native_host_lobby_ready(pregame, 999, 1100) && !native_host_lobby_ready(pregame, 456, 1501));
    assert(!native_host_lobby_ready(pregame, 456, 999));
    pregame.native_host = false;
    assert(!native_host_lobby_ready(pregame, 456, 1100));
    pregame.native_host = true; pregame.native_game_started = true;
    assert(!native_host_lobby_ready(pregame, 456, 1100));
    pregame.native_game_started = false; pregame.native_state = 7;
    assert(!native_host_lobby_ready(pregame, 456, 1100));
    constexpr auto framework = client + 0x500, native_session = client + 0x600, system = client + 0x700;
    memory.write<std::uint32_t>(matchmaking + 0x7e508, framework);
    memory.write<std::uint32_t>(framework, matchmaking + 0x530e4);
    assert(read_native_session(read, matchmaking).available && read_native_session(read, matchmaking).lobby == 0);
    memory.write<std::uint32_t>(framework + 8, native_session);
    memory.write<std::uint32_t>(native_session, matchmaking + 0x55384);
    memory.write<int>(native_session + 0x18, 2);
    memory.write<std::uint32_t>(native_session + 0x1c, system);
    memory.write<std::uint32_t>(system, matchmaking + 0x52cdc);
    memory.write<std::uint64_t>(system + 0x70, 109775241300000123ULL);
    auto native = read_native_session(read, matchmaking);
    assert(native.available && !native.game_started && native.lobby == 109775241300000123ULL);
    memory.write<int>(native_session + 0x18, 3);
    assert(read_native_session(read, matchmaking).game_started);
    memory.write<std::uint32_t>(system, 0x1234);
    assert(!read_native_session(read, matchmaking).available);
    memory.write<int>(client + 8 + 0x68, 6);
    memory.write<double>(channel + 0xa8, std::numeric_limits<double>::infinity());
    assert(!read_game_connection(read, engine, 2200).available);

    MatchConnectionTracker tracker;
    auto old = playing(1000);
    tracker.arm(old, 1000);
    auto same = old;
    same.sampled_ms = 1100;
    assert(!tracker.observe(same, same.identity.server, true, 1100).target_confirmed); // Never adopt the old game.
    auto candidate = playing(1200, channel + 32);
    candidate.identity.created = 120;
    assert(!tracker.observe(candidate, {}, true, 1200).target_confirmed); // A join callback is not a connection.
    assert(!tracker.observe(candidate, {0x05060708, 27015}, true, 1200).target_confirmed);
    assert(!tracker.observe(candidate, candidate.identity.server, false, 1200).target_confirmed);
    auto observation = tracker.observe(candidate, candidate.identity.server, true, 1200);
    assert(observation.target_confirmed && !observation.received_data && !observation.loss && !observation.choke);
    candidate.sampled_ms = 1300;
    candidate.received_bytes += 500;
    observation = tracker.observe(candidate, candidate.identity.server, true, 1300);
    assert(observation.connection == ConnectionState::Playing && observation.received_data && observation.ping_ms == 50);
    assert(!tracker.observe(candidate, candidate.identity.server, true, 1900).target_confirmed); // Stale sampling.
    candidate.sampled_ms = 2400;
    assert(!tracker.observe(candidate, candidate.identity.server, true, 2400).received_data); // No new packets.
    auto replacement = candidate;
    replacement.sampled_ms = 2500;
    replacement.identity.created += 1;
    assert(!tracker.observe(replacement, replacement.identity.server, true, 2500).target_confirmed); // Reused allocation.
    assert(!may_disconnect(replacement, *tracker.disconnect_identity(), 2500));
    assert(may_disconnect(candidate, *tracker.disconnect_identity(), 2500));
    assert(!may_disconnect(candidate, *tracker.disconnect_identity(), 3000));
    candidate.playback = true;
    assert(!may_disconnect(candidate, candidate.identity, 2500));
    candidate.playback = false;
    candidate.loopback = true;
    assert(!may_disconnect(candidate, candidate.identity, 2500));
    idle.sampled_ms = 2600;
    observation = tracker.observe(idle, {}, false, 2600);
    assert(observation.target_confirmed && observation.no_active_connection);
    tracker.reset();
    assert(!tracker.disconnect_identity());
    auto background = playing(3000);
    background.background = true;
    tracker.arm(background, 3000);
    candidate = playing(3100, channel + 64);
    assert(tracker.observe(candidate, candidate.identity.server, true, 3100).target_confirmed);
    GameConnectionSnapshot unsupported;
    tracker.arm(unsupported, 4000);
    candidate.sampled_ms = 4100;
    assert(!tracker.observe(candidate, candidate.identity.server, true, 4100).target_confirmed);
    old = playing(5000);
    old.identity.native_lobby = 200;
    tracker.arm(old, 5000, 300);
    candidate = old;
    candidate.sampled_ms = 5100;
    candidate.native_game_started = true;
    candidate.identity.native_lobby = 300;
    assert(!tracker.observe(candidate, {}, true, 5100).target_confirmed); // Lobby ID alone is not a new transport.
    candidate.identity.channel += 128;
    candidate.sampled_ms = 5200;
    assert(tracker.observe(candidate, {}, true, 5200).target_confirmed); // Native session can identify a server with no published endpoint.
    candidate.sampled_ms = 5300;
    candidate.received_bytes += 100;
    assert(tracker.observe(candidate, {}, true, 5300).received_data);
    candidate.identity.native_lobby = 301;
    candidate.sampled_ms = 5400;
    assert(!tracker.observe(candidate, candidate.identity.server, true, 5400).target_confirmed);
    assert(!may_disconnect(candidate, *tracker.disconnect_identity(), 5400));
    idle.sampled_ms = 5500;
    tracker.arm(idle, 5500, 400);
    idle.sampled_ms = 5600;
    idle.native_available = true; idle.native_session = 123; idle.native_state = 2;
    idle.identity.native_lobby = 400;
    assert(!tracker.observe(idle, {}, false, 5600).lobby_waiting); // Steam must confirm membership.
    const auto waiting = tracker.observe(idle, {}, true, 5600);
    assert(waiting.lobby_waiting && waiting.target_confirmed && !tracker.disconnect_identity());
    auto left_lobby=idle; left_lobby.sampled_ms=5700; left_lobby.native_session=0; left_lobby.identity.native_lobby=0; left_lobby.background=true;
    const auto left=tracker.observe(left_lobby,{},true,5700);
    assert(left.target_confirmed && left.no_active_connection && left.connection==ConnectionState::Disconnected && !left.lobby_waiting);
    idle.identity.native_lobby = 401;
    assert(!tracker.observe(idle, {}, true, 5600).lobby_waiting);
    // A native join attempt can end before a successful Steam enter callback,
    // as happens with unavailable sessions, failed loading and early rejects.
    auto baseline=left_lobby; baseline.sampled_ms=6000; tracker.arm(baseline,6000,500);
    auto attempt=baseline; attempt.sampled_ms=6100; attempt.native_session=456; attempt.identity.native_lobby=500;
    assert(!tracker.observe(attempt,{},false,6100).target_confirmed);
    auto failed=baseline; failed.sampled_ms=6200;
    const auto rejected=tracker.observe(failed,{},false,6200);
    assert(rejected.target_confirmed && rejected.no_active_connection && rejected.connection==ConnectionState::Disconnected);
    tracker.arm(baseline,6000,500);
    attempt.identity.native_lobby=501; tracker.observe(attempt,{},false,6100);
    assert(!tracker.observe(failed,{},false,6200).target_confirmed); // Another session is never attributed to our attempt.
    tracker.arm(baseline,6000,500); tracker.observe(baseline,{},true,6000);
    assert(!tracker.observe(failed,{},true,6200).target_confirmed); // Steam success alone cannot prove that the game has already tried.
    // A map/version rejection can close the lobby before the user cancels.
    // Fresh idle evidence allows cancellation to release the profile controls.
    GameConnectionSnapshot cancelled_host;
    cancelled_host.available = cancelled_host.native_available = true;
    cancelled_host.sampled_ms = 10000; cancelled_host.signon = 0;
    assert(game_session_closed(cancelled_host,10000) && game_session_closed(cancelled_host,10500));
    assert(!game_session_closed(cancelled_host,10501));
    cancelled_host.native_available = false; assert(!game_session_closed(cancelled_host,10000));
    cancelled_host.native_available = true; cancelled_host.native_session = 123;
    assert(!game_session_closed(cancelled_host,10000));
    cancelled_host.native_session = 0; cancelled_host.identity.native_lobby = 456;
    assert(!game_session_closed(cancelled_host,10000));
    cancelled_host.identity.native_lobby = 0; cancelled_host.signon = 6; cancelled_host.identity.channel = 123;
    assert(!game_session_closed(cancelled_host,10000));
    cancelled_host.background = true; assert(!game_session_closed(cancelled_host,10000));
    cancelled_host.loopback = true; assert(game_session_closed(cancelled_host,10000));
    cancelled_host.playback = true; assert(!game_session_closed(cancelled_host,10000));
    // Hosting requires the exact endpoint even if a new transport reuses the
    // native lobby ID. Member matching retains its existing fallback behavior.
    baseline=left_lobby; baseline.sampled_ms=20000;
    tracker.arm(baseline,20000,500,false,true);
    candidate=playing(20100); candidate.native_available=true; candidate.native_session=123;
    candidate.native_game_started=true; candidate.identity.native_lobby=500;
    assert(!tracker.observe(candidate,{},true,20100).target_confirmed);
    assert(!tracker.observe(candidate,{0x05060708,27015},true,20100).target_confirmed);
    assert(!tracker.disconnect_identity());
    assert(tracker.observe(candidate,candidate.identity.server,true,20100).target_confirmed);
    auto synchronized=candidate; synchronized.sampled_ms=20150; synchronized.identity.native_lobby=0;
    assert(tracker.observe(synchronized,synchronized.identity.server,true,20150).target_confirmed);
    synchronized.sampled_ms=20175; synchronized.identity.native_lobby=500;
    assert(tracker.observe(synchronized,synchronized.identity.server,true,20175).target_confirmed);
    assert(tracker.disconnect_identity() && *tracker.disconnect_identity()==synchronized.identity);
    auto other=candidate; other.sampled_ms=20200; other.identity.server.ip^=1;
    assert(!tracker.observe(other,candidate.identity.server,true,20200).target_confirmed);
    assert(!may_disconnect(other,*tracker.disconnect_identity(),20200));
    tracker.arm(baseline,20000,500,false,true);
    auto pending=candidate; pending.sampled_ms=20100; pending.signon=1;
    pending.received_bytes=0; pending.ping_ms=10; pending.map.clear();
    auto pending_observation=tracker.observe(pending,pending.identity.server,true,20100);
    assert(pending_observation.target_confirmed && !pending_observation.server_responded && !pending_observation.received_data);
    pending.sampled_ms=20200; pending.received_bytes=256;
    pending_observation=tracker.observe(pending,pending.identity.server,true,20200);
    assert(pending_observation.server_responded && !pending_observation.received_data && pending.map.empty()); // Reply does not need a map name.
    pending.received_bytes=0; pending.signon=2; pending.sampled_ms=20300;
    pending_observation=tracker.observe(pending,pending.identity.server,true,20300);
    assert(pending_observation.server_responded && pending_observation.connection==ConnectionState::Loading && !pending_observation.received_data);
    pending.sampled_ms=20400; pending.identity.server.ip^=1;
    assert(!tracker.observe(pending,candidate.identity.server,true,20400).server_responded);
    pending.identity.server=candidate.identity.server; pending.background=true;
    assert(!server_response_observed(pending,20400));
    pending.background=false; pending.playback=true; assert(!server_response_observed(pending,20400));
    pending.playback=false; assert(!server_response_observed(pending,21000));
    pending.loopback=true; pending.signon=1; pending.received_bytes=256;
    assert(!server_response_observed(pending,20400));
    pending.signon=2; assert(server_response_observed(pending,20400));
    // History starts at the actual transport address, before map loading or
    // packets. It runs equally for manual connections and plugin-driven joins.
    ServerHistoryTracker history;
    auto visit=playing(30000); visit.signon=1; visit.map.clear(); visit.received_bytes=0;
    auto entry=history.observe(visit,32000); // The hidden plugin retains its 2s poll.
    assert(entry && *entry==visit.identity.server);
    assert(!history.observe(visit,32001));
    visit.sampled_ms=32100; visit.signon=2; visit.identity.native_lobby=123;
    assert(!history.observe(visit,32100)); // A lobby metadata change is not another visit.
    auto missing_visit=visit; missing_visit.available=false;
    assert(!history.observe(missing_visit,32150));
    assert(!history.observe(visit,40000)); // Stale samples do not forget a live connection.
    visit.sampled_ms=40100; visit.signon=6; visit.map="c1m1_hotel"; visit.received_bytes=100;
    assert(!history.observe(visit,40100));
    auto history_idle=visit; history_idle.signon=0; history_idle.identity={}; history_idle.sampled_ms=40200;
    assert(!history.observe(history_idle,40200));
    visit.sampled_ms=40300; assert(history.observe(visit,40300)); // Revisit the same server.
    visit.sampled_ms=40400; visit.identity.created+=1;
    assert(history.observe(visit,40400)); // A new transport also counts without an idle sample.
    ServerHistoryTracker excluded;
    for(int kind=0;kind<5;++kind) {
        auto invalid=visit;
        if(kind==0) invalid.identity.channel=0;
        if(kind==1) invalid.identity.server={};
        if(kind==2) invalid.background=true;
        if(kind==3) invalid.playback=true;
        if(kind==4) invalid.loopback=true;
        assert(!excluded.observe(invalid,40400));
    }
    assert(!excluded.observe(visit,40399) && !excluded.observe(visit,42901));
    assert(excluded.observe(visit,40400));
    // The game's no-server prompt survives a search that finished between two
    // samples. Match its type, title, lobby usage ID and fallback callbacks;
    // never treat another confirmation (or a stale lobby prompt) as our failure.
    constexpr auto lobby_panel=client+0x400,confirmation=client+0x1000;
    assert(!native_search_failure_dialog(read,game_ui,lobby_panel,confirmation));
    memory.write<std::uint32_t>(confirmation,game_ui+0x1753a4);
    memory.write<std::uint32_t>(confirmation+0x2e4,game_ui+0x172f50);
    memory.write<std::uint32_t>(lobby_panel+0x614,42);
    memory.write<std::uint32_t>(confirmation+0x310,42);
    memory.write<std::uint32_t>(confirmation+0x2f8,game_ui+0x4f330);
    memory.write<unsigned char>(confirmation+0x227,1);
    assert(native_search_failure_dialog(read,game_ui,lobby_panel,confirmation));
    memory.write<std::uint32_t>(confirmation+0x2f8,game_ui+0x4abd0);
    assert(native_search_failure_dialog(read,game_ui,lobby_panel,confirmation));
    memory.write<std::uint32_t>(confirmation+0x300,game_ui+0x1234);
    assert(!native_search_failure_dialog(read,game_ui,lobby_panel,confirmation));
    memory.write<std::uint32_t>(confirmation+0x300,0);
    memory.write<std::uint32_t>(confirmation+0x310,43);
    assert(!native_search_failure_dialog(read,game_ui,lobby_panel,confirmation));
    memory.write<std::uint32_t>(confirmation+0x310,42);
    memory.write<std::uint32_t>(confirmation+0x2e4,game_ui+0x172f54);
    assert(!native_search_failure_dialog(read,game_ui,lobby_panel,confirmation));
    assert(!native_search_failure_dialog(read,game_ui,0,confirmation));
    std::cout << "Connection sampling, target identity and disconnect guards passed\n";
}
