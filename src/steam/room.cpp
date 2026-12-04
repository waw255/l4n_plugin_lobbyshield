#include "steam/room.h"
#include "steam/probe_route.h"
#include <algorithm>
#include <cstring>
#include <iterator>

namespace lobbyscreening {
namespace {
struct LobbyCreated { int result; std::uint64_t lobby; };
struct LobbyEnter { std::uint64_t lobby; std::uint32_t permissions; bool locked; std::uint32_t response; };
struct LobbyDataUpdate { std::uint64_t lobby; std::uint64_t member; std::uint8_t success; };
struct LobbyChatUpdate { std::uint64_t lobby; std::uint64_t user; std::uint64_t actor; std::uint32_t change; };
struct LobbyChatMessage { std::uint64_t lobby; std::uint64_t user; std::uint8_t type; std::uint32_t id; };
static_assert(offsetof(LobbyCreated, lobby) == 8 && sizeof(LobbyCreated) == 16, "Steam callback layout mismatch");
static_assert(offsetof(LobbyEnter, response) == 16 && sizeof(LobbyEnter) == 24, "Steam callback layout mismatch");
static_assert(offsetof(LobbyChatMessage, id) == 20 && sizeof(LobbyChatMessage) == 24, "Steam callback layout mismatch");

template<typename Function>
bool resolve(HMODULE module, Function& function, const char* name, std::string& error) {
    function = reinterpret_cast<Function>(GetProcAddress(module, name));
    if (!function) error = std::string("Steam 接口不可用：") + name;
    return function != nullptr;
}
}

RoomCallback::RoomCallback(RoomController* owner, int callback, int size)
    : callback_id(callback), owner_(owner), size_(size) {}
void RoomCallback::Run(void* data) { owner_->receive(callback_id, data, false, 0); }
void RoomCallback::Run(void* data, bool failed, std::uint64_t call) { owner_->receive(callback_id, data, failed, call); }
int RoomCallback::GetCallbackSizeBytes() { return size_; }

RoomController::RoomController()
    : created_callback_(this, 513, sizeof(LobbyCreated)), entered_callback_(this, 504, sizeof(LobbyEnter)),
      data_callback_(this, 505, sizeof(LobbyDataUpdate)), members_callback_(this, 506, sizeof(LobbyChatUpdate)),
      chat_callback_(this, 507, sizeof(LobbyChatMessage)) {}

bool RoomController::load(std::string& error) {
    HMODULE module = GetModuleHandleW(L"steam_api.dll");
    if (!module) { error = "游戏尚未加载 Steam 接口。"; return false; }
    if (!resolve(module, matchmaking_interface_, "SteamAPI_SteamMatchmaking_v009", error) ||
        !resolve(module, user_interface_, "SteamAPI_SteamUser_v021", error) ||
        !resolve(module, utils_interface_, "SteamAPI_SteamUtils_v010", error) ||
        !resolve(module, friends_interface_, "SteamAPI_SteamFriends_v017", error) ||
        !resolve(module, logged_on_, "SteamAPI_ISteamUser_BLoggedOn", error) ||
        !resolve(module, steam_id_, "SteamAPI_ISteamUser_GetSteamID", error) ||
        !resolve(module, app_id_, "SteamAPI_ISteamUtils_GetAppID", error) ||
        !resolve(module, create_, "SteamAPI_ISteamMatchmaking_CreateLobby", error) ||
        !resolve(module, leave_, "SteamAPI_ISteamMatchmaking_LeaveLobby", error) ||
        !resolve(module, set_data_, "SteamAPI_ISteamMatchmaking_SetLobbyData", error) ||
        !resolve(module, get_data_, "SteamAPI_ISteamMatchmaking_GetLobbyData", error) ||
        !resolve(module, member_count_, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", error) ||
        !resolve(module, owner_, "SteamAPI_ISteamMatchmaking_GetLobbyOwner", error) ||
        !resolve(module, set_type_, "SteamAPI_ISteamMatchmaking_SetLobbyType", error) ||
        !resolve(module, member_by_index_, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex", error) ||
        !resolve(module, persona_name_, "SteamAPI_ISteamFriends_GetFriendPersonaName", error) ||
        !resolve(module, send_chat_, "SteamAPI_ISteamMatchmaking_SendLobbyChatMsg", error) ||
        !resolve(module, get_chat_, "SteamAPI_ISteamMatchmaking_GetLobbyChatEntry", error) ||
        !resolve(module, register_callback_, "SteamAPI_RegisterCallback", error) ||
        !resolve(module, register_result_, "SteamAPI_RegisterCallResult", error)) return false;
    void* user = user_interface_();
    void* utils = utils_interface_();
    matchmaking_ = matchmaking_interface_();
    friends_ = friends_interface_();
    if (!user || !utils || !matchmaking_ || !friends_ || !logged_on_(user) || app_id_(utils) != 550) {
        error = "Steam 会话未就绪或应用 ID 不是 550。";
        return false;
    }
    local_user_ = steam_id_(user);
    return true;
}

bool RoomController::listen(std::string& error) {
    if (!load(error)) return false;
    if (!listening_) {
        register_callback_(&entered_callback_, 504);
        register_callback_(&data_callback_, 505);
        register_callback_(&members_callback_, 506);
        register_callback_(&chat_callback_, 507);
        listening_ = true;
    }
    error.clear();
    return true;
}

bool RoomController::query_lobby(std::uint64_t id,std::string& error) {
    if(!id || !listen(error)) return false;
    if(!resolve(GetModuleHandleW(L"steam_api.dll"),request_data_,"SteamAPI_ISteamMatchmaking_RequestLobbyData",error)) return false;
    query_lobby_=id; query_started_=GetTickCount64(); query_result_=1;
    if(!request_data_(matchmaking_,id)) { query_result_=-1; error="大厅不存在或已失效。"; return false; }
    error.clear(); return true;
}

bool RoomController::create(const HostProfile& profile, std::string& error) {
    if (creating_ || lobby_) { error = "请先离开当前大厅。"; return false; }
    if (profile.host_campaign.empty()) {
        error = "建房设置无效。";
        return false;
    }
    if (!listen(error)) return false;
    profile_ = profile;
    create_call_ = create_(matchmaking_, 2, 4);
    if (!create_call_) { error = "Steam 未接受建房请求。"; return false; }
    creating_ = true;
    cancel_create_ = false;
    status_ = "正在创建公开 Steam 大厅。";
    register_result_(&created_callback_, create_call_);
    return true;
}

bool RoomController::adopt(std::uint64_t lobby, const HostProfile& profile, std::string& error) {
    if (!lobby || !listen(error) || owner_(matchmaking_, lobby) != local_user_) {
        error = "Steam 尚未确认本机是该大厅房主。"; return false;
    }
    if (!observe(lobby, error)) return false;
    profile_ = profile;
    const bool updated = set_type_(matchmaking_, lobby_, 2) &&
        set_data_(matchmaking_, lobby_, "LobbyScreening:version", "1.1");
    if (!updated) { error = "大厅已创建，但公开权限未确认。"; return false; }
    status_ = "已接入游戏原生公开大厅。";
    next_members_refresh_ = GetTickCount64() + 1000;
    error.clear();
    return true;
}

bool RoomController::observe(std::uint64_t lobby, std::string& error) {
    if (probe_route::owns(lobby)) { error = "该大厅正在获取服务器数据。"; return false; }
    if (!lobby || !listen(error)) return false;
    // Read membership first. Observing another player's lobby never joins it or changes its metadata.
    const int count = (std::clamp)(member_count_(matchmaking_, lobby), 0, 250);
    bool member = false;
    for (int index = 0; index < count; ++index) member |= member_by_index_(matchmaking_, lobby, index) == local_user_;
    if (!member) { error = "Steam 尚未确认本机已进入大厅。"; return false; }
    if (lobby_ != lobby) forget();
    lobby_ = lobby;
    refresh_members();
    next_members_refresh_ = GetTickCount64() + 1000;
    status_ = local_owner() ? "已接入房主大厅。" : "已加入玩家大厅。";
    error.clear();
    return true;
}

std::string RoomController::value(const char* key) const {
    const char* result = lobby_ && get_data_ ? get_data_(matchmaking_, lobby_, key) : nullptr;
    return result ? result : "";
}

std::optional<bool> RoomController::host_permission() const {
    if(!lobby_ || !owner_ || !local_user_) return std::nullopt;
    const auto owner=owner_(matchmaking_,lobby_);
    // Steam returns an invalid ID while room data is unavailable or membership
    // is ending. That is not evidence that a different player became host.
    return owner?std::optional<bool>(owner==local_user_):std::nullopt;
}
bool RoomController::local_owner() const { return host_permission().value_or(false); }

void RoomController::forget() {
    lobby_ = 0;
    members_.clear();
    messages_.clear();
    status_ = "已离开大厅。";
}

void RoomController::leave() {
    if (creating_) cancel_create_ = true;
    if (lobby_ && leave_) leave_(matchmaking_, lobby_);
    forget();
    status_ = creating_ ? "建房完成后将自动离开。" : "已离开大厅。";
}

std::string RoomController::persona(std::uint64_t id) const {
    const char* name = friends_ && persona_name_ ? persona_name_(friends_, id) : nullptr;
    return name ? std::string(name) : std::string{};
}

void RoomController::refresh_members() {
    members_.clear();
    if (!lobby_) return;
    const int count = (std::clamp)(member_count_(matchmaking_, lobby_), 0, 250);
    for (int index = 0; index < count; ++index) {
        const auto id = member_by_index_(matchmaking_, lobby_, index);
        if (id) members_.push_back({id, persona(id)});
    }
    if(std::none_of(members_.begin(),members_.end(),[this](const RoomMember& member) { return member.id==local_user_; })) forget();
}

bool RoomController::send(const std::string& message, std::string& error) {
    if (!lobby_ || !send_chat_) { error = "请先创建大厅。"; return false; }
    if (message.empty() || message.size() >= 4096 || message.find('\0') != std::string::npos) {
        error = "聊天消息为空或过长。";
        return false;
    }
    if (!send_chat_(matchmaking_, lobby_, message.c_str(), static_cast<int>(message.size() + 1))) {
        error = "发送消息失败。";
        return false;
    }
    error.clear();
    return true;
}

void RoomController::receive(int callback, const void* data, bool failed, std::uint64_t call) {
    Event event;
    event.callback = callback;
    event.failed = failed || !data;
    event.call = call;
    if (data && callback == 513) {
        const auto& value = *static_cast<const LobbyCreated*>(data);
        event.lobby = value.lobby;
        event.value = static_cast<unsigned int>(value.result);
    } else if (data && callback == 504) {
        const auto& value = *static_cast<const LobbyEnter*>(data);
        if (probe_route::ignores_enter(value.lobby)) return;
        event.lobby = value.lobby;
        event.value = value.response;
    } else if (data && callback == 505) {
        const auto& update=*static_cast<const LobbyDataUpdate*>(data);
        event.lobby = update.lobby; event.user=update.member; event.value=update.success;
    } else if (data && callback == 506) {
        const auto& value = *static_cast<const LobbyChatUpdate*>(data);
        event.lobby = value.lobby;
        event.user = value.user;
        event.value = value.change;
    } else if (data && callback == 507) {
        const auto& value = *static_cast<const LobbyChatMessage*>(data);
        event.lobby = value.lobby;
        event.user = value.user;
        event.value = value.id;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (events_.size() < 512) events_.push_back(event);
}

void RoomController::tick() {
    std::deque<Event> events;
    { std::lock_guard<std::mutex> lock(mutex_); events.swap(events_); }
    for (const auto& event : events) {
        if(event.callback==505 && query_result_==1 && event.lobby==query_lobby_ && (!event.user || event.user==event.lobby))
            query_result_=!event.failed && event.value?2:-1;
        if (event.callback == 513 && creating_ && event.call == create_call_) {
            creating_ = false;
            create_call_ = 0;
            if (event.failed || event.value != 1 || !event.lobby) {
                status_ = "Steam 创建大厅失败，结果码：" + std::to_string(event.value);
            } else if (cancel_create_) {
                leave_(matchmaking_, event.lobby);
                status_ = "已取消并离开大厅。";
            } else {
                lobby_ = event.lobby;
                bool metadata_ok = set_data_(matchmaking_, lobby_, "Game:mode", profile_.mode.c_str());
                metadata_ok &= set_data_(matchmaking_, lobby_, "Game:difficulty", profile_.difficulty.c_str());
                metadata_ok &= set_data_(matchmaking_, lobby_, "Game:campaign", profile_.host_campaign.c_str());
                metadata_ok &= set_data_(matchmaking_, lobby_, "Game:state", "lobby");
                metadata_ok &= set_data_(matchmaking_, lobby_, "LobbyScreening:version", "1.1");
                status_ = metadata_ok ? "公开 Steam 大厅已创建；游戏原生兼容性尚未验证。" : "大厅已创建，但设置元数据失败。";
                refresh_members();
            }
        } else if (event.callback == 504 && !event.failed) {
            if (probe_route::ignores_enter(event.lobby)) continue;
            last_entered_lobby_ = event.lobby;
            last_entered_result_ = event.value;
            ++enter_generation_;
            if(event.value==1 && event.lobby) {
                std::string error;
                observe(event.lobby,error);
            }
        } else if ((event.callback == 505 || event.callback == 506) && event.lobby == lobby_) {
            if (event.callback == 506 && event.user == local_user_ && (event.value & 30u) != 0) {
                lobby_ = 0;
                members_.clear();
                messages_.clear();
                status_ = "已退出或失去 Steam 大厅连接。";
            } else refresh_members();
        } else if (event.callback == 507 && event.lobby == lobby_ && lobby_) {
            char buffer[4096]{};
            std::uint64_t sender = 0;
            int type = 0;
            const int length = get_chat_(matchmaking_, lobby_, static_cast<int>(event.value), &sender, buffer, sizeof(buffer), &type);
            if (length > 0 && length <= static_cast<int>(sizeof(buffer)) && type == 1) {
                const std::size_t size = buffer[length - 1] == '\0' ? static_cast<std::size_t>(length - 1) : static_cast<std::size_t>(length);
                if (std::memchr(buffer, '\0', size) == nullptr) {
                    messages_.push_back({sender, persona(sender), std::string(buffer, size)});
                    if (messages_.size() > 200) messages_.pop_front();
                }
            }
        }
    }
    const auto now = GetTickCount64();
    if(query_result_==1 && now-query_started_>=20000) query_result_=-2;
    if (lobby_ && now >= next_members_refresh_) {
        next_members_refresh_ = now + 1000;
        refresh_members();
    }
}

RoomController& room() { static RoomController instance; return instance; }

}
