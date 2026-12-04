#pragma once
#include "core/matching.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace lobbyscreening {
struct L4d2JoinProfile;
// Read only the current title's wire version, DLC mask and title-update string.
// Does not create/join a native session or issue game commands.
bool read_lab_join_profile(L4d2JoinProfile& profile, std::string& error);

struct ServerEndpoint {
    std::uint32_t ip = 0;
    std::uint16_t port = 0;
    bool valid() const { return ip != 0 && port != 0; }
    bool operator==(const ServerEndpoint& other) const { return ip == other.ip && port == other.port; }
};

struct ConnectionIdentity {
    std::uintptr_t channel = 0;
    double created = 0;
    ServerEndpoint server;
    std::uint64_t native_lobby = 0;
    bool same_transport(const ConnectionIdentity& other) const {
        return channel == other.channel && created == other.created && server == other.server;
    }
    bool operator==(const ConnectionIdentity& other) const {
        return same_transport(other) && native_lobby == other.native_lobby;
    }
};

struct GameConnectionSnapshot {
    bool available = false;
    std::uint64_t sampled_ms = 0;
    int signon = -1;
    bool background = false;
    bool loopback = false;
    bool playback = false;
    bool timing_out = false;
    bool native_game_started = false;
    bool native_search_failed = false;
    bool native_available = false;
    bool native_host = false;
    int native_state = 0;
    std::uintptr_t native_session = 0;
    std::optional<HostProfile> native_gameplay;
    ConnectionIdentity identity;
    double seconds_since_received = 0;
    std::uint32_t received_bytes = 0;
    std::optional<double> ping_ms;
    std::optional<double> average_ping_ms;
    std::optional<double> loss;
    std::optional<double> choke;
    std::optional<double> server_frame_ms;
    std::optional<double> server_frame_var_ms;
    std::optional<double> incoming_kbps, outgoing_kbps, incoming_packets, outgoing_packets;
    std::string map;
    std::string reason = "等待游戏状态采样。";
    bool disconnected() const { return available && signon == 0 && !identity.channel; }
    bool fresh(std::uint64_t now) const { return available && now >= sampled_ms && now - sampled_ms <= 500; }
    bool native_fresh(std::uint64_t now) const { return native_available && now >= sampled_ms && now - sampled_ms <= 500; }
};

// Record a real transport as soon as its address is available, including map
// loading. Repeated samples and native-lobby metadata changes are the same visit.
class ServerHistoryTracker {
public:
    std::optional<ServerEndpoint> observe(const GameConnectionSnapshot& game, std::uint64_t now);
private:
    std::optional<ConnectionIdentity> connection_;
};

using GameMemoryReader = std::function<bool(std::uintptr_t, void*, std::size_t)>;
struct NativeSessionSnapshot {
    bool available = false;
    std::uint64_t lobby = 0;
    bool game_started = false;
    bool host = false;
    int state = 0;
    std::uintptr_t session = 0;
};
// This layout is specific to the documented engine.dll fingerprint, never a generic Source ABI.
bool validate_engine_layout(const GameMemoryReader& read, std::uintptr_t base);
bool validate_matchmaking_layout(const GameMemoryReader& read, std::uintptr_t base);
bool validate_lobby_ui_layout(const GameMemoryReader& read, std::uintptr_t base);
// The native no-server confirmation belongs to the current lobby by usage ID.
// A generic confirmation, cached address or missing transport is not a failure.
bool native_search_failure_dialog(const GameMemoryReader& read, std::uintptr_t ui_base,
                                 std::uintptr_t lobby_panel, std::uintptr_t confirmation);
bool dismiss_native_search_failure(); // Game window thread; cancels only this verified confirmation.
NativeSessionSnapshot read_native_session(const GameMemoryReader& read, std::uintptr_t base);
GameConnectionSnapshot read_game_connection(const GameMemoryReader& read, std::uintptr_t base, std::uint64_t now);
bool supported_engine_file(const std::filesystem::path& path);
bool supported_matchmaking_file(const std::filesystem::path& path);
bool supported_game_ui_file(const std::filesystem::path& path);
GameConnectionSnapshot sample_game_connection(); // Call on the game window thread.
std::optional<HostProfile> read_native_gameplay(std::uintptr_t session); // Game window thread; verified KeyValues getters.
bool native_host_lobby_ready(const GameConnectionSnapshot& game, std::uint64_t lobby, std::uint64_t now);
// Requires fresh native and transport evidence; the menu's loopback map is idle.
bool game_session_closed(const GameConnectionSnapshot& game, std::uint64_t now);
// Actual transport/handshake evidence; cached Steam addresses and pings do not
// participate. Callers must separately validate lobby and attempt ownership.
bool server_response_observed(const GameConnectionSnapshot& game, std::uint64_t now);
bool may_disconnect(const GameConnectionSnapshot& current, const ConnectionIdentity& expected, std::uint64_t now);
std::string endpoint_text(const ServerEndpoint& endpoint);

class MatchConnectionTracker {
public:
    void arm(const GameConnectionSnapshot& baseline, std::uint64_t now, std::uint64_t lobby = 0, bool allow_loopback = false, bool strict_endpoint = false);
    void reset();
    MatchObservation observe(const GameConnectionSnapshot& snapshot, ServerEndpoint expected,
                             bool lobby_entered, std::uint64_t now);
    std::optional<ConnectionIdentity> disconnect_identity() const { return target_; }
private:
    bool armed_ = false;
    bool baseline_known_ = false;
    bool baseline_disconnected_ = false;
    bool saw_lobby_ = false;
    bool saw_attempt_ = false;
    bool allow_loopback_ = false;
    bool strict_endpoint_ = false;
    std::uint64_t armed_ms_ = 0;
    std::uint64_t lobby_ = 0;
    ConnectionIdentity baseline_;
    std::optional<ConnectionIdentity> target_;
    std::optional<std::uint32_t> last_bytes_;
    std::optional<std::uint64_t> last_receive_ms_;
    std::uint64_t last_sample_ms_ = 0;
};

}
