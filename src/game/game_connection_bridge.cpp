#include "game/game_connection_bridge.h"

namespace lobbyscreening {

bool GameConnectionBridge::attach(HWND window) {
    window_ = window;
    message_ = RegisterWindowMessageW(L"LobbyScreening.GameConnection");
    return window_ && message_;
}

void GameConnectionBridge::poll(std::uint64_t now, std::uint64_t interval) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (next_sample_ > now + interval) next_sample_ = now;
    if (!window_ || !message_ || sampling_ || now < next_sample_) return;
    sampling_ = PostMessageW(window_, message_, ++sample_generation_, 0) != FALSE;
    next_sample_ = now + interval;
}

bool GameConnectionBridge::handle(UINT message, WPARAM wparam, LPARAM lparam) {
    if (!message_ || message != message_) return false;
    if (lparam == 0) {
        { std::lock_guard<std::mutex> lock(mutex_); if(!sampling_ || wparam!=sample_generation_) return true; }
        const auto sampled = sampler_();
        std::lock_guard<std::mutex> lock(mutex_);
        if(wparam!=sample_generation_) return true;
        latest_ = sampled;
        sampling_ = false;
    } else if (lparam == 1) {
        ConnectionIdentity expected;
        bool current=false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (wparam != generation_ || disconnect_status_ != DisconnectStatus::Pending) return true;
            expected = disconnect_target_;
            current=disconnect_current_;
        }
        const auto sampled = sampler_();
        const auto now = GetTickCount64();
        DisconnectStatus result = DisconnectStatus::Refused;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (wparam != generation_ || disconnect_status_ != DisconnectStatus::Pending) return true;
            latest_ = sampled;
            if(current) result=game_session_closed(sampled,now)?DisconnectStatus::AlreadyDisconnected:DisconnectStatus::Pending;
            else if (sampled.fresh(now) && sampled.disconnected()) result = DisconnectStatus::AlreadyDisconnected;
            else if (may_disconnect(sampled, expected, now)) result = DisconnectStatus::Pending;
        }
        // Source may synchronously wait for rendering during disconnect. Never hold the snapshot
        // mutex across an engine command: the render hook needs it to finish the frame.
        if (result == DisconnectStatus::Pending) result = disconnect_() ? DisconnectStatus::Executed : DisconnectStatus::Failed;
        std::lock_guard<std::mutex> lock(mutex_);
        if (wparam == generation_ && disconnect_status_ == DisconnectStatus::Pending) disconnect_status_ = result;
    }
    return true;
}

GameConnectionSnapshot GameConnectionBridge::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return latest_;
}

bool GameConnectionBridge::request_disconnect(const ConnectionIdentity& expected) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!window_ || !message_ || disconnect_status_ == DisconnectStatus::Pending) return false;
    disconnect_target_ = expected;
    disconnect_current_=false;
    ++generation_;
    disconnect_status_ = DisconnectStatus::Pending;
    if (!PostMessageW(window_, message_, generation_, 1)) { disconnect_status_ = DisconnectStatus::Failed; return false; }
    return true;
}

bool GameConnectionBridge::request_disconnect_current() {
    std::lock_guard<std::mutex> lock(mutex_);
    if(!window_ || !message_ || disconnect_status_==DisconnectStatus::Pending) return false;
    disconnect_current_=true;
    ++generation_; disconnect_status_=DisconnectStatus::Pending;
    if(!PostMessageW(window_,message_,generation_,1)) { disconnect_status_=DisconnectStatus::Failed; return false; }
    return true;
}

void GameConnectionBridge::cancel_disconnect() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++generation_;
    disconnect_status_ = DisconnectStatus::None;
    disconnect_current_=false;
}
void GameConnectionBridge::suspend() {
    cancel_disconnect();
    std::lock_guard<std::mutex> lock(mutex_);
    ++sample_generation_; sampling_=false; next_sample_=0;
}

DisconnectStatus GameConnectionBridge::disconnect_status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return disconnect_status_;
}

}
