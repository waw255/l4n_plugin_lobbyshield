#include "game/game_connection.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>

namespace lobbyscreening {
namespace {
template<typename T> bool get(const GameMemoryReader& read, std::uintptr_t address, T& value) {
    return read(address, &value, sizeof(value));
}
bool bytes(const GameMemoryReader& read, std::uintptr_t address, std::initializer_list<unsigned char> expected) {
    unsigned char actual[32]{};
    return expected.size() <= sizeof(actual) && read(address, actual, expected.size()) &&
           std::equal(expected.begin(), expected.end(), actual);
}
bool pointer(const GameMemoryReader& read, std::uintptr_t address, std::uintptr_t expected) {
    std::uint32_t actual = 0;
    return get(read, address, actual) && actual == expected;
}
bool bounded(double number, double maximum) { return std::isfinite(number) && number >= 0 && number <= maximum; }
std::optional<double> seconds_to_ms(float value) {
    return bounded(value, 120) ? std::optional<double>(static_cast<double>(value) * 1000) : std::nullopt;
}
}

bool validate_engine_layout(const GameMemoryReader& read, std::uintptr_t base) {
    // Check relocated pointer operands and getter bodies as well as the on-disk SHA-256.
    return bytes(read, base + 0x5f1a0, {0xe8,0xfb,0x3a,0x02,0x00,0x33,0xc9,0x83,0x78,0x68,0x06,0x0f,0x94,0xc0,0xc3}) &&
           bytes(read, base + 0x5f1b0, {0xe8,0xeb,0x3a,0x02,0x00,0x33,0xc9,0x83,0x78,0x68,0x02,0x0f,0x9d,0xc0,0xc3}) &&
           bytes(read, base + 0x82ca0, {0xa1}) && pointer(read, base + 0x82ca1, base + 0x4268ec) &&
           bytes(read, base + 0x82ca5, {0x83,0xc0,0x08,0xc3}) &&
           bytes(read, base + 0x5dda0, {0xe8,0xfb,0x4e,0x02,0x00,0x8b,0x40,0x10,0xc3}) &&
           pointer(read, base + 0x359dec + 26 * 4, base + 0x5f1a0) &&
           pointer(read, base + 0x359dec + 27 * 4, base + 0x5f1b0) &&
           pointer(read, base + 0x359dec + 74 * 4, base + 0x5dda0) &&
           pointer(read, base + 0x35b544 + 6 * 4, base + 0x60b60) &&
           bytes(read, base + 0x60b60, {0x8a,0x81,0xd0,0x05,0x00,0x00,0xc3}) &&
           bytes(read, base + 0x1b1500, {0x8b,0x0d}) && pointer(read, base + 0x1b1502, base + 0x4ef2f0) &&
           pointer(read, base + 0x390f5c + 9 * 4, base + 0x1b2030) &&
           bytes(read, base + 0x1b2030, {0x55,0x8b,0xec,0x8b,0x45,0x08,0x69,0xc0,0x2c,0x1e,0x00,0x00,0xd9,0x84,0x08,0x68,0x05,0x00,0x00}) &&
           pointer(read, base + 0x390f5c + 13 * 4, base + 0x1b1e80) &&
           pointer(read, base + 0x390f5c + 14 * 4, base + 0x1b1ea0) &&
           pointer(read, base + 0x390f5c + 25 * 4, base + 0x1b2000) &&
           bytes(read, base + 0x1b1e8c, {0xd9,0x84,0x08,0x54,0x05,0x00,0x00}) &&
           bytes(read, base + 0x1b1eac, {0xd9,0x84,0x08,0x58,0x05,0x00,0x00}) &&
           bytes(read, base + 0x1b20b0, {0xdd,0x05}) && pointer(read, base + 0x1b20b2, base + 0x6b2b48);
}

GameConnectionSnapshot read_game_connection(const GameMemoryReader& read, std::uintptr_t base, std::uint64_t now) {
    GameConnectionSnapshot result;
    result.sampled_ms = now;
    result.reason = "游戏状态暂不可读。";
    std::uint32_t client = 0, channel = 0;
    unsigned char background = 0;
    if (!get(read, base + 0x4268ec, client) || !client ||
        !get(read, static_cast<std::uintptr_t>(client) + 8 + 0x68, result.signon) || result.signon < 0 || result.signon > 6 ||
        !get(read, static_cast<std::uintptr_t>(client) + 8 + 0x10, channel) ||
        !get(read, base + 0x645680, background)) return result;
    result.background = background != 0;
    result.identity.channel = channel;
    if (!channel) {
        result.available = true;
        result.reason = result.signon == 0 ? "未连接游戏服务器。" : "等待游戏网络通道。";
        return result;
    }
    if (!pointer(read, channel, base + 0x390f5c)) { result.reason = "网络通道类型不匹配。"; return result; }
    const auto address = static_cast<std::uintptr_t>(channel);
    int address_type = 0;
    std::uint32_t demo_player = 0;
    unsigned char ip[4]{}, port[2]{}, playback = 0;
    double net_time = 0;
    float received = 0, latency = 0, average = 0, loss = 0, choke = 0, frame = 0, timeout = 0;
    char map[40]{};
    constexpr std::size_t incoming = 0x1e2c;
    if (!get(read, address + 0x98, address_type) || !read(address + 0x9c, ip, sizeof(ip)) ||
        !read(address + 0xa0, port, sizeof(port)) || !get(read, address + 0xa8, result.identity.created) ||
        !get(read, address + 0xa4, received) || !get(read, base + 0x6b2b48, net_time) ||
        !get(read, base + 0x4ef2f0, demo_player) || !demo_player || !pointer(read, demo_player, base + 0x35b544) ||
        !get(read, static_cast<std::uintptr_t>(demo_player) + 0x5d0, playback) || !get(read, address + 0x568, latency) ||
        !get(read, address + 0x564, average) || !get(read, address + incoming + 0x55c, loss) ||
        !get(read, address + incoming + 0x560, choke) || !get(read, address + incoming + 0x570, result.received_bytes) ||
        !get(read, address + 0x4230, frame) || !get(read, address + 0x4208, timeout) ||
        !read(static_cast<std::uintptr_t>(client) + 8 + 0xe0, map, sizeof(map))) return result;
    if (!bounded(net_time, 1e12) || !bounded(result.identity.created, 1e12) ||
        !bounded(received, 1e12) || result.identity.created > net_time + 1 || received > net_time + 1) return result;
    if (address_type == 3) {
        result.identity.server.ip = (static_cast<std::uint32_t>(ip[0]) << 24) | (static_cast<std::uint32_t>(ip[1]) << 16) |
                                    (static_cast<std::uint32_t>(ip[2]) << 8) | ip[3];
        result.identity.server.port = static_cast<std::uint16_t>((port[0] << 8) | port[1]);
    }
    result.loopback = address_type == 1;
    result.playback = playback != 0;
    result.seconds_since_received = (std::max)(0.0, net_time - received);
    // CNetChan::IsTimingOut uses a fixed four-second warning, not the disconnect timeout.
    result.timing_out = std::isfinite(timeout) && timeout >= 0 && result.seconds_since_received > 4;
    result.ping_ms = seconds_to_ms(latency); // FLOW_OUTGOING is the acknowledged round trip, not two one-way measurements.
    result.average_ping_ms = seconds_to_ms(average);
    if (bounded(loss, 1)) result.loss = loss;
    if (bounded(choke, 1)) result.choke = choke;
    if (frame > 0 && bounded(frame, 10)) result.server_frame_ms = static_cast<double>(frame) * 1000;
    float data = 0;
    if (get(read, address + 0x4234, data) && bounded(data, 10)) result.server_frame_var_ms = static_cast<double>(data) * 1000;
    for (int flow = 0; flow < 2; ++flow) {
        const auto offset = address + static_cast<std::uintptr_t>(flow) * incoming;
        if (get(read, offset + 0x554, data) && bounded(data, 1024 * 1024 * 1024))
            (flow ? result.incoming_kbps : result.outgoing_kbps) = static_cast<double>(data) / 1024;
        if (get(read, offset + 0x558, data) && bounded(data, 100000))
            (flow ? result.incoming_packets : result.outgoing_packets) = data;
    }
    map[sizeof(map) - 1] = '\0';
    result.map = map;
    result.available = true;
    result.reason.clear();
    return result;
}

bool validate_lobby_ui_layout(const GameMemoryReader& read, std::uintptr_t base) {
    // Native LeaveLobbyImpl: CloseSession, CloseAllWindows, OpenFrontScreen.
    return bytes(read, base + 0x4aba0, {0x8b,0x0d}) && pointer(read, base + 0x4aba2, base + 0x22153c) &&
           bytes(read, base + 0x4aba6, {0x8b,0x01,0x8b,0x50,0x3c,0xff,0xd2,0x6a,0x00,0xe8,0xdc,0xee,0xfb,0xff,0x8b,0xc8}) &&
           bytes(read, base + 0x4abb6, {0xe8,0xd5,0xfa,0xfb,0xff,0xe8,0xd0,0xee,0xfb,0xff,0x8b,0xc8,0xe9,0xd9,0x0d,0xfc,0xff}) &&
           bytes(read, base + 0x9a90, {0xa1}) && pointer(read, base + 0x9a91, base + 0x1ffb10) &&
           bytes(read, base + 0x9a95, {0xc3}) &&
           bytes(read, base + 0xa440, {0x55,0x8b,0xec,0x8b,0x45,0x08,0x8b,0x10,0x8d,0x8c,0x91,0xa8,0x01,0x00,0x00}) &&
           pointer(read, base + 0x1753a4 + 96 * 4, base + 0x56f60) &&
           pointer(read, base + 0x1753a4 + 121 * 4, base + 0x574b0) &&
           bytes(read, base + 0x56f60, {0x55,0x8b,0xec,0x56,0x57,0x8b,0x7d,0x08,0x68});
}

bool native_search_failure_dialog(const GameMemoryReader& read,std::uintptr_t base,
                                 std::uintptr_t lobby,std::uintptr_t confirmation) {
    if(!lobby || !confirmation || !pointer(read,confirmation,base+0x1753a4) ||
       !pointer(read,confirmation+0x2e4,base+0x172f50)) return false;
    std::uint32_t owner=0,usage=0,accept=0,cancel=0;
    unsigned char cancellable=0;
    return get(read,lobby+0x614,owner) && owner && get(read,confirmation+0x310,usage) && owner==usage &&
        get(read,confirmation+0x2f8,accept) && (accept==base+0x4abd0 || accept==base+0x4f330) &&
        get(read,confirmation+0x300,cancel) && !cancel &&
        get(read,confirmation+0x227,cancellable) && cancellable;
}

bool validate_matchmaking_layout(const GameMemoryReader& read, std::uintptr_t base) {
    return bytes(read, base + 0x1bd30, {0x8b,0x41,0x08,0xc3}) &&
           pointer(read, base + 0x530e4 + 9 * 4, base + 0x1bd30) &&
           pointer(read, base + 0x530e4 + 12 * 4, base + 0x1bd90) &&
           pointer(read, base + 0x530e4 + 15 * 4, base + 0x1bf30) &&
           pointer(read, base + 0x55384, base + 0x286e0) &&
           pointer(read, base + 0x54904, base + 0x23120) &&
           pointer(read, base + 0x54904 + 1 * 4, base + 0x231c0) &&
           pointer(read, base + 0x55384 + 1 * 4, base + 0x28780) &&
           bytes(read, base + 0x231c0, {0x8b,0x41,0x08,0xc3}) &&
           bytes(read, base + 0x28780, {0x8b,0x41,0x08,0xc3}) &&
           bytes(read, base + 0x31ee0, {0x55,0x8b,0xec,0x81,0xec,0x44,0x02,0x00,0x00}) &&
           bytes(read, base + 0x30c10, {0x55,0x8b,0xec,0x8b,0x45,0x08,0x6a,0x00,0x50}) &&
           bytes(read, base + 0x30f40, {0x55,0x8b,0xec,0x8b,0x45,0x08,0x6a,0x01,0x50}) &&
           pointer(read, base + 0x54904 + 2 * 4, base + 0x231d0) &&
           bytes(read, base + 0x231d0, {0x55,0x8b,0xec,0x56,0x8b,0xf1,0x8b,0x46,0x18,0x83,0xf8,0x02}) &&
           bytes(read, base + 0x23211, {0x8b,0x4e,0x08,0x6a,0x00,0x57,0xe8,0x24,0xe1,0x00,0x00}) &&
           bytes(read, base + 0x31378, {0x6a,0x01,0x6a,0x00,0x68}) &&
           pointer(read, base + 0x3137d, base + 0x50094) &&
           bytes(read, base + 0x50094, {'U','p','d','a','t','e',0}) &&
           pointer(read, base + 0x54904 + 3 * 4, base + 0x25190) &&
           pointer(read, base + 0x52cdc + 1 * 4, base + 0x1bb80) &&
           bytes(read, base + 0x286e0, {0x56,0x8b,0xf1,0x8b,0x4e,0x1c}) &&
           bytes(read, base + 0x1bac0, {0x56,0x57,0x6a,0x00,0x8b,0xf1,0x8b,0x8e,0x84,0x00,0x00,0x00,0x6a,0x00,0x68}) &&
           pointer(read, base + 0x1bacf, base + 0x52254) &&
           bytes(read, base + 0x1bad8, {0x89,0x46,0x70}) && bytes(read, base + 0x1bae0, {0x89,0x56,0x74}) &&
           bytes(read, base + 0x1bb2f, {0x8b,0x01,0x8b,0x50,0x38,0xff,0xd2}) &&
           bytes(read, base + 0x1b8d0, {0x3b,0x46,0x70});
}

bool native_host_lobby_ready(const GameConnectionSnapshot& game, std::uint64_t lobby, std::uint64_t now) {
    return lobby && game.native_fresh(now) && game.native_host && game.native_session &&
        game.native_state == 2 && !game.native_game_started && game.identity.native_lobby == lobby;
}

bool game_session_closed(const GameConnectionSnapshot& game, std::uint64_t now) {
    return game.fresh(now) && game.native_fresh(now) && !game.native_session && !game.identity.native_lobby && !game.playback &&
        (game.disconnected() || (game.background && game.loopback));
}

NativeSessionSnapshot read_native_session(const GameMemoryReader& read, std::uintptr_t base) {
    NativeSessionSnapshot result;
    std::uint32_t framework = 0, session = 0, session_table = 0, system = 0, system_table = 0;
    if (!get(read, base + 0x7e508, framework) || !framework || !pointer(read, framework, base + 0x530e4) ||
        !get(read, static_cast<std::uintptr_t>(framework) + 8, session)) return result;
    if (!session) { result.available = true; return result; }
    result.session = session;
    if (!get(read, session, session_table)) return result;
    const bool host = session_table == base + 0x54904;
    if (!host && session_table != base + 0x55384) return result;
    int state = 0;
    if (!get(read, static_cast<std::uintptr_t>(session) + 0x18, state) ||
        !get(read, static_cast<std::uintptr_t>(session) + 0x1c, system) || !system || !get(read, system, system_table) ||
        system_table != base + (host ? 0x52c9c : 0x52cdc) || !get(read, static_cast<std::uintptr_t>(system) + 0x70, result.lobby)) return result;
    result.game_started = state == (host ? 7 : 3);
    result.host = host;
    result.state = state;
    result.available = true;
    return result;
}

std::string endpoint_text(const ServerEndpoint& endpoint) {
    if (!endpoint.valid()) return "---";
    return std::to_string(endpoint.ip >> 24) + "." + std::to_string((endpoint.ip >> 16) & 255) + "." +
           std::to_string((endpoint.ip >> 8) & 255) + "." + std::to_string(endpoint.ip & 255) + ":" + std::to_string(endpoint.port);
}

std::optional<ServerEndpoint> ServerHistoryTracker::observe(const GameConnectionSnapshot& game,std::uint64_t now) {
    // Hidden idle polling is every two seconds. Missing/stale samples must not
    // reset the visit and turn one connection into repeated history/refresh jobs.
    if(!game.available || now<game.sampled_ms || now-game.sampled_ms>2500) return {};
    if(game.disconnected() || game.background || game.playback || game.loopback) { connection_.reset(); return {}; }
    if(!game.identity.channel || !game.identity.server.valid() || game.signon<1 || game.signon>6) return {};
    if(connection_ && connection_->same_transport(game.identity)) return {};
    connection_=game.identity;
    return game.identity.server;
}

bool may_disconnect(const GameConnectionSnapshot& current, const ConnectionIdentity& expected, std::uint64_t now) {
    return current.fresh(now) && !current.background && !current.playback && !current.loopback &&
           current.signon >= 1 && expected.channel && expected.server.valid() && current.identity == expected;
}

bool server_response_observed(const GameConnectionSnapshot& game,std::uint64_t now) {
    if(!game.fresh(now) || game.background || game.playback || !game.identity.channel ||
       (!game.loopback && !game.identity.server.valid()) || game.signon<1 || game.signon>6) return false;
    // Connected sign-on states are reached after the game accepted the server's
    // handshake. A local channel counts only once native map loading starts.
    if(game.signon>=2) return true;
    return !game.loopback && game.received_bytes>0 && std::isfinite(game.seconds_since_received) &&
        game.seconds_since_received>=0 && game.seconds_since_received<=1 && !game.timing_out;
}

void MatchConnectionTracker::reset() { *this = MatchConnectionTracker{}; }

void MatchConnectionTracker::arm(const GameConnectionSnapshot& baseline, std::uint64_t now, std::uint64_t lobby,bool allow_loopback,bool strict_endpoint) {
    reset();
    armed_ = true;
    armed_ms_ = now;
    lobby_ = lobby;
    allow_loopback_=allow_loopback;
    strict_endpoint_=strict_endpoint;
    baseline_known_ = baseline.fresh(now) && !baseline.playback;
    baseline_disconnected_ = baseline_known_ && (baseline.disconnected() || baseline.background);
    baseline_ = baseline.identity;
}

MatchObservation MatchConnectionTracker::observe(const GameConnectionSnapshot& snapshot, ServerEndpoint expected,
                                               bool lobby_entered, std::uint64_t now) {
    MatchObservation observation;
    observation.sampled_ms = snapshot.sampled_ms;
    if (!armed_ || !snapshot.fresh(now) || snapshot.sampled_ms < armed_ms_ || snapshot.playback)
        return observation;
    // A fresh native session/transport created after this request is evidence
    // that the game attempted it, even before Steam confirms lobby membership.
    if(baseline_known_ && snapshot.native_available && snapshot.identity.native_lobby==lobby_ &&
       snapshot.native_session && (baseline_disconnected_ || snapshot.identity.native_lobby!=baseline_.native_lobby)) saw_attempt_=true;
    if(baseline_known_ && snapshot.identity.channel && snapshot.signon>0 && !snapshot.background &&
       !snapshot.identity.same_transport(baseline_) &&
       ((expected.valid() && snapshot.identity.server==expected) || (lobby_ && snapshot.identity.native_lobby==lobby_))) saw_attempt_=true;
    if (baseline_known_ && lobby_entered && lobby_ && snapshot.native_available && snapshot.native_session &&
        snapshot.identity.native_lobby == lobby_ && snapshot.native_state == 2 && !snapshot.native_game_started &&
        (snapshot.disconnected() || snapshot.background)) {
        observation.target_confirmed = true;
        observation.lobby_waiting = true;
        observation.no_active_connection = true;
        saw_lobby_=true;
        return observation;
    }
    if((saw_lobby_ || saw_attempt_) && snapshot.native_available && !snapshot.native_session &&
       (snapshot.disconnected() || snapshot.background)) {
        observation.target_confirmed=true; observation.no_active_connection=true;
        observation.connection=ConnectionState::Disconnected; return observation;
    }
    if (snapshot.background || (snapshot.loopback && !allow_loopback_)) return observation;
    if (snapshot.disconnected()) {
        observation.connection = ConnectionState::Disconnected;
        observation.no_active_connection = true;
        observation.target_confirmed = target_.has_value();
        return observation;
    }
    // Require both a new transport and either Steam's endpoint or the native game's started session ID.
    const bool native_match = lobby_ && snapshot.identity.native_lobby == lobby_ && snapshot.native_game_started;
    if (lobby_ && snapshot.identity.native_lobby && snapshot.identity.native_lobby != lobby_) return observation;
    const bool endpoint_match = expected.valid() && snapshot.identity.server == expected;
    if(strict_endpoint_ && !allow_loopback_ && !endpoint_match) return observation;
    if (!target_ && baseline_known_ && lobby_entered && (native_match || endpoint_match) && snapshot.identity.channel &&
        (baseline_disconnected_ || !snapshot.identity.same_transport(baseline_))) {
        target_ = snapshot.identity;
        last_bytes_ = snapshot.received_bytes;
    }
    if (!target_ || !snapshot.identity.same_transport(*target_) || !lobby_entered || (!native_match && !endpoint_match)) return observation;
    // The same channel can learn its native lobby ID after the handshake. Its
    // transport is unchanged; keep disconnect guards aligned with fresh metadata.
    target_=snapshot.identity;
    observation.target_confirmed = true;
    observation.connection = snapshot.signon == 6 ? ConnectionState::Playing :
                             snapshot.signon >= 2 ? ConnectionState::Loading : ConnectionState::Connecting;
    observation.server_responded=server_response_observed(snapshot,now);
    if (snapshot.sampled_ms != last_sample_ms_) {
        if (last_bytes_ && snapshot.received_bytes != *last_bytes_ && snapshot.seconds_since_received <= 1)
            last_receive_ms_ = snapshot.sampled_ms;
        last_bytes_ = snapshot.received_bytes;
        last_sample_ms_ = snapshot.sampled_ms;
    }
    observation.received_data = !snapshot.map.empty() && last_receive_ms_ && now >= *last_receive_ms_ &&
                                now - *last_receive_ms_ <= 1000 && !snapshot.timing_out;
    observation.timing_out = snapshot.timing_out;
    observation.ping_ms = snapshot.ping_ms;
    observation.loss = snapshot.loss;
    observation.choke = snapshot.choke;
    return observation;
}

}
