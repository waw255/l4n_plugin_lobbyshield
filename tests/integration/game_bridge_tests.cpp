#include "game/game_connection_bridge.h"
#include <cassert>
#include <iostream>

using namespace lobbyscreening;
namespace {
GameConnectionSnapshot sampled;
int disconnects = 0;
int samples = 0;
DWORD sample_thread = 0, disconnect_thread = 0;
bool command_success = true;
bool allow_unreadable = false;
extern GameConnectionBridge bridge;
GameConnectionSnapshot sample() { ++samples; sample_thread = GetCurrentThreadId(); sampled.sampled_ms = GetTickCount64(); return sampled; }
bool disconnect() {
    ++disconnects;
    disconnect_thread = GetCurrentThreadId();
    // Model Source waiting for a render-hook snapshot while its console command is in progress.
    assert(bridge.snapshot().available || allow_unreadable);
    bridge.poll(GetTickCount64() + 1000);
    return command_success;
}
GameConnectionBridge bridge(sample, disconnect);
LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (bridge.handle(message, wparam, lparam)) return 0;
    return DefWindowProcW(window, message, wparam, lparam);
}
void pump() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
}
}

int main() {
    WNDCLASSW type{};
    type.lpfnWndProc = window_proc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"LobbyScreeningProbeTest";
    assert(RegisterClassW(&type));
    HWND window = CreateWindowExW(0, type.lpszClassName, L"Probe test", 0, 0, 0, 100, 100, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
    assert(window && bridge.attach(window));
    sampled.available = true;
    sampled.signon = 6;
    sampled.identity = {0x1234, 25.0, {0x01020304, 27015}};
    const auto expected = sampled.identity;
    bridge.poll(GetTickCount64());
    assert(!bridge.snapshot().available);
    pump();
    assert(bridge.snapshot().available && sample_thread == GetCurrentThreadId());
    assert(bridge.request_disconnect(expected));
    bridge.cancel_disconnect();
    pump();
    assert(disconnects == 0 && bridge.disconnect_status() == DisconnectStatus::None); // Stop invalidates queued commands.
    assert(bridge.request_disconnect(expected));
    sampled.identity.created = 26;
    pump();
    assert(disconnects == 0 && bridge.disconnect_status() == DisconnectStatus::Refused);
    sampled.identity = expected;
    assert(bridge.request_disconnect(expected));
    pump();
    assert(disconnects == 1 && bridge.disconnect_status() == DisconnectStatus::Executed && disconnect_thread == GetCurrentThreadId());
    command_success = false;
    assert(bridge.request_disconnect(expected));
    pump();
    assert(bridge.disconnect_status() == DisconnectStatus::Failed);
    sampled.signon = 0;
    sampled.identity = {};
    assert(bridge.request_disconnect(expected));
    pump();
    assert(disconnects == 2 && bridge.disconnect_status() == DisconnectStatus::AlreadyDisconnected);
    sampled.available = false;
    assert(bridge.request_disconnect(expected));
    pump();
    assert(disconnects == 2 && bridge.disconnect_status() == DisconnectStatus::Refused);
    // A player's explicit disconnect uses the current game connection even
    // when the task has no matching identity or the sampler is unavailable.
    command_success=true;
    assert(bridge.request_disconnect_current()); bridge.cancel_disconnect(); pump();
    assert(disconnects==2 && bridge.disconnect_status()==DisconnectStatus::None);
    assert(bridge.request_disconnect_current());
    sampled.available=true; sampled.signon=6; sampled.identity=expected; sampled.identity.created=99;
    pump(); assert(disconnects==3 && bridge.disconnect_status()==DisconnectStatus::Executed);
    assert(bridge.request_disconnect_current()); sampled.available=false;
    allow_unreadable=true; pump(); allow_unreadable=false;
    assert(disconnects==4 && bridge.disconnect_status()==DisconnectStatus::Executed);
    sampled.available=sampled.native_available=true; sampled.native_session=0; sampled.signon=0; sampled.identity={};
    assert(bridge.request_disconnect_current()); pump();
    assert(disconnects==4 && bridge.disconnect_status()==DisconnectStatus::AlreadyDisconnected);
    const auto idle_start = GetTickCount64() + 60000;
    bridge.poll(idle_start, 2000); pump(); const auto idle_samples = samples;
    bridge.poll(idle_start + 1999, 2000); pump(); assert(samples == idle_samples);
    bridge.poll(idle_start + 2000, 2000); pump(); assert(samples == idle_samples + 1);
    const auto before_suspend=samples;
    bridge.poll(idle_start+4000,2000);
    assert(bridge.request_disconnect_current());
    bridge.suspend();pump();
    assert(samples==before_suspend && disconnects==4);
    // A reopened foreground task can sample again; a stale queued message
    // from the previous visibility generation cannot add an extra sample.
    bridge.poll(idle_start+6000,2000);bridge.suspend();
    bridge.poll(idle_start+6001,2000);pump();
    assert(samples==before_suspend+1);
    DestroyWindow(window);
    std::cout << "Window-thread sampling and queued disconnect checks passed\n";
}
