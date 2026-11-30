#pragma once
#include "game/game_connection.h"
#include <mutex>
#include <windows.h>

namespace lobbyscreening {

enum class DisconnectStatus { None, Pending, Executed, AlreadyDisconnected, Refused, Failed };

// 渲染线程只发消息、读快照；采样与断开必须在游戏窗口线程执行。
// 断开前重新核对连接身份，过期请求不能影响玩家后来进入的服务器。
class GameConnectionBridge {
public:
    using Sampler = GameConnectionSnapshot (*)();
    using Disconnect = bool (*)();
    GameConnectionBridge(Sampler sampler, Disconnect disconnect) : sampler_(sampler), disconnect_(disconnect) {}
    bool attach(HWND window);
    void poll(std::uint64_t now, std::uint64_t interval = 100);
    bool handle(UINT message, WPARAM wparam, LPARAM lparam);
    GameConnectionSnapshot snapshot() const;
    bool request_disconnect(const ConnectionIdentity& expected);
    void cancel_disconnect();
    DisconnectStatus disconnect_status() const;
private:
    HWND window_ = nullptr;
    UINT message_ = 0;
    Sampler sampler_;
    Disconnect disconnect_;
    mutable std::mutex mutex_;
    GameConnectionSnapshot latest_;
    bool sampling_ = false;
    std::uint64_t next_sample_ = 0;
    std::uintptr_t generation_ = 0;
    ConnectionIdentity disconnect_target_;
    DisconnectStatus disconnect_status_ = DisconnectStatus::None;
};

}
