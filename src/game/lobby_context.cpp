#include "game/lobby_context.h"

namespace lobbyscreening {
const LobbyContext& LobbyContextTracker::update(const GameConnectionSnapshot& g,std::uint64_t steam,
    std::optional<bool> owner,bool active,std::uint64_t now,std::optional<ServerEndpoint> expected) {
    const auto previous=context_; context_.role_changed=false; context_.fresh=false;
    const bool native=g.native_fresh(now), transport=g.fresh(now);
    const bool response=server_response_observed(g,now) &&
        (!expected || (!g.loopback && g.identity.server==*expected));
    if(game_session_closed(g,now)) {
        context_={};
        context_.fresh=true; context_.stage=active?LobbyStage::Abnormal:LobbyStage::None;
    } else if(native && g.native_session && g.identity.native_lobby) {
        context_.fresh=true;
        context_.lobby=g.identity.native_lobby; context_.session=g.native_session;
        const bool same=previous.lobby==context_.lobby;
        const bool search_failed=active && g.native_search_failed && transport && g.native_host && (g.disconnected() || g.background);
        const bool ready=!search_failed && g.native_state==2 && !g.native_game_started && transport && (g.disconnected() || g.background);
        const bool disconnected=transport && g.disconnected() && same &&
            (previous.stage==LobbyStage::Admitting || previous.stage==LobbyStage::Abnormal);
        const bool keep_admission=same && previous.stage==LobbyStage::Admitting && !ready && !disconnected;
        context_.stage=search_failed?LobbyStage::Abnormal:response || keep_admission?LobbyStage::Admitting:
            disconnected && !ready?LobbyStage::Abnormal:LobbyStage::Waiting;
        context_.role=g.native_host?LobbyRole::Host:LobbyRole::Member;
        if(keep_admission) {
            // Permissions freeze after an actual response, including loading.
            // Merely issuing Start must not suppress a pre-response transfer.
            context_.role=previous.role;
        } else if(steam && steam==context_.lobby && owner && *owner!=g.native_host) {
            context_.role=LobbyRole::Unknown;
        }
        context_.role_changed=!keep_admission && confirmed_lobby_==context_.lobby &&
            confirmed_role_!=LobbyRole::Unknown && context_.role!=LobbyRole::Unknown && confirmed_role_!=context_.role;
    } else if(native && !g.native_session && transport && (g.disconnected() || g.background)) {
        context_={}; context_.fresh=true; context_.stage=active?LobbyStage::Abnormal:LobbyStage::None;
    } else if(response) {
        context_.fresh=true; context_.stage=LobbyStage::Admitting;
        const auto id=g.identity.native_lobby?g.identity.native_lobby:steam?steam:previous.lobby;
        if(id!=previous.lobby || previous.stage!=LobbyStage::Admitting) {
            context_.lobby=id; context_.role=owner?(*owner?LobbyRole::Host:LobbyRole::Member):previous.role;
        }
    }
    if(context_.fresh && !context_.has_lobby()) { confirmed_role_=LobbyRole::Unknown; confirmed_lobby_=0; }
    else if(context_.fresh && context_.role!=LobbyRole::Unknown) { confirmed_role_=context_.role; confirmed_lobby_=context_.lobby; }
    return context_;
}
}
