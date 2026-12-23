#include "game/native_lobby.h"

namespace lobbyscreening {
void NativeLobbyBridge::attach(HWND window) {
    window_ = window;
    message_ = RegisterWindowMessageW(L"LobbyScreening.NativeLobby");
}
bool NativeLobbyBridge::request(const NativeLobbyRequest& request) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!window_ || !message_ || pending_ || executing_ || result_) return false;
    if (request.task_generation && request.task_generation!=task_generation_) return false;
    if (request.entry_generation && request.entry_generation!=entry_generation_) return false;
    pending_ = request;
    if (!PostMessageW(window_, message_, 0, 0)) { pending_.reset(); return false; }
    return true;
}
bool NativeLobbyBridge::handle(UINT message) {
    if (!message_ || message != message_) return false;
    NativeLobbyRequest request;
    std::uint64_t cancellation_generation;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!pending_ || executing_) return true;
        request = std::move(*pending_);
        cancellation_generation=cancellation_generation_;
        pending_.reset();
        executing_ = true;
    }
    // The engine may wait for a render frame. No plugin mutex may cross this call.
    auto result = executor_(request);
    result.task_generation = request.task_generation;
    result.entry_generation = request.entry_generation;
    result.requested_session = request.session;
    result.lobby = request.lobby;
    result.server = request.server;
    if(!result.completed_ms) result.completed_ms=GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if(cancellation_generation==cancellation_generation_) result_ = std::move(result);
        executing_ = false;
    }
    return true;
}
std::optional<NativeLobbyResult> NativeLobbyBridge::take_result() {
    std::lock_guard<std::mutex> lock(mutex_);
    auto result = std::move(result_);
    result_.reset();
    return result;
}
bool NativeLobbyBridge::busy() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_.has_value() || executing_ || result_.has_value();
}
void NativeLobbyBridge::cancel() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++cancellation_generation_;
    pending_.reset(); result_.reset();
}
void NativeLobbyBridge::set_task_generation(std::uint64_t generation) {
    std::lock_guard<std::mutex> lock(mutex_);
    task_generation_=generation;
    if(pending_ && pending_->task_generation && pending_->task_generation!=generation) pending_.reset();
}
void NativeLobbyBridge::set_entry_generation(std::uint64_t generation) {
    std::lock_guard<std::mutex> lock(mutex_);
    entry_generation_=generation;
    if(pending_ && pending_->entry_generation && pending_->entry_generation!=generation) pending_.reset();
}
}
