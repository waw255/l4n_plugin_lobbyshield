#pragma once
#include "game/game_connection.h"
#include <deque>
#include <mutex>
#include <variant>
#include <vector>
#include <windows.h>

namespace lobbyscreening {

enum class NativeLobbyAction { Create, Update, Start, Leave, GroupStart, Cancel, Ready, RestoreServer };
enum class NativeFailure { Retry, Unavailable, Identity };
struct NativeLobbySetting {
    std::string key;
    std::variant<std::string, int> value;
};
std::vector<NativeLobbySetting> native_gameplay_settings(const HostProfile& profile, NativeLobbyAction action);
struct NativeLobbyRequest {
    std::uint64_t task_generation = 0;
    std::uint64_t entry_generation = 0;
    NativeLobbyAction action = NativeLobbyAction::Create;
    HostProfile profile;
    std::uintptr_t session = 0;
    std::uint64_t lobby = 0;
    ServerEndpoint server;
};
struct NativeLobbyResult {
    std::uint64_t task_generation = 0;
    std::uint64_t entry_generation = 0;
    bool success = false;
    NativeLobbyAction action = NativeLobbyAction::Create;
    std::uintptr_t session = 0;
    std::string error;
    std::optional<HostProfile> gameplay;
    std::uint64_t completed_ms = 0;
    std::uint64_t lobby = 0;
    ServerEndpoint server;
    std::uintptr_t requested_session = 0;
    NativeFailure failure = NativeFailure::Retry;
};

bool native_lobby_available();
NativeLobbyResult execute_native_lobby(const NativeLobbyRequest& request); // Game window thread only.

// 用窗口消息把建房、改玩法、开局送到游戏线程；渲染线程取回一次性结果。
// 原生调用可能等待渲染，执行 executor 时必须释放插件互斥锁。
class NativeLobbyBridge {
public:
    using Executor = NativeLobbyResult (*)(const NativeLobbyRequest&);
    explicit NativeLobbyBridge(Executor executor) : executor_(executor) {}
    void attach(HWND window);
    bool request(const NativeLobbyRequest& request);
    bool handle(UINT message);
    std::optional<NativeLobbyResult> take_result();
    bool busy() const;
    void cancel();
    void set_task_generation(std::uint64_t generation);
    void set_entry_generation(std::uint64_t generation);
private:
    HWND window_ = nullptr;
    UINT message_ = 0;
    Executor executor_;
    mutable std::mutex mutex_;
    std::optional<NativeLobbyRequest> pending_;
    std::optional<NativeLobbyResult> result_;
    bool executing_ = false;
    std::uint64_t cancellation_generation_ = 0;
    std::uint64_t task_generation_ = 0;
    std::uint64_t entry_generation_ = 0;
};

}
