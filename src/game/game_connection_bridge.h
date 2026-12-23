#pragma once
#include "game/game_connection.h"
#include <mutex>
#include <windows.h>

namespace lobbyscreening {

enum class DisconnectStatus { None, Pending, Executed, AlreadyDisconnected, Refused, Failed };

// 渲染线程只发消息、读快照；采样与断开必须在游戏窗口线程执行。
// 成员匹配自动断开核对连接身份；手动退服及建房自动恢复作用于当前连接。
// 两类请求都以代次取消，避免已取消请求继续执行。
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
    // Explicit clicks and the user-authorized hosting recovery flow address
    // the current connection even when telemetry cannot confirm its identity.
    // Member matching continues to use the guarded expected-identity method.
    bool request_disconnect_current();
    void cancel_disconnect();
    void suspend();
    DisconnectStatus disconnect_status() const;
private:
    HWND window_ = nullptr;
    UINT message_ = 0;
    Sampler sampler_;
    Disconnect disconnect_;
    mutable std::mutex mutex_;
    GameConnectionSnapshot latest_;
    bool sampling_ = false;
    std::uintptr_t sample_generation_ = 0;
    std::uint64_t next_sample_ = 0;
    std::uintptr_t generation_ = 0;
    ConnectionIdentity disconnect_target_;
    bool disconnect_current_ = false;
    DisconnectStatus disconnect_status_ = DisconnectStatus::None;
};

}
