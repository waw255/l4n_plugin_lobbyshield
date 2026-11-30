#pragma once
#include "game/game_connection.h"

namespace lobbyscreening {
enum class LobbyStage { None, Waiting, Admitting, Abnormal };
enum class LobbyRole { Unknown, Host, Member };
struct LobbyContext {
    LobbyStage stage = LobbyStage::None;
    LobbyRole role = LobbyRole::Unknown;
    std::uint64_t lobby = 0;
    std::uintptr_t session = 0;
    bool fresh = false, role_changed = false;
    bool has_lobby() const { return lobby && (stage==LobbyStage::Waiting || stage==LobbyStage::Admitting); }
    bool host() const { return has_lobby() && role==LobbyRole::Host; }
};
// Native evidence governs permissions. Steam membership supplies room data;
// stale/contradictory samples never become a permission grant or a disconnect.
class LobbyContextTracker {
public:
    const LobbyContext& update(const GameConnectionSnapshot& game,std::uint64_t steam_lobby,
        std::optional<bool> steam_host,bool task_active,std::uint64_t now,
        std::optional<ServerEndpoint> expected_server = std::nullopt);
    const LobbyContext& context() const { return context_; }
private:
    LobbyContext context_;
    LobbyRole confirmed_role_ = LobbyRole::Unknown;
    std::uint64_t confirmed_lobby_ = 0;
};
}
