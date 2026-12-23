#include "game/native_lobby.h"
#include <cassert>
#include <iostream>
#include <map>

using namespace lobbyscreening;
namespace {
extern NativeLobbyBridge bridge;
int executions = 0;
DWORD executor_thread = 0;
bool early_failure = false;
bool cancel_in_executor = false;
NativeLobbyResult execute(const NativeLobbyRequest& request) {
    ++executions;
    executor_thread = GetCurrentThreadId();
    assert(bridge.busy()); // A render-side read must remain possible inside the engine operation.
    if(cancel_in_executor)bridge.cancel();
    NativeLobbyResult result;
    result.action = request.action;
    if(early_failure) { result.failure=NativeFailure::Unavailable; result.error="fixture early failure"; return result; }
    result.success = true;
    result.session = request.action == NativeLobbyAction::Create ? 0x1234 : request.session;
    return result;
}
NativeLobbyBridge bridge(execute);
LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (bridge.handle(message)) return 0;
    return DefWindowProcW(window, message, wparam, lparam);
}
void pump() { MSG message{}; while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message); }

using Settings = std::map<std::string, std::variant<std::string, int>>;
Settings initial_settings(const HostProfile& profile) {
    Settings values;
    for (const auto& setting : native_gameplay_settings(profile, NativeLobbyAction::Create)) values[setting.key] = setting.value;
    values["system/access"] = std::string("public");
    return values;
}
void merge_native_update(Settings& destination, const std::vector<NativeLobbySetting>& payload) {
    // Independently model the observed MergeFrom operation 0: only the Update
    // child is applied. Naming the payload itself Update does not wrap its keys.
    for (const auto& setting : payload) if (setting.key.rfind("update/", 0) == 0)
        destination[setting.key.substr(7)] = setting.value;
}
void check_gameplay_updates() {
    const HostProfile original;
    const auto initial = initial_settings(original);
    assert(std::get<std::string>(initial.at("game/campaign")) == "L4D2C1");
    assert(std::get<int>(initial.at("game/chapter")) == 1);
    std::vector<HostProfile> edits;
    auto edit = original; edit.host_campaign = "L4D2C2"; edits.push_back(edit);
    edit = original; edit.difficulty = "impossible"; edits.push_back(edit);
    edit = original; edit.chapter = 3; edits.push_back(edit);
    edit = original; edit.server_type = "local"; edits.push_back(edit);
    edit = original; edit.mode = "realism"; edits.push_back(edit);
    edit = edits[0]; edit.difficulty = "hard"; edit.chapter = 2; edit.server_type = "dedicated"; edits.push_back(edit);
    for (const auto& wanted : edits) {
        auto unchanged = initial;
        merge_native_update(unchanged, native_gameplay_settings(wanted, NativeLobbyAction::Create));
        assert(unchanged == initial); // The previous flat update format silently does nothing.
        auto changed = initial;
        merge_native_update(changed, native_gameplay_settings(wanted, NativeLobbyAction::Update));
        assert(changed == initial_settings(wanted)); // Each control persists, without resetting other fields.
    }
    assert(std::get<std::string>(initial_settings(edits[3]).at("options/server")) == "listen");
    edit = original; edit.server_type = "group";
    assert(std::get<std::string>(initial_settings(edit).at("options/server")) == "group");
    auto reserved = initial_settings(edit); reserved["options/serverlist"] = std::string("127.0.0.1:27015");
    merge_native_update(reserved, native_gameplay_settings(original, NativeLobbyAction::Update));
    assert(std::get<std::string>(reserved.at("options/serverlist")).empty());
    assert(native_gameplay_settings(original, NativeLobbyAction::Start).empty());
}
}
int main() {
    check_gameplay_updates();
    assert(!native_lobby_available());
    for (auto action : {NativeLobbyAction::Create, NativeLobbyAction::Update, NativeLobbyAction::Start, NativeLobbyAction::Leave, NativeLobbyAction::GroupStart, NativeLobbyAction::Cancel}) {
        NativeLobbyRequest request;
        request.action = action;
        const auto result = execute_native_lobby(request);
        assert(!result.success && !result.error.empty() && result.failure==NativeFailure::Unavailable); // Never call unverified game functions in a test host.
    }
    WNDCLASSW type{};
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"LobbyScreeningNativeTest";
    type.lpfnWndProc = window_proc;
    assert(RegisterClassW(&type));
    HWND window = CreateWindowExW(0, type.lpszClassName, L"Native test", 0, 0, 0, 100, 100, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
    assert(window);
    bridge.attach(window);
    for (auto action : {NativeLobbyAction::Create, NativeLobbyAction::Update, NativeLobbyAction::Start, NativeLobbyAction::Leave, NativeLobbyAction::GroupStart, NativeLobbyAction::Cancel}) {
        NativeLobbyRequest request;
        request.action = action;
        request.session = 0x1234;
        request.lobby = 109775241300000123ULL;
        request.server = {0x7f000001,27015};
        assert(bridge.request(request) && bridge.busy() && !bridge.request(request));
        assert(!bridge.take_result());
        pump();
        auto result = bridge.take_result();
        assert(result && result->success && result->action == action && result->session == 0x1234);
        assert(result->lobby==request.lobby && result->server==request.server);
        assert(result->requested_session==request.session);
        assert(!bridge.busy());
    }
    assert(executions == 6 && executor_thread == GetCurrentThreadId());
    bridge.set_task_generation(100);
    NativeLobbyRequest tagged; tagged.task_generation=100; tagged.action=NativeLobbyAction::Start; tagged.session=123; tagged.lobby=456;
    assert(bridge.request(tagged));
    bridge.set_task_generation(101); pump();
    assert(executions==6 && !bridge.busy() && !bridge.take_result()); // Cancelled while still queued.
    assert(!bridge.request(tagged));
    tagged.task_generation=101;
    assert(bridge.request(tagged)); pump();
    bridge.set_task_generation(102);
    const auto late=bridge.take_result();
    assert(late && late->task_generation==101 && late->task_generation!=102 && !bridge.busy());
    early_failure=true; tagged.task_generation=102;
    assert(bridge.request(tagged)); pump();
    const auto failed=bridge.take_result();
    assert(failed && !failed->success && !failed->session && failed->requested_session==tagged.session);
    assert(failed->failure==NativeFailure::Unavailable && failed->lobby==tagged.lobby && failed->task_generation==102);
    early_failure=false;
    bridge.set_entry_generation(10); NativeLobbyRequest entry; entry.action=NativeLobbyAction::Leave; entry.entry_generation=10;
    entry.session=123; entry.lobby=456; const auto before_entry=executions;
    assert(bridge.request(entry)); bridge.set_entry_generation(11); pump();
    assert(executions==before_entry && !bridge.busy() && !bridge.request(entry));
    entry.entry_generation=11; assert(bridge.request(entry)); pump(); bridge.set_entry_generation(12);
    const auto late_entry=bridge.take_result(); assert(late_entry && late_entry->entry_generation==11 && late_entry->entry_generation!=12);
    // The controller can identify an already-executed late command without ever
    // using it to start a new task; non-task commands still use generation zero.
    const auto before_cancel=executions;
    NativeLobbyRequest untagged;
    assert(bridge.request(untagged));bridge.cancel();pump();
    assert(executions==before_cancel && !bridge.busy() && !bridge.take_result());
    cancel_in_executor=true;
    assert(bridge.request(untagged));pump();
    assert(executions==before_cancel+1 && !bridge.busy() && !bridge.take_result());
    cancel_in_executor=false;
    assert(bridge.request(untagged));pump();assert(bridge.take_result());
    DestroyWindow(window);
    std::cout << "Native gameplay update envelope, field preservation, version gate and window-thread queue passed\n";
}
