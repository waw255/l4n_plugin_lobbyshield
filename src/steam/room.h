#pragma once
#include "storage/config.h"
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include <windows.h>

namespace lobbyscreening {

struct RoomMember {
    std::uint64_t id = 0;
    std::string name;
};

struct RoomMessage {
    std::uint64_t sender = 0;
    std::string name;
    std::string text;
};

class RoomController;

class RoomCallback {
public:
    RoomCallback(RoomController* owner, int callback, int size);
    virtual void Run(void* data);
    virtual void Run(void* data, bool failed, std::uint64_t call);
    virtual int GetCallbackSizeBytes();
    unsigned char flags = 0;
    int callback_id = 0;
private:
    RoomController* owner_;
    int size_;
};

// 观察游戏当前大厅的成员和聊天。回调只投递事件，tick 串行更新可见状态。
// 生产建房走 game/native_lobby；这里保留的 Steam-only create 用于接口验证。
class RoomController {
public:
    RoomController();
    bool listen(std::string& error);
    bool create(const HostProfile& profile, std::string& error);
    bool adopt(std::uint64_t lobby, const HostProfile& profile, std::string& error);
    bool observe(std::uint64_t lobby, std::string& error);
    std::string value(const char* key) const;
    bool local_owner() const;
    std::optional<bool> host_permission() const;
    void forget();
    void leave();
    bool send(const std::string& message, std::string& error);
    void tick();
    void receive(int callback, const void* data, bool failed, std::uint64_t call);
    bool creating() const { return creating_; }
    std::uint64_t lobby() const { return lobby_; }
    const std::vector<RoomMember>& members() const { return members_; }
    const std::deque<RoomMessage>& messages() const { return messages_; }
    const std::string& status() const { return status_; }
    std::uint64_t last_entered_lobby() const { return last_entered_lobby_; }
    unsigned int last_entered_result() const { return last_entered_result_; }
    std::uint64_t enter_generation() const { return enter_generation_; }
    bool query_lobby(std::uint64_t id,std::string& error);
    std::uint64_t queried_lobby() const { return query_lobby_; }
    int query_result() const { return query_result_; } // 0 idle, 1 pending, 2 found, -1 absent, -2 timeout
private:
    struct Event {
        int callback = 0;
        bool failed = false;
        std::uint64_t call = 0;
        std::uint64_t lobby = 0;
        std::uint64_t user = 0;
        unsigned int value = 0;
    };
    bool load(std::string& error);
    void refresh_members();
    std::string persona(std::uint64_t id) const;

    using Interface = void* (__cdecl*)();
    using LoggedOn = bool (__cdecl*)(void*);
    using SteamId = std::uint64_t (__cdecl*)(void*);
    using AppId = std::uint32_t (__cdecl*)(void*);
    using CreateLobby = std::uint64_t (__cdecl*)(void*, int, int);
    using LeaveLobby = void (__cdecl*)(void*, std::uint64_t);
    using SetData = bool (__cdecl*)(void*, std::uint64_t, const char*, const char*);
    using GetData = const char* (__cdecl*)(void*, std::uint64_t, const char*);
    using MemberCount = int (__cdecl*)(void*, std::uint64_t);
    using LobbyOwner = std::uint64_t (__cdecl*)(void*, std::uint64_t);
    using LobbyPermission = bool (__cdecl*)(void*, std::uint64_t, int);
    using MemberByIndex = std::uint64_t (__cdecl*)(void*, std::uint64_t, int);
    using PersonaName = const char* (__cdecl*)(void*, std::uint64_t);
    using SendChat = bool (__cdecl*)(void*, std::uint64_t, const void*, int);
    using GetChat = int (__cdecl*)(void*, std::uint64_t, int, std::uint64_t*, void*, int, int*);
    using RegisterCallback = void (__cdecl*)(void*, int);
    using RegisterResult = void (__cdecl*)(void*, std::uint64_t);

    Interface matchmaking_interface_ = nullptr, user_interface_ = nullptr, utils_interface_ = nullptr, friends_interface_ = nullptr;
    LoggedOn logged_on_ = nullptr;
    SteamId steam_id_ = nullptr;
    AppId app_id_ = nullptr;
    CreateLobby create_ = nullptr;
    LeaveLobby leave_ = nullptr;
    SetData set_data_ = nullptr;
    GetData get_data_ = nullptr;
    using RequestData = bool (__cdecl*)(void*,std::uint64_t);
    RequestData request_data_ = nullptr;
    MemberCount member_count_ = nullptr;
    LobbyOwner owner_ = nullptr;
    LobbyPermission set_type_ = nullptr;
    MemberByIndex member_by_index_ = nullptr;
    PersonaName persona_name_ = nullptr;
    SendChat send_chat_ = nullptr;
    GetChat get_chat_ = nullptr;
    RegisterCallback register_callback_ = nullptr;
    RegisterResult register_result_ = nullptr;
    void* matchmaking_ = nullptr;
    void* friends_ = nullptr;
    bool listening_ = false;
    bool creating_ = false;
    bool cancel_create_ = false;
    std::uint64_t create_call_ = 0;
    std::uint64_t lobby_ = 0;
    std::uint64_t local_user_ = 0;
    std::uint64_t last_entered_lobby_ = 0;
    unsigned int last_entered_result_ = 0;
    std::uint64_t enter_generation_ = 0;
    std::uint64_t next_members_refresh_ = 0;
    std::uint64_t query_lobby_=0,query_started_=0;
    int query_result_=0;
    HostProfile profile_;
    std::vector<RoomMember> members_;
    std::deque<RoomMessage> messages_;
    std::string status_;
    std::mutex mutex_;
    std::deque<Event> events_;
    RoomCallback created_callback_;
    RoomCallback entered_callback_;
    RoomCallback data_callback_;
    RoomCallback members_callback_;
    RoomCallback chat_callback_;
};

RoomController& room();

}
