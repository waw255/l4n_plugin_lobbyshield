#include "ui/overlay.h"
#include "core/debug_log.h"
#include "ui/debug_log_window.h"
#include "storage/config.h"
#include "game/game_ui.h"
#include "game/game_connection_bridge.h"
#include "game/lobby_context.h"
#include "ui/input/ime.h"
#include "core/matching.h"
#include "core/entry_check.h"
#include "steam/room.h"
#include "steam/channel_data.h"
#include "steam/probe_route.h"
#include <functional>
#include "game/native_lobby.h"
#include "steam/steam.h"
#include "steam/steam_server_api.h"
#include "version.h"
#include "ui/widgets/ui_text.h"
#include "ui/widgets/ui_tabs.h"
#include "ui/widgets/ui_list.h"
#include "ui/widgets/ui_help.h"
#include "ui/widgets/ui_locale.h"
#include "ui/widgets/ui_panel.h"
#include "ui/theme/ui_theme.h"
#include "ui/theme/theme_background.h"
#include "ui/theme/theme_settings.h"
#include <type_traits>
#include <imgui_internal.h>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <imgui_impl_dx9.h>
#include <imgui_impl_win32.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>
#include <shellapi.h>
#include <windowsx.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace lobbyscreening {
namespace {
// --- 窗口线程与渲染线程的交接 ---
// 窗口消息写入原子状态/受锁保护的队列；ImGui 和下方 ui 状态只在渲染线程访问。
using PresentFunction = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using ResetFunction = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

struct InputMessage { HWND window; UINT message; WPARAM wparam; LPARAM lparam; };
std::atomic<bool> visible{false};
std::atomic<bool> compact_visible{false};
bool activities_suspended=false;
bool shutdown_restore_pending=false,shutdown_restore_inflight=false;
std::atomic<long> compact_left{0}, compact_top{0}, compact_right{0}, compact_bottom{0};
std::atomic<bool> installed{false};
std::atomic<bool> pending_hotkey{false};
std::atomic<bool> hotkey_down_seen{false};
std::atomic<unsigned int> hotkey_code{0x479};
std::atomic<bool> capturing_hotkey{false};
std::atomic<unsigned int> captured_hotkey{0};
std::atomic<int> captured_release_key{0};
std::atomic<unsigned int> activation_generation{0};
std::atomic<int> activation_result{0};
std::atomic<UINT> activation_message{0};
std::atomic<UINT> ime_message{0};
std::atomic<UINT> registration_message{0};
std::atomic<bool> registration_pending{false};
std::atomic<CommandRegistration> command_registration{CommandRegistration::Unavailable};
std::atomic<bool> wants_text_input{false};
std::atomic<bool> wants_keyboard{false},overlay_keyboard_focus{true},overlay_mouse_focus{false},overlay_modal{false};
std::mutex regions_mutex;
std::vector<RECT> overlay_regions;
unsigned overlay_mouse_buttons=0,game_mouse_buttons=0;
std::mutex input_mutex;
std::deque<InputMessage> inputs;
std::mutex console_mutex;
std::deque<ConsoleAction> console_actions;
ImeSession ime_session;
AppSettings app_settings;
PresentFunction original_present = nullptr;
ResetFunction original_reset = nullptr;
WNDPROC original_window_proc = nullptr;
HHOOK keyboard_message_hook = nullptr;
std::atomic<unsigned int> raw_modifiers{0};
HWND game_window = nullptr;
IDirect3DDevice9* initialized_device = nullptr;
ThemeBackground theme_background;
bool imgui_initialized = false;
bool initialization_failed = false;
bool dxvk_active = false;
bool first_frame_logged = false;
bool begin_scene_error_logged = false;
bool window_hook_changed_logged = false;
HotkeyEdge hotkey_edge;
std::string ui_message;
std::uint64_t selected_id = 0;
ImGuiStyle base_style;
float current_scale = 0;
#ifdef LOBBYSCREENING_UI_FIXTURE
bool fixture_footer_clipped=false;
unsigned fixture_channel_failed_rows=0;
unsigned fixture_host_actions=0;
unsigned fixture_host_enabled_actions=0;
#endif
constexpr char activation_error[] = "无法执行 gameui_activate，请先关闭插件窗口，再按 Esc 打开游戏菜单。";

struct ServerTabView {
    ListPage page,host_page;
    std::uint64_t selected=0;
    ServerSortColumn sort=ServerSortColumn::Name;
    bool descending=false;
    std::string keyword_input,ip_input,keyword_error,ip_error;
    std::set<std::string> selected_keywords,selected_ips;
};
// --- 页面状态 ---
// 频道搜索、匹配搜索和四种服务器来源独立保存选择与排序，不能借用另一页的结果。
struct OverlayState {
    ui_help::State help;
    bool channel_entry_cleanup=false,channel_entry_launched=false,channel_entry_bypass=false;
    bool channel_membership_seen=false;
    std::uint64_t channel_generation=0,channel_enter_generation=0,channel_join_started=0,channel_retry_after=0,channel_server_refresh=0;
    std::uintptr_t channel_ready_session=0;
    ServerEndpoint channel_server;
    ServerEndpoint channel_expected;
    ConnectionIdentity channel_baseline;
    std::optional<ConnectionIdentity> channel_rejected;
    std::string channel_failure;
    bool channel_pending_probe=false;
    ui_panel::CompactState channel_compact;
    TypedFilterSet channel_rules;
    std::uint64_t channel_rules_seen=~0ULL,channel_data_seen=~0ULL;
    bool channel_hidden_seen=false,channel_fetch_seen=false,channel_sort_ip=false;
    int channel_add_type=0;
    FilterConfig channel_cached_config;
    std::vector<std::uint64_t> channel_candidates;
    struct RuleVerdict {std::size_t observations=0;std::uint64_t data=0,rules=0;bool accepted=true;std::string reason;};
    std::map<std::uint64_t,RuleVerdict> channel_verdicts;
    std::string channel_action_message;
    ui_panel::CompactState compact_panel;
    bool manual_join_open=false,manual_join_pending=false;
    std::string manual_join_input,manual_join_message;
    bool manual_join_error=false;
    std::vector<std::uint64_t> manual_join_history;
    ListPage channel_page,match_page,map_page;
    std::uint64_t requested_match_lobby=0;
    std::vector<std::uint64_t> match_order;
    bool channel_steam_order=false,matching_steam_order=false;
    int page_size_input=1000;
    int debug_log_lines_input=1500;
    int rate_limit_threshold_input=50;
    int server_fetch_attempts_input=2;
    std::array<ServerTabView,4> server_views=[] {
        std::array<ServerTabView,4> views;
        views[static_cast<unsigned>(ServerSource::History)].sort=ServerSortColumn::Played;
        views[static_cast<unsigned>(ServerSource::History)].descending=true;
        return views;
    }();
    int server_source=0, server_tabs_seen=-1, host_tabs_seen=-1;
    bool compact_reset=true, match_quality_started=false, restore_server_pending=false, host_window_closed=false;
    std::uint64_t match_ready_next=0;
    std::uint64_t restore_server_next=0;
    std::uintptr_t match_ready_session=0;
    int match_ready_attempts=0, host_quality_seconds=10;
    ServerHistoryTracker history_tracker;
    std::string favorite_address,favorite_add_error;
    FilterConfig config;
    FilterConfig loaded_config;
    std::string loaded_name = "内置默认";
    std::string search_name;
    std::filesystem::path profile_path;
    std::filesystem::path delete_path;
    bool builtin_profile = true;
    bool settings_open = false;
    int settings_page = 0;
    std::array<std::uint64_t,3> profile_load_after{};
    WindowGeometry geometry;
    bool initialized = false;
    bool apply_geometry = true;
    bool maximized = false;
    std::vector<std::filesystem::path> configs;
    int selected_config = -1;
    std::string save_name;
    std::string settings_message;
    ImVec2 last_display{};
    std::vector<LobbyListRow> lobby_rows;
    std::size_t lobby_unknown_rows = 0;
    std::uint64_t lobby_revision = 0;
    SearchOptions lobby_filter;
    std::string lobby_keyword;
    bool lobby_hide_invalid = false;
    bool lobby_rows_initialized = false;
    LobbySortColumn lobby_sort = LobbySortColumn::Id;
    bool lobby_sort_descending = false;
    bool matching_page = false;
    bool server_group_page = false;
    std::uint64_t group_selected = 0;
    ServerSortColumn group_sort = ServerSortColumn::Name;
    bool group_sort_descending = false;
    std::string host_server_search;
    std::string keyword_input, ip_input, keyword_error, ip_error;
    bool force_group_server = false;
    std::uint64_t match_selected_id = 0;
    LobbySortColumn match_sort = LobbySortColumn::Id;
    bool match_sort_descending = false;
    bool host_match_next = false;
    bool host_close_after_stop = false, host_success_pending = false;
    bool close_all_pending = false;
    std::uint64_t host_retry_after = 0, host_recovery_started = 0;
    std::uint64_t host_evidence_after = 0;
    std::uint64_t host_unknown_since = 0;
    std::string host_identity_error;
    std::string host_recovery_reason;
    ServerEndpoint host_previous_native_endpoint;
    bool host_native_attempt_seen = false;
    bool host_waiting_sample = false;
    std::uint64_t task_menu_after = 0;
    int task_menu_retries = 0;
    std::optional<HostTaskAction> host_action;
    std::vector<GroupServer> host_frozen_servers;
    std::vector<const GroupServer*> host_frozen_rows;
    ServerSource host_frozen_source = ServerSource::Group;
    ServerSortColumn host_frozen_sort = ServerSortColumn::Name;
    bool host_frozen_descending = false;
    std::uintptr_t host_match_session = 0;
    std::uint64_t host_match_lobby = 0;
    std::string host_match_message;
    HostProfile host_match_profile;
    MatchProfile match_profile;
    HostProfile create_profile;
    // Defaults are snapshots from accepted user starts, independent of edits
    // remembered in last.json and independent of automatic recovery/retries.
    MatchProfile default_match_profile;
    HostProfile default_host_profile;
    MatchProfile active_match_profile;
    SearchOptions active_match_search;
    MatchSettings match_settings;
    bool match_settings_initialized = false;
    std::vector<std::filesystem::path> match_configs;
    std::vector<std::filesystem::path> host_configs;
    int match_selected = -1;
    int host_selected = -1;
    int map_filter = 0;
    int map_sort = 0;
    std::string map_search;
    std::string match_loaded_name = "临时配置";
    std::string host_loaded_name = "临时配置";
    std::filesystem::path match_delete_path;
    std::string match_save_name;
    std::string chat_text;
    std::string match_message;
    std::uint64_t match_enter_generation = 0;
    bool match_initialized = false;
    bool match_start_pending = false;
    bool match_manual_disconnect = false;
    bool match_lobby_entered = false, match_membership_seen = false;
    std::uint64_t match_disconnect_started = 0;
    std::uint64_t match_connect_started = 0;
    std::uint64_t match_server_refresh = 0;
    ServerEndpoint match_server;
    std::uintptr_t host_session = 0;
    std::uint64_t host_lobby = 0;
    std::uint64_t host_started = 0;
    std::uint64_t host_adopt_next = 0;
    bool host_creating = false;
    bool host_cancel = false;
    bool host_closing = false;
    HostProfile host_profile;
    std::optional<HostProfile> pending_host_profile;
    std::string host_update_status;
    std::uint64_t host_update_completed = 0;
    std::uint64_t host_update_lobby = 0;
    std::uint64_t room_observe_next = 0;
    int last_game_signon = -1;
    bool map_cache_complete = false;
    std::vector<std::string> match_maps;
    std::map<std::string, CampaignInfo> match_campaign_details;
    std::map<std::string, CampaignInfo> official_campaign_details;
};

OverlayState ui;
MatchSession match_session;
EntryCheck channel_entry;
MatchConnectionTracker channel_connection;
HostServerMatch host_server_match;
LobbyContextTracker lobby_context;
bool lobby_is_host() { return lobby_context.context().host(); }
bool lobby_present() { return lobby_context.context().has_lobby(); }
// Actual widget bounds used by the offline host; production keeps no registry.
#ifdef LOBBYSCREENING_UI_FIXTURE
std::map<std::string,ImVec4> channel_widget_bounds;
std::map<std::string,ImGuiWindow*> channel_widget_owners;
#endif
void channel_widget(const char* name) {
#ifdef LOBBYSCREENING_UI_FIXTURE
    const auto p=ImGui::GetItemRectMin(),size=ImGui::GetItemRectSize();channel_widget_bounds[name]={p.x,p.y,size.x,size.y};
    channel_widget_owners[name]=ImGui::GetCurrentWindow();
#else
    (void)name;
#endif
}
std::optional<ServerEndpoint> host_expected_server() {
    const auto target=host_server_match.target();
    if(!host_server_match.active() || host_server_match.local() || !target) return std::nullopt;
    return ServerEndpoint{static_cast<std::uint32_t>(target>>16),static_cast<std::uint16_t>(target)};
}
void stop_all_activities();
void close_all_plugin_windows() {
    stop_all_activities();
    debug_window::close();
    ui.close_all_pending=true;
    visible.store(false); compact_visible.store(false);
    ui.settings_open=false; ui.manual_join_open=false; ui.manual_join_pending=false;
    ui.help.open=false;
    capturing_hotkey.store(false); captured_hotkey.store(0);
}
void request_host_action(HostTaskAction action,const std::string& reason = {},bool retry_current = false);
void complete_host_task(bool success, const std::string& message);
void recover_host_task(const std::string& reason,bool retry_current = false);

MatchConnectionTracker match_connection;
MatchConnectionTracker host_connection;
GameConnectionSnapshot overlay_connection_sample() {
#ifdef LOBBYSCREENING_UI_FIXTURE
    using Sample=const GameConnectionSnapshot* (__cdecl*)();
    auto sample=reinterpret_cast<Sample>(GetProcAddress(GetModuleHandleW(nullptr),"HostingFixtureSample"));
    if(sample) { auto result=*sample(); result.sampled_ms=GetTickCount64(); return result; }
#endif
    return sample_game_connection();
}
bool overlay_disconnect() {
#ifdef LOBBYSCREENING_UI_FIXTURE
    using Disconnect=bool (__cdecl*)();
    auto disconnect=reinterpret_cast<Disconnect>(GetProcAddress(GetModuleHandleW(nullptr),"HostingFixtureDisconnect"));
    if(disconnect) return disconnect();
#endif
    return disconnect_game();
}
NativeLobbyResult overlay_native_command(const NativeLobbyRequest& request) {
#ifdef LOBBYSCREENING_UI_FIXTURE
    using Execute=void (__cdecl*)(const NativeLobbyRequest*,NativeLobbyResult*);
    auto execute=reinterpret_cast<Execute>(GetProcAddress(GetModuleHandleW(nullptr),"HostingFixtureExecute"));
    if(execute) {
        NativeLobbyResult result; execute(&request,&result);
        return result;
    }
#endif
    return execute_native_lobby(request);
}
GameConnectionBridge game_connection_bridge(overlay_connection_sample, overlay_disconnect);
GameConnectionSnapshot game_connection;
MatchObservation match_observation;
NativeLobbyBridge native_lobby_bridge(overlay_native_command);
std::function<void()> pending_native_entry;
ProbeEnvironment probe_environment() {
    const auto now=GetTickCount64();ProbeEnvironment e;
    e.task_running=match_session.active() || ui.match_start_pending || host_server_match.active() || channel_entry.busy() || ui.host_creating || ui.host_closing || native_lobby_bridge.busy() || static_cast<bool>(pending_native_entry);
    e.native_lobby=room().lobby() || ui.host_session || game_connection.native_session;
    e.connected=!game_connection.background && (game_connection.signon>0 || game_connection.identity.channel);
    e.known=game_connection.fresh(now) && game_connection.native_fresh(now);return e;
}
bool defer_native_entry(std::function<void()> action) {
    channel_data().stop();
    if(!channel_data().busy())return false;
    pending_native_entry=std::move(action);ui_message="正在清理服务器数据获取，随后继续操作。";return true;
}

// --- 输入路由、中文输入与 D3D 初始化 ---
unsigned int encode_hotkey(const Hotkey& hotkey) {
    return static_cast<unsigned int>(hotkey.key) | (hotkey.control ? 0x100u : 0) |
           (hotkey.alt ? 0x200u : 0) | (hotkey.shift ? 0x400u : 0);
}

Hotkey decode_hotkey(unsigned int code) {
    return {static_cast<int>(code & 0xffu), (code & 0x100u) != 0, (code & 0x200u) != 0, (code & 0x400u) != 0};
}

unsigned int modifiers(bool asynchronous) {
    const auto down = [asynchronous](int key) {
        return ((asynchronous ? GetAsyncKeyState(key) : GetKeyState(key)) & 0x8000) != 0;
    };
    return (down(VK_CONTROL) ? 0x100u : 0) | (down(VK_MENU) ? 0x200u : 0) | (down(VK_SHIFT) ? 0x400u : 0);
}

bool modifier_key(WPARAM key) {
    return key == VK_SHIFT || key == VK_LSHIFT || key == VK_RSHIFT || key == VK_CONTROL || key == VK_LCONTROL ||
           key == VK_RCONTROL || key == VK_MENU || key == VK_LMENU || key == VK_RMENU || key == VK_LWIN || key == VK_RWIN;
}

void queue_console_action(ConsoleAction action) {
    std::lock_guard<std::mutex> lock(console_mutex);
    if (console_actions.size() < 64) console_actions.push_back(action);
}

std::string utf8_from_wide(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::vector<char> buffer(static_cast<std::size_t>(size));
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, buffer.data(), size, nullptr, nullptr);
    return buffer.data();
}

std::string readable(const std::string& value) {
    if (value.empty()) return "---";
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0) > 0) return value;
    return "[非 UTF-8 数据，原始字节已保存在记录中]";
}

bool input_message(UINT message) {
    return (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) ||
           (message >= WM_KEYFIRST && message <= WM_KEYLAST) || message == WM_MOUSELEAVE ||
           message == WM_SETFOCUS || message == WM_KILLFOCUS;
}
bool point_in_overlay(POINT point) {
    if(overlay_modal.load()) return true;
    std::lock_guard<std::mutex> lock(regions_mutex);
    return std::any_of(overlay_regions.begin(),overlay_regions.end(),[&](const RECT& area) { return PtInRect(&area,point)!=FALSE; });
}
bool overlay_visible() { return visible.load() || compact_visible.load() || debug_window::visible(); }
bool text_window_visible() { return visible.load() || debug_window::visible(); }

void queue_input(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    std::lock_guard<std::mutex> lock(input_mutex);
    if (inputs.size() < 4096) inputs.push_back({window, message, wparam, lparam});
}

void update_ime_request(bool active) {
    if (wants_text_input.exchange(active) == active) return;
    const UINT message = ime_message.load();
    if (message) PostMessageW(game_window, message, 0, 0);
}

bool detect_hotkey(WPARAM key, LPARAM flags, unsigned int current_modifiers) {
    const unsigned int code = hotkey_code.load();
    if (key != (code & 0xffu)) return false;
    if (flags & (1u << 31)) { hotkey_down_seen.store(false); return false; }
    if (!(flags & (1u << 30)) && !capturing_hotkey.load() && current_modifiers == (code & 0x700u)) {
        if (!hotkey_down_seen.exchange(true)) pending_hotkey.store(true);
        return true;
    }
    return false;
}

LRESULT CALLBACK keyboard_message_proc(int code, WPARAM action, LPARAM data) {
    if (code == HC_ACTION) {
        if (GetForegroundWindow() != game_window) {
            raw_modifiers.store(0);
            hotkey_down_seen.store(false);
        } else if (action == WM_KEYDOWN || action == WM_SYSKEYDOWN || action == WM_KEYUP || action == WM_SYSKEYUP) {
            const auto* event = reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
            const auto key = event->vkCode;
            const bool released = action == WM_KEYUP || action == WM_SYSKEYUP;
            unsigned int bit = 0;
            if (key == VK_SHIFT || key == VK_LSHIFT || key == VK_RSHIFT) bit = 0x400;
            else if (key == VK_CONTROL || key == VK_LCONTROL || key == VK_RCONTROL) bit = 0x100;
            else if (key == VK_MENU || key == VK_LMENU || key == VK_RMENU) bit = 0x200;
            if (bit) { if (released) raw_modifiers &= ~bit; else raw_modifiers |= bit; }
            if (!released && visible.load() && capturing_hotkey.load()) {
                if (key == VK_ESCAPE) { captured_hotkey.store(0x20000u); capturing_hotkey.store(false); }
                else if (!modifier_key(key)) {
                    const unsigned int captured = key | raw_modifiers.load();
                    if (key <= 254 && valid_hotkey(decode_hotkey(captured))) {
                        captured_release_key.store(key);
                        captured_hotkey.store(captured);
                        capturing_hotkey.store(false);
                    } else captured_hotkey.store(0x10000u);
                }
            } else detect_hotkey(key, released ? static_cast<LPARAM>(1u << 31) : 0, raw_modifiers.load());
        }
    }
    return CallNextHookEx(keyboard_message_hook, code, action, data);
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if(!overlay_visible()) overlay_mouse_buttons=game_mouse_buttons=0;
    if (message == WM_KILLFOCUS) { raw_modifiers = 0; hotkey_down_seen.store(false); overlay_mouse_buttons=game_mouse_buttons=0; }
    else if (message == WM_SETFOCUS) raw_modifiers = modifiers(true);
    if (game_connection_bridge.handle(message, wparam, lparam)) return 0;
    if (native_lobby_bridge.handle(message)) return 0;
    const UINT ui_message_id = activation_message.load();
    if (ui_message_id && message == ui_message_id) {
        const auto generation = static_cast<unsigned int>(wparam);
        if (overlay_visible() && generation == activation_generation.load()) {
            const bool activated = activate_game_ui();
            if (overlay_visible() && generation == activation_generation.load()) activation_result.store(activated ? 1 : -1);
        }
        return 0;
    }
    const UINT ime_message_id = ime_message.load();
    if (ime_message_id && message == ime_message_id) {
        ime_session.update(window, text_window_visible() && wants_text_input.load());
        return 0;
    }
    const UINT registration_id = registration_message.load();
    if (registration_id && message == registration_id) {
        command_registration.store(register_lobby_command(queue_console_action));
        if (!keyboard_message_hook && GetModuleHandleW(L"engine.dll")) {
            HMODULE self = nullptr;
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                  reinterpret_cast<LPCWSTR>(&keyboard_message_proc), &self))
                keyboard_message_hook = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_message_proc, self, 0);
        }
        registration_pending.store(false);
        return 0;
    }
    if(message==WM_QUERYENDSESSION || message==WM_CLOSE || message==WM_DESTROY) {
        std::string error;
        server_groups().checkpoint();
        flush_storage(error);
    }
    if (message == WM_DESTROY) ime_session.update(window, false);
    if ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && !(lparam & (1L << 30))) {
        if (!keyboard_message_hook && visible.load() && capturing_hotkey.load()) {
            if (wparam == VK_ESCAPE) { captured_hotkey.store(0x20000u); capturing_hotkey.store(false); }
            else if (!modifier_key(wparam)) {
                const unsigned int code = static_cast<unsigned int>(wparam) | modifiers(false);
                if (wparam <= 254 && valid_hotkey(decode_hotkey(code))) {
                    captured_release_key.store(static_cast<int>(wparam));
                    captured_hotkey.store(code);
                    capturing_hotkey.store(false);
                }
                else captured_hotkey.store(0x10000u);
            }
            return 0;
        }
        if (!keyboard_message_hook && detect_hotkey(wparam, lparam, modifiers(false))) return 0;
    }
    if (!keyboard_message_hook && (message == WM_KEYUP || message == WM_SYSKEYUP)) detect_hotkey(wparam, lparam | (1u << 31), modifiers(false));
    if (overlay_visible() && message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) {
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL) ScreenToClient(window, &point);
        const bool inside=text_window_visible()?point_in_overlay(point):
            point.x>=compact_left.load() && point.x<compact_right.load() && point.y>=compact_top.load() && point.y<compact_bottom.load();
        overlay_mouse_focus.store(inside);
        unsigned button=0; bool down=false,up=false;
        switch(message) {
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: button=1; down=true; break;
        case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: button=2; down=true; break;
        case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: button=4; down=true; break;
        case WM_LBUTTONUP: button=1; up=true; break;
        case WM_RBUTTONUP: button=2; up=true; break;
        case WM_MBUTTONUP: button=4; up=true; break;
        default: break;
        }
        if(down) {
            if(inside) overlay_mouse_buttons|=button; else game_mouse_buttons|=button;
            overlay_keyboard_focus.store(inside);
        }
        const bool captured=overlay_mouse_buttons!=0;
        const bool game_captured=game_mouse_buttons!=0;
        if(up) { overlay_mouse_buttons&=~button; game_mouse_buttons&=~button; }
        queue_input(window, message, wparam, lparam);
        if (!game_captured && (inside || captured)) return 0;
        return CallWindowProcW(original_window_proc,window,message,wparam,lparam);
    }
    if (text_window_visible() && message == WM_INPUT && (overlay_mouse_focus.load() || wants_text_input.load())) return DefWindowProcW(window, message, wparam, lparam);
    if (text_window_visible() && wants_text_input.load() && message == WM_UNICHAR) {
        if (wparam == UNICODE_NOCHAR) return TRUE;
        queue_input(window, message, wparam, lparam);
        return 0;
    }
    if (text_window_visible() && wants_text_input.load() && message == WM_IME_CHAR) {
        queue_input(window, message, wparam, lparam);
        return 0;
    }
    if (text_window_visible() && wants_text_input.load()) {
        if (message == WM_IME_COMPOSITION) {
            if (lparam & GCS_RESULTSTR) {
                HIMC context = ImmGetContext(window);
                std::wstring result;
                const bool captured = read_ime_result(context, result);
                if (context) ImmReleaseContext(window, context);
                if (captured) {
                    std::lock_guard<std::mutex> lock(input_mutex);
                    for (wchar_t character : result) {
                        if (inputs.size() >= 4096) break;
                        inputs.push_back({window, WM_IME_CHAR, static_cast<WPARAM>(character), 0});
                    }
                    lparam &= ~GCS_RESULTSTR;
                    if (!lparam) return 0;
                }
            }
            return DefWindowProcW(window, message, wparam, lparam);
        }
        if (message == WM_IME_STARTCOMPOSITION || message == WM_IME_ENDCOMPOSITION ||
            message == WM_IME_NOTIFY || message == WM_IME_SETCONTEXT || message == WM_IME_REQUEST)
            return DefWindowProcW(window, message, wparam, lparam);
    }
    if (text_window_visible() && message == WM_INPUTLANGCHANGE) {
        queue_input(window, message, wparam, lparam);
        if (wants_text_input.load() && ime_message_id) PostMessageW(window, ime_message_id, 0, 0);
    }
    if (text_window_visible() && input_message(message)) {
        queue_input(window, message, wparam, lparam);
        if (message == WM_SETFOCUS && wants_text_input.load() && ime_message_id) PostMessageW(window, ime_message_id, 0, 0);
        if ((message == WM_KEYUP || message == WM_SYSKEYUP) && modifier_key(wparam)) {
            return CallWindowProcW(original_window_proc, window, message, wparam, lparam);
        }
        if (message != WM_SETFOCUS && message != WM_KILLFOCUS &&
            (wants_text_input.load() || capturing_hotkey.load() || (overlay_keyboard_focus.load() && wants_keyboard.load()))) return 0;
    }
    return CallWindowProcW(original_window_proc, window, message, wparam, lparam);
}

bool initialize(IDirect3DDevice9* device) {
    if (imgui_initialized) return device == initialized_device;
    if (initialization_failed) return false;
    D3DDEVICE_CREATION_PARAMETERS parameters{};
    if (FAILED(device->GetCreationParameters(&parameters)) || !parameters.hFocusWindow) {
        diagnostic("Cannot find D3D9 focus window");
        initialization_failed = true;
        return false;
    }
    game_window = parameters.hFocusWindow;
    std::string storage_error;
    if (!prepare_storage(storage_error)) ui_message = storage_error;
    const auto settings_directory = local_directory();
    if (!settings_directory.empty()) {
        const auto settings_path = std::filesystem::path(settings_directory) / L"settings.json";
        load_app_settings(settings_path, app_settings);
    }
    set_time_zone(app_settings.timezone_offset_minutes);
    ui.page_size_input=app_settings.list_page_size;
    ui.debug_log_lines_input=app_settings.debug_log_lines;
    ui.rate_limit_threshold_input=app_settings.server_rate_limit_threshold;
    channel_data().set_rate_limit_threshold(app_settings.server_rate_limit_threshold);
    ui.server_fetch_attempts_input=app_settings.server_fetch_attempts;
    channel_data().set_attempt_limit(app_settings.server_fetch_attempts);
    debug_log().configure(app_settings.show_debug,app_settings.debug_log_lines);
    hotkey_code.store(encode_hotkey(app_settings.hotkey));
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ui_locale::Chinese();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.MouseDrawCursor = true;
    wchar_t windows_dir[MAX_PATH]{};
    if (GetWindowsDirectoryW(windows_dir, MAX_PATH)) {
        auto font = std::filesystem::path(windows_dir) / L"Fonts" / L"msyh.ttc";
        const std::string font_path = utf8_from_wide(font.wstring());
        if (!font_path.empty()) io.Fonts->AddFontFromFileTTF(font_path.c_str(), 17.0f, nullptr, io.Fonts->GetGlyphRangesChineseFull());
    }
    if (io.Fonts->Fonts.empty()) io.Fonts->AddFontDefault();
    ImGui::StyleColorsDark();
    theme_settings::initialize(std::filesystem::path(plugin_directory())/L"LobbyScreening");
    channel_data().set_profile_reader(&read_lab_join_profile);
    ui_theme::apply(theme_settings::current());
    auto& style=ImGui::GetStyle();
    style.FramePadding=ImVec2(4,3);
    style.FrameRounding=5;
    style.GrabRounding=5;
    style.ChildRounding=5;
    style.PopupRounding=6;
    style.TabRounding=5;
    style.ItemSpacing=ImVec2(8,4);
    style.CellPadding=ImVec2(4,2);
    base_style = ImGui::GetStyle();
    if (!ImGui_ImplWin32_Init(game_window)) {
        diagnostic("ImGui Win32 initialization failed");
        ImGui::DestroyContext();
        initialization_failed = true;
        return false;
    }
    if (!ImGui_ImplDX9_Init(device)) {
        diagnostic("ImGui D3D9 initialization failed");
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        initialization_failed = true;
        return false;
    }
    original_window_proc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(game_window, GWLP_WNDPROC));
    if (!original_window_proc) {
        diagnostic("Could not resolve the game window procedure");
        ImGui_ImplDX9_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        initialization_failed = true;
        return false;
    }
    SetLastError(0);
    LONG_PTR previous = SetWindowLongPtrW(game_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(window_proc));
    if (!previous && GetLastError()) {
        diagnostic("Could not attach input handler");
        ImGui_ImplDX9_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        initialization_failed = true;
        return false;
    }
    original_window_proc = reinterpret_cast<WNDPROC>(previous);
    activation_message.store(RegisterWindowMessageW(L"LobbyScreening.ActivateGameUI"));
    ime_message.store(RegisterWindowMessageW(L"LobbyScreening.UpdateIME"));
    registration_message.store(RegisterWindowMessageW(L"LobbyScreening.RegisterCommand"));
    game_connection_bridge.attach(game_window);
    native_lobby_bridge.attach(game_window);
    raw_modifiers = modifiers(false);
    initialized_device = device;
    imgui_initialized = true;
    diagnostic("Overlay initialized");
    return true;
}

// --- 大厅详情、导出与频道配置 ---
void export_snapshot(const Controller& state, const SearchOptions* display, bool hide_invalid, const std::string& text) {
    const auto directory = data_directory();
    if (directory.empty()) { ui_message = "无法找到记录目录。"; return; }
    std::error_code directory_error;
    std::filesystem::create_directories(directory, directory_error);
    if (directory_error) { ui_message = "无法创建记录目录。"; return; }
    const auto stamp = local_time_filename();
    const auto name = L"snapshot-" + std::wstring(stamp.begin(),stamp.end()) + L"-" + std::to_wstring(GetTickCount64()) + L".jsonl";
    const std::wstring path = (std::filesystem::path(directory) / name).wstring();
    Batch batch;
    batch.status = display ? "snapshot_visible" : "snapshot_all";
    batch.timestamp = now_timestamp();
    batch.query.options = state.options();
    batch.query.mode = state.options().mode;
    batch.query.state = state.options().state;
    batch.query.difficulty = state.options().difficulty;
    if (display) {
        batch.has_display_filter = true;
        batch.display_options = *display;
        batch.hide_invalid_counts = hide_invalid;
        batch.display_text = text;
    }
    for (const auto& entry : state.catalog().records()) {
        if (!display || matches_display(entry.second.lobby, *display, hide_invalid, text)) batch.lobbies.push_back(entry.second.lobby);
    }
    batch.returned = static_cast<unsigned int>(batch.lobbies.size());
    std::string error;
    ui_message = append_batch(path, batch, error) ? "列表已导出到 log 文件夹。" : "导出失败：" + error;
}

bool row_clicked(const ImVec2& start, float height, bool selected) {
    return ui_list::Row(start,height,selected,false)==ui_list::RowAction::Select;
}

void draw_lobby_fields(const char* id,const FilterFields& fields) {
    if(!ImGui::BeginTable(id,2,ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg))return;
    ImGui::TableSetupColumn("字段",ImGuiTableColumnFlags_WidthStretch,1);
    ImGui::TableSetupColumn("值",ImGuiTableColumnFlags_WidthStretch,1.3f);
    ImGui::TableHeadersRow();
    for(const auto& field:fields) {
        ImGui::PushID(field.first.c_str());ImGui::TableNextRow();ImGui::TableNextColumn();
        ui_text::TextWrapped("%s",readable(field.first).c_str());ImGui::TableNextColumn();
        ui_text::TextWrapped("%s",readable(field.second).c_str());ImGui::PopID();
    }
    ImGui::EndTable();
}
void draw_lobby(const LobbyRecord& record,const ChannelServerData* server=nullptr) {
    const Lobby& lobby = record.lobby;
    const auto type = campaign_type(lobby);
    ui_text::TextDisabled("大厅 ID"); ImGui::SameLine(); ui_text::TextColored(ui_theme::color("Info"),"%llu",static_cast<unsigned long long>(lobby.id));
    if(server && !server->refresh_error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text,ui_theme::color("Error"));
        ui_text::TextWrapped("%s：%s",server->received?"刷新失败，保留上次数据":"服务器数据获取失败",server->refresh_error.c_str());
        ImGui::PopStyleColor();
        channel_widget("server_refresh_error");
    }
    if(ImGui::BeginTable("lobby_summary",ImGui::GetContentRegionAvail().x>330*current_scale?2:1,ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings)) {
        const auto fact=[](const char* label,const std::string& value) { ImGui::TableNextColumn(); ImGui::PushID(label); ImGui::TextDisabled("%s",label); ui_text::TextWrapped("%s",value.c_str()); ImGui::PopID(); };
        if(server && server->received) {
            fact("IP:端口",server->endpoint.valid()?ip_text(server->endpoint.ip)+":"+std::to_string(server->endpoint.port):"---");
            channel_widget("server_address");
            fact("实际人数 / 上限",(server->players?std::to_string(*server->players):"---")+" / "+(server->slots?std::to_string(*server->slots):"---"));
            channel_widget("server_players");
            if(ImGui::IsItemHovered())ImGui::SetTooltip("ReplyJoinData 返回的会话人数与容量，记录于获取时；不是列表声明人数。");
        }
        fact(server && server->received?"声明人数 / 上限":"人数 / 上限",(lobby.members>=0?std::to_string(lobby.members):"---")+" / "+(lobby.limit>0?std::to_string(lobby.limit):"---"));
        fact("更新时间",dynamic_time(record.last_seen));
        fact("战役类型",type==CampaignType::Official?"官方":type==CampaignType::Addon?"附加":"---");
        fact("重复搜索",std::to_string(record.observations?record.observations-1:0));
        if(type==CampaignType::Addon) fact("本机地图",lobby.install_state==InstallState::Installed?"存在":lobby.install_state==InstallState::NotInstalled?"未找到":"---");
        ImGui::EndTable();
    }
    if (lobby.metadata_errors) ui_text::Text("读取失败的字段: %d", lobby.metadata_errors);
    if(server && server->received) {
        ImGui::SeparatorText("服务器成员");channel_widget("server_members");
        if(!server->timestamp.empty())ui_text::TextDisabled("获取于 %s",dynamic_time(server->timestamp).c_str());
        if(server->members.empty())ui_text::TextDisabled("返回数据未提供成员明细。");
        else if(ImGui::BeginTable("channel_server_members",2,ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("名字",ImGuiTableColumnFlags_WidthStretch,1);
            ImGui::TableSetupColumn("Steam ID",ImGuiTableColumnFlags_WidthStretch,1.3f);ImGui::TableHeadersRow();
            for(const auto& member:server->members) {
                ImGui::TableNextRow();ImGui::TableNextColumn();
                ui_text::TextWrapped("%s",member.name.empty()?"---":readable(member.name).c_str());ImGui::TableNextColumn();
                ui_text::TextWrapped("%s",member.steam_id?std::to_string(member.steam_id).c_str():"---");
            }
            ImGui::EndTable();
        }
    }
    ImGui::SeparatorText("全部 Steam 元数据");
    if (ImGui::BeginTable("metadata", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("字段", ImGuiTableColumnFlags_WidthFixed, 220.0f);
        ImGui::TableSetupColumn("值");
        ImGui::TableHeadersRow();
        for (const auto& item : lobby.metadata) {
            ImGui::PushID(item.first.c_str());
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ui_text::TextUnformatted(readable(item.first).c_str());
            ImGui::TableSetColumnIndex(1);
            ui_text::TextWrapped("%s", readable(item.second).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if(server && server->received) {
        ImGui::SeparatorText("服务器数据");channel_widget("server_fields");
        draw_lobby_fields("channel_server_fields",server->fields);
    }
}

std::filesystem::path window_config_path() {
    const auto directory = local_directory();
    return directory.empty() ? std::filesystem::path{} : std::filesystem::path(directory) / L"window.json";
}

void refresh_config_list() {
    const auto selected = ui.selected_config >= 0 && static_cast<std::size_t>(ui.selected_config) < ui.configs.size()
        ? ui.configs[ui.selected_config] : std::filesystem::path{};
    ui.configs.clear();
    ui.selected_config = -1;
    const auto directory = config_directory();
    if (directory.empty()) return;
    std::string default_error;
    if (!ensure_default_config(directory, default_error)) { ui_message = default_error; return; }
    std::error_code error;
    std::filesystem::directory_iterator iterator(directory, error), end;
    if (error) { ui_message = "无法读取配置目录。"; return; }
    for (; iterator != end; iterator.increment(error)) {
        if (error) { ui_message = "配置列表读取不完整。"; break; }
        if (iterator->is_regular_file(error) && iterator->path().extension() == L".json" &&
            _wcsicmp(iterator->path().filename().c_str(), L"last.json") != 0) ui.configs.push_back(iterator->path());
        if (error) { error.clear(); }
    }
    std::sort(ui.configs.begin(), ui.configs.end());
    const auto found = std::find(ui.configs.begin(), ui.configs.end(), selected);
    if (found != ui.configs.end()) ui.selected_config = static_cast<int>(found - ui.configs.begin());
}

void select_config(const std::filesystem::path& path) {
    const auto found = std::find(ui.configs.begin(), ui.configs.end(), path);
    ui.selected_config = found == ui.configs.end() ? -1 : static_cast<int>(found - ui.configs.begin());
}

std::string profile_source() {
    if (ui.builtin_profile) return "@builtin";
    return ui.profile_path.empty() ? std::string{} : utf8_from_wide(ui.profile_path.filename().wstring());
}

bool remember_profile(std::string& error, const std::string& source) {
    const auto directory = config_directory();
    if (directory.empty()) { error = "无法找到插件配置目录。"; return false; }
    return save_filter_config(std::filesystem::path(directory) / L"last.json", ui.config, error, source, true,SaveMode::Deferred);
}

void sync_profile_changes() {
    if (same_filter_config(ui.config, ui.loaded_config)) return;
    const bool switching = ui.loaded_name != "临时配置" || ui.builtin_profile || !ui.profile_path.empty();
    ui.builtin_profile = false;
    ui.profile_path.clear();
    ui.loaded_name = "临时配置";
    ui.loaded_config = ui.config;
    ui.selected_config = -1;
    std::string error;
    if (!remember_profile(error, {})) ui_message = "临时配置保存失败：" + error;
    else if (switching) ui_message.clear();
}

void initialize_config() {
    if (ui.initialized) return;
    ui.initialized = true;
    const auto directory = config_directory();
    if (directory.empty()) { ui_message = "无法找到插件配置目录。"; return; }
    const auto folder = std::filesystem::path(directory);
    std::error_code error;
    std::string message;
    if (!prepare_storage(message)) { ui_message = message; return; }
    const auto defaults = folder / L"default.json";
    const auto last = folder / L"last.json";
    std::filesystem::path loaded_path;
    std::string source;
    if (std::filesystem::exists(last, error) && !error) {
        if (load_filter_config(last, ui.config, message, &source, true)) {
            ui.loaded_name = "临时配置";
            ui.builtin_profile = false;
        }
        else ui_message = "上次配置读取失败，已使用内置默认值：" + message;
    } else if (std::filesystem::exists(defaults, error) && !error) {
        if (load_filter_config(defaults, ui.config, message)) { ui.loaded_name = "default"; ui.builtin_profile = false; loaded_path = defaults; }
        else ui_message = "默认配置读取失败，已使用内置默认值：" + message;
    }
    ui.loaded_config = ui.config;
    refresh_config_list();
    if (source == "@builtin" && same_filter_config(ui.config, FilterConfig{})) {
        ui.builtin_profile = true;
        ui.loaded_name = "内置默认";
    } else if (!source.empty()) {
        for (const auto& path : ui.configs) {
            if (utf8_from_wide(path.filename().wstring()) != source) continue;
            FilterConfig saved;
            std::string load_error;
            if (load_filter_config(path, saved, load_error) && same_filter_config(saved, ui.config)) {
                ui.loaded_name = utf8_from_wide(path.stem().wstring());
                loaded_path = path;
            }
            break;
        }
    }
    ui.profile_path = loaded_path;
    if (!loaded_path.empty()) select_config(loaded_path);
    const auto geometry_path = window_config_path();
    if (!geometry_path.empty() && load_window_geometry(geometry_path, ui.geometry)) ui.maximized = ui.geometry.maximized;
}

// One cancellation path for X, hotkeys, console close and explicit shutdown.
// It never disconnects the player's game or discards the displayed catalogs.
void stop_all_activities() {
    shutdown_restore_pending=shutdown_restore_pending || shutdown_restore_inflight || ui.restore_server_pending || host_server_match.active();
    shutdown_restore_inflight=false;
    controller().cancel(); matching_controller().cancel(); channel_data().stop();
    server_groups().stop_search(); server_groups().stop_refresh();
    pending_native_entry={};
    if(match_session.active())match_session.stop();
    if(host_server_match.active())host_server_match.stop();
    channel_entry.stop();
    native_lobby_bridge.cancel();
    native_lobby_bridge.set_task_generation(host_server_match.generation());
    native_lobby_bridge.set_entry_generation(++ui.channel_generation);
    game_connection_bridge.suspend();
    match_connection.reset(); host_connection.reset(); channel_connection.reset();
    match_observation={}; ui.match_start_pending=false; ui.requested_match_lobby=0;
    ui.match_manual_disconnect=false; ui.channel_pending_probe=false;
    ui.channel_entry_cleanup=false; ui.channel_entry_launched=false;
    ui.host_creating=ui.host_closing=ui.host_cancel=false;
    ui.host_action.reset(); ui.host_match_next=false; ui.host_close_after_stop=false;
    ui.pending_host_profile.reset(); ui.force_group_server=false;
    ui.restore_server_pending=false; ui.host_success_pending=false;
    ui.task_menu_retries=0; ui.manual_join_pending=false;
    ui.channel_fetch_seen=ui.config.fetch_server_data;
    activities_suspended=true;
}
bool activities_allowed() {
    return visible.load() || compact_visible.load() || app_settings.background_running;
}
enum class HideReason { User, Compact };
void set_overlay_visible(bool show,HideReason reason=HideReason::User) {
    if (show && visible.load()) return;
    if(!show && !visible.load() && !compact_visible.load()) {
        if(!app_settings.background_running && reason==HideReason::User && !activities_suspended) stop_all_activities();
        return;
    }
    const unsigned int generation = ++activation_generation;
    activation_result.store(0);
    if (show) {
        overlay_keyboard_focus.store(true);
        ui.apply_geometry = true;
        compact_visible.store(false);
        visible.store(true);
        activities_suspended=false;
        const UINT message = activation_message.load();
        if (!message || !PostMessageW(game_window, message, generation, 0)) activation_result.store(-1);
    } else {
        visible.store(false);
        compact_visible.store(reason==HideReason::Compact &&
            (match_session.active() || host_server_match.active() || channel_entry.busy()));
        ui.settings_open = false;
        ui.manual_join_open = false;
        ui.manual_join_pending = false;
        ui.help.open=false;
        if(ImGui::GetCurrentContext()) ImGui::ClosePopupsOverWindow(nullptr,false);
        capturing_hotkey.store(false);
        captured_hotkey.store(0);
        captured_release_key.store(0);
        update_ime_request(false);
        if(reason==HideReason::User && !app_settings.background_running) stop_all_activities();
        ui.geometry.maximized = ui.maximized;
        const auto path = window_config_path();
        if (!path.empty() && ui.initialized) save_window_geometry(path, ui.geometry,SaveMode::Deferred);
        std::lock_guard<std::mutex> lock(input_mutex);
        inputs.clear();
    }
}

int find_index(const std::string& value, const char* const* options, int count) {
    for (int index = 0; index < count; ++index) if (value == options[index]) return index;
    return 0;
}

void combo_string(const char* label, std::string& value, const char* const* values, int count, const char* labels, float width) {
    int index = find_index(value, values, count);
    ImGui::SetNextItemWidth(width);
    if (ImGui::Combo(label, &index, labels)) value = values[index];
}
void field_label(const char* text) { ui_text::FieldLabel(text); }
void field_combo(const char* label,std::string& value,const char* const* values,int count,const char* labels) {
    ImGui::PushID(label); field_label(label); combo_string("##value",value,values,count,labels,-1); ImGui::PopID();
}
float primary_button_height() { return ImGui::GetFontSize()+12*current_scale; }
bool primary_button(const char* label,float width=0) {
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(12*current_scale,6*current_scale));
    const bool pressed=ImGui::Button(label,ImVec2(width,0));
    ImGui::PopStyleVar();
    return pressed;
}
float task_button_width(const char* label) { return ImGui::CalcTextSize(label).x+24*current_scale; }
float task_actions_height(const std::vector<const char*>& labels,float width) {
    float used=0; int rows=0; const auto& style=ImGui::GetStyle();
    for(const auto* label:labels) {
        const float next=(std::min)(task_button_width(label),(std::max)(1.f,width));
        if(!rows) ++rows;
        if(used && used+style.ItemSpacing.x+next>width) { ++rows; used=0; }
        used+=next+(used?style.ItemSpacing.x:0);
    }
    return rows*primary_button_height()+(std::max)(0,rows-1)*style.ItemSpacing.y;
}
bool task_button(const char* label,bool& first) {
    const float width=task_button_width(label);
    if(!first) { ImGui::SameLine(); if(ImGui::GetContentRegionAvail().x<width) ImGui::NewLine(); }
    first=false;
    const bool pressed=primary_button(label,(std::min)(width,(std::max)(1.f,ImGui::GetContentRegionAvail().x)));
#ifdef LOBBYSCREENING_UI_FIXTURE
    const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();
    const auto& clip=ImGui::GetCurrentWindow()->ClipRect;
    fixture_footer_clipped|=a.x<clip.Min.x-2 || a.y<clip.Min.y-2 || b.x>clip.Max.x+2 || b.y>clip.Max.y+2;
#endif
    return pressed;
}
bool animated_button(const char* label,float width=0) {
    const bool pressed=primary_button(label,width);
    if(!(ImGui::GetCurrentContext()->CurrentItemFlags&ImGuiItemFlags_Disabled)) {
        const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();
        const float pulse=static_cast<float>((std::sin(ImGui::GetTime()*2.2)+1)*.5);
        auto color=ui_theme::color("ActionBorder"); color.w*=.25f+.75f*pulse;
        auto* draw=ImGui::GetWindowDrawList();
        const int first=draw->VtxBuffer.Size;
        draw->AddRect(a,b,ImGui::GetColorU32(color),ImGui::GetStyle().FrameRounding,0,(1.2f+.5f*pulse)*current_scale);
        auto other=ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered); other.w=color.w;
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(draw,first,draw->VtxBuffer.Size,a,ImVec2(b.x,a.y),ImGui::GetColorU32(color),ImGui::GetColorU32(other));
    }
    return pressed;
}

void filter_rows(SearchOptions& search, float scale, float field_width = 0) {
    static const int comparisons[] = {-2, -1, 0, 1, 2, 3};
    if (ImGui::Button("+ 字符串条件") && search.string_filters.size() < 32) search.string_filters.push_back({});
    channel_widget("add_string");
    ImGui::SameLine();
    if (ImGui::Button("+ 数字条件") && search.numerical_filters.size() < 32) search.numerical_filters.push_back({});
    const auto draw_rows=[&](auto& filters,const char* id,const char* title) {
        if(filters.empty()) return;
        ImGui::PushID(id);
        ImGui::TextDisabled("%s",title);
        if(ImGui::BeginTable("conditions",5,ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings)) {
            ImGui::TableSetupColumn("使用",ImGuiTableColumnFlags_WidthFixed,ImGui::GetFrameHeight());
            ImGui::TableSetupColumn("字段",ImGuiTableColumnFlags_WidthStretch,2);
            ImGui::TableSetupColumn("比较",ImGuiTableColumnFlags_WidthFixed,65*scale);
            ImGui::TableSetupColumn("值",ImGuiTableColumnFlags_WidthStretch,2);
            ImGui::TableSetupColumn("操作",ImGuiTableColumnFlags_WidthFixed,ImGui::CalcTextSize("删除").x+ImGui::GetStyle().FramePadding.x*2);
            for(std::size_t index=0;index<filters.size();) {
                auto& filter=filters[index]; ImGui::PushID(static_cast<int>(index)); ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0); ImGui::Checkbox("##enabled",&filter.enabled);
                ImGui::BeginDisabled(!filter.enabled);
                ImGui::TableSetColumnIndex(1); ImGui::SetNextItemWidth(-1); ui_text::InputTextWithHint("##key","Steam 字段",&filter.key);
                int comparison=2; for(int i=0;i<6;++i) if(comparisons[i]==filter.comparison) comparison=i;
                ImGui::TableSetColumnIndex(2); ImGui::SetNextItemWidth(-1);
                if(ImGui::Combo("##op",&comparison,"<=\0<\0=\0>\0>=\0!=\0")) filter.comparison=comparisons[comparison];
                ImGui::TableSetColumnIndex(3); ImGui::SetNextItemWidth(-1);
                if constexpr(std::is_same_v<std::decay_t<decltype(filter.value)>,std::string>) ui_text::InputTextWithHint("##value","完整值",&filter.value);
                else ui_text::InputInt("##value",&filter.value,0,0);
                ImGui::EndDisabled(); ImGui::TableSetColumnIndex(4);
                const bool remove=ImGui::Button("删除"); ImGui::PopID();
                if(remove) filters.erase(filters.begin()+index); else ++index;
            }
            ImGui::EndTable();
        }
        ImGui::PopID();
    };
    draw_rows(search.string_filters,"string_conditions","字符串比较");
    draw_rows(search.numerical_filters,"number_conditions","数字比较");
    (void)field_width;
}

void draw_near_filter(SearchOptions& search, float scale) {
    if(ImGui::BeginTable("near_fields",3,ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableSetupColumn("使用",ImGuiTableColumnFlags_WidthFixed,ImGui::CalcTextSize("接近值排序").x+ImGui::GetFrameHeight()+ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::TableSetupColumn("字段",ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("目标",ImGuiTableColumnFlags_WidthFixed,85*scale);
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::Checkbox("接近值排序", &search.use_near);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("按数字字段与目标值的接近程度排序，只改变 Steam 返回顺序，不排除大厅。\n例如 Members:numPlayers 目标为 2，会优先返回接近 2 人的大厅。\n开始搜索后使用 Steam 顺序；点击列表表头可切换为手动排序。");
        ImGui::BeginDisabled(!search.use_near);
        ImGui::TableSetColumnIndex(1); ImGui::SetNextItemWidth(-1); ui_text::InputTextWithHint("##near_key", "数字字段", &search.near_key);
        ImGui::TableSetColumnIndex(2); ImGui::SetNextItemWidth(-1); ui_text::InputInt("##near_value", &search.near_value, 0, 0);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("目标值：按与此数值的距离排序");
        ImGui::EndDisabled();
        ImGui::EndTable();
    }
}

void same_line_if_fits(const char* label,bool primary=false) {
    ImGui::SameLine();
    const float width = primary?task_button_width(label):ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2;
    if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
}
void same_line_checkbox(const char* label) {
    ImGui::SameLine();
    if(ImGui::GetContentRegionAvail().x<ImGui::CalcTextSize(label).x+ImGui::GetFrameHeight()+ImGui::GetStyle().ItemInnerSpacing.x)ImGui::NewLine();
}

// Config switches discard every derived view, while the transport retains its
// pending call only long enough to clean up a late Steam admission result.
void clear_channel_view() {
    channel_data().clear();ui.channel_fetch_seen=false;
    controller().reset_for_config();selected_id=0;
    ui.channel_candidates.clear();ui.channel_verdicts.clear();ui.lobby_rows.clear();
    ui.lobby_unknown_rows=0;ui.lobby_rows_initialized=false;ui.channel_page.reset();
}

void load_screening_profile(int index) {
    if(index<0 || static_cast<std::size_t>(index)>=ui.configs.size() || GetTickCount64()<ui.profile_load_after[0]) return;
    ui.profile_load_after[0]=GetTickCount64()+1000;
    std::string error; FilterConfig loaded; const auto path=ui.configs[index];
    if(load_filter_config(path,loaded,error)) {
        clear_channel_view();ui.config=std::move(loaded);ui.loaded_config=ui.config;
        ui.loaded_name=utf8_from_wide(path.stem().wstring()); ui.profile_path=path; ui.builtin_profile=false; ui.search_name.clear();
        ui.selected_config=index; ui_message="旧搜索已停止并清空，请重新搜索。";
        if(!remember_profile(error,profile_source())) ui_message+=" 上次配置保存失败："+error;
    } else ui_message="加载失败："+error;
}

void draw_config_panel() {
    ImGui::SeparatorText("筛选配置");
    if (ImGui::Button("保存配置")) { ui.save_name.clear(); ImGui::OpenPopup("保存筛选配置"); }
    channel_widget("save_profile");
    same_line_if_fits("加载所选");
    ImGui::BeginDisabled(ui.selected_config < 0 || static_cast<std::size_t>(ui.selected_config) >= ui.configs.size());
    if(ImGui::Button("加载所选")) load_screening_profile(ui.selected_config);
    channel_widget("load_profile");
    ImGui::EndDisabled();
    same_line_if_fits("还原默认");
    if (ImGui::Button("还原默认")) {
        clear_channel_view();ui.channel_add_type=0;
        ui.config = FilterConfig{};
        ui.loaded_config = ui.config;
        ui.loaded_name = "内置默认";
        ui.profile_path.clear();
        ui.builtin_profile = true;
        ui.search_name.clear();
        ui.selected_config = -1;
        ui_message = "已还原默认条件并清空旧结果，请重新搜索。";
        std::string error;
        if (!remember_profile(error, profile_source())) ui_message += " 上次配置保存失败：" + error;
    }
    channel_widget("restore_defaults");
    same_line_if_fits("删除配置");
    ImGui::BeginDisabled(ui.selected_config < 0 || static_cast<std::size_t>(ui.selected_config) >= ui.configs.size());
    if (ImGui::Button("删除配置")) {
        ui.delete_path = ui.configs[ui.selected_config];
        ImGui::OpenPopup("确认删除配置");
    }
    channel_widget("delete_profile");
    ImGui::EndDisabled();
    ui_text::TextWrapped("配置已加载：%s", ui.loaded_name.c_str());
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::GetStyleColorVec4(ImGuiCol_ChildBg));
    ImGui::PushStyleColor(ImGuiCol_Header, ui_theme::color("ProfileSelected"));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ui_theme::color("ProfileHovered"));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, ui_theme::color("ProfileActive"));
    if (ImGui::BeginListBox("##saved_configs", ImVec2(-1, -1))) {
        for (std::size_t index = 0; index < ui.configs.size(); ++index) {
            const auto name = utf8_from_wide(ui.configs[index].stem().wstring());
            const auto action=ui_list::ProfileChoice(name.c_str(),ui.selected_config==static_cast<int>(index),app_settings.double_click_join);
            channel_widget(("profile_"+name).c_str());
            if(action!=ui_list::RowAction::None) ui.selected_config=static_cast<int>(index);
            if(action==ui_list::RowAction::Activate) load_screening_profile(static_cast<int>(index));
        }
        ImGui::EndListBox();
    }
    ImGui::PopStyleColor(4);
    if (ImGui::BeginPopupModal("保存筛选配置", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ui_text::InputTextWithHint("配置名称", "例如：合作模式", &ui.save_name);channel_widget("profile_name");
        if (ImGui::Button("确定")) {
            std::filesystem::path filename;
            std::string error;
            const auto directory = config_directory();
            if (directory.empty()) ui_message = "无法找到配置目录。";
            else if (!config_filename(ui.save_name, filename)) ui_message = "配置名称无效或为保留名称。";
            else {
                const auto path = std::filesystem::path(directory) / filename;
                std::error_code filesystem_error;
                if (std::filesystem::exists(path, filesystem_error)) ui_message = "配置已存在，请使用其他名称。";
                else if (filesystem_error) ui_message = "无法检查配置文件。";
                else if (save_filter_config(path, ui.config, error)) {
                    refresh_config_list();
                    select_config(path);
                    ui.loaded_name = utf8_from_wide(path.stem().wstring());
                    ui.loaded_config = ui.config;
                    ui.profile_path = path;
                    ui.builtin_profile = false;
                    ui_message = "配置已保存：" + ui.loaded_name;
                    if (!remember_profile(error, profile_source())) ui_message += " 上次配置保存失败：" + error;
                    ImGui::CloseCurrentPopup();
                } else ui_message = "保存失败：" + error;
            }
        }
        channel_widget("confirm_save");
        ImGui::SameLine();
        if (ImGui::Button("取消")) ImGui::CloseCurrentPopup();
        if (!ui_message.empty()) ui_text::TextWrapped("%s", ui_message.c_str());
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(320.0f * current_scale, 0), ImGui::GetIO().DisplaySize);
    if (ImGui::BeginPopupModal("确认删除配置", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const auto name = utf8_from_wide(ui.delete_path.stem().wstring());
        ui_text::TextWrapped("确定删除配置“%s”吗？", name.c_str());
        if (ImGui::Button("确定要删除")) {
            std::string error;
            const bool active = !ui.profile_path.empty() && ui.profile_path == ui.delete_path;
            if (active && !remember_profile(error, {})) {
                ui_message = "未删除配置：无法保存当前临时配置：" + error;
            } else {
                std::error_code filesystem_error;
                const bool removed = std::filesystem::remove(ui.delete_path, filesystem_error);
                if (!removed || filesystem_error) {
                    if (active) remember_profile(error, profile_source());
                    ui_message = "删除配置失败，请检查文件是否存在及访问权限。";
                } else {
                    if (active) {
                        if (ui.search_name == ui.loaded_name) ui.search_name = "临时配置";
                        ui.profile_path.clear();
                        ui.builtin_profile = false;
                        ui.loaded_name = "临时配置";
                        ui.loaded_config = ui.config;
                    }
                    refresh_config_list();
                    ui_message = "已删除配置：" + name + (active ? "；当前设置已保留为临时配置。" : "。");
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        channel_widget("confirm_delete");
        ImGui::SameLine();
        if (ImGui::Button("不删")) ImGui::CloseCurrentPopup();
        channel_widget("cancel_delete");
        if (!ui_message.empty()) ui_text::TextWrapped("%s", ui_message.c_str());
        ImGui::EndPopup();
    }
}

void start_search(Controller& state, bool continuous) {
    if (match_session.active() || ui.match_start_pending) { ui_message = "请先停止大厅匹配。"; return; }
    if (!state.start(continuous, ui.config.search)) return;
    channel_data().restart(ui.config.fetch_server_data,true);ui.channel_fetch_seen=ui.config.fetch_server_data;
    ui.lobby_rows_initialized=false;
    ui.channel_steam_order=state.options().use_near;
    ui.search_name = ui.loaded_name;
    std::string error;
    if (!remember_profile(error, profile_source()))
        ui_message = "搜索已开始，但上次配置保存失败：" + error;
    else ui_message.clear();
}

void sort_search_rows(std::vector<LobbyListRow>& rows,const Controller& state,LobbySortColumn column,bool descending,bool steam_order) {
    if(!steam_order) sort_lobby_rows(rows,column,descending);
    else std::stable_sort(rows.begin(),rows.end(),[&](const LobbyListRow& a,const LobbyListRow& b) {
        return state.catalog().records().at(a.id).search_order<state.catalog().records().at(b.id).search_order;
    });
}
void prepare_external_order_headers(bool external_order) {
    if(!external_order) return;
    auto* table=ImGui::GetCurrentTable();
    for(int column=0;column<table->ColumnsCount;++column) if(table->Columns[column].SortOrder>=0) {
        ImGui::TableSetColumnSortDirection(column,ImGuiSortDirection_None,false); break;
    }
}
void sort_channel_rows(const Controller& state) {
    if(!ui.channel_sort_ip){sort_search_rows(ui.lobby_rows,state,ui.lobby_sort,ui.lobby_sort_descending,ui.channel_steam_order);return;}
    const auto key=[](std::uint64_t id){auto* d=channel_data().data(id);return d && d->received && d->endpoint.valid()?(static_cast<std::uint64_t>(d->endpoint.ip)<<16)|d->endpoint.port:0;};
    std::stable_sort(ui.lobby_rows.begin(),ui.lobby_rows.end(),[&](const auto& a,const auto& b){auto x=key(a.id),y=key(b.id);
        if(!x || !y)return x!=y?x!=0:a.id<b.id;return x==y?a.id<b.id:ui.lobby_sort_descending?x>y:x<y;});
}
void refresh_lobby_rows(const Controller& state) {
    ui.channel_rules.configure(ui.config.type_filters_enabled,ui.config.type_filters);
    if(ui.channel_fetch_seen!=ui.config.fetch_server_data){channel_data().enable(ui.config.fetch_server_data);ui.channel_fetch_seen=ui.config.fetch_server_data;ui.lobby_rows_initialized=false;}
    const bool local_changed=!same_search_options(ui.lobby_filter,ui.config.display) || ui.lobby_keyword!=ui.config.keyword || ui.lobby_hide_invalid!=ui.config.hide_invalid_counts;
    const bool candidates_changed=!ui.lobby_rows_initialized || ui.lobby_revision!=state.catalog().revision() || local_changed;
    if(!candidates_changed && ui.channel_data_seen==channel_data().revision() && ui.channel_rules_seen==ui.channel_rules.revision() && ui.channel_hidden_seen==ui.config.hide_without_server_data)return;
    if(local_changed)ui.channel_page.reset();
    ui.lobby_rows.clear();ui.lobby_unknown_rows=0;
    if(candidates_changed){ui.channel_candidates.clear();for(const auto& item:state.catalog().records())
        if(matches_display(item.second.lobby,ui.config.display,ui.config.hide_invalid_counts,ui.config.keyword))ui.channel_candidates.push_back(item.first);
        channel_data().retain(state.catalog());channel_data().candidates(ui.channel_candidates);
        for(auto it=ui.channel_verdicts.begin();it!=ui.channel_verdicts.end();)if(!state.catalog().records().count(it->first))it=ui.channel_verdicts.erase(it);else ++it;}
    for(auto id:ui.channel_candidates){const auto found=state.catalog().records().find(id);if(found==state.catalog().records().end())continue;
        const auto& lobby=found->second.lobby;const auto* d=channel_data().data(id);const bool received=d && d->received;
        if(channel_data().excluded(id) || (ui.config.hide_without_server_data && (!d || !d->has_current_address())))continue;
        auto& verdict=ui.channel_verdicts[id];const auto data_revision=d?d->revision:0;
        if(verdict.observations!=found->second.observations || verdict.data!=data_revision || verdict.rules!=ui.channel_rules.revision()){
            verdict.reason=ui.channel_rules.exclusion_reason(lobby,received?&d->fields:nullptr,received?d->endpoint.ip:0,received?d->endpoint.port:0);
            verdict.accepted=verdict.reason.empty();
            verdict.observations=found->second.observations;verdict.data=data_revision;verdict.rules=ui.channel_rules.revision();}
        if(!verdict.accepted)continue;
        auto row=make_lobby_list_row(lobby);
        if(row.campaign=="---" || row.state.find("---")!=std::string::npos || row.difficulty.find("---")!=std::string::npos || !row.players || !row.capacity || row.server_type=="---")++ui.lobby_unknown_rows;
        ui.lobby_rows.push_back(std::move(row));
    }
    sort_channel_rows(state);ui.lobby_revision=state.catalog().revision();ui.lobby_filter=ui.config.display;ui.lobby_keyword=ui.config.keyword;
    ui.lobby_hide_invalid=ui.config.hide_invalid_counts;ui.lobby_rows_initialized=true;
    ui.channel_data_seen=channel_data().revision();ui.channel_rules_seen=ui.channel_rules.revision();ui.channel_hidden_seen=ui.config.hide_without_server_data;
}
std::string channel_hidden_reason(const Controller& state,std::uint64_t id) {
    if(!id || !state.catalog().records().count(id))return {};
    if(channel_data().excluded(id))return channel_data().data(id)->refresh_error;
    if(std::find(ui.channel_candidates.begin(),ui.channel_candidates.end(),id)==ui.channel_candidates.end())
        return "不符合本地显示筛选。";
    const auto* data=channel_data().data(id);
    if(ui.config.hide_without_server_data && (!data || !data->has_current_address())) {
        if(data && !data->refresh_error.empty())return "最近获取服务器数据失败。";
        return "尚未取得有效服务器 IP:端口。";
    }
    const auto verdict=ui.channel_verdicts.find(id);
    return verdict!=ui.channel_verdicts.end() && !verdict->second.accepted?verdict->second.reason:std::string{};
}

// --- 匹配页配置与状态显示 ---
std::filesystem::path matching_config_directory() {
    const auto directory = config_directory();
    return directory.empty() ? std::filesystem::path{} : std::filesystem::path(directory).parent_path() / L"matching";
}

std::filesystem::path hosting_config_directory() {
    const auto directory = matching_config_directory();
    return directory.empty() ? std::filesystem::path{} : directory.parent_path() / L"hosting";
}

constexpr int default_profile_selection=-2;
std::filesystem::path default_profile_path(bool hosting) {
    const auto directory=local_directory();
    return directory.empty()?std::filesystem::path{}:std::filesystem::path(directory)/
        (hosting?L"hosting-default.json":L"matching-default.json");
}
void load_default_profiles() {
    ui.default_host_profile=HostProfile{}; ui.default_match_profile=MatchProfile{};
    std::string error;
    load_host_profile(default_profile_path(true),ui.default_host_profile,error);
    load_match_profile(default_profile_path(false),ui.default_match_profile,error);
}

void refresh_matching_configs() {
    const auto scan = [](const std::filesystem::path& directory, std::vector<std::filesystem::path>& files, int& selected) {
        const auto previous = selected >= 0 && static_cast<std::size_t>(selected) < files.size() ? files[selected] : std::filesystem::path{};
        const bool use_default=selected==default_profile_selection;
        files.clear(); selected = use_default?default_profile_selection:-1;
        if (directory.empty()) return;
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        std::filesystem::directory_iterator it(directory, error), end;
        for (; !error && it != end; it.increment(error)) {
            if (it->is_regular_file(error) && it->path().extension() == L".json" &&
                _wcsicmp(it->path().filename().c_str(), L"last.json") != 0) files.push_back(it->path());
        }
        std::sort(files.begin(), files.end());
        const auto found = std::find(files.begin(), files.end(), previous);
        if (found != files.end()) selected = static_cast<int>(found - files.begin());
    };
    scan(matching_config_directory(), ui.match_configs, ui.match_selected);
    scan(hosting_config_directory(), ui.host_configs, ui.host_selected);
}

void initialize_matching_page(Controller& state) {
    if (ui.match_initialized) return;
    ui.match_initialized = true;
    ui.match_settings = app_settings.matching;
    state.scan_installed_maps();
    std::string error;
    const auto matching = matching_config_directory(), hosting = hosting_config_directory();
    if (matching.empty() || hosting.empty()) { ui.match_message = "无法找到匹配配置目录。"; return; }
    load_match_profile(matching / L"last.json", ui.match_profile, error);
    load_host_profile(hosting / L"last.json", ui.create_profile, error);
    load_default_profiles();
    refresh_matching_configs();
}

const std::vector<std::string>& matching_maps(const Controller& state) {
    if (!ui.map_cache_complete && state.maps_finished()) {
        const auto missions = state.installed_addons();
        ui.match_maps.assign(missions.begin(), missions.end());
        for (const auto& info : state.installed_campaigns()) ui.match_campaign_details[info.mission_file] = info;
        for (const auto& info : state.official_campaigns()) ui.official_campaign_details[info.id] = info;
        ui.map_cache_complete = true;
    }
    return ui.match_maps;
}

void toggle_match_map(const std::string& map) {
    const auto found = std::find(ui.match_profile.campaigns.begin(), ui.match_profile.campaigns.end(), map);
    if (found == ui.match_profile.campaigns.end()) {
        if (ui.match_profile.campaigns.size() >= 256) { ui.match_message = "最多选择 256 张地图。"; return; }
        ui.match_profile.campaigns.push_back(map);
    } else ui.match_profile.campaigns.erase(found);
    ui.match_loaded_name = "临时配置";
}

void save_matching_last() {
    const auto directory = matching_config_directory();
    if (directory.empty()) { ui.match_message = "无法找到匹配配置目录。"; return; }
    std::string error;
    if (!save_match_profile(directory / L"last.json", ui.match_profile, error,SaveMode::Deferred)) ui.match_message = "上次匹配配置保存失败：" + error;
}

void save_hosting_last() {
    const auto directory = hosting_config_directory();
    std::string error;
    if (directory.empty() || !save_host_profile(directory / L"last.json", ui.create_profile, error,SaveMode::Deferred)) ui.match_message = "上次创建配置保存失败：" + error;
}

static const char* official_names[] = {"死亡中心", "黑色狂欢节", "沼泽激战", "暴风骤雨", "教区", "短暂时刻", "牺牲", "毫不留情", "坠机险途", "死亡丧钟", "寂静时分", "血腥收获", "刺骨寒溪", "最后一搏"};
std::string matching_map_title(const std::string& id) {
    for (int index = 0; index < 14; ++index) if (id == std::string("L4D2C") + std::to_string(index + 1)) return official_names[index];
    const auto details = ui.match_campaign_details.find(id);
    if (details != ui.match_campaign_details.end()) return readable(details->second.title);
    for (const auto& item : ui.match_campaign_details) if (item.second.id == id) return readable(item.second.title);
    return readable(id.rfind("missions/", 0) == 0 ? std::filesystem::u8path(id).stem().u8string() : id);
}

const char* match_phase_title() {
    switch (match_session.phase()) {
    case MatchPhase::Searching: return "正在寻找大厅";
    case MatchPhase::Candidate: return "发现候选 · 等待确认";
    case MatchPhase::Connecting: return "正在连接大厅";
    case MatchPhase::InLobby: return "已进大厅 · 等待房主开局";
    case MatchPhase::Loading: return "正在加载地图";
    case MatchPhase::Assessing: return "已进服 · 观察网络质量";
    case MatchPhase::NeedsDecision: return "需要你的选择";
    case MatchPhase::Disconnecting: return "正在退出并换房";
    case MatchPhase::Complete: return "匹配完成";
    default: return "未开始匹配";
    }
}

void draw_wait_progress(const char* text) {
    const auto size = ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight());
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::ProgressBar(0, size, "");
    auto* draw = ImGui::GetWindowDrawList();
    const float travel = static_cast<float>(std::fmod(ImGui::GetTime() * 0.7, 1.0));
    const float start = (travel * 1.25f - 0.25f) * size.x;
    draw->AddRectFilled(ImVec2(pos.x + (std::max)(0.0f, start), pos.y),
                        ImVec2(pos.x + (std::min)(size.x, start + size.x * 0.25f), pos.y + size.y),
                        ImGui::GetColorU32(ui_theme::color("Info")), 3);
    const auto width = ImGui::CalcTextSize(text).x;
    draw->AddText(ImVec2(pos.x + (std::max)(0.0f, (size.x - width) * 0.5f), pos.y + ImGui::GetStyle().FramePadding.y),
                  ImGui::GetColorU32(ImGuiCol_Text), text);
}

void draw_connection_row() {
    const bool fresh=game_connection.fresh(GetTickCount64());
    const bool network=fresh && game_connection.identity.channel;
    const auto metric=[fresh](const std::optional<double>& value,const char* format) {
        if(!fresh || !value) return std::string("---");
        char text[64]{}; std::snprintf(text,sizeof(text),format,*value); return std::string(text);
    };
    const auto percent=[&](const std::optional<double>& value) { return metric(value ? std::optional<double>(*value*100) : std::nullopt,"%.1f%%"); };
    const auto threshold_color=[](const std::optional<double>& value,double threshold) {
        return !value ? ui_theme::color("Muted") : *value>threshold ? ui_theme::color("Error") : *value>threshold*.7 ? ui_theme::color("Warning") : ui_theme::color("Success");
    };
    const char* connection=!fresh ? "---" : game_connection.disconnected() ? (room().lobby()?"大厅等待中":"未连接服务器") : game_connection.signon==6 ? "游戏中" : game_connection.signon>=2 ? "加载地图" : "正在连接";
    ui_text::TextColored(network?ui_theme::color("Success"):ui_theme::color("Muted"),"%s",connection);
    const auto lobby=room().lobby()?room().lobby():game_connection.identity.native_lobby?game_connection.identity.native_lobby:match_session.active()?match_session.lobby():0;
    if(lobby) { same_line_if_fits("大厅 ID"); ui_text::TextDisabled("大厅 ID：%llu",static_cast<unsigned long long>(lobby)); }
    Lobby detail;
    const auto& records=matching_controller().catalog().records();
    const auto candidate=records.find(lobby);
    if(candidate!=records.end()) detail=candidate->second.lobby;
    if(room().lobby()) {
        detail.id=room().lobby();
        for(const auto* key:{"Game:campaign","Game:MissionInfo:name","Game:MissionInfo:Name","Members:numPlayers","Members:numSlots","Game:mode","Game:difficulty","Game:state","Game:chapter","Options:server"}) {
            const auto value=room().value(key); if(value.empty()) continue;
            const auto old=std::find_if(detail.metadata.begin(),detail.metadata.end(),[key](const auto& item) { return item.first==key; });
            if(old==detail.metadata.end()) detail.metadata.emplace_back(key,value); else old->second=value;
        }
    }
    if(host_server_match.active()) {
        const auto& profile=ui.host_match_profile;
        const std::pair<const char*,std::string> fallback[]={{"Game:campaign",profile.host_campaign},
            {"Game:mode",profile.mode},{"Game:difficulty",profile.difficulty},{"Options:server",profile.server_type}};
        for(const auto& item:fallback) if(detail.value(item.first).empty()) detail.metadata.push_back(item);
    }
    std::string campaign=detail.id?matching_map_title(detail.value("Game:campaign")):"---";
    if(room().lobby() && detail.value("Game:campaign").empty()) campaign=matching_map_title(ui.create_profile.host_campaign);
    else if(detail.id && campaign=="---") campaign=campaign_name(detail);
    auto players=detail.value("Members:numPlayers"),capacity=detail.value("Members:numSlots");
    if(players.empty() && room().lobby() && !room().members().empty()) players=std::to_string(room().members().size());
    const auto row=make_lobby_list_row(detail);
    if(ImGui::BeginTable("connection_identity",2,ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ui_text::TextDisabled("战役"); ui_text::TextWrapped("%s",readable(campaign).c_str());
        ImGui::TableSetColumnIndex(1); ui_text::TextDisabled("人数"); ui_text::Text("%s / %s",readable(players).c_str(),readable(capacity).c_str());
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ui_text::TextDisabled("模式 / 难度"); ui_text::TextWrapped("%s",row.difficulty.c_str());
        ImGui::TableSetColumnIndex(1); ui_text::TextDisabled("状态"); ui_text::TextWrapped("%s",detail.id?row.state.c_str():"---");
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ui_text::TextDisabled("服务器"); ui_text::TextWrapped("%s",detail.id?row.server_type.c_str():"---");
        ImGui::TableSetColumnIndex(1); ui_text::TextDisabled("地图"); ui_text::TextWrapped("%s",fresh&&!game_connection.map.empty()?readable(game_connection.map).c_str():"---");
        const auto key=(static_cast<std::uint64_t>(game_connection.identity.server.ip)<<16)|game_connection.identity.server.port;
        // The host task already shows its target above. Keep a separate current
        // connection only when it differs, so ownership warnings remain clear.
        if(!host_server_match.active() || !fresh || !key || key!=host_server_match.target()) {
            ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ui_text::TextDisabled("连接地址");
            const auto found=server_groups().records().find(key);
            if(fresh && found!=server_groups().records().end() && !found->second.name.empty()) ui_text::TextWrapped("%s",server_display_name(found->second).c_str());
            ui_text::TextWrapped("%s",fresh?endpoint_text(game_connection.identity.server).c_str():"---");
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    if(ImGui::BeginTable("quality_cards",4,ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_BordersInnerV)) {
        const bool observing=host_server_match.active() && host_server_match.phase()==HostMatchPhase::Assessing;
        const auto& smoothed=host_server_match.quality().metrics();
        const auto ping=observing?smoothed[0].smoothed:game_connection.ping_ms;
        const auto loss=observing?smoothed[1].smoothed:game_connection.loss;
        const auto choke=observing?smoothed[2].smoothed:game_connection.choke;
        const char* labels[]={observing?"平滑 Ping":"Ping","丢包","阻塞","网络"};
        const std::string values[]={metric(ping,"%.0f ms"),percent(loss),percent(choke),!network?"---":game_connection.timing_out?"收包超时":game_connection.loopback?"本地连接":"持续收包"};
        const ImVec4 colors[]={threshold_color(fresh?ping:std::nullopt,app_settings.matching.max_ping_ms),threshold_color(fresh?loss:std::nullopt,app_settings.matching.max_loss_percent*.01),threshold_color(fresh?choke:std::nullopt,app_settings.matching.max_choke_percent*.01),network&&game_connection.timing_out?ui_theme::color("Error"):ui_theme::color("Info")};
        ImGui::TableNextRow();
        for(int i=0;i<4;++i) { ImGui::TableSetColumnIndex(i); ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg,ImGui::GetColorU32(ui_theme::color("QualityCard"))); ui_text::TextDisabled("%s",labels[i]); ui_text::TextColored(colors[i],"%s",values[i].c_str()); }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    const int columns=ImGui::GetContentRegionAvail().x>570*current_scale?3:2;
    if(ImGui::BeginTable("network_metrics",columns,ImGuiTableFlags_SizingStretchSame)) {
        const std::pair<const char*,std::string> items[]={
            {"平均 Ping",metric(game_connection.average_ping_ms,"%.0f ms")},
            {"服务器帧时",metric(game_connection.server_frame_ms,"%.2f ms")},
            {"帧时波动",metric(game_connection.server_frame_var_ms,"%.2f ms")},
            {"接收",metric(game_connection.incoming_kbps,"%.2f KB/s")},
            {"发送",metric(game_connection.outgoing_kbps,"%.2f KB/s")},
            {"收包 / 发包",metric(game_connection.incoming_packets,"%.1f")+" / "+metric(game_connection.outgoing_packets,"%.1f 包/s")},
            {"最近收包",metric(network?std::optional<double>(game_connection.seconds_since_received):std::nullopt,"%.1f s")},
            {"累计接收",network?std::to_string(game_connection.received_bytes/1024)+" KB":"---"}
        };
        for(int i=0;i<8;++i) { ImGui::TableNextColumn(); ui_text::TextWrapped("%s：%s",items[i].first,items[i].second.c_str()); } ImGui::EndTable();
    }
}

void draw_match_status(const Controller& state) {
    const auto phase = match_session.phase();
    const bool waiting = ui.host_creating || phase == MatchPhase::Searching || phase == MatchPhase::Connecting || phase == MatchPhase::Loading || phase == MatchPhase::InLobby || phase == MatchPhase::Disconnecting;
    const bool warning = phase == MatchPhase::NeedsDecision || phase == MatchPhase::Candidate;
    const ImVec4 color = warning ? ui_theme::color("Warning") : waiting ? ui_theme::color("Info") :
                        phase == MatchPhase::Complete || room().lobby() ? ui_theme::color("Success") : ui_theme::color("Muted");
    const auto point = ImGui::GetCursorScreenPos();
    const float radius = ImGui::GetFontSize() * .28f;
    auto light = color;
    if (waiting) light.w = .5f + .5f * static_cast<float>((std::sin(ImGui::GetTime() * 5) + 1) * .5);
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(point.x + radius, point.y + ImGui::GetTextLineHeight() * .5f), radius, ImGui::GetColorU32(light));
    ImGui::Dummy(ImVec2(radius * 3, ImGui::GetTextLineHeight())); ImGui::SameLine();
    const char* title = ui.host_creating ? "正在创建原生大厅" : phase == MatchPhase::Idle && room().lobby() ? (game_connection.signon==6 && !game_connection.background?"游戏中":"已在大厅") : match_phase_title();
    ui_text::TextColored(color, "%s", title);
    if(lobby_present()) ui_text::TextDisabled("当前身份：%s",lobby_is_host()?"房主":lobby_context.context().role==LobbyRole::Member?"成员":"确认中");
    if (phase == MatchPhase::Candidate || phase == MatchPhase::Connecting || phase == MatchPhase::Loading || phase == MatchPhase::Assessing) {
        const auto duration = match_session.phase_duration_ms(), remaining = match_session.remaining_phase_ms(GetTickCount64());
        char label[80]{};
        std::snprintf(label, sizeof(label), "%s %llu 秒", phase == MatchPhase::Assessing ? "本段观察剩余" : "剩余", static_cast<unsigned long long>((remaining + 999) / 1000));
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, color);
        ImGui::ProgressBar(duration ? static_cast<float>(remaining) / duration : 0, ImVec2(-1, 0), label);
        ImGui::PopStyleColor();
    } else if (waiting) draw_wait_progress(phase == MatchPhase::InLobby ? "等待房主开始游戏" : "处理中...");

    ImGui::Spacing();
    draw_connection_row();
    if (!ui.match_message.empty() && (match_session.active() || room().lobby() || ui.host_creating || match_session.phase()==MatchPhase::Complete)) { ImGui::Spacing(); ImGui::Separator(); ui_text::TextWrapped("%s", ui.match_message.c_str()); }
    if (phase == MatchPhase::Searching) {
        ui_text::TextDisabled("已发现 %zu 个大厅 · 搜索 %zu 批", state.catalog().records().size(), state.batches());
        if (!state.status().empty()) ui_text::TextWrapped("%s", state.status().c_str());
    }

}

// --- 匹配流程：搜索、候选、连接与质量观察 ---
// MatchSession 决定状态转换；这里负责调用 Steam/游戏适配器和呈现人工选择。
void start_matching(Controller& state) {
    if(defer_native_entry([target=&state]{start_matching(*target);}))return;
    if (match_session.active()) return;
    if(channel_entry.busy()) { ui.match_message="请先结束大厅频道的入厅检查。"; return; }
    if (room().lobby() || ui.host_creating || ui.host_session || native_lobby_bridge.busy()) { ui.match_message = "请先离开创建的大厅。"; return; }
    if (controller().running()) controller().stop();
    if (state.running()) state.stop();
    if (state.waiting() || controller().waiting()) { ui.match_start_pending = true; ui.match_message = "等待上一条搜索结束。"; return; }
    ui.match_start_pending = false;
    ui.host_match_message.clear();
    const auto options = ui.match_profile.search;
    std::string error;
    if (!room().listen(error)) { ui.match_message = error; return; }
    if (!match_session.start(app_settings.matching)) { ui.match_message = "匹配设置无效。"; return; }
    if (!state.start(true, options, ui.match_profile.campaigns)) { match_session.stop(); ui.match_message = state.status(); return; }
    ui.active_match_profile = ui.match_profile;
    ui.default_match_profile=ui.active_match_profile;
    if(!save_match_profile(default_profile_path(false),ui.default_match_profile,error,SaveMode::Deferred))
        ui_message="默认匹配配置保存失败："+error;
    ui.matching_steam_order=options.use_near;
    ui.active_match_search = options;
    ui.match_message.clear();
    ui.match_lobby_entered = false;
    ui.match_membership_seen = false;
    ui.match_server = {};
    match_connection.reset();
    game_connection_bridge.cancel_disconnect();
    save_matching_last();
    ui.compact_reset=true; ui.match_quality_started=false;
    if(ui.active_match_profile.compact_on_match) set_overlay_visible(false,HideReason::Compact);
}

void stop_matching(Controller& state) {
    const bool return_main=ui.active_match_profile.compact_on_match && !ui.match_quality_started && match_session.active();
    state.stop();
    match_session.stop();
    ui.match_start_pending = false;
    ui.requested_match_lobby = 0;
    ui.match_manual_disconnect = false;
    match_connection.reset();
    match_observation = {};
    game_connection_bridge.cancel_disconnect();
    compact_visible.store(false);
    ui.match_message = "匹配已停止。";
    if(return_main) set_overlay_visible(true);
}

void request_game_menu() {
    const auto generation = ++activation_generation;
    activation_result.store(0);
    const auto message = activation_message.load();
    if (!message || !PostMessageW(game_window, message, generation, 0)) activation_result.store(-1);
}
void release_task_mouse(std::uint64_t now) {
    request_game_menu();
    // Loading can hide GameUI again after its first in-game sample. Reassert
    // the idempotent menu command after native map setup has settled.
    ui.task_menu_after=now+500; ui.task_menu_retries=2;
}

bool matching_candidate(const Lobby& lobby) {
    if (ui.active_match_profile.campaigns.empty()) return true;
    const auto campaign = lobby.value("Game:campaign");
    const auto mission = lobby.value("Game:MissionInfo:MissionFile");
    if (campaign.empty() && mission.empty()) return true;
    return std::find(ui.active_match_profile.campaigns.begin(), ui.active_match_profile.campaigns.end(), campaign) != ui.active_match_profile.campaigns.end() ||
           std::find(ui.active_match_profile.campaigns.begin(), ui.active_match_profile.campaigns.end(), normalize_mission(mission)) != ui.active_match_profile.campaigns.end();
}

void disconnect_match_target(bool user_requested = false) {
    const auto now = GetTickCount64();
    game_connection = game_connection_bridge.snapshot();
    if(game_connection.native_fresh(now) && game_connection.native_session && !game_connection.native_game_started &&
       game_connection.identity.native_lobby==match_session.lobby() && (game_connection.disconnected() || game_connection.background)) {
        NativeLobbyRequest request; request.action=NativeLobbyAction::Leave;
        request.session=game_connection.native_session; request.lobby=match_session.lobby();
        if(!native_lobby_bridge.busy() && native_lobby_bridge.request(request)) {
            ui.match_disconnect_started=now; ui.match_message="正在离开当前等待大厅。";
        } else {
            match_session.disconnected(false); ui.match_manual_disconnect=true; ui.match_message="等待原生大厅操作结束后再换房。";
        }
        return;
    }
    if (game_connection.fresh(now) && (game_connection.disconnected() || (game_connection.background && game_connection.native_available && !game_connection.native_session))) {
        match_session.disconnected(true);
        match_connection.reset();
        game_connection_bridge.cancel_disconnect();
        ui.match_manual_disconnect = false;
        ui.match_message = "连接已断开，继续搜索。";
        return;
    }
    const auto identity = user_requested ? std::optional<ConnectionIdentity>(game_connection.identity) : match_connection.disconnect_identity();
    if (identity && may_disconnect(game_connection, *identity, now) && game_connection_bridge.request_disconnect(*identity)) {
        ui.match_disconnect_started = now;
        ui.match_message = "正在断开已确认的连接，等待游戏返回。";
    } else {
        match_session.disconnected(false);
        ui.match_manual_disconnect = true;
        ui.match_message = "连接归属或断开状态无法确认，请先处理当前连接。";
    }
    request_game_menu();
}

HostProfile host_local_options(HostProfile profile);
void update_hosted_lobby(std::uint64_t now) {
    if (auto result = native_lobby_bridge.take_result()) {
        if(result->entry_generation) {
            if(result->entry_generation==ui.channel_generation && !result->success) {
                ui.channel_action_message=result->error.empty()?"原生大厅尚未退出，正在重试。":result->error;
                if(result->action==NativeLobbyAction::Ready) ui.channel_ready_session=0;
                ui.channel_retry_after=now+1000;
            }
            return;
        }
        if(result->task_generation && result->task_generation!=host_server_match.generation()) return;
        const bool target_command=result->action==NativeLobbyAction::Start || result->action==NativeLobbyAction::GroupStart || result->action==NativeLobbyAction::Update;
        if(result->task_generation && target_command && result->lobby &&
           (result->lobby!=ui.host_match_lobby || result->requested_session!=ui.host_match_session)) return;
        if(result->task_generation && target_command && result->server.valid() &&
           ((static_cast<std::uint64_t>(result->server.ip)<<16)|result->server.port)!=host_server_match.target()) return;
        if(result->task_generation && !result->success && result->error.empty()) result->error="原生大厅操作失败。";
        if(result->task_generation) {
            ui.host_evidence_after=result->completed_ms;
            ui.host_retry_after=now+1000;
        }
        if(result->task_generation && !result->success && result->failure!=NativeFailure::Retry) {
            ui.host_creating=false;
            ui.host_identity_error=result->error;
            ui.host_match_message=result->error+" 正在恢复大厅。";
            ui.host_retry_after=now+1000;
            return;
        }
        if (result->action == NativeLobbyAction::Create) {
            if (result->success) {
                ui.host_session = result->session;
                ui.match_message = "等待原生大厅创建完成。";
            } else {
                ui.host_creating = false;
                ui.host_cancel = false;
                ui.match_message = result->error;
            }
        } else if (result->action == NativeLobbyAction::Leave) {
            ui.host_closing = false;
            if (result->success) {
                room().forget();
                ui.host_match_message.clear();
                ui.host_update_status.clear();
                ui.host_session = 0;
                ui.host_lobby = 0;
                ui.host_creating = false;
                ui.host_cancel = false;
                ui.match_message = "已离开原生大厅。";
            } else {
                ui.host_creating = false;
                ui.host_cancel = false;
                if (game_connection.native_session != ui.host_session) { ui.host_session = 0; ui.host_lobby = 0; }
                ui.match_message = result->error;
            }
        } else if (result->action == NativeLobbyAction::Update) {
            if(result->task_generation) {
                if(!result->success) ui.host_match_message=result->error;
                ui.host_retry_after=now+1000;
                return;
            }
            ui.pending_host_profile.reset();
            if (result->gameplay) {
                // Server selections are local UI state, not native lobby data.
                // Preserve edits made while the gameplay update was in flight.
                *result->gameplay = host_local_options(*result->gameplay);
                ui.create_profile = *result->gameplay;
                ui.host_profile = *result->gameplay;
                ui.pending_host_profile = result->gameplay;
                ui.host_update_completed = result->completed_ms;
                game_connection.native_gameplay = result->gameplay;
            }
            ui.match_message = result->success ? "原生大厅玩法已更新。" : result->error;
            ui.host_update_status = ui.match_message;
            if (result->gameplay) save_hosting_last();
        } else if(result->action==NativeLobbyAction::Ready) {
            if(result->success) { ui.match_ready_session=result->session; ui.match_message="已自动准备，等待房主开始游戏。"; }
            else ui.match_message=result->error;
        } else if(result->action==NativeLobbyAction::RestoreServer) {
            ui.restore_server_pending=!result->success;
            if(!result->success) ui.host_match_message=result->error;
        } else if (result->action == NativeLobbyAction::GroupStart || result->action==NativeLobbyAction::Start) {
            if (host_server_match.active() && result->requested_session == ui.host_match_session) {
                if(ui.host_action || host_server_match.phase()==HostMatchPhase::Waiting) return;
                if (result->success) { host_server_match.started(now); ui.host_match_message = "等待服务器接受原生大厅预约。"; }
                else { ui.host_match_message=result->error; host_server_match.retry(now); ui.host_retry_after=now+1000; }
            }
        } else if (result->action == NativeLobbyAction::Cancel) {
            if (host_server_match.active() && result->requested_session == ui.host_match_session) {
                if(result->success) {
                    host_server_match.cancel_attempt(now);
                } else { ui.host_match_message=result->error; ui.host_retry_after=now+1000; }
            }
        } else ui.match_message = result->success ? "已交由游戏原生流程开局。" : result->error;
    }
    // The render-side connection snapshot can precede the just-completed update.
    // Keep the read-back settings until a newer native sample arrives, so a rapid
    // second edit cannot restore fields from the previous snapshot.
    if (ui.pending_host_profile && !native_lobby_bridge.busy() &&
        (room().lobby() != ui.host_update_lobby ||
         (game_connection.native_fresh(now) && game_connection.sampled_ms > ui.host_update_completed))) ui.pending_host_profile.reset();
    if (!ui.host_session || native_lobby_bridge.busy() || ui.host_closing || !game_connection.native_fresh(now)) return;
    if (ui.host_creating) {
        if (!host_server_match.active() && (ui.host_cancel || now - ui.host_started >= 30000)) {
            NativeLobbyRequest request;
            request.action = NativeLobbyAction::Leave;
            request.session = ui.host_session;
            if (native_lobby_bridge.request(request)) {
                ui.host_closing = true;
                ui.match_message = ui.host_cancel ? "正在取消原生建房。" : "建房超时，正在关闭本次会话。";
            }
        } else if (game_connection.native_available && game_connection.native_host && game_connection.native_state == 2 &&
                   game_connection.native_session == ui.host_session && game_connection.identity.native_lobby && now >= ui.host_adopt_next) {
            ui.host_adopt_next = now + 1000;
            std::string error;
            if (room().adopt(game_connection.identity.native_lobby, ui.host_profile, error)) {
                ui.host_lobby = game_connection.identity.native_lobby;
                ui.host_creating = false;
                ui.match_message = "原生公开大厅已创建。";
            } else ui.match_message = error;
        }
    } else if (game_connection.native_available && game_connection.native_session != ui.host_session) {
        // Permission transfer can replace the native session object while
        // retaining the same Steam lobby. Keep that room's chat and members.
        const bool same_room=game_connection.native_session && room().lobby() &&
            game_connection.identity.native_lobby==room().lobby();
        if(!same_room) room().forget();
        ui.host_update_status.clear();
        ui.host_session = same_room?game_connection.native_session:0;
        ui.host_lobby = same_room?game_connection.identity.native_lobby:0;
        ui.match_message = same_room?"大厅权限已同步，保留当前大厅。":"原生大厅会话已结束。";
    }
}

void connect_match_candidate(bool already_connecting = false) {
    const auto now = GetTickCount64();
    ui.match_connect_started=now;
    if (!already_connecting && !match_session.connect(now)) return;
    game_connection_bridge.cancel_disconnect();
    ui.match_quality_started=false;
    game_connection = game_connection_bridge.snapshot();
    match_connection.arm(game_connection, now, match_session.lobby());
    ui.match_lobby_entered = false;
    ui.match_membership_seen = false;
    ui.match_manual_disconnect = false;
    ui.match_server_refresh = 0;
    ui.match_server = {};
    ui.match_enter_generation = room().enter_generation();
    ui.match_ready_session=0; ui.match_ready_attempts=0; ui.match_ready_next=0;
    const auto url = lobby_join_url(match_session.lobby());
    probe_route::native_entry(match_session.lobby());
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
        match_session.fail();
        match_session.disconnected(true);
        match_connection.reset();
        ui.match_message = "无法打开 Steam 大厅链接，继续搜索。";
    }
}

bool open_lobby_link(std::uint64_t id) {
    if(channel_data().busy())return false;
    probe_route::native_entry(id);
#ifdef LOBBYSCREENING_UI_FIXTURE
    using Join=bool (__cdecl*)(std::uint64_t);
    auto join=reinterpret_cast<Join>(GetProcAddress(GetModuleHandleW(nullptr),"ChannelFixtureJoin"));
    if(join) return join(id);
#endif
    const auto url=lobby_join_url(id);
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
}
bool join_lobby_direct(std::uint64_t id) {
    if(defer_native_entry([id]{join_lobby_direct(id);}))return true;
    if(!id || host_server_match.active() || match_session.active() || channel_entry.busy()) return false;
    if(!open_lobby_link(id)) {
        ui_message="无法打开 Steam 大厅链接。"; return false;
    }
    controller().stop(); matching_controller().stop(); set_overlay_visible(false); return true;
}

void invalidate_channel_commands() {
    native_lobby_bridge.set_entry_generation(++ui.channel_generation);
    game_connection_bridge.cancel_disconnect();
}
void end_channel_check(bool close) {
    invalidate_channel_commands(); channel_connection.reset();
    ui.channel_entry_cleanup=false;ui.channel_pending_probe=false;compact_visible.store(false);
    ui.channel_action_message.clear();
    if(!ui.channel_failure.empty())ui_message=ui.channel_failure;
    if(close) set_overlay_visible(false);
    else { ui.matching_page=ui.server_group_page=false; set_overlay_visible(true); }
}
bool launch_channel_entry(std::uint64_t now) {
    if(channel_data().busy()){ui.channel_pending_probe=true;return true;}
    ui.channel_pending_probe=false;
    ui.channel_baseline=game_connection.identity;
    channel_connection.arm(game_connection,now,channel_entry.lobby());
    ui.channel_enter_generation=room().enter_generation(); ui.channel_join_started=now;
    if(!open_lobby_link(channel_entry.lobby())) {
        channel_entry.fail("无法打开 Steam 大厅链接。"); end_channel_check(false); return false;
    }
    ui.channel_entry_launched=true; ui.channel_entry_cleanup=false; ui.channel_server_refresh=0;
    if(ui.channel_entry_bypass) { channel_entry.skip(); end_channel_check(true); }
    return true;
}
bool join_channel_lobby(std::uint64_t id) {
    if(!id || host_server_match.active() || match_session.active() || ui.host_creating || ui.host_closing) return false;
    if(!ui.config.verify_entry && !channel_entry.busy()) return join_lobby_direct(id);
    const auto now=GetTickCount64();
    channel_data().stop();
    const bool previous=channel_entry.busy() || ui.channel_entry_launched;
    invalidate_channel_commands();
    if(!channel_entry.start(id,app_settings.matching,true)) return false;
    ui.channel_expected={};ui.channel_rejected.reset();ui.channel_failure.clear();
    if(const auto* d=channel_data().data(id);d && d->received && d->endpoint.valid())ui.channel_expected=d->endpoint;
    controller().stop(); matching_controller().stop(); channel_connection.reset();
    ui.channel_entry_launched=false; ui.channel_entry_bypass=!ui.config.verify_entry;
    ui.channel_membership_seen=false; ui.channel_ready_session=0; ui.channel_action_message.clear();
    ui.channel_server={}; ui.channel_retry_after=0; ui.channel_join_started=now;
    std::string error;
    if(!room().listen(error)) { channel_entry.fail(error); end_channel_check(false); return false; }
    game_connection=game_connection_bridge.snapshot();
    ui.channel_entry_cleanup=previous || !game_session_closed(game_connection,now);
    ui.compact_reset=true;set_overlay_visible(false,HideReason::Compact);compact_visible.store(true);
    if(!ui.channel_entry_cleanup) return launch_channel_entry(now);
    ui.channel_action_message="先退出上次连接，再重新检查所选大厅。";
    return true;
}
EntryObservation channel_entry_observation(std::uint64_t now) {
    // After Skip, hidden sampling is deliberately every two seconds. Use the
    // latest bounded snapshot for membership only; it must not become a fresh
    // network/quality sample or restart high-frequency background monitoring.
    const bool idle_snapshot=!visible.load() && !channel_entry.busy() && now>=game_connection.sampled_ms &&
        now-game_connection.sampled_ms<=2500;
    const auto presence_time=idle_snapshot?game_connection.sampled_ms:now;
    const bool fresh=game_connection.native_fresh(presence_time) && game_connection.sampled_ms>=ui.channel_join_started;
    const bool native_lobby=fresh && game_connection.native_session && game_connection.identity.native_lobby==channel_entry.lobby();
    const bool steam_lobby=room().lobby()==channel_entry.lobby();
    if(steam_lobby) ui.channel_membership_seen=true;
    const bool closed=game_session_closed(game_connection,presence_time);
    const bool other_lobby=fresh && game_connection.native_session && game_connection.identity.native_lobby &&
        game_connection.identity.native_lobby!=channel_entry.lobby();
    EntryObservation observation;
    observation.lobby_entered=!closed && !other_lobby && (native_lobby || steam_lobby);
    if(now>=ui.channel_server_refresh) {
        controller().lobby_server(channel_entry.lobby(),ui.channel_server.ip,ui.channel_server.port);
        ui.channel_server_refresh=now+1000;
    }
    observation.game=channel_connection.observe(game_connection,ui.channel_server,observation.lobby_entered,now);
    // Steam can remove membership before native waiting-room fields update.
    // Conversely, a missing sample during loading is not proof of leaving.
    const bool native_waiting=native_lobby && game_connection.native_state==2 && !game_connection.native_game_started &&
        game_connection.fresh(presence_time) && (game_connection.disconnected() || game_connection.background);
    const bool membership_lost=native_waiting && ui.channel_membership_seen && !steam_lobby;
    observation.lobby_absent=closed || other_lobby || membership_lost;
    observation.lobby_left=observation.lobby_absent && channel_entry.present();
    return observation;
}
void refresh_channel_presence(std::uint64_t now) {
    if(ui.channel_entry_cleanup || !ui.channel_entry_launched) return;
    game_connection=game_connection_bridge.snapshot();
    const bool busy=channel_entry.busy();
    channel_entry.update(channel_entry_observation(now),now);
    if(busy && !channel_entry.busy()) end_channel_check(channel_entry.phase()==EntryPhase::Complete);
}
void leave_channel_entry() {
    refresh_channel_presence(GetTickCount64());
    if(!channel_entry.can_leave() || ui.channel_entry_cleanup) return;
    invalidate_channel_commands(); channel_entry.leave();
    ui.channel_entry_cleanup=true; ui.channel_entry_bypass=false;
    ui.channel_retry_after=0; ui.channel_action_message.clear();
}
void skip_channel_entry() {
    refresh_channel_presence(GetTickCount64());
    if(!channel_entry.can_skip() || ui.channel_entry_cleanup) return;
    channel_entry.skip(); end_channel_check(true);
}
void update_channel_entry(std::uint64_t now) {
    if(channel_entry.phase()==EntryPhase::Idle || channel_entry.phase()==EntryPhase::Cancelled) return;
    const auto old_phase=channel_entry.phase();
    if(old_phase==EntryPhase::Complete)return;
    if(ui.channel_pending_probe){
        if(channel_data().busy())return;
        launch_channel_entry(now);return;
    }
    const bool closed=game_session_closed(game_connection,now);
    if(ui.channel_entry_cleanup) {
        if(old_phase==EntryPhase::Leaving) {
            EntryObservation observation; observation.lobby_left=closed;
            channel_entry.update(observation);
        }
        if(!channel_entry.busy()) { end_channel_check(false); return; }
        if(closed) {
            if(native_lobby_bridge.busy()) return;
            invalidate_channel_commands(); room().forget();
            launch_channel_entry(now); return;
        }
        if(native_lobby_bridge.busy() || now<ui.channel_retry_after || game_connection_bridge.disconnect_status()==DisconnectStatus::Pending) return;
        ui.channel_retry_after=now+1000;
        const bool no_transport=game_connection.fresh(now) && (game_connection.disconnected() || game_connection.background);
        if(no_transport && game_connection.native_fresh(now) && game_connection.native_session) {
            NativeLobbyRequest request; request.action=NativeLobbyAction::Leave;
            request.session=game_connection.native_session; request.lobby=game_connection.identity.native_lobby;
            request.entry_generation=ui.channel_generation;
            native_lobby_bridge.request(request);
        } else if(ui.channel_rejected) {
            if(game_connection.fresh(now) && game_connection.identity.channel && !game_connection.identity.same_transport(*ui.channel_rejected)) {
                channel_entry.fail(ui.channel_failure);end_channel_check(false);return;
            }
            game_connection_bridge.request_disconnect(*ui.channel_rejected);
        } else game_connection_bridge.request_disconnect_current();
        return;
    }
    if(!ui.channel_entry_launched) return;
    // Compare independently of MatchConnectionTracker's endpoint acceptance.
    // Otherwise a mismatched target would never reach the rejection branch.
    if(ui.channel_expected.valid() && game_connection.fresh(now) && game_connection.native_fresh(now) &&
       game_connection.sampled_ms>=ui.channel_join_started && game_connection.identity.native_lobby==channel_entry.lobby() &&
       game_connection.identity.channel && !game_connection.identity.same_transport(ui.channel_baseline) &&
       server_response_observed(game_connection,now) && game_connection.identity.server.valid() &&
       !(game_connection.identity.server==ui.channel_expected)) {
        ui.channel_failure="服务器地址与入厅前取得的数据不一致，已按异常请求退服。";
        ui.channel_action_message=ui.channel_failure;ui.channel_rejected=game_connection.identity;
        invalidate_channel_commands();channel_entry.leave();ui.channel_entry_cleanup=true;ui.channel_retry_after=0;
        game_connection_bridge.request_disconnect(*ui.channel_rejected);return;
    }
    if(room().enter_generation()!=ui.channel_enter_generation) {
        ui.channel_enter_generation=room().enter_generation();
        if(channel_entry.active() && room().last_entered_lobby()==channel_entry.lobby() && room().last_entered_result()!=1) {
            channel_entry.fail("Steam 拒绝加入此大厅（结果码 "+std::to_string(room().last_entered_result())+"）。");
            end_channel_check(false); return;
        }
    }
    const bool busy=channel_entry.busy();
    const auto observation=channel_entry_observation(now);
    channel_entry.update(observation,now);
    if(busy && !channel_entry.busy()) {
        if(channel_entry.phase()==EntryPhase::Complete){
            invalidate_channel_commands();channel_connection.reset();compact_visible.store(false);
            ui.channel_entry_launched=false;ui.channel_entry_cleanup=false;
        }else end_channel_check(false);
        return;
    }
    if(!channel_entry.active()) return;
    // Waiting lobbies need the same native readiness signal as member matching.
    if(observation.game.lobby_waiting && !game_connection.native_host &&
       ui.channel_ready_session!=game_connection.native_session && now>=ui.channel_retry_after && !native_lobby_bridge.busy()) {
        NativeLobbyRequest request; request.action=NativeLobbyAction::Ready;
        request.session=game_connection.native_session; request.lobby=channel_entry.lobby(); request.entry_generation=ui.channel_generation;
        if(native_lobby_bridge.request(request)) { ui.channel_ready_session=game_connection.native_session; ui.channel_retry_after=now+1000; }
    }
    if(channel_entry.phase()!=old_phase) {
        ui.channel_action_message.clear();
        if(channel_entry.phase()==EntryPhase::Quality) release_task_mouse(now);
    }
}
void start_manual_join(const std::string& text) {
    if(defer_native_entry([text]{start_manual_join(text);}))return;
    std::uint64_t id=0;
    ui.manual_join_error=true;
    if(!parse_lobby_id(text,id)) { ui.manual_join_message="大厅 ID 格式无效，请输入完整的数字 ID。"; return; }
    if(match_session.active() || host_server_match.active() || channel_entry.busy() || room().lobby() || ui.host_creating) { ui.manual_join_message="请先结束当前检查或匹配，并离开大厅。"; return; }
    if(!room().query_lobby(id,ui.manual_join_message)) return;
    ui.manual_join_input=std::to_string(id); ui.manual_join_pending=true;
    ui.manual_join_error=false; ui.manual_join_message="正在向 Steam 查询大厅…";
}
void draw_manual_join() {
    if(!ui.manual_join_open) { ui.manual_join_pending=false; return; }
    const auto parent_pos=ImGui::GetWindowPos(),parent_size=ImGui::GetWindowSize();
    const ImVec2 size((std::min)(600*current_scale,parent_size.x-30*current_scale),(std::min)(490*current_scale,parent_size.y-40*current_scale));
    ImGui::SetNextWindowPos(ImVec2(parent_pos.x+(parent_size.x-size.x)*.5f,parent_pos.y+(parent_size.y-size.y)*.5f));
    ImGui::SetNextWindowSize(size);
    if(!ImGui::IsPopupOpen("加入大厅###LobbyManualJoin")) ImGui::OpenPopup("加入大厅###LobbyManualJoin");
    if(ImGui::BeginPopupModal("加入大厅###LobbyManualJoin",&ui.manual_join_open,ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::BeginDisabled(ui.manual_join_pending);
        field_label("大厅 ID");
        ImGui::SetNextItemWidth(-1);
        const bool enter=ui_text::InputTextWithHint("##manual_lobby_id","完整数字 ID",&ui.manual_join_input,ImGuiInputTextFlags_EnterReturnsTrue);
        if(primary_button("加入大厅") || enter) start_manual_join(ui.manual_join_input);
        ImGui::EndDisabled();
        if(ui.manual_join_pending && room().query_result()!=1) {
            ui.manual_join_pending=false;
            if(room().query_result()==2) {
                const auto id=room().queried_lobby();
                auto& history=ui.manual_join_history;
                history.erase(std::remove(history.begin(),history.end(),id),history.end()); history.insert(history.begin(),id);
                if(history.size()>50) history.resize(50);
                if(join_lobby_direct(id)) { ui.manual_join_open=false; ImGui::CloseCurrentPopup(); }
                else { ui.manual_join_error=true; ui.manual_join_message=ui_message; }
            } else { ui.manual_join_error=true; ui.manual_join_message=room().query_result()==-2?"Steam 查询超时，请重试。":"大厅不存在或已失效。"; }
        }
        ImGui::BeginChild("manual_join_hint",ImVec2(0,66*current_scale),true);
        if(!ui.manual_join_message.empty()) ui_text::TextColored(ui.manual_join_error?ui_theme::color("Error"):ui_theme::color("Info"),"%s",ui.manual_join_message.c_str());
        ImGui::EndChild(); ImGui::SeparatorText("历史大厅 ID · 本次游戏");
        ImGui::BeginChild("manual_join_history");
        for(const auto id:ui.manual_join_history) {
            ImGui::BeginDisabled(ui.manual_join_pending);
            const auto label=std::to_string(id);
            const auto action=ui_list::ProfileChoice(label.c_str(),ui.manual_join_input==label,true);
            if(action!=ui_list::RowAction::None) ui.manual_join_input=label;
            if(action==ui_list::RowAction::Activate) start_manual_join(label);
            ImGui::EndDisabled();
        }
        if(ui.manual_join_history.empty()) ui_text::TextDisabled("暂无记录");
        ImGui::EndChild(); ImGui::EndPopup();
    }
}
bool join_server_direct(const GroupServer& server) {
    if(defer_native_entry([server]{join_server_direct(server);}))return true;
    if(host_server_match.active() || match_session.active() || channel_entry.busy()) return false;
    const auto address=server.address(); const auto url=std::wstring(L"steam://connect/")+std::wstring(address.begin(),address.end());
    if(reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32) {
        ui_message="无法打开 Steam 服务器链接。"; return false;
    }
    controller().stop(); matching_controller().stop(); set_overlay_visible(false); return true;
}
void request_lobby_match(Controller& state,std::uint64_t id) {
    if(!id || host_server_match.active() || ui.host_creating || ui.host_closing || channel_entry.busy()) return;
    if(!match_session.active()) {
        if(room().lobby() && !lobby_is_host() && !native_lobby_bridge.busy()) {
            if(!match_session.start(app_settings.matching)) return;
            ui.active_match_profile=ui.match_profile; ui.active_match_search=ui.match_profile.search;
            controller().stop(); state.stop();
            match_session.prioritize(room().lobby(),GetTickCount64());
            ui.match_lobby_entered=true; ui.match_membership_seen=true;
            save_matching_last();
        } else start_matching(state);
        if(!match_session.active() && !ui.match_start_pending) return;
    }
    ui.requested_match_lobby=id;
    ui.match_quality_started=false;
    const auto phase=match_session.phase();
    if(phase!=MatchPhase::Searching && phase!=MatchPhase::Candidate && phase!=MatchPhase::Idle) {
        if(match_session.interrupt()) disconnect_match_target(true);
    }
    ui.compact_reset=true; set_overlay_visible(false,HideReason::Compact);
    compact_visible.store(true);
}

bool host_settings_ready();
HostProfile current_host_profile();
bool update_host_gameplay(const HostProfile& profile);

void finish_matching(Controller& state) {
    game_connection_bridge.cancel_disconnect();
    state.stop();
    compact_visible.store(false);
    if (ui.active_match_profile.auto_close) close_all_plugin_windows();
}

void update_matching(Controller& state) {
    const auto now = GetTickCount64();
    const bool foreground_work = visible.load() || match_session.active() || host_server_match.active() || channel_entry.busy() ||
        ui.host_creating || ui.host_closing || native_lobby_bridge.busy() || channel_data().working() || static_cast<bool>(pending_native_entry);
    game_connection_bridge.poll(now, foreground_work ? 100 : 2000);
    game_connection = game_connection_bridge.snapshot();
    if (game_connection.fresh(now)) {
        if (game_connection.signon == 6 && ui.last_game_signon != 6 && (visible.load() || compact_visible.load())) release_task_mouse(now);
        ui.last_game_signon = game_connection.signon;
    }
    room().tick();
    lobby_context.update(game_connection,room().lobby(),room().host_permission(),
        host_server_match.active(),now,host_expected_server());
    if(lobby_context.context().role_changed || (lobby_is_host() && lobby_context.context().stage==LobbyStage::Waiting && match_session.active())) {
        if(match_session.active()) {
            state.stop(); match_session.stop(); ui.match_start_pending=false;
            ui.requested_match_lobby=0; game_connection_bridge.cancel_disconnect();
            ui.match_message="大厅权限已变化，请按当前身份操作。";
            set_overlay_visible(true);
        }
        // An active hosting task recovers its frozen lobby/settings below;
        // transient ownership/session changes must not terminate the queue.
        ui.force_group_server=false;
    }
    update_hosted_lobby(now);
    lobby_context.update(game_connection,room().lobby(),room().host_permission(),
        host_server_match.active(),now,host_expected_server());
    if(ui.restore_server_pending && !host_server_match.active() && !native_lobby_bridge.busy() && now>=ui.restore_server_next) {
        NativeLobbyRequest request; request.action=NativeLobbyAction::RestoreServer;
        native_lobby_bridge.request(request);
        ui.restore_server_next=now+2000;
    }
    // Record the active game's transport immediately; candidates in a lobby or
    // browser are not connections. Each visit schedules only one server refresh.
    if(const auto endpoint=ui.history_tracker.observe(game_connection,now))
        server_groups().record_played(endpoint->ip,endpoint->port,game_connection.signon>=2?game_connection.map:std::string{});
    if (ui.force_group_server && !room().lobby()) ui.force_group_server = false;
    if (ui.force_group_server && host_settings_ready()) {
        auto profile = current_host_profile();
        const auto wanted=ui.create_profile.server_source==0?"group":"dedicated";
        if (profile.server_type==wanted) ui.force_group_server=false;
        else { profile.server_type=wanted; if(update_host_gameplay(profile)) ui.force_group_server=false; }
    }
    if (!ui.host_creating && !ui.host_closing && game_connection.native_fresh(now) && now >= ui.room_observe_next) {
        ui.room_observe_next = now + 1000;
        const auto lobby = game_connection.identity.native_lobby;
        if (lobby && game_connection.native_session && room().lobby() != lobby) {
            std::string error;
            room().observe(lobby, error);
        } else if (!lobby && room().lobby() && !game_connection.native_session) room().forget();
    }
    if (ui.match_start_pending && !state.waiting()) start_matching(state);
    if (!match_session.active()) return;
    if (match_session.phase() == MatchPhase::Searching) {
        struct OrderCache { std::uint64_t revision=~0ULL; LobbySortColumn sort=LobbySortColumn::Id; bool descending=false; };
        static OrderCache order_cache;
        if(order_cache.revision!=state.catalog().revision() || order_cache.sort!=ui.match_sort || order_cache.descending!=ui.match_sort_descending) {
            std::vector<LobbyListRow> rows; for(const auto& item:state.catalog().records()) rows.push_back(make_lobby_list_row(item.second.lobby));
            sort_search_rows(rows,state,ui.match_sort,ui.match_sort_descending,ui.matching_steam_order); ui.match_order.clear();
            for(const auto& row:rows) ui.match_order.push_back(row.id);
            order_cache={state.catalog().revision(),ui.match_sort,ui.match_sort_descending};
        }
        const bool manual=ui.requested_match_lobby!=0;
        const bool offered=manual?match_session.prioritize(ui.requested_match_lobby,now):match_session.offer_next(ui.match_order,now,ui.active_match_profile.auto_join);
        if(offered) {
            ui.match_quality_started=false;
            ui.requested_match_lobby=0;
            if(state.running()) state.stop();
            request_game_menu();
            if(manual || ui.active_match_profile.auto_join) connect_match_candidate(true);
        }
        if (match_session.phase() == MatchPhase::Searching && !state.running() && !state.waiting()) {
            if (!state.start(true, ui.active_match_search, ui.active_match_profile.campaigns)) ui.match_message = state.status();
        }
    }
    if(match_session.phase()==MatchPhase::Candidate && ui.requested_match_lobby && match_session.prioritize(ui.requested_match_lobby,now)) {
        ui.requested_match_lobby=0; if(state.running()) state.stop(); connect_match_candidate(true);
    }
    if (room().enter_generation() != ui.match_enter_generation) {
        ui.match_enter_generation = room().enter_generation();
        if ((match_session.phase() == MatchPhase::Connecting || match_session.phase()==MatchPhase::InLobby || match_session.phase()==MatchPhase::Loading) && room().last_entered_lobby() == match_session.lobby()) {
            if (room().last_entered_result() != 1) {
                ui.match_message="Steam 拒绝加入（结果码 "+std::to_string(room().last_entered_result())+"），正在换房。";
                match_session.fail();
                disconnect_match_target();
            } else {
                ui.match_lobby_entered = true;
                ui.match_server_refresh = 0;
                ui.match_message = "Steam 大厅已加入，等待游戏连接。";
            }
        }
    }
    if (match_session.phase() == MatchPhase::Disconnecting) {
        const auto status = game_connection_bridge.disconnect_status();
        if (game_connection.fresh(now) && !native_lobby_bridge.busy() && !game_connection.native_session && (game_connection.disconnected() || (game_connection.background && game_connection.native_available))) {
            match_session.disconnected(true);
            match_connection.reset();
            game_connection_bridge.cancel_disconnect();
            ui.match_manual_disconnect = false;
            ui.match_message = "连接已断开，继续搜索。";
        } else if (status == DisconnectStatus::Refused || status == DisconnectStatus::Failed || now - ui.match_disconnect_started >= 5000) {
            game_connection_bridge.cancel_disconnect();
            match_session.disconnected(false);
            ui.match_manual_disconnect = true;
            ui.match_message = "未确认连接已断开，自动换房已暂停。";
            request_game_menu();
        }
        return;
    }
    if (match_session.lobby() && now >= ui.match_server_refresh) {
        state.lobby_server(match_session.lobby(), ui.match_server.ip, ui.match_server.port);
        ui.match_server_refresh = now + 1000;
    }
    match_observation = match_connection.observe(game_connection, ui.match_server, ui.match_lobby_entered, now);
    if(room().lobby()==match_session.lobby()) ui.match_membership_seen=true;
    if(match_observation.lobby_waiting && ui.match_membership_seen && room().lobby()!=match_session.lobby()) {
        // Steam explicitly lost membership; stale native fields must not hold InLobby forever.
        match_observation={}; match_observation.connection=ConnectionState::Disconnected;
        match_observation.target_confirmed=true; match_observation.no_active_connection=true;
    }
    if(match_observation.lobby_waiting && room().lobby()==match_session.lobby() && !game_connection.native_host && game_connection.native_session!=ui.match_ready_session &&
       now>=ui.match_ready_next && ui.match_ready_attempts<3 && !native_lobby_bridge.busy()) {
        NativeLobbyRequest request; request.action=NativeLobbyAction::Ready;
        request.session=game_connection.native_session; request.lobby=match_session.lobby();
        if(native_lobby_bridge.request(request)) { ++ui.match_ready_attempts; ui.match_ready_next=now+1500; }
    }
    const auto old_phase=match_session.phase();
    const auto event = match_session.update(now, match_observation);
    if(match_session.phase()==MatchPhase::Assessing && old_phase!=MatchPhase::Assessing) release_task_mouse(now);
    if(match_session.phase()==MatchPhase::Assessing) ui.match_quality_started=true;
    if (event == MatchEvent::NeedsDecision) {
        ui.match_message = "连接归属或质量信息不完整，请选择继续游玩或换房。";
        request_game_menu();
    }
    if (event == MatchEvent::NeedsDisconnect) {
        diagnostic("Matching connection ended after "+std::to_string(now-ui.match_connect_started)+" ms; lobby "+std::to_string(match_session.lobby()));
        disconnect_match_target();
    }
    if (event == MatchEvent::Accepted) {
        finish_matching(state);
    }
}

void draw_match_details(const Controller& state) {
    if (match_session.phase() == MatchPhase::Candidate) {
        const auto found = state.catalog().records().find(match_session.lobby());
        if (found != state.catalog().records().end()) {
            const auto& lobby = found->second.lobby;
            if (!matching_candidate(lobby)) ui_text::TextWrapped("提示：大厅声明的地图与所选地图不同，信息可能已变化。");
            const auto players = lobby.value("Members:numPlayers");
            const auto slots = lobby.value("Members:numSlots");
            int player_count = 0, slot_count = 0;
            const auto parsed_players = std::from_chars(players.data(), players.data() + players.size(), player_count);
            const auto parsed_slots = std::from_chars(slots.data(), slots.data() + slots.size(), slot_count);
            if (!players.empty() && !slots.empty() && parsed_players.ec == std::errc{} && parsed_slots.ec == std::errc{} &&
                parsed_players.ptr == players.data() + players.size() && parsed_slots.ptr == slots.data() + slots.size() &&
                slot_count > 0 && player_count >= slot_count) ui_text::TextWrapped("提示：大厅声明人数已满，信息可能过期。");
            if (lobby.install_state == InstallState::NotInstalled) ui_text::TextWrapped("提示：此附加战役可能未安装。");

        }
        if (!game_connection.fresh(GetTickCount64())) ui_text::TextWrapped("尚未确认当前连接；点击加入大厅会交给游戏切换大厅。");
        else if (!game_connection.disconnected()) ui_text::TextWrapped("当前游戏已有连接；点击加入大厅会尝试切换到候选大厅。");
    } else if (match_session.phase() == MatchPhase::NeedsDecision && ui.match_manual_disconnect) {
        ui_text::TextWrapped("确认已退出上次连接后，再继续搜索。");
    }
}

std::vector<const char*> match_action_labels(bool open_button=false) {
    std::vector<const char*> labels;
    const auto phase=match_session.phase();
    if(phase==MatchPhase::Candidate) labels={"加入大厅","跳过大厅","停止匹配"};
    else if(phase==MatchPhase::NeedsDecision) labels=ui.match_manual_disconnect?
        std::vector<const char*>{"退出并换房","已退出，继续","停止匹配"}:
        std::vector<const char*>{"继续游玩","退出并换房","停止匹配"};
    else if(match_session.active() || ui.match_start_pending) {
        if(match_session.lobby() && (phase==MatchPhase::Connecting || phase==MatchPhase::InLobby || phase==MatchPhase::Loading)) labels.push_back("跳过大厅");
        labels.push_back("停止匹配");
    }
    if(open_button) labels.push_back("打开窗口");
    return labels;
}
void draw_match_actions(Controller& state,bool open_button=false) {
    bool first=true;
    const auto button=[&](const char* label){return task_button(label,first);};
    if (match_session.phase() == MatchPhase::Candidate) {
        if (button("加入大厅")) {
            connect_match_candidate();
        }
        if(button("跳过大厅")) {
            const auto id=match_session.lobby();
            if(match_session.skip()) { ui.match_message="已跳过大厅 "+std::to_string(id)+"，本次匹配不再自动选择。"; }
        }
        if (button("停止匹配")) stop_matching(state);
    } else if (match_session.phase() == MatchPhase::NeedsDecision) {
        if (ui.match_manual_disconnect) {
            if (button("退出并换房")) { match_session.fail(); disconnect_match_target(true); }
            if (button("已退出，继续")) {
                const auto now=GetTickCount64();
                if(!game_connection.fresh(now) || !game_connection.native_fresh(now)) ui.match_message="等待游戏确认已退出当前连接。";
                else if(game_connection.native_session || (!game_connection.disconnected() && !game_connection.background)) ui.match_message = "游戏仍有连接，请先退出或停止匹配。";
                else {
                    match_session.confirm_disconnected();
                    match_connection.reset();
                    game_connection_bridge.cancel_disconnect();
                    ui.match_manual_disconnect = false;
                    ui.match_message.clear();
                }
            }
        } else {
            if (button("继续游玩")) { match_session.continue_playing(); finish_matching(state); }
            if (button("退出并换房")) {
                match_session.fail();
                disconnect_match_target(true);
            }
        }
        if (button("停止匹配")) stop_matching(state);
    } else if(match_session.active() || ui.match_start_pending) {
        if(match_session.lobby() && (match_session.phase()==MatchPhase::Connecting || match_session.phase()==MatchPhase::InLobby || match_session.phase()==MatchPhase::Loading)) {
            if(button("跳过大厅")) { ui.requested_match_lobby=0; match_session.fail(); disconnect_match_target(true); }
        }
        if(button("停止匹配")) stop_matching(state);
    }
    if(open_button && button("打开窗口")) set_overlay_visible(true);
}

// --- 原生房主流程：玩法同步与逐台服务器预约 ---
bool host_settings_ready() {
    return lobby_is_host() && native_host_lobby_ready(game_connection, room().lobby(), GetTickCount64()) &&
        game_connection.native_gameplay && !ui.host_creating && !ui.host_closing && !native_lobby_bridge.busy() && !ui.pending_host_profile && !host_server_match.active();
}

const char* host_settings_block_reason() {
    if (host_server_match.active()) return "创建大厅匹配中，请先取消匹配再修改设置";
    if (ui.host_creating) return "等待大厅创建完成";
    if (ui.host_closing) return "正在离开大厅";
    if (native_lobby_bridge.busy()) return "正在更新原生大厅设置";
    if (ui.pending_host_profile) return "等待原生大厅设置同步";
    if (!lobby_is_host()) return "只有房主可以修改玩法";
    if (!game_connection.native_fresh(GetTickCount64())) return "等待原生大厅状态采样";
    if (game_connection.identity.native_lobby != room().lobby()) return "等待游戏确认同一大厅";
    if (game_connection.native_game_started) return "游戏已开始，返回大厅后修改";
    if (!game_connection.native_host || game_connection.native_state != 2) return "等待原生房主大厅就绪";
    if (!game_connection.native_gameplay) return "暂未读到原生大厅玩法";
    return "";
}

HostProfile host_local_options(HostProfile profile) {
    profile.group_servers=ui.create_profile.group_servers; profile.other_servers=ui.create_profile.other_servers;
    profile.server_source=ui.create_profile.server_source; profile.auto_close=ui.create_profile.auto_close;
    profile.observe_quality=ui.create_profile.observe_quality; return profile;
}
HostProfile current_host_profile() {
    if(host_server_match.active()) return ui.host_match_profile;
    if (ui.pending_host_profile) {
        return host_local_options(*ui.pending_host_profile);
    }
    if (game_connection.native_fresh(GetTickCount64()) && game_connection.identity.native_lobby == room().lobby() && game_connection.native_gameplay) {
        return host_local_options(*game_connection.native_gameplay);
    }
    auto profile = ui.create_profile;
    const auto field = [](std::string value) { for (auto& ch : value) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A'; return value; };
    if (!room().value("Game:mode").empty()) profile.mode = field(room().value("Game:mode"));
    if (!room().value("Game:difficulty").empty()) profile.difficulty = field(room().value("Game:difficulty"));
    if (!room().value("Game:campaign").empty()) profile.host_campaign = room().value("Game:campaign");
    if (!room().value("Options:server").empty()) profile.server_type = field(room().value("Options:server"));
    if (profile.server_type == "listen") profile.server_type = "local";
    return profile;
}

bool update_host_gameplay(const HostProfile& profile) {
    if (!host_settings_ready()) { ui.match_message = host_settings_block_reason(); return false; }
    NativeLobbyRequest request;
    request.action = NativeLobbyAction::Update; request.profile = profile;
    request.session = game_connection.native_session; request.lobby = room().lobby();
    if (!native_lobby_bridge.request(request)) return false;
    ui.pending_host_profile = profile; ui.host_loaded_name = "临时配置";
    ui.host_update_lobby = room().lobby();
    ui.match_message = "正在更新原生大厅玩法。";
    ui.host_update_status = ui.match_message;
    return true;
}

const std::vector<CampaignChapter>* host_chapters(const HostProfile& profile) {
    for (const auto* details : {&ui.official_campaign_details, &ui.match_campaign_details}) {
        for (const auto& entry : *details) if (_stricmp(entry.second.id.c_str(), profile.host_campaign.c_str()) == 0) {
            return campaign_chapters(entry.second, profile.mode);
        }
    }
    return nullptr;
}

void reset_host_chapter(HostProfile& profile) {
    const auto* chapters = host_chapters(profile);
    profile.chapter = chapters && !chapters->empty() ? chapters->front().number : 1;
}

bool create_hosted_lobby(Controller& state, HostProfile profile) {
    if(defer_native_entry([target=&state,profile]{create_hosted_lobby(*target,profile);}))return true;
    if(channel_entry.busy()) { ui.match_message="请先结束大厅频道的入厅检查。"; return false; }
    if (room().lobby() || ui.host_creating || ui.host_closing || native_lobby_bridge.busy()) {
        ui.match_message = "请先离开当前大厅。"; return false;
    }
    if (match_session.active()) stop_matching(state); else { match_session.stop(); if(state.running()) state.stop(); }
    std::string error;
    if (!room().listen(error)) { ui.match_message = error; return false; }
    NativeLobbyRequest request; request.profile = profile;
    if(host_server_match.active()) request.task_generation=host_server_match.generation();
    if (!native_lobby_bridge.request(request)) { ui.match_message = "原生大厅操作尚未结束。"; return false; }
    ui.create_profile = profile; ui.host_profile = profile;
    ui.host_session = 0; ui.host_lobby = 0; ui.host_update_lobby = 0;
    ui.pending_host_profile.reset(); ui.force_group_server = false;
    if (!host_server_match.active()) ui.host_match_message.clear();
    ui.host_update_status.clear();
    ui.host_started = GetTickCount64(); ui.host_adopt_next = 0;
    ui.host_creating = true; ui.host_cancel = false; ui.match_message = "正在创建原生公开大厅。";
    save_hosting_last();
    return true;
}

void create_default_lobby(Controller& state) {
    if(create_hosted_lobby(state,ui.default_host_profile)) {
        ui.host_loaded_name="默认玩法";
        ui.host_selected=default_profile_selection;
    }
}

std::vector<std::string>& chosen_servers(HostProfile& profile);
void complete_host_task(bool success, const std::string& message) {
    if(success) { if(host_server_match.phase()!=HostMatchPhase::Complete) host_server_match.accept(); }
    else if(host_server_match.active()) host_server_match.stop();
    native_lobby_bridge.set_task_generation(host_server_match.generation());
    game_connection_bridge.cancel_disconnect(); host_connection.reset();
    ui.host_match_next=false;
    ui.host_action.reset(); ui.host_creating=false; ui.host_cancel=false; ui.force_group_server=false;
    ui.host_identity_error.clear(); ui.host_unknown_since=0; ui.host_waiting_sample=false;
    ui.host_match_message=message; ui.restore_server_pending=true; ui.restore_server_next=0;
    compact_visible.store(false);
    if(success) ui.host_success_pending=true;
    else if(!ui.host_close_after_stop) set_overlay_visible(true);
    if(ui.host_close_after_stop) close_all_plugin_windows();
    ui.host_close_after_stop=false;
}

void request_host_action(HostTaskAction action,const std::string& reason,bool retry_current) {
    if(!host_server_match.active()) return;
    const auto allowed=host_server_match.actions();
    if(reason.empty() && std::find(allowed.begin(),allowed.end(),action)==allowed.end()) return;
    if(action==HostTaskAction::Close || action==HostTaskAction::CancelPlugin || action==HostTaskAction::StopOnly) {
        ui.host_close_after_stop=action==HostTaskAction::Close;
        complete_host_task(false,action==HostTaskAction::CancelPlugin?"插件任务已停止，原生游戏流程保持当前状态。":"任务已停止，当前连接保持不变。");
        return;
    }
    if(action==HostTaskAction::ContinuePlaying) { complete_host_task(true,"已选择继续游玩，任务完成。"); return; }
    if(ui.host_action) {
        // A player may stop an automatic recovery already in progress. Reuse
        // its serialized cleanup; do not queue a second disconnect or switch.
        if(reason.empty() && (action==HostTaskAction::CancelSearch || action==HostTaskAction::DisconnectAndStop)) {
            ui.host_action=action; ui.host_match_next=false; set_overlay_visible(true);
        }
        return;
    }
    ui.host_action=action;
    ui.host_match_next=!retry_current && (action==HostTaskAction::Skip || action==HostTaskAction::Switch);
    ui.host_recovery_reason=reason;
    if(ui.host_match_next) {
        ui.host_recovery_reason=reason.empty()?(action==HostTaskAction::Skip?"手动跳过服务器":"手动换服"):reason;
        host_server_match.blacklist_target(ui.host_recovery_reason);
    }
    ui.host_recovery_started=GetTickCount64(); ui.host_retry_after=0;
    // Cancel queued Start/Update calls immediately. A late native return cannot
    // advance this new cancellation generation or launch the following target.
    host_server_match.cancel_attempt(ui.host_recovery_started);
    native_lobby_bridge.set_task_generation(host_server_match.generation());
    if(reason.empty()) set_overlay_visible(true);
}

void begin_host_server_match(const std::vector<const GroupServer*>& rows,std::uint64_t preferred=0) {
    if(channel_entry.busy()) return;
    const auto plan=plan_host_start(current_host_profile(),rows,preferred);
    const bool double_ready=preferred && lobby_is_host() && !ui.host_creating && !ui.host_closing &&
        native_host_lobby_ready(game_connection,room().lobby(),GetTickCount64());
    if(match_session.active() || (!host_settings_ready() && !double_ready)) return;
    const auto now=GetTickCount64();
    const bool started=plan.native_start?host_server_match.start_native(now,app_settings.matching.connect_seconds,
        app_settings.matching.loading_seconds,plan.profile.server_type=="local"):
        host_server_match.start(plan.servers,now,app_settings.matching.connect_seconds,app_settings.matching.loading_seconds);
    if(!started) { ui.host_match_message="当前筛选下没有可用的已选服务器，请检查列表与勾选。"; return; }
    ui.default_host_profile=plan.profile;
    std::string default_error;
    if(!save_host_profile(default_profile_path(true),ui.default_host_profile,default_error,SaveMode::Deferred))
        ui_message="默认建房配置保存失败："+default_error;
    host_server_match.set_server_type(plan.profile.server_type);
    native_lobby_bridge.set_task_generation(host_server_match.generation());
    auto quality=app_settings.matching; quality.quality_seconds=app_settings.host_quality_seconds;
    host_server_match.set_quality(plan.profile.observe_quality?std::optional<MatchSettings>(quality):std::nullopt);
    controller().stop(); matching_controller().stop();
    ui.host_frozen_servers.clear(); ui.host_frozen_rows.clear();
    // Freeze only list columns and identity; player/rule payloads can be large
    // and are not needed in the hosting picker.
    ui.host_frozen_servers.reserve(rows.size());
    for(const auto* item:rows) {
        GroupServer copy;
        copy.ip=item->ip; copy.port=item->port; copy.query_port=item->query_port; copy.steam_id=item->steam_id;
        copy.name=item->name; copy.display_name=item->display_name; copy.map=item->map;
        copy.mode=item->mode; copy.difficulty=item->difficulty; copy.refreshed=item->refreshed;
        copy.players=item->players; copy.capacity=item->capacity; copy.ping=item->ping; copy.favorite=item->favorite;
        ui.host_frozen_servers.push_back(std::move(copy));
    }
    for(const auto& item:ui.host_frozen_servers) ui.host_frozen_rows.push_back(&item);
    ui.host_frozen_source=static_cast<ServerSource>(plan.profile.server_source);
    const auto& view=ui.server_views[plan.profile.server_source];
    ui.host_frozen_sort=view.sort; ui.host_frozen_descending=view.descending;
    ui.host_match_profile=plan.profile; ui.host_match_session=game_connection.native_session; ui.host_match_lobby=room().lobby();
    ui.host_match_next=false;
    ui.host_action.reset(); ui.host_retry_after=now; ui.host_recovery_started=now;
    ui.host_native_attempt_seen=false;
    ui.host_unknown_since=0; ui.host_identity_error.clear(); ui.host_evidence_after=0; ui.host_waiting_sample=false;
    ui.host_recovery_reason.clear();
    ui.host_success_pending=false; ui.host_close_after_stop=false;
    ui.settings_open=false; ui.host_match_message=plan.native_start?"已交由原生大厅寻找服务器。":"已按当前列表排序建立服务器队列。";
    ui.compact_reset=true; ui.host_window_closed=false; ui.restore_server_pending=true; ui.match_message.clear();
    if(preferred) set_overlay_visible(false,HideReason::Compact);
}

// Every automatic failure follows one path: end the current attempt, restore
// a native host lobby, then advance (or retry local within its original deadline).
// Recovery has no global timeout; only an exhausted finite queue ends the task.
void recover_host_task(const std::string& reason,bool retry_current) {
    if(!host_server_match.active() || ui.host_action || host_server_match.phase()==HostMatchPhase::Waiting) return;
    const auto now=GetTickCount64();
    retry_current=retry_current || (host_server_match.local() && !host_server_match.expired(now));
    const auto failure=reason.empty()?std::string("原生大厅状态异常"):reason;
    ui.host_match_message=failure+" 正在恢复大厅。";
    request_host_action(HostTaskAction::Switch,failure,retry_current);
}

void finish_host_transition(std::uint64_t now) {
    const bool resume=ui.host_action==HostTaskAction::Skip || ui.host_action==HostTaskAction::Switch;
    game_connection_bridge.cancel_disconnect(); host_connection.reset();
    if(!resume) { complete_host_task(false,"已取消搜索，任务已结束。"); return; }
    host_server_match.cancelled(now,true);
    // Keep the failed target and pending advance until a lobby is actually
    // restored. Even the last failed server returns to the lobby before ending.
    ui.host_action.reset();
    ui.host_identity_error.clear();
    ui.host_retry_after=now+1000; ui.host_recovery_started=now; ui.host_unknown_since=0;
    ui.host_match_message="正在恢复大厅，随后继续本轮任务。";
    ui.host_native_attempt_seen=false;
}

void update_host_transition(std::uint64_t now) {
    const bool transport=game_connection.fresh(now) && game_connection.sampled_ms>=ui.host_evidence_after;
    const bool no_transport=transport && (game_connection.disconnected() || game_connection.background);
    const auto current_lobby=game_connection.identity.native_lobby;
    const bool ready=game_connection.sampled_ms>=ui.host_evidence_after && !game_connection.native_search_failed &&
        native_host_lobby_ready(game_connection,current_lobby,now);
    if(game_session_closed(game_connection,now) || (ready && no_transport)) { finish_host_transition(now); return; }
    if(native_lobby_bridge.busy()) return;
    const auto status=game_connection_bridge.disconnect_status();
    // Loading can block the game thread. Keep one queued command, rather than
    // dropping it or issuing another connection before it has executed.
    if(status==DisconnectStatus::Pending || now<ui.host_retry_after) return;
    if((status==DisconnectStatus::Executed || status==DisconnectStatus::AlreadyDisconnected) && !transport) {
        // The game-thread command completed but telemetry is unavailable.
        // Native Create still validates the real session/transport before use.
        finish_host_transition(now); return;
    }
    ui.host_retry_after=now+1000;
    if(no_transport && game_connection.native_fresh(now) && game_connection.native_session) {
        NativeLobbyRequest request; request.session=game_connection.native_session; request.lobby=current_lobby;
        request.task_generation=host_server_match.generation();
        const bool cancellable=game_connection.native_host &&
            (game_connection.native_state==2 || game_connection.native_state==3 || game_connection.native_state==5);
        // First preserve the same lobby; a failed/unknown cancellation falls
        // back to the game's full leave flow, without requiring a player click.
        request.action=cancellable && now-ui.host_recovery_started<3000?NativeLobbyAction::Cancel:NativeLobbyAction::Leave;
        if(native_lobby_bridge.request(request)) return;
    }
    // Starting this task authorizes automatic cleanup of failed/unknown current
    // attempts too. Identity-only disconnect guards must not strand the queue.
    game_connection_bridge.request_disconnect_current();
}

void resume_host_task(std::uint64_t now) {
    ui.host_match_session=game_connection.native_session; ui.host_match_lobby=game_connection.identity.native_lobby;
    ui.host_session=ui.host_match_session; ui.host_lobby=ui.host_match_lobby;
    if(ui.host_match_next || (host_server_match.local() && host_server_match.timed_phase() && !host_server_match.remaining_ms(now))) {
        if(!host_server_match.advance(now)) {
            const auto message=host_server_match.local()?std::string("本地开局失败，任务已结束。"):
                "已尝试 "+std::to_string(host_server_match.count())+" 台服务器，没有可用服务器，任务已结束。";
            complete_host_task(false,message+(ui.host_recovery_reason.empty()?"":" 原因："+ui.host_recovery_reason)); return;
        }
    } else host_server_match.retry(now);
    native_lobby_bridge.set_task_generation(host_server_match.generation());
    game_connection_bridge.cancel_disconnect(); host_connection.reset();
    ui.host_match_next=ui.host_creating=false;
    ui.host_unknown_since=0; ui.host_waiting_sample=false; ui.host_identity_error.clear();
    ui.host_evidence_after=game_connection.sampled_ms; ui.host_retry_after=now+1000;
    ui.host_match_message="大厅已恢复，继续本轮任务。";
}

void update_host_recovery(std::uint64_t now) {
    if(native_lobby_bridge.busy() || now<ui.host_retry_after) return;
    const bool transport=game_connection.fresh(now) && game_connection.sampled_ms>=ui.host_evidence_after;
    const bool native=game_connection.native_fresh(now) && game_connection.sampled_ms>=ui.host_evidence_after;
    const bool no_transport=transport && (game_connection.disconnected() || game_connection.background);
    const auto lobby=game_connection.identity.native_lobby;
    const bool ready=native && !game_connection.native_search_failed && native_host_lobby_ready(game_connection,lobby,now);
    if(ready && no_transport) {
        std::string error;
        if(room().lobby()==lobby && room().local_owner()) { resume_host_task(now); return; }
        if(room().adopt(lobby,ui.host_match_profile,error)) { resume_host_task(now); return; }
        ui.host_match_message=error+" 正在重新同步大厅。";
        // Give Steam a short synchronization grace, then recreate instead of
        // stopping indefinitely on inconsistent membership/permissions.
        if(now-ui.host_recovery_started<3000) { ui.host_retry_after=now+1000; return; }
    }
    if(ui.host_creating && now-ui.host_started<30000) return;
    if(ui.host_creating) {
        ui.host_creating=false;
        ui.host_match_message="大厅创建超时，正在重新恢复。";
    }
    const auto status=game_connection_bridge.disconnect_status();
    if(status==DisconnectStatus::Pending) return;
    ui.host_retry_after=now+1000;
    if(native && game_connection.native_session) {
        if(!no_transport && transport) {
            game_connection_bridge.request_disconnect_current(); return;
        }
        NativeLobbyRequest request; request.action=NativeLobbyAction::Leave;
        request.session=game_connection.native_session; request.lobby=lobby; request.task_generation=host_server_match.generation();
        native_lobby_bridge.request(request); return;
    }
    if(!no_transport && (!transport || !game_connection.disconnected())) {
        if(transport || (status!=DisconnectStatus::Executed && status!=DisconnectStatus::AlreadyDisconnected)) {
            game_connection_bridge.request_disconnect_current(); return;
        }
    }
    // No usable lobby: recreate from the frozen task profile. A failed Create
    // is retried after one second; it never resets the target's phase deadline.
    room().forget(); ui.host_session=0; ui.host_lobby=0; ui.host_closing=false;
    create_hosted_lobby(matching_controller(),ui.host_match_profile);
}

void update_host_server_match(std::uint64_t now) {
    if(!host_server_match.active()) return;
    if(ui.host_action) { update_host_transition(now); return; }
    if(host_server_match.phase()==HostMatchPhase::Waiting) { update_host_recovery(now); return; }
    const bool fresh=game_connection.fresh(now) && game_connection.native_fresh(now) && game_connection.sampled_ms>=ui.host_evidence_after;
    if(fresh) host_server_match.observe_current_connection(server_response_observed(game_connection,now),game_connection.signon>=2);
    if(!ui.host_identity_error.empty()) {
        const auto reason=std::move(ui.host_identity_error); ui.host_identity_error.clear(); recover_host_task(reason); return;
    }
    // Lobby loss has priority over target/quality checks in every task phase.
    if(fresh && (game_session_closed(game_connection,now) || !game_connection.native_session || !game_connection.identity.native_lobby)) {
        recover_host_task("原生大厅已结束",host_server_match.phase()==HostMatchPhase::Preparing && !host_server_match.timed_phase()); return;
    }
    const bool same_lobby=fresh && game_connection.native_session==ui.host_match_session &&
        game_connection.identity.native_lobby==ui.host_match_lobby;
    const bool permission=same_lobby && (host_server_match.admitted() ||
        (game_connection.native_host && lobby_context.context().role==LobbyRole::Host));
    const bool native_progress=game_connection.native_state==2 || game_connection.native_state==3 ||
        game_connection.native_state==5 || (!game_connection.background && game_connection.identity.channel && game_connection.signon>0);
    const bool gameplay_known=host_server_match.phase()!=HostMatchPhase::Preparing || game_connection.native_gameplay.has_value();
    if(!fresh || !permission || !native_progress || !gameplay_known) {
        if(!ui.host_unknown_since) ui.host_unknown_since=now;
        ui.host_waiting_sample=true;
        const bool expired=host_server_match.expired(now) || host_server_match.observe(MatchObservation{},now)==MatchEvent::NeedsDisconnect;
        // Normal map loading can temporarily block game-thread sampling. Its
        // existing fixed deadline keeps counting; never turn that into a pause
        // or an extra two-second loading timeout.
        const bool timed_sample_gap=!fresh && host_server_match.timed_phase() && host_server_match.phase()!=HostMatchPhase::Assessing;
        if(expired || (!timed_sample_gap && now-ui.host_unknown_since>=2000)) recover_host_task(!fresh?"游戏状态暂时无法读取":
            !permission?"大厅会话或权限已变化":!gameplay_known?"大厅玩法暂时无法读取":"原生找服或连接状态异常");
        return;
    }
    ui.host_unknown_since=0; ui.host_waiting_sample=false;
    ServerEndpoint endpoint{static_cast<std::uint32_t>(host_server_match.target()>>16),static_cast<std::uint16_t>(host_server_match.target())};
    const auto phase=host_server_match.phase();
    if(game_connection.native_search_failed && !host_server_match.admitted() && (game_connection.disconnected() || game_connection.background)) {
        recover_host_task("原生搜索失败"); return;
    }
    const bool watching_target=phase==HostMatchPhase::NativeSearch || phase==HostMatchPhase::Connecting ||
        phase==HostMatchPhase::Loading || phase==HostMatchPhase::Assessing;
    if(host_server_match.native_start() && !host_server_match.local() && watching_target) {
        ServerEndpoint found;
        if(!game_connection.background && game_connection.native_game_started) found=game_connection.identity.server;
        if(!found.valid()) matching_controller().lobby_server(ui.host_match_lobby,found.ip,found.port);
        const bool connecting=!game_connection.background && game_connection.identity.channel;
        if(found.valid() && (!(found==ui.host_previous_native_endpoint) || game_connection.native_state==5 || game_connection.native_game_started || connecting)) {
            const auto key=(static_cast<std::uint64_t>(found.ip)<<16)|found.port;
            if(!host_server_match.bind_target(key,now)) {
                recover_host_task(host_server_match.blacklisted(key)?"原生搜索返回本轮已失败服务器":"原生目标地址发生变化"); return;
            }
            endpoint=found;
        }
    }
    if(!host_server_match.local() && endpoint.valid() && !game_connection.background && game_connection.identity.channel &&
       game_connection.identity.server.valid() && !(game_connection.identity.server==endpoint)) {
        recover_host_task("实际连接与本轮目标不一致"); return;
    }
    const auto observation=host_connection.observe(game_connection,endpoint,true,now);
    const auto event=host_server_match.observe(observation,now);
    if(host_server_match.phase()==HostMatchPhase::Assessing && phase!=HostMatchPhase::Assessing) release_task_mouse(now);
    if(event==MatchEvent::Accepted) { complete_host_task(true,"已进入服务器，建房任务完成。"); return; }
    if(event==MatchEvent::NeedsDisconnect) {
        const auto reason=host_server_match.expired(now)?(phase==HostMatchPhase::Loading?"地图加载超时":"服务器连接超时"):
            observation.timing_out?"连接超时":observation.connection==ConnectionState::Disconnected?"连接已断开":
            host_server_match.quality().valid_metrics()<2 && phase==HostMatchPhase::Assessing && !host_server_match.remaining_ms(now)?
            "有效网络指标不足":"连接或网络质量异常";
        recover_host_task(reason); return;
    }
    if(native_lobby_bridge.busy()) return;
    const bool ready=!game_connection.native_search_failed && native_host_lobby_ready(game_connection,ui.host_match_lobby,now);
    if(game_connection.native_state!=2 || game_connection.native_game_started) ui.host_native_attempt_seen=true;
    if(ui.host_native_attempt_seen && ready && phase!=HostMatchPhase::Preparing && phase!=HostMatchPhase::Starting &&
       (game_connection.disconnected() || game_connection.background)) {
        recover_host_task("原生找服或预约已返回等待大厅"); return;
    }
    if(phase==HostMatchPhase::NativeSearch && ready && !ui.host_native_attempt_seen && now>=ui.host_retry_after+3000) {
        recover_host_task("开局后未启动原生搜索"); return;
    }
    if(phase==HostMatchPhase::Preparing && ready && now>=ui.host_retry_after) {
        const auto& frozen=ui.host_match_profile;
        const auto& actual=game_connection.native_gameplay;
        if(!actual || _stricmp(actual->mode.c_str(),frozen.mode.c_str()) || _stricmp(actual->difficulty.c_str(),frozen.difficulty.c_str()) ||
           _stricmp(actual->host_campaign.c_str(),frozen.host_campaign.c_str()) || actual->chapter!=frozen.chapter || actual->server_type!=frozen.server_type) {
            NativeLobbyRequest update; update.action=NativeLobbyAction::Update; update.profile=frozen;
            update.session=ui.host_match_session; update.lobby=ui.host_match_lobby; update.task_generation=host_server_match.generation();
            if(native_lobby_bridge.request(update)) ui.host_retry_after=now+1000;
            return;
        }
        NativeLobbyRequest request; request.action=host_server_match.native_start()?NativeLobbyAction::Start:NativeLobbyAction::GroupStart;
        request.profile=frozen; request.session=ui.host_match_session; request.lobby=ui.host_match_lobby;
        request.server=endpoint; request.task_generation=host_server_match.generation();
        matching_controller().lobby_server(ui.host_match_lobby,ui.host_previous_native_endpoint.ip,ui.host_previous_native_endpoint.port);
        host_connection.arm(game_connection,now,ui.host_match_lobby,host_server_match.local(),true);
        ui.host_native_attempt_seen=false;
        if(native_lobby_bridge.request(request)) {
            host_server_match.requesting(now); ui.host_retry_after=now+1000; ui.host_match_message="已发起开局，等待游戏连接。";
        }
    }
}
void draw_host_match_status() {
    ImGui::SeparatorText("创建大厅任务");
    const auto& context=lobby_context.context();
    const auto phase=host_server_match.phase();
    const char* stage=context.stage==LobbyStage::Abnormal?"异常状态":host_server_match.admitted()?"入服状态":"等待状态";
    const auto target=host_server_match.target();
    const auto found=std::find_if(ui.host_frozen_servers.begin(),ui.host_frozen_servers.end(),[&](const GroupServer& item){return item.key()==target;});
    const auto cached=server_groups().records().find(target);
    const auto* server=found!=ui.host_frozen_servers.end()?&*found:cached!=server_groups().records().end()?&cached->second:nullptr;
    const auto accent=ui_theme::color(context.stage==LobbyStage::Abnormal?"Error":phase==HostMatchPhase::Waiting?"Warning":"Info");
    // Align just this task summary. The gameplay columns, network cards and
    // full countdown below keep their existing layout.
    if(ImGui::BeginTable("host_task_summary",2,ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("项目",ImGuiTableColumnFlags_WidthFixed,ImGui::CalcTextSize("进度").x+8*current_scale);
        ImGui::TableSetupColumn("内容",ImGuiTableColumnFlags_WidthStretch);
        const auto field=[](const char* label,const std::string& value,const ImVec4& color) {
            ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ui_text::TextDisabled("%s",label);
            ImGui::TableSetColumnIndex(1); ImGui::PushStyleColor(ImGuiCol_Text,color);
            ui_text::TextWrapped("%s",value.c_str()); ImGui::PopStyleColor();
        };
        std::string progress=host_phase_name(phase);
        if(!host_server_match.native_start()) progress+=" · "+std::to_string(host_server_match.index()+1)+" / "+std::to_string(host_server_match.count())+" 台";
        field("进度",progress,accent);
        field("状态",std::string(stage)+" · "+(context.role==LobbyRole::Host?"房主":context.role==LobbyRole::Member?"成员":"确认权限中"),ImGui::GetStyleColorVec4(ImGuiCol_Text));
        if(server && !server->name.empty()) field("目标",server_display_name(*server),ImGui::GetStyleColorVec4(ImGuiCol_Text));
        if(target) field("地址",endpoint_text({static_cast<std::uint32_t>(target>>16),static_cast<std::uint16_t>(target)}),ImGui::GetStyleColorVec4(ImGuiCol_Text));
        ImGui::EndTable();
    }
    const bool repeated=ui.host_match_message=="等待服务器接受原生大厅预约。" ||
        ui.host_match_message=="已取得新采样，继续确认本轮连接。" || ui.host_match_message=="已确认本轮服务器响应，继续检查连接。";
    if(!repeated && !ui.host_match_message.empty() && (phase!=HostMatchPhase::Assessing ||
       context.stage==LobbyStage::Abnormal || ui.host_waiting_sample)) {
        ImGui::PushStyleColor(ImGuiCol_Text,phase==HostMatchPhase::Waiting || context.stage==LobbyStage::Abnormal?accent:ui_theme::color("Muted"));
        ui_text::TextWrapped("%s",ui.host_match_message.c_str()); ImGui::PopStyleColor();
    }
    if(host_server_match.timed_phase() && host_server_match.phase()!=HostMatchPhase::Waiting && host_server_match.phase()!=HostMatchPhase::Cancelling) {
        const auto duration=host_server_match.duration_ms(),remaining=host_server_match.remaining_ms(GetTickCount64());
        char label[96]{}; std::snprintf(label,sizeof(label),"%s %llu 秒",host_server_match.phase()==HostMatchPhase::Assessing?"观察剩余":"等待剩余",
            static_cast<unsigned long long>((remaining+999)/1000));
        ImGui::ProgressBar(duration?static_cast<float>(remaining)/duration:0,ImVec2(-1,0),label);
    } else draw_wait_progress("搜索与恢复中...");
}
float host_actions_height(float width,bool open_button) {
    std::vector<const char*> labels;
    for(const auto action:host_server_match.actions()) labels.push_back(host_action_name(action));
    if(open_button) labels.push_back("打开窗口");
    return task_actions_height(labels,width);
}
void draw_host_match_actions(bool open_button=false) {
#ifdef LOBBYSCREENING_UI_FIXTURE
    fixture_host_actions=0;
    fixture_host_enabled_actions=0;
#endif
    bool first=true;
    for(const auto action:host_server_match.actions()) {
        const bool stopping=action==HostTaskAction::Close || action==HostTaskAction::CancelPlugin ||
            action==HostTaskAction::StopOnly || action==HostTaskAction::CancelSearch || action==HostTaskAction::DisconnectAndStop;
        const bool disabled=ui.host_action.has_value() && !stopping;
#ifdef LOBBYSCREENING_UI_FIXTURE
        fixture_host_actions|=1u<<static_cast<unsigned>(action);
        if(!disabled) fixture_host_enabled_actions|=1u<<static_cast<unsigned>(action);
#endif
        const auto* name=host_action_name(action);
        ImGui::BeginDisabled(disabled);
        const bool clicked=task_button(name,first); ImGui::EndDisabled();
        if(clicked) { request_host_action(action); break; }
    }
    if(open_button && task_button("打开窗口",first)) set_overlay_visible(true);
}

struct MatchMapRow {
    std::string key, host_id, title;
    const CampaignInfo* info = nullptr;
};

void draw_matching_main_actions(Controller& state);

// --- 匹配页控件：地图、配置、玩法与条件 ---
void draw_matching_map_list(Controller& state, float height) {
    matching_maps(state);
    const bool in_room = lobby_present() && !ui.host_creating;
    const bool single = ui.host_creating || in_room;
    ImGui::BeginChild("matching_maps", ImVec2(0, height), true);
    ImGui::BeginChild("map_body",ImVec2(0,-primary_button_height()-ImGui::GetStyle().ItemSpacing.y*2),false);
    ImGui::SeparatorText(in_room ? "地图列表 · 当前大厅" : single ? "地图列表 · 单选建房" : "地图列表 · 多选匹配");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .45f);
    if(ImGui::Combo("##map_category", &ui.map_filter, "全部地图\0官方地图\0附加地图\0")) ui.map_page.reset();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    if(ImGui::Combo("##map_sort", &ui.map_sort, "原始顺序\0名称升序\0名称降序\0已选优先\0")) ui.map_page.reset();
    ImGui::SetNextItemWidth(-1);
    if(ui_text::InputTextWithHint("##map_search", "搜索地图名称 / ID", &ui.map_search)) ui.map_page.reset();
    std::vector<std::string> selected_names;
    for(const auto& map:ui.match_profile.campaigns) selected_names.push_back(matching_map_title(map));
    if (single) {
        const auto id = in_room ? current_host_profile().host_campaign : ui.create_profile.host_campaign;
        ui_text::TextWrapped("%s：%s", in_room ? "当前地图" : "创建地图", matching_map_title(id).c_str());
    } else {
        ImGui::AlignTextToFramePadding();
        ui_text::Text("已选 %zu 张%s", ui.match_profile.campaigns.size(), ui.match_profile.campaigns.empty() ? " · 不限地图" : "");
        ImGui::SameLine();
        ImGui::BeginDisabled(ui.match_profile.campaigns.empty());
        if (ImGui::Button("清除选择")) { ui.match_profile.campaigns.clear(); ui.match_loaded_name = "临时配置"; }
        ImGui::EndDisabled();
        ImGui::BeginChild("selected_campaign_names",ImVec2(0,ImGui::GetTextLineHeightWithSpacing()*2+ImGui::GetStyle().WindowPadding.y*2),true,ImGuiWindowFlags_AlwaysVerticalScrollbar);
        ui_list::Chips(selected_names);
        ImGui::EndChild();
    }
    std::vector<MatchMapRow> rows;
    if (ui.map_filter != 2) for (int i = 0; i < 14; ++i) {
        const auto id = std::string("L4D2C") + std::to_string(i + 1);
        const auto info = ui.official_campaign_details.find(id);
        rows.push_back({id, id, official_names[i], info == ui.official_campaign_details.end() ? nullptr : &info->second});
    }
    if (ui.map_filter != 1) for (const auto& map : ui.match_maps) {
        const auto details = ui.match_campaign_details.find(map);
        rows.push_back({map, details == ui.match_campaign_details.end() ? "" : details->second.id, matching_map_title(map), details == ui.match_campaign_details.end() ? nullptr : &details->second});
    }
    const auto selected = [single, in_room](const MatchMapRow& row) {
        if (in_room) return !row.host_id.empty() ? _stricmp(current_host_profile().host_campaign.c_str(), row.host_id.c_str()) == 0 :
            normalize_mission(room().value("Game:MissionInfo:MissionFile")) == row.key;
        return single ? !row.host_id.empty() && ui.create_profile.host_campaign == row.host_id :
            std::find(ui.match_profile.campaigns.begin(), ui.match_profile.campaigns.end(), row.key) != ui.match_profile.campaigns.end();
    };
    const auto folded = [](std::string text) { for (auto& ch : text) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A'; return text; };
    const auto query = folded(ui.map_search);
    rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const MatchMapRow& row) {
        return !query.empty() && folded(row.title).find(query) == std::string::npos && folded(row.key).find(query) == std::string::npos && folded(row.host_id).find(query) == std::string::npos && (!row.info || folded(row.info->author).find(query) == std::string::npos);
    }), rows.end());
    if (ui.map_sort) std::stable_sort(rows.begin(), rows.end(), [&](const MatchMapRow& a, const MatchMapRow& b) {
        if (ui.map_sort == 3 && selected(a) != selected(b)) return selected(a);
        const auto first = folded(a.title), second = folded(b.title);
        return ui.map_sort == 2 ? first > second : first < second;
    });
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    auto map_range=ui.map_page.range(rows.size(),app_settings.list_page_size);
    if (ImGui::BeginTable("matching_map_table", 3, ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV,
                          ImVec2(0,ui_list::TableHeight(map_range)))) {
        ui_list::ResetScroll(ui.map_page);
        ImGui::TableSetupColumn("标题", ImGuiTableColumnFlags_WidthStretch, .65f);
        ImGui::TableSetupColumn("版本", ImGuiTableColumnFlags_WidthFixed, 45 * current_scale);
        ImGui::TableSetupColumn("作者", ImGuiTableColumnFlags_WidthStretch, .35f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgActive));
        ImGui::PushStyleColor(ImGuiCol_CheckMark, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
        ui_list::BufferedClipper clipper; clipper.Begin(map_range.size());
        while(clipper.Step()) for(int map_index=clipper.DisplayStart;map_index<clipper.DisplayEnd;++map_index) {
            const auto& row=rows[map_range.begin+static_cast<std::size_t>(map_index)];
            const float row_height = ImGui::GetFrameHeight();
            ImGui::TableNextRow(0, row_height); ImGui::TableSetColumnIndex(0);
            const auto start = ImGui::GetCursorScreenPos();
            ImGui::PushID(row.key.c_str());
            const bool checked = selected(row);
            const bool disabled = host_server_match.active() || ui.host_creating || (in_room && !host_settings_ready()) || (single && row.host_id.empty());
            ImGui::BeginDisabled(disabled);
            if (row_clicked(start,row_height,checked) && !disabled) {
                if (single && !checked) { auto profile = current_host_profile(); profile.host_campaign = row.host_id; reset_host_chapter(profile); update_host_gameplay(profile); }
                else if (!single) toggle_match_map(row.key);
            }
            ImGui::EndDisabled();
            const auto& work = ImGui::GetCurrentTable()->WorkRect;
            const bool hovered = ImGui::IsMouseHoveringRect(ImVec2(work.Min.x,start.y),ImVec2(work.Max.x,start.y+row_height)) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            auto* draw = ImGui::GetWindowDrawList();
            const float box = ImGui::GetFontSize();
            const ImVec2 box_min(start.x, start.y + (row_height - box) * .5f), box_max(start.x + box, start.y + (row_height + box) * .5f);
            draw->AddRectFilled(box_min, box_max, ImGui::GetColorU32(hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), 2);
            draw->AddRect(box_min, box_max, ImGui::GetColorU32(ImGuiCol_Border), 2);
            if (checked) {
                const auto color = ImGui::GetColorU32(ImGuiCol_CheckMark);
                draw->AddLine(ImVec2(box_min.x + box * .2f, box_min.y + box * .5f), ImVec2(box_min.x + box * .43f, box_min.y + box * .75f), color, 2 * current_scale);
                draw->AddLine(ImVec2(box_min.x + box * .43f, box_min.y + box * .75f), ImVec2(box_min.x + box * .82f, box_min.y + box * .22f), color, 2 * current_scale);
            }
            ImGui::SetCursorScreenPos(ImVec2(start.x + box + ImGui::GetStyle().ItemInnerSpacing.x, start.y));
            ui_text::TextColored(checked ? ui_theme::color("Success") : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s", row.title.c_str());
            ImGui::TableSetColumnIndex(1);
            ui_text::TextUnformatted(row.info ? readable(row.info->version).c_str() : "---");
            ImGui::TableSetColumnIndex(2);
            ui_text::TextUnformatted(row.info ? readable(row.info->author).c_str() : "---");
            if (hovered) {
                ImGui::BeginTooltip(); ImGui::PushTextWrapPos(440 * current_scale);
                ui_text::TextUnformatted(row.title.c_str());
                ui_text::Text("版本：%s  |  作者：%s", row.info ? readable(row.info->version).c_str() : "---", row.info ? readable(row.info->author).c_str() : "---");
                ui_text::Text("最后修改：%s", row.info ? dynamic_time(row.info->modified_local).c_str() : "---");
                if (row.info && !row.info->source_file.empty()) {
                    ui_text::TextWrapped("文件：%s", utf8_from_wide(row.info->source_file.wstring()).c_str());
                }
                ui_text::TextWrapped("%s", row.key.c_str());
                if (single && row.host_id.empty()) ui_text::TextDisabled("未读取到战役创建 ID");
                else if (disabled) ui_text::TextDisabled("%s", host_settings_block_reason());
                ImGui::PopTextWrapPos(); ImGui::EndTooltip();
            }
            ImGui::PopID();
        }
        if (rows.empty()) { ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ui_text::TextDisabled("没有符合搜索的地图"); }
        ImGui::PopStyleVar(); ImGui::PopStyleColor(4);
        ImGui::EndTable();
    }
    ui_list::Footer(ui.map_page,map_range);
    ImGui::PopStyleColor(); ImGui::EndChild();
    ImGui::Separator(); draw_matching_main_actions(state);
    ImGui::EndChild();
}

void load_matching_profile(Controller& state,bool hosting,int index) {
    auto& files=hosting?ui.host_configs:ui.match_configs;
    const auto now=GetTickCount64(); const auto slot=hosting?1:2;
    const bool use_default=index==default_profile_selection;
    if((!use_default && (index<0 || static_cast<std::size_t>(index)>=files.size())) || now<ui.profile_load_after[slot] || ui.host_creating || host_server_match.active() || (hosting && room().lobby() && !lobby_is_host())) return;
    ui.profile_load_after[slot]=now+1000;
    std::string error;
    const auto name = use_default?std::string("默认玩法"):utf8_from_wide(files[index].stem().wstring());
    if (hosting) {
        HostProfile loaded=ui.default_host_profile;
        if (!use_default && !load_host_profile(files[index], loaded, error)) { ui.match_message = error; return; }
        // Commit the local selection only after the native operation is accepted.
        // A busy/playing lobby must not leave half of a new profile applied.
        if (room().lobby()) {
            if (!update_host_gameplay(loaded)) return;
            ui.create_profile = loaded;
            save_hosting_last();
        } else if (!create_hosted_lobby(state, loaded)) return;
        ui.force_group_server = false;
        ui.host_loaded_name = name;
    } else {
        MatchProfile loaded=ui.default_match_profile;
        if (!use_default && !load_match_profile(files[index], loaded, error)) { ui.match_message = error; return; }
        ui.match_profile = std::move(loaded); ui.match_loaded_name = name;
        ui.match_message = "匹配配置已加载；下次匹配生效。";
        save_matching_last();
    }
}

void draw_matching_profiles(Controller& state, bool hosting, float height) {
    auto& files = hosting ? ui.host_configs : ui.match_configs;
    auto& selected = hosting ? ui.host_selected : ui.match_selected;
    auto& loaded_name = hosting ? ui.host_loaded_name : ui.match_loaded_name;
    const auto directory = hosting ? hosting_config_directory() : matching_config_directory();
    const bool has_selected = selected >= 0 && static_cast<std::size_t>(selected) < files.size();
    const bool has_loadable=has_selected || selected==default_profile_selection;
    ImGui::PushID(hosting ? "hosting_profiles" : "matching_profiles");
    ImGui::BeginChild("profiles", ImVec2(0, height), true);
    ImGui::SeparatorText(hosting ? "创建大厅配置列表" : "匹配大厅配置列表");
    ImGui::BeginDisabled(host_server_match.active() || ui.host_creating || (hosting && room().lobby() && !lobby_is_host()));
    if (ImGui::Button("保存")) {
        if (hosting && room().lobby() && lobby_is_host()) ui.create_profile = current_host_profile();
        ui.match_save_name.clear(); ImGui::OpenPopup("保存配置");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!has_loadable);
    if(ImGui::Button("加载")) load_matching_profile(state,hosting,selected);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!has_selected || host_server_match.active());
    if (ImGui::Button("删除")) { ui.match_delete_path = files[selected]; ImGui::OpenPopup("删除配置"); }
    ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::AlignTextToFramePadding();
    ui_text::TextDisabled("配置已加载：%s", loaded_name.c_str());
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    ImGui::PushStyleColor(ImGuiCol_Header, ui_theme::color("ProfileSelected"));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ui_theme::color("ProfileHovered"));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, ui_theme::color("ProfileActive"));
    if (ImGui::BeginListBox("##profiles", ImVec2(-1, -1))) {
        ImGui::PushID("default_profile");
        const auto default_action=ui_list::ProfileChoice("默认玩法",selected==default_profile_selection,app_settings.double_click_join);
        if(default_action!=ui_list::RowAction::None) selected=default_profile_selection;
        if(default_action==ui_list::RowAction::Activate) load_matching_profile(state,hosting,default_profile_selection);
        ImGui::PopID();
        for (std::size_t i = 0; i < files.size(); ++i) {
            const auto name = utf8_from_wide(files[i].stem().wstring());
            const auto action=ui_list::ProfileChoice(name.c_str(),selected==static_cast<int>(i),app_settings.double_click_join);
            if(action!=ui_list::RowAction::None) selected=static_cast<int>(i);
            if(action==ui_list::RowAction::Activate) load_matching_profile(state,hosting,static_cast<int>(i));
        }
        ImGui::EndListBox();
    }
    ImGui::PopStyleColor(4);
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * .5f, ImGui::GetIO().DisplaySize.y * .5f), ImGuiCond_Appearing, ImVec2(.5f,.5f));
    if (ImGui::BeginPopupModal("保存配置", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ui_text::TextUnformatted(hosting ? "保存当前创建条件" : "保存当前匹配条件");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool confirm = ui_text::InputText("配置名", &ui.match_save_name, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("确定") || confirm) {
            std::filesystem::path filename;
            std::string error;
            if (!config_filename(ui.match_save_name, filename)) ui.match_message = "配置文件名无效。";
            else if(filename.stem()==L"默认玩法") ui.match_message="请为手动保存的配置使用其他名称。";
            else if (hosting ? save_host_profile(directory / filename, room().lobby() && lobby_is_host() ? current_host_profile() : ui.create_profile, error) : save_match_profile(directory / filename, ui.match_profile, error)) {
                loaded_name = utf8_from_wide(filename.stem().wstring());
                refresh_matching_configs();
                const auto found = std::find(files.begin(), files.end(), directory / filename);
                if (found != files.end()) selected = static_cast<int>(found - files.begin());
                if (hosting) save_hosting_last(); else save_matching_last();
                ui.match_message = hosting ? "创建配置已保存。" : "匹配配置已保存。";
                ImGui::CloseCurrentPopup();
            } else ui.match_message = error;
        }
        ImGui::SameLine(); if (ImGui::Button("取消")) ImGui::CloseCurrentPopup();
        if (!ui.match_message.empty()) ui_text::TextWrapped("%s", ui.match_message.c_str());
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * .5f, ImGui::GetIO().DisplaySize.y * .5f), ImGuiCond_Appearing, ImVec2(.5f,.5f));
    if (ImGui::BeginPopupModal("删除配置", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ui_text::Text("删除 %s？", utf8_from_wide(ui.match_delete_path.stem().wstring()).c_str());
        if (ImGui::Button("确定要删除")) {
            std::error_code error;
            if (ui.match_delete_path.parent_path() == directory && std::filesystem::remove(ui.match_delete_path, error) && !error) {
                if (loaded_name == utf8_from_wide(ui.match_delete_path.stem().wstring())) loaded_name = "临时配置";
                refresh_matching_configs();
                ui.match_message = "配置已删除。";
            } else ui.match_message = "删除配置失败。";
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(); if (ImGui::Button("不删")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    ImGui::PopID();
}

std::string gameplay_label(const std::string& value) {
    static const std::pair<const char*, const char*> values[] = {
        {"coop", "战役"}, {"realism", "写实"}, {"versus", "对抗"}, {"survival", "生存"}, {"scavenge", "清道夫"},
        {"easy", "简单"}, {"normal", "中等"}, {"hard", "困难"}, {"impossible", "专家"},
        {"official", "官方专用"}, {"dedicated", "最佳可用专用"}, {"local", "本地服务器"}, {"listen", "本地服务器"}, {"group", "Steam 组服务器"}
    };
    for (const auto& item : values) if (_stricmp(value.c_str(), item.first) == 0) return item.second;
    return readable(value);
}

void draw_room_gameplay() {
    ImGui::SeparatorText(lobby_is_host()?"设置大厅玩法":"显示大厅玩法");
    auto profile=current_host_profile();
    if(ImGui::BeginTable("room_controls_notes",2,ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("玩法",ImGuiTableColumnFlags_WidthStretch,2); ImGui::TableSetupColumn("说明",ImGuiTableColumnFlags_WidthStretch,1);
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0);
    if (lobby_is_host()) {
        const auto previous = profile;
        ImGui::BeginDisabled(!host_settings_ready());
        static const char* modes[] = {"coop", "realism", "versus", "survival", "scavenge"};
        static const char* difficulties[] = {"easy", "normal", "hard", "impossible"};
        static const char* servers[] = {"official", "dedicated", "local", "group"};
        if(ImGui::BeginTable("host_fields",3,ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0);
        field_combo("模式", profile.mode, modes, 5, "战役\0写实\0对抗\0生存\0清道夫\0");
        if (profile.mode != previous.mode) reset_host_chapter(profile);
        ImGui::TableSetColumnIndex(1);
        field_combo("难度", profile.difficulty, difficulties, 4, "简单\0中等\0困难\0专家\0");
        ImGui::TableSetColumnIndex(2);
        field_combo("服务器",profile.server_type,servers,4,"官方专用\0最佳可用专用\0本地服务器\0Steam 组服务器\0");
        ImGui::EndTable(); }
        const auto* chapters = host_chapters(profile);
        const bool have_chapters = chapters && !chapters->empty();
        std::string chapter_label = "第 " + std::to_string(profile.chapter) + " 章";
        if (have_chapters) for (const auto& chapter : *chapters) if (chapter.number == profile.chapter) chapter_label += " · " + chapter.title;
        field_label("章节");
        ImGui::BeginDisabled(!have_chapters);
        if (ImGui::BeginCombo("##host_chapter", chapter_label.c_str())) {
            if (have_chapters) for (const auto& chapter : *chapters) {
                const auto label = std::to_string(chapter.number) + " · " + chapter.title;
                if (ImGui::Selectable(label.c_str(), profile.chapter == chapter.number)) profile.chapter = chapter.number;
                if (profile.chapter == chapter.number) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (previous.mode != profile.mode || previous.difficulty != profile.difficulty || previous.server_type != profile.server_type || previous.chapter != profile.chapter) update_host_gameplay(profile);
        ImGui::BeginDisabled(host_server_match.active());
        bool changed=ImGui::Checkbox("自动关闭窗口",&ui.create_profile.auto_close);
        same_line_if_fits("观察网络质量"); changed=ImGui::Checkbox("观察网络质量",&ui.create_profile.observe_quality) || changed;
        if(changed) { ui.host_loaded_name="临时配置"; save_hosting_last(); }
        ImGui::EndDisabled();
    } else ui_text::TextWrapped("模式：%s\n难度：%s",gameplay_label(profile.mode).c_str(),gameplay_label(profile.difficulty).c_str());
        ImGui::TableSetColumnIndex(1);
        ui_text::TextWrapped("地图：%s · 第 %d 章",matching_map_title(profile.host_campaign).c_str(),profile.chapter);
        ui_text::TextWrapped("服务器：%s · %s",gameplay_label(profile.server_type).c_str(),lobby_is_host()?"房主":"玩家");
        if(lobby_is_host()) {
            if(!host_settings_ready()) ui_text::TextWrapped("%s",host_settings_block_reason());
            else ui_text::TextWrapped("左侧点选地图，修改同步到原生大厅。");
            if(!ui.host_update_status.empty()) ui_text::TextWrapped("%s",ui.host_update_status.c_str());
        }
        ImGui::EndTable();
    }
 }

bool room_ratio_splitter(const char* id,float& ratio,float span,bool vertical) {
    const float side=6*current_scale;
    const auto point=ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id,vertical?ImVec2(side,ImGui::GetContentRegionAvail().y):ImVec2(-1,side));
    if(ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(vertical?ImGuiMouseCursor_ResizeEW:ImGuiMouseCursor_ResizeNS);
    const bool dragging=ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left);
    if(dragging) {
        const auto delta=ImGui::GetIO().MouseDelta;
        ratio=(std::clamp)(ratio+(vertical?delta.x:delta.y)/(std::max)(1.f,span),.15f,.85f);
        const auto directory=local_directory();
        if(!directory.empty()) save_app_settings(std::filesystem::path(directory)/L"settings.json",app_settings,SaveMode::Deferred);
    }
    ImGui::GetWindowDrawList()->AddRectFilled(point,ImVec2(point.x+ImGui::GetItemRectSize().x,point.y+ImGui::GetItemRectSize().y),
        ImGui::GetColorU32(ImGui::IsItemActive()?ImGuiCol_SeparatorActive:ImGui::IsItemHovered()?ImGuiCol_SeparatorHovered:ImGuiCol_Separator),2*current_scale);
    return dragging;
}
void draw_lobby_room() {
    ImGui::SeparatorText("大厅室");
    const float available=(std::max)(80.f,ImGui::GetContentRegionAvail().y-6*current_scale-ImGui::GetStyle().ItemSpacing.y*2);
    const float players_height=(std::max)(35*current_scale,available*app_settings.room_players_ratio);
    ImGui::BeginChild("room_players",ImVec2(0,players_height),false);
    ImGui::TextDisabled("玩家列表");
    if(ImGui::BeginTable("room_members",2,ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY,
        ImVec2(0,ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn("玩家",ImGuiTableColumnFlags_WidthStretch,1);
        ImGui::TableSetupColumn("Steam ID",ImGuiTableColumnFlags_WidthStretch,1.5f);
        ImGui::TableSetupScrollFreeze(0,1); ImGui::TableHeadersRow();
        for(const auto& member:room().members()) {
            ImGui::TableNextRow(); ImGui::TableNextColumn(); ui_text::TextWrapped("%s",readable(member.name).c_str());
            ImGui::TableNextColumn(); ui_text::Text("%llu",static_cast<unsigned long long>(member.id));
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    room_ratio_splitter("##room_players_split",app_settings.room_players_ratio,available,false);
    ImGui::BeginChild("room_chat_section",ImVec2(0,0),false);
    ImGui::TextDisabled("聊天框");
    const auto body=(std::max)(20*current_scale,ImGui::GetContentRegionAvail().y-ImGui::GetFrameHeightWithSpacing());
    ImGui::BeginChild("room_messages",ImVec2(0,body),false);
    for(const auto& message:room().messages()) {
        ui_text::TextColored(ui_theme::color("Info"),"%s",readable(message.name).c_str());
        ui_text::TextWrapped("%s",readable(message.text).c_str()); ImGui::Spacing();
    }
    ImGui::EndChild();
    ImGui::BeginDisabled(!room().lobby());
    ImGui::SetNextItemWidth(-(ImGui::CalcTextSize("发送").x+ImGui::GetStyle().FramePadding.x*2+ImGui::GetStyle().ItemSpacing.x));
    const bool enter=ui_text::InputText("##room_chat_input",&ui.chat_text,ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if(ImGui::Button("发送") || enter) {
        std::string error; if(!room().send(ui.chat_text,error)) ui.match_message=error; else ui.chat_text.clear();
    }
    ImGui::EndDisabled(); ImGui::EndChild();
}

void draw_matching_conditions(float scale) {
    ImGui::PushID("matching_conditions");
    ImGui::SeparatorText("匹配大厅条件（Steam 搜索）");
    auto& search = ui.match_profile.search;
    const auto before = search;
    static const char* modes[] = {"", "coop", "realism", "versus", "survival", "scavenge"};
    static const char* difficulties[] = {"", "easy", "normal", "hard", "impossible"};
    static const char* states[] = {"", "lobby", "playing"};
    const int columns=ImGui::GetContentRegionAvail().x>650*scale?3:2;
    if(ImGui::BeginTable("match_fields",columns,ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn(); field_combo("模式",search.mode,modes,6,"任意\0战役\0写实\0对抗\0生存\0清道夫\0");
        ImGui::TableNextColumn(); field_combo("难度",search.difficulty,difficulties,5,"任意\0简单\0中等\0困难\0专家\0");
        ImGui::TableNextColumn(); field_combo("大厅状态",search.state,states,3,"全部（等待 / 游戏中）\0等待开局\0游戏中\0");
        ImGui::TableNextColumn(); field_label("最少空位"); ui_text::InputInt("##slots",&search.available_slots,0,0);
        ImGui::TableNextColumn(); field_label("搜索距离"); ImGui::Combo("##distance",&search.distance,"近\0默认\0远\0全球\0");
        ImGui::TableNextColumn(); field_label("每批上限（1–50）"); ui_text::InputInt("##limit",&search.result_limit,0,0);
        ImGui::EndTable();
    }
    const float fixed_width = ImGui::GetFrameHeight() + 75 * scale + ImGui::CalcTextSize("删除").x +
        ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x * 5;
    const float field_width = (std::clamp)((ImGui::GetContentRegionAvail().x - fixed_width) * .5f, 40 * scale, 190 * scale);
    filter_rows(search, scale, field_width);
    draw_near_filter(search, scale);
    if (ImGui::Checkbox("自动加入游戏", &ui.match_profile.auto_join)) ui.match_loaded_name = "临时配置";
    same_line_if_fits("匹配时小窗口化"); if(ImGui::Checkbox("匹配时小窗口化",&ui.match_profile.compact_on_match)) ui.match_loaded_name="临时配置";
    same_line_if_fits("自动关闭窗口"); if(ImGui::Checkbox("自动关闭窗口",&ui.match_profile.auto_close)) ui.match_loaded_name="临时配置";
    if (!same_search_options(before, search)) ui.match_loaded_name = "临时配置";
    ui_text::TextDisabled("条件修改在下次匹配时生效。");
    ImGui::PopID();
}

// --- 服务器页及建房选服共用控件 ---
ServerSource browser_source(bool hosting=false) {
    return hosting && host_server_match.active()?ui.host_frozen_source:static_cast<ServerSource>(hosting?ui.create_profile.server_source:ui.server_source);
}
std::vector<std::string>& chosen_servers(HostProfile& profile) {
    return profile.server_source==0?profile.group_servers:profile.other_servers[profile.server_source-1];
}
const std::vector<const GroupServer*>& group_rows(bool hosting = false) {
    if(hosting && host_server_match.active()) return ui.host_frozen_rows;
    auto& service=server_groups(); service.initialize(); const auto source=browser_source(hosting);
    auto& view=ui.server_views[static_cast<unsigned>(source)];
    struct Cache { std::uint64_t revision=~0ULL; GroupFilters filters; ServerSortColumn sort=ServerSortColumn::Name; bool descending=false;
        ServerSource source=ServerSource::Group; std::vector<const GroupServer*> rows; };
    static Cache caches[2]; auto& cache=caches[hosting?1:0]; const auto& filters=service.filters(source);
    if(cache.revision!=service.revision() || !(cache.filters==filters) || cache.source!=source || cache.sort!=view.sort || cache.descending!=view.descending) {
        cache.rows.clear(); for(const auto& item:service.records())
            if((item.second.sources & server_source_bit(source)) && matches_server(item.second,filters)) cache.rows.push_back(&item.second);
        sort_servers(cache.rows,view.sort,view.descending); cache.revision=service.revision(); cache.filters=filters;
        cache.source=source; cache.sort=view.sort; cache.descending=view.descending;
    }
    return cache.rows;
}
void draw_server_tabs(bool hosting) {
    auto& source=hosting?ui.create_profile.server_source:ui.server_source;
    auto& seen=hosting?ui.host_tabs_seen:ui.server_tabs_seen;
    const char* labels[4];
    for(int i=0;i<4;++i) labels[i]=server_source_name(static_cast<ServerSource>(i));
    int clicked=-1;
    const bool changed=ui_tabs::SelectionTabs(hosting?"host_sources":"server_sources",source,seen,labels,4,&clicked);
    if((changed || clicked==static_cast<int>(ServerSource::History)) && source==static_cast<int>(ServerSource::History)) {
        auto& view=ui.server_views[source];
        view.sort=ServerSortColumn::Played; view.descending=true;
        view.page.reset(); view.host_page.reset();
    }
    if(changed && hosting) {
        ui.force_group_server=true; ui.host_loaded_name="临时配置"; save_hosting_last();
    }
}
void draw_server_search_filters(ServerSource source) {
    auto& service=server_groups(); auto& f=service.filters(source); const auto before=f;
    if(ImGui::BeginTable("server_search_filters",5,ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("服务器名",ImGuiTableColumnFlags_WidthStretch,2);
        ImGui::TableSetupColumn("地图名",ImGuiTableColumnFlags_WidthStretch,2);
        ImGui::TableSetupColumn("模式",ImGuiTableColumnFlags_WidthStretch,1);
        ImGui::TableSetupColumn("难度",ImGuiTableColumnFlags_WidthStretch,1);
        ImGui::TableSetupColumn("地图筛选",ImGuiTableColumnFlags_WidthStretch,1.3f);
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::SetNextItemWidth(-1);
        ui_text::InputTextWithHint("##group_name","服务器名搜索",&f.name);
        ImGui::TableSetColumnIndex(1); ImGui::SetNextItemWidth(-1); ui_text::InputTextWithHint("##group_map","地图名搜索",&f.map);
        static const char* modes[]={"","coop","realism","versus","survival","scavenge"};
        static const char* difficulties[]={"","easy","normal","hard","impossible"};
        ImGui::TableSetColumnIndex(2); combo_string("##group_mode",f.mode,modes,6,"全部模式\0战役\0写实\0对抗\0生存\0清道夫\0",ImGui::GetContentRegionAvail().x);
        ImGui::TableSetColumnIndex(3); combo_string("##group_difficulty",f.difficulty,difficulties,5,"全部难度\0简单\0中等\0困难\0专家\0",ImGui::GetContentRegionAvail().x);
        ImGui::TableSetColumnIndex(4); int type=static_cast<int>(f.map_filter); ImGui::SetNextItemWidth(-1);
        if(ImGui::Combo("##group_map_type",&type,"全部地图\0官方地图\0附加地图\0本地已安装\0本地未安装\0")) f.map_filter=static_cast<CampaignFilter>(type);
        ImGui::EndTable();
    }
    if(!(before==f)) { service.save_filters(source); auto& view=ui.server_views[static_cast<unsigned>(source)]; view.page.reset(); view.host_page.reset(); }
}
void draw_group_table(bool hosting) {
    const auto source=browser_source(hosting); auto& view=ui.server_views[static_cast<unsigned>(source)];
    const auto& rows=group_rows(hosting);
    auto& page=hosting?view.host_page:view.page;
    auto range=page.range(rows.size(),app_settings.list_page_size);
    ImGui::PushID(static_cast<int>(source));
    ImGui::BeginChild(hosting?"host_paged_servers":"paged_servers",ImVec2(0,0),false,ImGuiWindowFlags_NoScrollbar);
    std::uint64_t activated=0;
    const bool history_order=(hosting && host_server_match.active()?ui.host_frozen_sort:view.sort)==ServerSortColumn::Played;
    if(ImGui::BeginTable(hosting?"host_group_servers":"group_servers",8,
        ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable |
        (history_order?ImGuiTableFlags_SortTristate:0),ImVec2(0,ui_list::TableHeight(range)))) {
        ui_list::ResetScroll(page);
        const char* headers[]={"标记","服务器名","IP/端口","地图","模式/难度","人数/容量","延迟","刷新时间"};
        const ServerSortColumn columns[]={ServerSortColumn::Favorite,ServerSortColumn::Name,ServerSortColumn::Address,ServerSortColumn::Map,ServerSortColumn::Mode,ServerSortColumn::Players,ServerSortColumn::Ping,ServerSortColumn::Refreshed};
        for(int i=0;i<8;++i) {
            ImGuiTableColumnFlags flags=i==0?ImGuiTableColumnFlags_WidthFixed:ImGuiTableColumnFlags_WidthStretch;
            if(hosting && host_server_match.active()) flags|=ImGuiTableColumnFlags_NoSort;
            const bool frozen=hosting && host_server_match.active();
            if(columns[i]==(frozen?ui.host_frozen_sort:view.sort)) flags|=ImGuiTableColumnFlags_DefaultSort |
                ((frozen?ui.host_frozen_descending:view.descending)?ImGuiTableColumnFlags_PreferSortDescending:0);
            ImGui::TableSetupColumn(headers[i],flags,i==0?44*current_scale:i==1?2.2f:1.0f);
        }
        prepare_external_order_headers(history_order);
        ImGui::TableSetupScrollFreeze(0,1); ImGui::TableHeadersRow();
        if(auto* specs=ImGui::TableGetSortSpecs(); specs && specs->SpecsCount && specs->SpecsDirty && !(hosting && host_server_match.active())) {
            view.sort=columns[specs->Specs[0].ColumnIndex]; view.descending=specs->Specs[0].SortDirection==ImGuiSortDirection_Descending;
            page.reset(); range=page.range(rows.size(),app_settings.list_page_size);
            group_rows(hosting); specs->SpecsDirty=false;
        }
        ui_list::BufferedClipper clipper; clipper.Begin(range.size());
        while(clipper.Step()) for(int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i) {
            const auto& server=*rows[range.begin+static_cast<std::size_t>(i)]; const auto address=server.address();
            ImGui::PushID(address.c_str()); const float height=ImGui::GetFrameHeight(); ImGui::TableNextRow(0,height); ImGui::TableSetColumnIndex(0);
            auto& chosen=chosen_servers(hosting && host_server_match.active()?ui.host_match_profile:ui.create_profile);
            const auto found=std::find(chosen.begin(),chosen.end(),address);
            const bool checked=hosting?found!=chosen.end():view.selected==server.key();
            const auto action=ui_list::Row(ImGui::GetCursorScreenPos(),height,checked,app_settings.double_click_join);
            const bool clicked=action==ui_list::RowAction::Select;
            if(action==ui_list::RowAction::Activate && !(hosting && host_server_match.active())) { view.selected=server.key(); activated=server.key(); }
            ui_list::FavoriteMark(server.favorite);
            ImGui::TableSetColumnIndex(1);
            if(hosting) {
                auto point=ImGui::GetCursorScreenPos(); point.y+=ImGui::GetStyle().FramePadding.y;
                const float side=ImGui::GetFontSize(); auto* draw=ImGui::GetWindowDrawList();
                draw->AddRectFilled(point,ImVec2(point.x+side,point.y+side),ImGui::GetColorU32(ImGuiCol_FrameBg),3);
                draw->AddRect(point,ImVec2(point.x+side,point.y+side),ImGui::GetColorU32(ImGuiCol_Border),3);
                if(checked) { draw->AddLine(ImVec2(point.x+side*.18f,point.y+side*.5f),ImVec2(point.x+side*.42f,point.y+side*.75f),ImGui::GetColorU32(ImGuiCol_CheckMark),2); draw->AddLine(ImVec2(point.x+side*.42f,point.y+side*.75f),ImVec2(point.x+side*.85f,point.y+side*.2f),ImGui::GetColorU32(ImGuiCol_CheckMark),2); }
                ImGui::Dummy(ImVec2(side,ImGui::GetFrameHeight())); ImGui::SameLine();
            }
            const auto name=server.name.empty()?address:server_display_name(server); ui_text::TextUnformatted(name.c_str());
            if(ImGui::IsItemHovered() && !ImGui::IsMouseDown(0)) {
                ImGui::SetNextWindowSize(ImVec2((std::min)(440*current_scale,ImGui::GetIO().DisplaySize.x*.8f),0));
                ImGui::BeginTooltip(); ui_text::TextWrapped("%s\n%s",name.c_str(),address.c_str()); ImGui::EndTooltip();
            }
            ImGui::TableSetColumnIndex(2); ui_text::TextUnformatted(address.c_str());
            ImGui::TableSetColumnIndex(3); ui_text::TextUnformatted(readable(server.map.empty()?"---":server.map).c_str());
            ImGui::TableSetColumnIndex(4); ui_text::Text("%s/%s",game_mode_name(server.mode).c_str(),game_difficulty_name(server.difficulty).c_str());
            ImGui::TableSetColumnIndex(5); ui_text::Text("%d / %d",server.players,server.capacity);
            ImGui::TableSetColumnIndex(6); if(server.ping<0) ui_text::TextDisabled("---"); else ui_text::Text("%d ms",server.ping);
            ImGui::TableSetColumnIndex(7); ui_text::TextUnformatted(dynamic_time(server.refreshed).c_str());
            if(clicked) {
                view.selected=server.key();
                if(hosting && !host_server_match.active()) {
                    if(found==chosen.end()) { chosen.push_back(address); ui.force_group_server=true; } else chosen.erase(found);
                    ui.host_loaded_name="临时配置"; save_hosting_last();
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ui_list::Footer(page,range); ImGui::EndChild(); ImGui::PopID();
    if(activated && !host_server_match.active()) {
        if(hosting) begin_host_server_match(rows,activated);
        else join_server_direct(server_groups().records().at(activated));
    }
}
void draw_host_group_picker() {
    ImGui::SeparatorText("服务器列表"); ImGui::BeginDisabled(host_server_match.active());
    draw_server_tabs(true); const auto source=browser_source(true);
    draw_server_search_filters(source);
    if(ImGui::Button("清除选择")) { chosen_servers(ui.create_profile).clear(); ui.host_loaded_name="临时配置"; save_hosting_last(); }
    ImGui::SameLine(); ui_text::TextDisabled("已选 %zu",chosen_servers(ui.create_profile).size());
    const auto type=current_host_profile().server_type;
    std::string note=type=="official" || type=="local"?"当前服务器类型不使用下方列表 · ":"";
    note+=source==ServerSource::Group?"Steam 组服务器":"最佳可用服务器";
    note+=" · 筛选与服务器页面同步";
    ImGui::SameLine();
    ImGui::BeginChild("host_server_note",ImVec2(0,ImGui::GetFrameHeight()),false,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    const float note_width=ImGui::CalcTextSize(note.c_str()).x;
    ImGui::SetCursorPosX((std::max)(ImGui::GetCursorPosX(),ImGui::GetWindowContentRegionMax().x-note_width));
    ImGui::AlignTextToFramePadding(); ui_text::TextDisabled("%s",note.c_str());
    if(ImGui::IsItemHovered() && note_width>ImGui::GetWindowWidth()) ImGui::SetTooltip("%s",note.c_str());
    ImGui::EndChild();
    ImGui::EndDisabled(); draw_group_table(true);
}
void draw_group_detail_actions() {
    auto& service=server_groups(); const auto& view=ui.server_views[static_cast<unsigned>(browser_source())];
    const auto found=service.records().find(view.selected);
    ImGui::BeginDisabled(found==service.records().end());
    if(ImGui::Button("获取详情") && found!=service.records().end()) service.refresh({found->second.key()},true);
    ImGui::SameLine();
    const bool favorite=found!=service.records().end() && found->second.favorite;
    if(ImGui::Button(favorite?"取消收藏":"标收藏") && found!=service.records().end()) service.set_favorite(found->second.key(),!favorite);
    if(service.refreshing()) { same_line_if_fits("停止刷新"); if(ImGui::Button("停止刷新")) service.stop_refresh(); }
    ImGui::EndDisabled(); ImGui::Separator();
}
void draw_group_details() {
    auto& service=server_groups(); const auto& view=ui.server_views[static_cast<unsigned>(browser_source())];
    const auto found=service.records().find(view.selected);
    if(found==service.records().end()) { ui_text::TextDisabled("选择服务器查看信息"); return; }
    const auto& s=found->second;
    ui_text::TextColored(ui_theme::color("Info"),"%s",server_display_name(s).c_str());
    const auto fact=[](const char* label,const std::string& value) { ImGui::TableNextColumn(); ImGui::PushID(label); ImGui::TextDisabled("%s",label); ui_text::TextWrapped("%s",value.c_str()); ImGui::PopID(); };
    const int columns=ImGui::GetContentRegionAvail().x>=280*current_scale?2:1;
    if(ImGui::BeginTable("server_summary",columns,ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings)) {
        fact("连接地址",s.address()); fact("地图",readable(s.map));
        fact("玩法",game_mode_name(s.mode)+" / "+game_difficulty_name(s.difficulty));
        fact("人数",std::to_string(s.players)+" / "+std::to_string(s.capacity));
        fact("延迟",s.ping<0?"---":std::to_string(s.ping)+" ms"); fact("更新",dynamic_time(s.refreshed));
        ImGui::EndTable();
    }
    if(!s.played_at.empty()) ui_text::Text("上次游玩：%s",dynamic_time(s.played_at).c_str());
    if(s.password) ui_text::TextColored(ui_theme::color("Warning"),"需要密码");
    if(!s.error.empty()) ui_text::TextWrapped("%s",s.error.c_str());
    if(ImGui::CollapsingHeader("更多信息")) {
        if(ImGui::BeginTable("server_secondary",2,ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings)) {
            fact("查询端口",std::to_string(s.query_port)); fact("Steam ID",std::to_string(s.steam_id));
            fact("App ID",std::to_string(s.app_id)); fact("目录",readable(s.directory));
            fact("版本",std::to_string(s.version)); fact("机器人",std::to_string(s.bots));
            fact("密码",s.password?"有":"无"); fact("VAC",s.secure?"是":"否");
            ImGui::EndTable();
        }
        ui_text::TextWrapped("描述：%s",readable(s.description).c_str());
        ui_text::TextWrapped("标签：%s",readable(s.tags).c_str());
    }
    if(s.players_known || s.rules_known) {
        if(s.players_refreshed==s.rules_refreshed || !s.rules_known) ui_text::Text("详情更新：%s",dynamic_time(s.players_refreshed).c_str());
        else if(!s.players_known) ui_text::Text("详情更新：%s",dynamic_time(s.rules_refreshed).c_str());
        else ui_text::Text("详情更新 · 玩家 %s / 规则 %s",dynamic_time(s.players_refreshed).c_str(),dynamic_time(s.rules_refreshed).c_str());
    }
    ImGui::SeparatorText("玩家信息");
    if(!s.players_known) ui_text::TextWrapped("点“获取详情”查看名字、得分和在线时长。");
    else if(s.player_list.empty()) ui_text::TextDisabled("服务器未返回玩家");
    else if(ImGui::BeginTable("server_players",3,ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)) {
        ImGui::TableSetupColumn("玩家",ImGuiTableColumnFlags_WidthStretch,2); ImGui::TableSetupColumn("得分"); ImGui::TableSetupColumn("在线时长"); ImGui::TableHeadersRow();
        for(const auto& player:s.player_list) { ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ui_text::TextUnformatted(readable(player.name).c_str()); ImGui::TableSetColumnIndex(1); ui_text::Text("%d",player.score); ImGui::TableSetColumnIndex(2); ui_text::TextUnformatted(player_duration(player.seconds).c_str()); }
        ImGui::EndTable();
    }
    ImGui::SeparatorText("服务器规则");
    if(!s.rules_known) ui_text::TextDisabled("未查询");
    if(!s.rules.empty() && ImGui::BeginTable("server_rules",2,ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)) {
        ImGui::TableSetupColumn("字段"); ImGui::TableSetupColumn("值"); ImGui::TableHeadersRow();
        for(const auto& rule:s.rules) { ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ui_text::TextWrapped("%s",readable(rule.first).c_str()); ImGui::TableSetColumnIndex(1); ui_text::TextWrapped("%s",readable(rule.second).c_str()); } ImGui::EndTable();
    }
}

std::array<float,3> pane_heights(const std::array<float,3>& weights,float available) {
    const float total=(std::max)(60.0f,available);
    const float sum=weights[0]+weights[1]+weights[2];
    return {total*weights[0]/sum,total*weights[1]/sum,total*weights[2]/sum};
}
void pane_splitter(const char* id,std::array<float,3>& heights,std::array<float,3>& weights,int index) {
    const float thickness=6*current_scale;
    const auto point=ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id,ImVec2(ImGui::GetContentRegionAvail().x,thickness));
    const bool hover=ImGui::IsItemHovered(),active=ImGui::IsItemActive();
        if(hover || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if(active) {
        const float minimum=(std::min)(40*current_scale,(heights[index]+heights[index+1])*.4f);
        const float delta=(std::clamp)(ImGui::GetIO().MouseDelta.y,minimum-heights[index],heights[index+1]-minimum);
        heights[index]+=delta; heights[index+1]-=delta; weights=heights;
    }
    ImGui::GetWindowDrawList()->AddLine(ImVec2(point.x,point.y+thickness*.5f),ImVec2(point.x+ImGui::GetItemRectSize().x,point.y+thickness*.5f),
        ImGui::GetColorU32(hover||active?ImGuiCol_SeparatorActive:ImGuiCol_Separator),hover||active?2.0f:1.0f);
    if(ImGui::IsItemDeactivated()) {
        const auto path=local_directory(); if(!path.empty()) save_app_settings(std::filesystem::path(path)/L"settings.json",app_settings,SaveMode::Deferred);
    }
}
void draw_group_rules(bool ip) {
    auto& service=server_groups(); auto& filters=service.filters(browser_source());
    auto& view=ui.server_views[static_cast<unsigned>(browser_source())];
    auto& rules=ip?filters.ip_list:filters.keywords;
    auto& selected=ip?view.selected_ips:view.selected_keywords;
    auto& white=ip?filters.whitelist:filters.keyword_whitelist;
    auto& input=ip?view.ip_input:view.keyword_input;
    auto& error=ip?view.ip_error:view.keyword_error;
    for(auto it=selected.begin();it!=selected.end();) {
        if(std::find(rules.begin(),rules.end(),*it)==rules.end()) it=selected.erase(it); else ++it;
    }
    ImGui::PushID(ip?"ip_rules":"keyword_rules");
    bool changed=false;
    auto& use=ip?filters.use_ips:filters.use_keywords;
    if(ImGui::BeginTable("rule_toolbar",2,ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableSetupColumn("名单",ImGuiTableColumnFlags_WidthStretch);
        const float width=ImGui::CalcTextSize("删除 取消选择").x+ImGui::GetStyle().FramePadding.x*4+ImGui::GetStyle().ItemSpacing.x;
        ImGui::TableSetupColumn("操作",ImGuiTableColumnFlags_WidthFixed,width);
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(ip?"IP / 端口名单":"关键词名单"); ImGui::TableSetColumnIndex(1);
        if(!selected.empty()) {
            if(ImGui::Button("删除")) {
                rules.erase(std::remove_if(rules.begin(),rules.end(),[&](const std::string& value) { return selected.count(value)!=0; }),rules.end());
                selected.clear(); changed=true;
            }
            ImGui::SameLine(); if(ImGui::Button("取消选择")) selected.clear();
        }
        ImGui::EndTable();
    }
    int mode=white?1:0;
    if(ImGui::BeginTable("rule_inputs",4,ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableSetupColumn("使用",ImGuiTableColumnFlags_WidthFixed,ImGui::GetFrameHeight());
        ImGui::TableSetupColumn("规则",ImGuiTableColumnFlags_WidthFixed,72*current_scale);
        ImGui::TableSetupColumn("输入",ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("添加",ImGuiTableColumnFlags_WidthFixed,ImGui::CalcTextSize("添加").x+ImGui::GetStyle().FramePadding.x*2);
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0);
        if(ImGui::Checkbox("##use_rules",&use)) changed=true;
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("使用名单规则");
        ImGui::TableSetColumnIndex(1); ImGui::SetNextItemWidth(-1);
        if(ImGui::Combo("##rule_mode",&mode,"黑名单\0白名单\0")) { white=mode==1; changed=true; }
        ImGui::TableSetColumnIndex(2); ImGui::SetNextItemWidth(-1);
        const bool enter=ui_text::InputTextWithHint("##new_rule",ip?"IP / IP:端口 / CIDR":"关键词",&input,ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::TableSetColumnIndex(3);
        if(ImGui::Button("添加") || enter) { if(add_group_rule(rules,input,ip,error)) { input.clear(); changed=true; } }
        ImGui::EndTable();
    }
    if(!error.empty()) ui_text::TextWrapped("%s",error.c_str());
    if(rules.empty()) ui_text::TextDisabled("暂无条目，不限制%s",ip?"IP":"关键词");
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,ImGui::GetFrameHeight()*.5f);
    const float full_width=ImGui::GetContentRegionAvail().x;
    for(std::size_t i=0;i<rules.size();++i) {
        const auto& rule=rules[i]; ImGui::PushID(static_cast<int>(i));
        const bool checked=selected.count(rule)!=0;
        const float width=(std::min)(ImGui::CalcTextSize(rule.c_str()).x+16*current_scale,full_width);
        if(i) { ImGui::SameLine(); if(ImGui::GetContentRegionAvail().x<width) ImGui::NewLine(); }
        ImGui::PushStyleColor(ImGuiCol_Button,checked?ui_theme::color("ChipSelected"):ui_theme::color("Chip"));
        ImGui::PushStyleColor(ImGuiCol_Border,checked?ui_theme::color("Info"):ImGui::GetStyleColorVec4(ImGuiCol_Border));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,checked?1.0f:0.0f);
        if(ImGui::Button(rule.c_str(),ImVec2(width,0))) { if(checked) selected.erase(rule); else selected.insert(rule); }
        ImGui::PopStyleVar(); ImGui::PopStyleColor(2);
        if(ImGui::BeginPopupContextItem("rule_copy")) { if(ImGui::MenuItem("复制")) ImGui::SetClipboardText(rule.c_str()); ImGui::EndPopup(); }
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    if(changed) { service.save_filters(browser_source()); view.page.reset(); view.host_page.reset(); }
    ImGui::PopID();
}
void draw_favorite_undo(ServerGroupService& service,float scale) {
    if(browser_source()!=ServerSource::Favorites || !service.clear_pending()) return;
    const auto remaining=service.clear_remaining_ms();
    const std::string label="还有"+std::to_string((remaining+999)/1000)+"秒删除";
    const float width=175*scale,height=ImGui::GetFrameHeight();
    ImGui::SameLine();
    ImGui::SetCursorPosX((std::max)(ImGui::GetCursorPosX(),ImGui::GetWindowContentRegionMax().x-width));
    const auto a=ImGui::GetCursorScreenPos(),b=ImVec2(a.x+width,a.y+height);
    const bool clicked=ImGui::InvisibleButton("##restore_favorites",ImVec2(width,height));
    auto* draw=ImGui::GetWindowDrawList(); const float rounding=ImGui::GetStyle().FrameRounding;
    draw->AddRectFilled(a,b,ImGui::GetColorU32(ImGui::IsItemHovered()?ImGuiCol_ButtonHovered:ImGuiCol_Button),rounding);
    auto fill=ui_theme::color("Info"); fill.w*=.4f;
    draw->PushClipRect(a,ImVec2(a.x+width*static_cast<float>(remaining)/30000,b.y),true);
    draw->AddRectFilled(a,b,ImGui::GetColorU32(fill),rounding); draw->PopClipRect();
    const auto text_size=ImGui::CalcTextSize(label.c_str());
    draw->AddText(ImVec2(a.x+(width-text_size.x)*.5f,a.y+(height-text_size.y)*.5f),ImGui::GetColorU32(ImGuiCol_Text),label.c_str());
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("点击还原收藏夹");
    if(clicked && service.undo_clear()) ui.server_views[static_cast<unsigned>(ServerSource::Favorites)].page.reset();
}
void draw_server_group_page(float scale) {
    auto& service=server_groups(); service.initialize();
    ui_text::TextUnformatted("服务器");
    draw_server_search_filters(browser_source());
    if(ImGui::Button(service.searching()?"停止搜索":"搜索服务器")) { if(service.searching()) service.stop_search(); else service.search(browser_source()); }
    ImGui::SameLine();
    if(ImGui::Button(service.refreshing()?"停止刷新":"刷新服务器")) {
        if(service.refreshing()) service.stop_refresh(); else { std::vector<std::uint64_t> keys; for(const auto* row:group_rows()) keys.push_back(row->key()); service.refresh(keys); }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(browser_source()==ServerSource::Favorites && service.clear_pending());
    if(ImGui::Button("清除列表")) ImGui::OpenPopup("清除服务器记录");
    ImGui::EndDisabled();
    const auto parent_pos=ImGui::GetWindowPos(),parent_size=ImGui::GetWindowSize();
    ImGui::SetNextWindowPos(ImVec2(parent_pos.x+parent_size.x*.5f,parent_pos.y+parent_size.y*.5f),ImGuiCond_Appearing,ImVec2(.5f,.5f));
    const std::string clear_prompt=std::string("清除“")+server_source_name(browser_source())+"”的本机列表？其他标签保留。";
    const float prompt_width=ImGui::CalcTextSize(clear_prompt.c_str()).x+ImGui::GetStyle().WindowPadding.x*2+12*scale;
    const float popup_width=(std::min)((std::max)(360*scale,prompt_width+ImGui::GetStyle().ScrollbarSize),parent_size.x-24*scale);
    ImGui::SetNextWindowSize(ImVec2(popup_width,0));
    ImGui::SetNextWindowSizeConstraints(ImVec2(popup_width,0),ImVec2(popup_width,parent_size.y-24*scale));
    if(ImGui::BeginPopupModal("清除服务器记录",nullptr,ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("清除“%s”的本机列表？其他标签保留。",server_source_name(browser_source()));
        if(browser_source()==ServerSource::Favorites) ImGui::TextWrapped("收藏夹记录会暂存 30 秒，期间可以还原。");
        if(ImGui::Button("确定清除") || ImGui::IsKeyPressed(ImGuiKey_Enter)) { if(service.clear(browser_source())) { auto& view=ui.server_views[static_cast<unsigned>(browser_source())]; view.selected=0; view.page.reset(); } ImGui::CloseCurrentPopup(); }
        ImGui::SameLine(); if(ImGui::Button("取消") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup(); ImGui::EndPopup();
    }
    if(browser_source()==ServerSource::Favorites) {
        ImGui::SameLine();
        const float undo_width=service.clear_pending()?175*scale+ImGui::GetStyle().ItemSpacing.x:0;
        const float input_width=(std::min)(250*scale,ImGui::GetContentRegionAvail().x-undo_width-ImGui::CalcTextSize("添加").x-ImGui::GetStyle().FramePadding.x*2-ImGui::GetStyle().ItemSpacing.x);
        ImGui::SetNextItemWidth((std::max)(120*scale,input_width));
        const bool enter=ui_text::InputTextWithHint("##favorite_address","IP:端口",&ui.favorite_address,ImGuiInputTextFlags_EnterReturnsTrue);
        if(ImGui::IsItemEdited()) ui.favorite_add_error.clear();
        ImGui::SameLine();
        if(ImGui::Button("添加") || enter) {
            if(const auto key=service.add_favorite(ui.favorite_address)) {
                auto& view=ui.server_views[static_cast<unsigned>(ServerSource::Favorites)];
                view.selected=*key; view.page.reset();
                ui.favorite_address.clear(); ui.favorite_add_error.clear();
            } else ui.favorite_add_error=service.status();
        }
    } else if(browser_source()==ServerSource::History) {
        ImGui::SameLine(); ImGui::SetNextItemWidth(145*scale);
        auto& view=ui.server_views[static_cast<unsigned>(ServerSource::History)];
        const char* preview=view.sort==ServerSortColumn::Played?(view.descending?"最近游玩":"最早游玩"):"表头排序";
        if(ImGui::BeginCombo("##history_order",preview)) {
            for(int i=0;i<2;++i) if(ImGui::Selectable(i==0?"最近游玩":"最早游玩",view.sort==ServerSortColumn::Played && view.descending==(i==0))) {
                view.sort=ServerSortColumn::Played; view.descending=i==0; view.page.reset(); view.host_page.reset();
            }
            ImGui::EndCombo();
        }
    }
    draw_favorite_undo(service,scale);
    ui_text::Text("显示 %zu / %zu",group_rows().size(),service.records().size());
    ImGui::SameLine();
    if(browser_source()==ServerSource::Favorites && !ui.favorite_add_error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text,ui_theme::color("Error")); ui_text::TextWrapped("%s",ui.favorite_add_error.c_str()); ImGui::PopStyleColor();
    } else ui_text::TextWrapped("%s",service.status().c_str());
    if(service.refreshing()) { char label[64]{}; std::snprintf(label,sizeof(label),"%zu / %zu",service.refresh_done(),service.refresh_total()); ImGui::ProgressBar(service.refresh_total()?static_cast<float>(service.refresh_done())/service.refresh_total():0,ImVec2(-1,0),label); }
    draw_server_tabs(false);
    auto& view=ui.server_views[static_cast<unsigned>(browser_source())];
    if(ImGui::BeginTable("group_content",2,ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("服务器列表",ImGuiTableColumnFlags_WidthStretch,2); ImGui::TableSetupColumn("详情与筛选",ImGuiTableColumnFlags_WidthStretch,1);
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); draw_group_table(false);
        ImGui::TableSetColumnIndex(1);
        const float gap=ImGui::GetStyle().ItemSpacing.y;
        auto heights=pane_heights(app_settings.server_panes,ImGui::GetContentRegionAvail().y-12*scale-gap*5);
        ImGui::BeginChild("group_detail_panel",ImVec2(0,heights[0]),true,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        draw_group_detail_actions();
        ImGui::BeginChild("group_detail_scroll",ImVec2(0,-primary_button_height()-ImGui::GetStyle().ItemSpacing.y)); draw_group_details(); ImGui::EndChild();
        ImGui::BeginDisabled(!service.records().count(view.selected) || match_session.active() || host_server_match.active());
        if(primary_button("加入游戏",-1)) {
            join_server_direct(service.records().at(view.selected));
        }
        ImGui::EndDisabled(); ImGui::EndChild();
        pane_splitter("##group_split_0",heights,app_settings.server_panes,0);
        ImGui::BeginChild("keyword_panel",ImVec2(0,heights[1]),true); draw_group_rules(false); ImGui::EndChild();
        pane_splitter("##group_split_1",heights,app_settings.server_panes,1);
        ImGui::BeginChild("ip_panel",ImVec2(0,heights[2]),true); draw_group_rules(true); ImGui::EndChild();
        ImGui::EndTable();
    }
}

// --- 匹配页与小窗口布局 ---
void draw_matching_lobbies(Controller& state) {
    ImGui::SeparatorText("匹配大厅列表");
    struct Cache { std::uint64_t revision = ~0ULL; std::vector<LobbyListRow> rows; };
    static Cache cache;
    if (cache.revision != state.catalog().revision()) {
        cache.rows.clear(); for (const auto& item : state.catalog().records()) cache.rows.push_back(make_lobby_list_row(item.second.lobby));
        sort_search_rows(cache.rows,state,ui.match_sort,ui.match_sort_descending,ui.matching_steam_order); cache.revision = state.catalog().revision();
    }
    if (ImGui::BeginTable("match_lobbies_split", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("大厅列表", ImGuiTableColumnFlags_WidthStretch, 2); ImGui::TableSetupColumn("大厅详情", ImGuiTableColumnFlags_WidthStretch, 1);
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0);
        ImGui::BeginChild("match_paged_lobbies",ImVec2(0,0),false,ImGuiWindowFlags_NoScrollbar);
        auto& page=ui.match_page; auto range=page.range(cache.rows.size(),app_settings.list_page_size);
        std::uint64_t activated=0;
        if (ImGui::BeginTable("match_lobbies", 6, ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable | (ui.matching_steam_order?ImGuiTableFlags_SortTristate:0),ImVec2(0,ui_list::TableHeight(range)))) {
            ui_list::ResetScroll(page);
            const char* headers[] = {"大厅 ID", "地图", "状态", "模式/难度", "人数/上限", "服务器"};
            for (const auto* header : headers) ImGui::TableSetupColumn(header);
            prepare_external_order_headers(ui.matching_steam_order);
            ImGui::TableSetupScrollFreeze(0,1); ImGui::TableHeadersRow();
            if (auto* specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsCount && specs->SpecsDirty) {
                ui.match_sort = static_cast<LobbySortColumn>(specs->Specs[0].ColumnIndex);
                ui.match_sort_descending = specs->Specs[0].SortDirection == ImGuiSortDirection_Descending;
                ui.matching_steam_order=false;
                sort_search_rows(cache.rows,state,ui.match_sort,ui.match_sort_descending,ui.matching_steam_order); specs->SpecsDirty = false;
                page.reset(); range=page.range(cache.rows.size(),app_settings.list_page_size);
            }
            ui_list::BufferedClipper clipper; clipper.Begin(range.size());
            while (clipper.Step()) for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& row = cache.rows[range.begin+static_cast<std::size_t>(i)]; ImGui::PushID(std::to_string(row.id).c_str());
                ImGui::TableNextRow(0,ImGui::GetFrameHeight()); ImGui::TableSetColumnIndex(0);
                const auto action=ui_list::Row(ImGui::GetCursorScreenPos(),ImGui::GetFrameHeight(),row.id==ui.match_selected_id,app_settings.double_click_join);
                if(action!=ui_list::RowAction::None) ui.match_selected_id=row.id;
                if(action==ui_list::RowAction::Activate) activated=row.id;
                ImGui::PushStyleColor(ImGuiCol_Text,match_session.lobby()==row.id?ui_theme::color("MatchCurrent"):match_session.blacklisted(row.id)?ui_theme::color("MatchBlocked"):ImGui::GetStyleColorVec4(ImGuiCol_Text));
                ui_text::TextUnformatted(std::to_string(row.id).c_str());
                ImGui::TableSetColumnIndex(1); ui_text::TextUnformatted(row.campaign.c_str()); ImGui::TableSetColumnIndex(2); ui_text::TextUnformatted(row.state.c_str());
                ImGui::TableSetColumnIndex(3); ui_text::TextUnformatted(row.difficulty.c_str()); ImGui::TableSetColumnIndex(4); ui_text::Text("%s / %s", row.players_text.c_str(), row.capacity_text.c_str());
                ImGui::TableSetColumnIndex(5); ui_text::TextUnformatted(row.server_type.c_str()); ImGui::PopStyleColor(); ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ui_list::Footer(page,range); ImGui::EndChild();
        ImGui::TableSetColumnIndex(1); ImGui::BeginChild("match_lobby_details");
        const auto found = state.catalog().records().find(ui.match_selected_id);
        if (found != state.catalog().records().end()) draw_lobby(found->second); else ui_text::TextWrapped("选择大厅查看详情。");
        ImGui::EndChild(); ImGui::EndTable();
        if(activated) request_lobby_match(state,activated);
    }
}

void draw_matching_main_actions(Controller& state) {
    const bool in_room=lobby_present() && !ui.host_creating;
    const float button_width=(std::max)(1.0f,(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x*2)/3);
    if (host_server_match.active()) {
        ui_text::TextDisabled("匹配中，请先在提示框取消，再修改玩法或配置");
    } else if (ui.host_creating || ui.host_closing) {
        ImGui::BeginDisabled(ui.host_closing);
        if (ImGui::Button(ui.host_closing ? "正在退出" : "取消创建")) ui.host_cancel = true;
        ImGui::EndDisabled();
    } else if (in_room) {
        ImGui::BeginDisabled(native_lobby_bridge.busy());
        if (primary_button("离开大厅")) {
            if (match_session.active()) stop_matching(state);
            const auto game = game_connection_bridge.snapshot();
            NativeLobbyRequest request;
            request.action = NativeLobbyAction::Leave;
            request.session = game.native_session; request.lobby = room().lobby();
            if (game.native_fresh(GetTickCount64()) && game.identity.native_lobby == request.lobby && native_lobby_bridge.request(request)) ui.host_closing = true;
            else ui.match_message = "等待游戏确认当前大厅后再离开。";
        }
        if (lobby_is_host()) {
            ImGui::SameLine();
            const bool ready = host_settings_ready();
            ImGui::BeginDisabled(!ready);
            if (primary_button("开始游戏")) {
                begin_host_server_match(group_rows(true));
            }
            ImGui::EndDisabled();
            if (!ready) { ImGui::SameLine(); ui_text::TextDisabled(game_connection.native_game_started ? "游戏已开始" : "等待原生大厅就绪"); }
        }
        ImGui::EndDisabled();
    } else {
        ImGui::BeginDisabled(native_lobby_bridge.busy() || match_session.active());
        if (animated_button("创建大厅",button_width)) create_default_lobby(state);
        ImGui::SameLine();
        if(animated_button("加入大厅",button_width)) { ui.manual_join_open=true; ui.manual_join_message.clear(); ui.manual_join_error=false; }
        ImGui::SameLine();
        if (animated_button("匹配大厅",button_width)) start_matching(state);
        ImGui::EndDisabled();
    }
}

void draw_matching_page(Controller& state, float scale) {
#ifdef LOBBYSCREENING_UI_FIXTURE
    fixture_footer_clipped=false;
#endif
    initialize_matching_page(state);
    const bool hosting_layout=ui.host_creating || host_server_match.active() || (lobby_present() && lobby_is_host());
    auto& left_weights=hosting_layout?app_settings.hosting_left_panes:app_settings.matching_left_panes;
    auto& right_weights=hosting_layout?app_settings.hosting_panes:app_settings.matching_panes;
    ui_text::TextUnformatted("大厅匹配");
    if (!ImGui::BeginTable("matching_layout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) return;
    ImGui::TableSetupColumn("地图与配置", ImGuiTableColumnFlags_WidthStretch, .35f);
    ImGui::TableSetupColumn("玩法与状态", ImGuiTableColumnFlags_WidthStretch, .65f);
    ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0);
    const float total = ImGui::GetContentRegionAvail().y;
    const float gap = ImGui::GetStyle().ItemSpacing.y;
    auto left_heights=pane_heights(left_weights,total-12*scale-gap*5);
    draw_matching_map_list(state,left_heights[0]);
    pane_splitter("##map_split_0",left_heights,left_weights,0);
    draw_matching_profiles(state,true,left_heights[1]);
    pane_splitter("##map_split_1",left_heights,left_weights,1);
    draw_matching_profiles(state,false,left_heights[2]);
    ImGui::TableSetColumnIndex(1);
    ImGui::BeginChild("matching_main",ImVec2(0,total),false);
    const bool in_room=lobby_present() && !ui.host_creating;
    auto heights=pane_heights(right_weights,ImGui::GetContentRegionAvail().y-12*scale-gap*5);
    const bool task_running=host_server_match.active() || match_session.active();
    const float info_content_width=ImGui::GetContentRegionAvail().x-ImGui::GetStyle().WindowPadding.x*2;
    const float available_span=(std::max)(1.f,info_content_width-gap*2-6*scale);
    const float min_side=(std::min)(160*scale,available_span*.5f);
    const float information_width=(std::clamp)(available_span*(1-app_settings.room_width_ratio),min_side,available_span-min_side);
    if(task_running) {
        const float width=in_room?information_width:info_content_width;
        const float footer=host_server_match.active()?host_actions_height(width,false):task_actions_height(match_action_labels(),width);
        // A dragged divider must not hide the task controls. Borrow space from
        // scrollable neighbors without changing the user's saved proportions.
        float missing=(std::max)(0.f,footer+ImGui::GetTextLineHeightWithSpacing()*2+ImGui::GetStyle().WindowPadding.y*2+32*scale-heights[1]);
        for(int neighbor:{0,2}) {
            const float take=(std::min)(missing,(std::max)(0.f,heights[neighbor]-40*scale));
            heights[neighbor]-=take; heights[1]+=take; missing-=take;
        }
    }
    ImGui::BeginChild("matching_conditions_panel",ImVec2(0,heights[0]),true);
    if(in_room) draw_room_gameplay();
    else if(ui.host_creating) { ImGui::SeparatorText("设置大厅玩法"); ui_text::TextWrapped("创建地图：%s",matching_map_title(ui.create_profile.host_campaign).c_str()); }
    else draw_matching_conditions(scale);
    ImGui::EndChild();
    pane_splitter("##match_split_0",heights,right_weights,0);
    ImGui::BeginChild("matching_info_panel",ImVec2(0,heights[1]),true,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    const float info_span=ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x*2-6*scale;
    const float info_side=(std::min)(160*scale,(std::max)(1.f,info_span)*.5f);
    const float actual_information_width=(std::clamp)(info_span*(1-app_settings.room_width_ratio),info_side,(std::max)(info_side,info_span-info_side));
    if(in_room) ImGui::BeginChild("matching_info_left",ImVec2(actual_information_width,0),false,ImGuiWindowFlags_NoScrollbar);
    ImGui::SeparatorText("提示 / 信息");
    const bool actions=host_server_match.active() || match_session.active();
    const float action_height=host_server_match.active()?host_actions_height(ImGui::GetContentRegionAvail().x,false):task_actions_height(match_action_labels(),ImGui::GetContentRegionAvail().x);
    ImGui::BeginChild("matching_info_scroll",ImVec2(0,actions?-action_height-ImGui::GetStyle().ItemSpacing.y*2:0));
    if(host_server_match.active()) { draw_host_match_status(); draw_connection_row(); }
    else { draw_match_status(state); if(!ui.host_match_message.empty()) ui_text::TextWrapped("%s",ui.host_match_message.c_str()); }
    draw_match_details(state); ImGui::EndChild();
    if(actions) { ImGui::Separator(); if(host_server_match.active()) draw_host_match_actions(); else draw_match_actions(state); }
    if(in_room) {
        ImGui::EndChild(); ImGui::SameLine();
        float information_ratio=actual_information_width/(std::max)(1.f,info_span);
        if(room_ratio_splitter("##room_width_split",information_ratio,info_span,true)) {
            app_settings.room_width_ratio=1-information_ratio;
            const auto directory=local_directory(); if(!directory.empty()) save_app_settings(std::filesystem::path(directory)/L"settings.json",app_settings,SaveMode::Deferred);
        }
        ImGui::SameLine(); ImGui::BeginChild("matching_room",ImVec2(0,0),false); draw_lobby_room(); ImGui::EndChild();
    }
    ImGui::EndChild();
    pane_splitter("##match_split_1",heights,right_weights,1);
    ImGui::BeginChild("matching_results_panel",ImVec2(0,heights[2]),true);
    if(in_room && lobby_is_host()) draw_host_group_picker(); else draw_matching_lobbies(state);
    ImGui::EndChild();
    ImGui::EndChild(); ImGui::EndTable();
}

void draw_sidebar(float scale) {
    ImGui::BeginChild("sidebar", ImVec2(92 * scale, 0), true);
    ui_text::TextDisabled("LOBBY"); ImGui::Separator(); ImGui::Spacing();
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5 * scale);
    const auto tab = [scale](const char* title, int page, bool selected) {
        ImGui::PushStyleColor(ImGuiCol_Button, selected ? ui_theme::color("SidebarSelected") : ui_theme::color("Sidebar"));
        if (ImGui::Button(title, ImVec2(-1, 35 * scale))) { ui.matching_page = page == 1; ui.server_group_page = page == 2; }
        ImGui::PopStyleColor();
    };
    tab("大厅频道", 0, !ui.matching_page && !ui.server_group_page);
    tab("大厅匹配", 1, ui.matching_page);
    tab("服务器", 2, ui.server_group_page);
    ImGui::PopStyleVar();
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - 55 * scale);
    ImGui::BeginDisabled(host_server_match.active());
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,7*scale);
    ImGui::PushStyleColor(ImGuiCol_Button,ui_theme::color("Sidebar"));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
    const auto settings_pos=ImGui::GetCursorScreenPos();
    if(ImGui::Button("##settings",ImVec2(-1,36*scale))) ui.settings_open=true;
    auto* draw=ImGui::GetWindowDrawList(); const auto tint=ImGui::GetColorU32(ImGuiCol_Text);
    const ImVec2 center(settings_pos.x+17*scale,settings_pos.y+18*scale);
    draw->AddCircle(center,5*scale,tint,12,1.5f*scale); draw->AddCircle(center,1.5f*scale,tint,8,1.2f*scale);
    for(int i=0;i<8;++i) { const float angle=i*3.14159265f/4; draw->AddLine(ImVec2(center.x+std::cos(angle)*6*scale,center.y+std::sin(angle)*6*scale),ImVec2(center.x+std::cos(angle)*8*scale,center.y+std::sin(angle)*8*scale),tint,1.5f*scale); }
    draw->AddText(ImVec2(settings_pos.x+32*scale,settings_pos.y+(36*scale-ImGui::GetFontSize())*.5f),tint,"设置");
    ImGui::PopStyleColor(2); ImGui::PopStyleVar();
    ImGui::EndDisabled();
    ImGui::EndChild();
    ImGui::SameLine();
}

void draw_channel_status(Controller& state,bool compact=false);
void draw_channel_entry_actions();
void draw_compact_matching(Controller& state) {
    bool open=true;
#ifdef LOBBYSCREENING_UI_FIXTURE
    fixture_footer_clipped=false;
#endif
    if(channel_entry.busy()){
        ui.channel_compact.reserved_height=330;
        ui.channel_compact.action_height=(ImGui::GetFrameHeightWithSpacing()*2)/current_scale;
        ui_panel::BeginCompact("加入大厅###LobbyScreeningChannelEntry",ui.channel_compact,470*current_scale,current_scale,ui.compact_reset,app_settings.compact_placement,&open);
        ui.compact_reset=false;draw_channel_status(controller(),true);ui_panel::EndCompactBody(ui.channel_compact);draw_channel_entry_actions();
        const auto p=ImGui::GetWindowPos(),sz=ImGui::GetWindowSize();
        compact_left.store(static_cast<long>(p.x));compact_top.store(static_cast<long>(p.y));compact_right.store(static_cast<long>(p.x+sz.x));compact_bottom.store(static_cast<long>(p.y+sz.y));
        ui_panel::EndCompact();if(!open) set_overlay_visible(false);return;
    }
    const float compact_width=(std::min)(470*current_scale,ImGui::GetIO().DisplaySize.x-24*current_scale);
    const float action_width=compact_width-ImGui::GetStyle().WindowPadding.x*2;
    ui.compact_panel.action_height=(host_server_match.active()?host_actions_height(action_width,true):task_actions_height(match_action_labels(true),action_width))/current_scale;
    ui_panel::BeginCompact(host_server_match.active()?"创建大厅匹配###LobbyScreeningCompact":"大厅匹配状态###LobbyScreeningCompact",
        ui.compact_panel,470*current_scale,current_scale,ui.compact_reset,app_settings.compact_placement,&open);
    ui.compact_reset=false;
    if (host_server_match.active()) { draw_host_match_status(); draw_connection_row(); }
    else { draw_match_status(state); draw_match_details(state); }
    ui_panel::EndCompactBody(ui.compact_panel);
    if(host_server_match.active()) draw_host_match_actions(true); else draw_match_actions(state,true);
    const auto position = ImGui::GetWindowPos();
    const auto size = ImGui::GetWindowSize();
    compact_left.store(static_cast<long>(position.x));
    compact_top.store(static_cast<long>(position.y));
    compact_right.store(static_cast<long>(position.x + size.x));
    compact_bottom.store(static_cast<long>(position.y + size.y));
    ui_panel::EndCompact();
    if(!open) set_overlay_visible(false);
}

bool background_window_visible() {
    return app_settings.background_running && app_settings.background_compact &&
        !visible.load() && !compact_visible.load() && !debug_window::visible() &&
        !ui.settings_open && !ui.manual_join_open && !ui.help.open &&
        !ImGui::GetCurrentContext()->OpenPopupStack.Size;
}
void draw_background_window() {
    const float scale=current_scale;
    const ImVec2 size(300*scale,92*scale);
    ImGui::SetNextWindowPos(ui_panel::CompactPosition(ImGui::GetIO().DisplaySize,size,12*scale,app_settings.compact_placement));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    // The current theme supplies WindowBg alpha; this HUD never captures input.
    if(ImGui::Begin("后台运行###LobbyShieldBackground",nullptr,ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoBringToFrontOnFocus)) {
        ImGui::TextUnformatted("后台运行");
        if(host_server_match.active()) ImGui::Text("建房：%s",host_phase_name(host_server_match.phase()));
        else if(channel_entry.busy()) ImGui::TextUnformatted("加入大厅：检查中");
        else if(match_session.active()) ImGui::TextUnformatted("大厅匹配中");
        else if(controller().running()) ImGui::Text("大厅搜索：%zu 次",controller().batches());
        else if(server_groups().busy()) ImGui::TextUnformatted("服务器查询中");
        else if(!channel_data().working()) ImGui::TextUnformatted("暂无任务");
        if(channel_data().working()) ImGui::Text("服务器数据：%zu / %zu",channel_data().received(),channel_data().total());
    }
    ImGui::End();ImGui::PopStyleVar();
}

// --- 大厅频道布局 ---
void draw_channel_search(float scale) {
    ImGui::SeparatorText("Steam 搜索条件（下次搜索生效）");
    static const char* modes[] = {"", "coop", "realism", "versus", "survival", "scavenge"};
    static const char* states[] = {"", "lobby", "playing"};
    static const char* difficulties[] = {"", "easy", "normal", "hard", "impossible"};
    if(ImGui::GetContentRegionAvail().x<320*scale) {
        if(ImGui::BeginTable("compact_channel_search",2,ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn(); field_label("模式"); combo_string("##channel_mode",ui.config.search.mode,modes,6,"任意\0战役\0写实\0对抗\0生存\0清道夫\0",-1);
            ImGui::TableNextColumn(); field_label("状态"); combo_string("##channel_state",ui.config.search.state,states,3,"游戏与大厅\0仅大厅\0仅游戏\0",-1);
            ImGui::TableNextColumn(); field_label("难度"); combo_string("##channel_difficulty",ui.config.search.difficulty,difficulties,5,"任意\0简单\0中等\0困难\0专家\0",-1);
            ImGui::TableNextColumn(); field_label("距离"); ImGui::Combo("##channel_distance",&ui.config.search.distance,"近\0默认\0远\0全球\0");
            ImGui::TableNextColumn(); field_label("上限 1–50"); ui_text::InputInt("##channel_limit",&ui.config.search.result_limit,0,0);
            ImGui::TableNextColumn(); field_label("最少空位"); ui_text::InputInt("##channel_slots",&ui.config.search.available_slots,0,0);
            ImGui::EndTable();
        }
        filter_rows(ui.config.search,scale); draw_near_filter(ui.config.search,scale); return;
    }
    combo_string("模式", ui.config.search.mode, modes, 6, "任意\0战役\0写实\0对抗\0生存\0清道夫\0", 110 * scale); ImGui::SameLine();
    combo_string("状态##search", ui.config.search.state, states, 3, "游戏与大厅\0仅大厅\0仅游戏\0", 110 * scale);
    combo_string("难度##search", ui.config.search.difficulty, difficulties, 5, "任意\0简单\0中等\0困难\0专家\0", 110 * scale); ImGui::SameLine();
    ImGui::SetNextItemWidth(110 * scale); ImGui::Combo("距离", &ui.config.search.distance, "近\0默认\0远\0全球\0");
    ImGui::SetNextItemWidth(85 * scale); ui_text::InputInt("上限 1-50", &ui.config.search.result_limit, 0, 0); ImGui::SameLine();
    ImGui::SetNextItemWidth(85 * scale); ui_text::InputInt("最少空位", &ui.config.search.available_slots, 0, 0);
    filter_rows(ui.config.search, scale);
    draw_near_filter(ui.config.search, scale);
}

void draw_channel_local(float scale) {
    static const char* states[]={"","lobby","playing"};static const char* difficulties[]={"","easy","normal","hard","impossible"};
    ImGui::SeparatorText("本地显示筛选（即时生效）");
    int campaign=static_cast<int>(ui.config.display.campaign_filter);
    field_label("战役");ImGui::SetNextItemWidth(-1);
    if(ImGui::Combo("##local_campaign",&campaign,"任意\0官方战役\0附加战役\0已安装的附加战役\0"))ui.config.display.campaign_filter=static_cast<CampaignFilter>(campaign);
    if(ImGui::BeginTable("local_selectors",2,ImGuiTableFlags_SizingStretchSame)){
        ImGui::TableNextColumn();field_combo("状态",ui.config.display.state,states,3,"游戏与大厅\0仅大厅\0仅游戏\0");
        ImGui::TableNextColumn();field_combo("难度",ui.config.display.difficulty,difficulties,5,"任意\0简单\0中等\0困难\0专家\0");ImGui::EndTable();}
    ImGui::Checkbox("隐藏声明人数超过容量",&ui.config.hide_invalid_counts);
    channel_widget("hide_invalid");same_line_checkbox("隐藏无服务器大厅");
    ImGui::Checkbox("隐藏无服务器大厅",&ui.config.hide_without_server_data);
    if(ImGui::IsItemHovered())ImGui::SetTooltip("只显示已取得有效 IP:端口、且最近获取未失败的大厅。\n隐藏不影响后台获取和重试。");
    channel_widget("hide_without_data");
    ImGui::SeparatorText("附加功能");
    ImGui::Checkbox("有效入厅",&ui.config.verify_entry);
    if(ImGui::IsItemHovered())ImGui::SetTooltip("以小窗口确认入厅和地图加载；已有服务器地址时核对 IP 与端口，入图后 10 秒结束。");
    channel_widget("verify_entry");same_line_checkbox("获取服务器数据");
    ImGui::Checkbox("获取服务器数据",&ui.config.fetch_server_data);
    channel_widget("fetch_enabled");
    if(ImGui::IsItemHovered())ImGui::SetTooltip("对通过本地显示条件的大厅短暂入厅获取数据，随后自动离开；停止搜索不停止获取。");
    (void)scale;
}
void draw_channel_types() {
    ImGui::SeparatorText("类型筛选");
    ImGui::Checkbox("启用类型筛选",&ui.config.type_filters_enabled);
    channel_widget("type_enabled");ImGui::SameLine();
    const float add_width=ImGui::CalcTextSize("添加").x+ImGui::GetStyle().FramePadding.x*2;
    const float type_label=ImGui::CalcTextSize("类型").x+ImGui::GetStyle().ItemSpacing.x;
    if(ImGui::GetContentRegionAvail().x<type_label+add_width+95*current_scale+ImGui::GetStyle().ItemSpacing.x)ImGui::NewLine();
    ImGui::AlignTextToFramePadding();ImGui::TextUnformatted("类型");ImGui::SameLine();
    ImGui::SetNextItemWidth((std::max)(70*current_scale,ImGui::GetContentRegionAvail().x-add_width-ImGui::GetStyle().ItemSpacing.x));
    ImGui::Combo("##new_type",&ui.channel_add_type,"ip地址\0大厅元数据\0服务器加入数据\0");channel_widget("type_selector");ImGui::SameLine();
    ImGui::BeginDisabled(ui.config.type_filters.size()>=128);
    if(ImGui::Button("添加"))ui.config.type_filters.push_back({static_cast<FilterType>(ui.channel_add_type),true,{}});
    channel_widget("type_add");ImGui::EndDisabled();ui.channel_rules.configure(ui.config.type_filters_enabled,ui.config.type_filters);
    const char* names[]={"ip地址","大厅元数据","服务器加入数据"};
    for(int type=0;type<3;++type){bool heading=false;
        for(std::size_t i=0;i<ui.config.type_filters.size();){auto& r=ui.config.type_filters[i];if(static_cast<int>(r.type)!=type){++i;continue;}
            if(!heading){ImGui::SeparatorText(names[type]);heading=true;}
            ImGui::PushID(static_cast<int>(i));
            const auto& compiled=ui.channel_rules.rules()[i];const bool invalid=!compiled.error.empty();
            if(invalid)ImGui::PushStyleColor(ImGuiCol_Text,ui_theme::color("Error"));
            ImGui::Checkbox("##use",&r.enabled);ImGui::SameLine();
            const float reserved=ImGui::CalcTextSize(invalid?"无效 删除":"删除").x+ImGui::GetStyle().FramePadding.x*2+14;
            ImGui::SetNextItemWidth((std::max)(45.f,ImGui::GetContentRegionAvail().x-reserved));
            ui_text::InputTextWithHint("##condition",type==0?"IP 或 IP:端口":"Game.mode == \"coop\"",&r.text);
            if(invalid && ImGui::IsItemHovered())ImGui::SetTooltip("%s",compiled.error.c_str());
            if(invalid){ImGui::SameLine();ImGui::TextUnformatted("无效");if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",compiled.error.c_str());}
            ImGui::SameLine();const bool remove=ImGui::Button("删除");
            if(invalid)ImGui::PopStyleColor();ImGui::PopID();
            if(remove){ui.config.type_filters.erase(ui.config.type_filters.begin()+i);ui.channel_rules.configure(ui.config.type_filters_enabled,ui.config.type_filters);}else ++i;
        }
    }
}

void draw_channel_fetch_spinner() {
    const float height=primary_button_height(),radius=6*current_scale;
    const auto start=ImGui::GetCursorScreenPos();
    const ImVec2 center(start.x+radius+2*current_scale,start.y+height*.5f);
    const float angle=static_cast<float>(ImGui::GetTime()*5);
    auto* draw=ImGui::GetWindowDrawList();
    draw->AddCircle(center,radius,ImGui::GetColorU32(ImGuiCol_TextDisabled),24,1.5f*current_scale);
    draw->PathArcTo(center,radius,angle,angle+4.4f,24);
    draw->PathStroke(ImGui::GetColorU32(ImGuiCol_Text),0,2*current_scale);
    ImGui::Dummy(ImVec2((radius+2*current_scale)*2,height));channel_widget("fetch_spinner");
}
void draw_channel_list(Controller& state) {
#ifdef LOBBYSCREENING_UI_FIXTURE
    fixture_channel_failed_rows=0;
#endif
    const auto& style=ImGui::GetStyle();
    const bool can_stop_fetch=channel_data().fetching() || (channel_data().armed() && (state.running() || state.waiting()));
    const char* fetch_label=can_stop_fetch?"停止获取服务器":"获取服务器";
    const float search_width=state.running()?task_button_width("停止搜索"):
        task_button_width("搜索一轮")+task_button_width("持续搜索")+style.ItemSpacing.x;
    const float fetch_width=task_button_width(fetch_label)+24*current_scale+style.ItemSpacing.x;
    const float actions_width=search_width+task_button_width("清除结果")+style.ItemSpacing.x+
        (ui.config.fetch_server_data?fetch_width+style.ItemSpacing.x:0);
    const float available=ImGui::GetContentRegionAvail().x;
    const bool inline_keyword=available>=actions_width+140*current_scale+style.ItemSpacing.x;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(12*current_scale,6*current_scale));
    ImGui::SetNextItemWidth(inline_keyword?(std::min)(260*current_scale,available-actions_width-style.ItemSpacing.x):-1);
    ui_text::InputTextWithHint("##keyword","战役 / 作者 / 大厅 ID",&ui.config.keyword);channel_widget("keyword");
    ImGui::PopStyleVar();
    if(inline_keyword)ImGui::SameLine();
    ImGui::BeginDisabled(match_session.active() || ui.match_start_pending);
    if (!state.running()) {
        ImGui::BeginDisabled(state.waiting());
        if (primary_button("搜索一轮")) start_search(state, false);
        channel_widget("search");
        same_line_if_fits("持续搜索",true);
        if (primary_button("持续搜索")) start_search(state, true);
        channel_widget("continuous_search");
        ImGui::EndDisabled();
    } else {if(primary_button("停止搜索"))state.stop();channel_widget("stop_search");}
    same_line_if_fits("清除结果",true);
    if (primary_button("清除结果")) { channel_data().clear();state.clear_results(); selected_id = 0; ui_message = "当前列表已清除。"; }
    ImGui::EndDisabled();
    if(ui.config.fetch_server_data){
        const bool fetching=channel_data().fetching();
        const float width=task_button_width(fetch_label)+(fetching?16*current_scale+style.ItemSpacing.x:0);
        ImGui::SameLine();
        if(ImGui::GetContentRegionAvail().x<width)ImGui::NewLine();
        ImGui::SetCursorPosX((std::max)(ImGui::GetCursorPosX(),ImGui::GetWindowContentRegionMax().x-width));
        if(fetching){draw_channel_fetch_spinner();ImGui::SameLine();}
        ImGui::BeginDisabled(!can_stop_fetch && ui.channel_candidates.empty());
        if(primary_button(fetch_label)) {
            if(can_stop_fetch)channel_data().stop();
            else channel_data().resume(ui.channel_candidates);
        }
        channel_widget(can_stop_fetch?"stop_fetch":"resume_fetch");ImGui::EndDisabled();
    }
    refresh_lobby_rows(state);
    if (ImGui::GetContentRegionAvail().x < 320 * current_scale) ImGui::NewLine();
    ImGui::AlignTextToFramePadding();
    ui_text::TextWrapped("| 有效/数量 %zu/%zu | 未知 %zu | 搜索次数 %zu | 上限 %zu |",
                       ui.lobby_rows.size(), state.catalog().records().size(), ui.lobby_unknown_rows, state.batches(), state.saturated());
    if(ui.config.fetch_server_data){same_line_if_fits("服务器 00000/00000");ui_text::Text("服务器 %zu/%zu |",channel_data().received(),channel_data().total());}
    auto& page=ui.channel_page; auto range=page.range(ui.lobby_rows.size(),app_settings.list_page_size);
    std::uint64_t activated=0;
    if (ImGui::BeginTable("lobby_list", 7, ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable | (ui.channel_steam_order?ImGuiTableFlags_SortTristate:0),ImVec2(0,ui_list::TableHeight(range)))) {
        ui_list::ResetScroll(page);
        ImGui::TableSetupColumn("大厅 ID", ImGuiTableColumnFlags_WidthStretch | (ui.channel_steam_order?0:ImGuiTableColumnFlags_DefaultSort),.5f);
        ImGui::TableSetupColumn("地图",ImGuiTableColumnFlags_WidthStretch,1);
        ImGui::TableSetupColumn("状态",ImGuiTableColumnFlags_WidthStretch,1);
        ImGui::TableSetupColumn("模式/难度",ImGuiTableColumnFlags_WidthStretch,.5f);
        ImGui::TableSetupColumn("人数/上限",ImGuiTableColumnFlags_WidthStretch,.5f);
        ImGui::TableSetupColumn("服务器",ImGuiTableColumnFlags_WidthStretch,1);
        ImGui::TableSetupColumn("IP地址",ImGuiTableColumnFlags_WidthStretch,1.3f);
        prepare_external_order_headers(ui.channel_steam_order);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        channel_widget("lobby_headers");
#ifdef LOBBYSCREENING_UI_FIXTURE
        {auto* table=ImGui::GetCurrentTable();channel_widget_bounds["id_header"]={table->Columns[0].MinX,table->RowPosY1,table->Columns[0].WidthGiven,table->RowPosY2-table->RowPosY1};}
#endif
        if (auto* specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsDirty && specs->SpecsCount > 0) {
            const auto& spec = specs->Specs[0];
            ui.channel_sort_ip=spec.ColumnIndex==6;
            if(!ui.channel_sort_ip)ui.lobby_sort = static_cast<LobbySortColumn>(spec.ColumnIndex);
            ui.lobby_sort_descending = spec.SortDirection == ImGuiSortDirection_Descending;
            ui.channel_steam_order=false;
            sort_channel_rows(state);
            page.reset(); range=page.range(ui.lobby_rows.size(),app_settings.list_page_size);
            specs->SpecsDirty = false;
        }
        ui_list::BufferedClipper clipper;
        clipper.Begin(range.size());
        while (clipper.Step()) for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
            const auto& row = ui.lobby_rows[range.begin+static_cast<std::size_t>(index)];
            ImGui::PushID(std::to_string(row.id).c_str());
            ImGui::TableNextRow(0,ImGui::GetFrameHeight());
            ImGui::TableSetColumnIndex(0);
            const auto action=ui_list::Row(ImGui::GetCursorScreenPos(),ImGui::GetFrameHeight(),selected_id==row.id,app_settings.double_click_join);
#ifdef LOBBYSCREENING_UI_FIXTURE
            if(index==0){const auto p=ImGui::GetCursorScreenPos();channel_widget_bounds["first_row"]={p.x,p.y,ImGui::GetCurrentTable()->Columns[0].WidthGiven,ImGui::GetFrameHeight()};}
#endif
            if(action!=ui_list::RowAction::None) selected_id=row.id;
            if(action==ui_list::RowAction::Activate) activated=row.id;
            const auto* d=channel_data().data(row.id);
            const bool failed=d && !d->refresh_error.empty();
            if(failed)ImGui::PushStyleColor(ImGuiCol_Text,ui_theme::color("Error"));
#ifdef LOBBYSCREENING_UI_FIXTURE
            if(failed)++fixture_channel_failed_rows;
#endif
            const auto id_text=std::to_string(row.id);const auto text_start=ImGui::GetCursorScreenPos();
            const float id_width=ImGui::GetContentRegionAvail().x;
            ImGui::PushClipRect(text_start,ImVec2(text_start.x+id_width,text_start.y+ImGui::GetFrameHeight()),true);
            ImGui::SetCursorScreenPos(ImVec2(text_start.x+id_width-ImGui::CalcTextSize(id_text.c_str()).x,text_start.y));
            ui_text::TextUnformatted(id_text.c_str());ImGui::PopClipRect();
            if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",id_text.c_str());
            ImGui::TableSetColumnIndex(1); ui_text::TextUnformatted(row.campaign.c_str());
            ImGui::TableSetColumnIndex(2); ui_text::TextUnformatted(row.state.c_str());
            ImGui::TableSetColumnIndex(3); ui_text::TextUnformatted(row.difficulty.c_str());
            ImGui::TableSetColumnIndex(4); ui_text::Text("%s / %s", row.players_text.c_str(), row.capacity_text.c_str());
            ImGui::TableSetColumnIndex(5); ui_text::TextUnformatted(row.server_type.c_str());
            ImGui::TableSetColumnIndex(6);
            const auto address=d && d->received && d->endpoint.valid()?ip_text(d->endpoint.ip)+":"+std::to_string(d->endpoint.port):"";
            ui_text::TextUnformatted(address.c_str());
            if(failed)ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ui_list::Footer(page,range);
    if(activated) join_channel_lobby(activated);
}

void draw_channel_details(Controller& state, float scale) {
    const auto found = state.catalog().records().find(selected_id);
    const bool selected = found != state.catalog().records().end();
    const float button_width=100*scale;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(12*scale,6*scale));
    ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("大厅详细信息"); ImGui::PopStyleVar();
    const float gap=ImGui::GetStyle().ItemSpacing.x;
    const float refresh_width=ImGui::CalcTextSize("刷新大厅").x+ImGui::GetStyle().FramePadding.x*2;
    ImGui::SameLine();
    if(ImGui::GetContentRegionAvail().x<refresh_width*2+button_width+gap*3)ImGui::NewLine();
    ImGui::BeginDisabled(!selected || channel_data().refreshing_lobby());
    if(ImGui::Button("刷新大厅")) {
        std::string error;
        ui_message=channel_data().refresh_lobby(selected_id,error)?"正在刷新所选大厅信息。":error;
    }
    channel_widget("refresh_lobby");ImGui::EndDisabled();
    same_line_if_fits("刷新服务器");
    ImGui::BeginDisabled(!selected || channel_data().refreshing_server(selected_id));
    if(ImGui::Button("刷新服务器")) {
        std::string error;
        ui_message=channel_data().refresh_server(selected_id,probe_environment(),error)?"正在刷新所选大厅的服务器数据。":error;
    }
    channel_widget("refresh_server");ImGui::EndDisabled();
    ImGui::SameLine();
    if(ImGui::GetContentRegionAvail().x<button_width)ImGui::NewLine();
    ImGui::SetCursorPosX((std::max)(ImGui::GetCursorPosX(),ImGui::GetWindowContentRegionMax().x-button_width));
    ImGui::BeginDisabled(!selected || match_session.active());
    if(animated_button("加入游戏",button_width)) join_channel_lobby(selected_id);
    channel_widget("join_game");
    ImGui::EndDisabled();
    ImGui::BeginChild("lobby_details_scroll", ImVec2(0, 0), false);
    if (selected) {
        const auto hidden=channel_hidden_reason(state,selected_id);
        if(!hidden.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text,ui_theme::color("Warning"));
            ui_text::TextWrapped("已从列表隐藏，详情保留。%s",hidden.c_str());
            ImGui::PopStyleColor();channel_widget("selected_hidden_reason");
        }
        draw_lobby(found->second,channel_data().data(selected_id));
    }
    else ui_text::TextWrapped("选择大厅查看详情。");
    ImGui::EndChild();
}

std::string hotkey_name(const Hotkey& hotkey);

void draw_channel_entry_actions() {
    ImGui::BeginDisabled(!channel_entry.can_leave() || ui.channel_entry_cleanup);
    if(ImGui::Button("离开大厅"))leave_channel_entry();ImGui::EndDisabled();
    same_line_if_fits("不检查直接进");ImGui::BeginDisabled(!channel_entry.can_skip() || ui.channel_entry_cleanup);
    if(ImGui::Button("不检查直接进"))skip_channel_entry();ImGui::EndDisabled();
}
void draw_channel_status(Controller& state,bool compact) {
    ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(compact?"入厅状态":"提示");
    if(!compact && app_settings.show_debug) {
        const float width=ImGui::CalcTextSize("日志").x+ImGui::GetStyle().FramePadding.x*2;
        ImGui::SameLine((std::max)(ImGui::GetCursorPosX(),ImGui::GetWindowContentRegionMax().x-width));
        if(ImGui::Button("日志") && !debug_window::open())ui_message="无法打开日志窗口。";
        channel_widget("debug_log");
    }
    ImGui::Separator();
    const auto phase=channel_entry.phase();
    if(phase!=EntryPhase::Idle && !compact){draw_channel_entry_actions();ImGui::Separator();}
    // The two actions stay above this scroll region, including small windows.
    ImGui::BeginChild("channel_status_content",ImVec2(0,0),false);
    if(phase!=EntryPhase::Idle) {
        if(compact){auto found=state.catalog().records().find(channel_entry.lobby());if(found!=state.catalog().records().end()){
            const auto r=make_lobby_list_row(found->second.lobby);
            ui_text::TextWrapped("%s · %s",r.campaign.c_str(),r.state.c_str());
            ui_text::TextWrapped("%s · %s/%s 人",r.difficulty.c_str(),r.players_text.c_str(),r.capacity_text.c_str());
            if(ui.channel_expected.valid())ui_text::TextWrapped("服务器 %s:%u",ip_text(ui.channel_expected.ip).c_str(),ui.channel_expected.port);
        }}
        const auto accent=ui_theme::color(phase==EntryPhase::Failed?"Error":"Info");
        const char* title=phase==EntryPhase::Lobby?"1 / 3 · 确认入厅":phase==EntryPhase::Map?"2 / 3 · 等待地图":
            phase==EntryPhase::Quality?"3 / 3 · 网络质量":phase==EntryPhase::Failed?"检查未通过":
            phase==EntryPhase::Leaving?"离开大厅":phase==EntryPhase::Complete?"入厅完成":phase==EntryPhase::Skipped?"已跳过检查":"检查已结束";
        ui_text::TextColored(accent,"%s",title);
        ui_text::TextDisabled("大厅 ID：%llu",static_cast<unsigned long long>(channel_entry.lobby()));
        ui_text::TextWrapped("%s",channel_entry.message().c_str());
        if(ui.channel_pending_probe)ui_text::TextWrapped("正在清理短暂入厅，随后进入所选大厅。");
        if(phase==EntryPhase::Quality){const auto remaining=channel_entry.remaining_close_ms(GetTickCount64());
            const auto label="还有 "+std::to_string((remaining+999)/1000)+" 秒关闭小窗口";
            ImGui::ProgressBar(static_cast<float>(remaining)/10000.f,ImVec2(-1,0),label.c_str());}

        if(!ui.channel_action_message.empty()) ui_text::TextWrapped("%s",ui.channel_action_message.c_str());
        if(phase==EntryPhase::Quality && ImGui::BeginTable("entry_quality",3,ImGuiTableFlags_SizingStretchSame)) {
            const bool live=game_connection.fresh(GetTickCount64()) && !game_connection.background &&
                game_connection.identity.native_lobby==channel_entry.lobby();
            const std::optional<double> values[]={live?game_connection.ping_ms:std::nullopt,live?game_connection.loss:std::nullopt,live?game_connection.choke:std::nullopt};
            const char* labels[]={"Ping","丢包","阻塞"};
            for(int i=0;i<3;++i) {
                ImGui::TableNextColumn(); ui_text::TextDisabled("%s",labels[i]);
                const double value=values[i].value_or(-1)*(i?100:1);
                const double limit=i==0?app_settings.matching.max_ping_ms:i==1?app_settings.matching.max_loss_percent:app_settings.matching.max_choke_percent;
                if(value<0 || !std::isfinite(value)) ui_text::TextDisabled("---");
                else ui_text::TextColored(ui_theme::color(value>limit?"Warning":"Success"),i?"%.1f%%":"%.0f ms",value);
            }
            ImGui::EndTable();
        }
        ImGui::Spacing(); ImGui::Separator();
    }
    if(compact){ImGui::EndChild();return;}
    if(ui.config.fetch_server_data){
        ui_text::TextWrapped("%s",channel_data().status().c_str());
        if(const auto remaining=channel_data().cooldown_remaining_ms()) {
            const auto label="Steam 冷却：还有 "+std::to_string((remaining+999)/1000)+" 秒";
            ImGui::ProgressBar(static_cast<float>(remaining)/(channel_data().cooldown_seconds()*1000.f),ImVec2(-1,0),label.c_str());
            channel_widget("server_cooldown");
        }
        ui_text::TextDisabled("已获取 %zu / %zu · 未返回 %zu",channel_data().received(),channel_data().total(),channel_data().failed());
    }
    if(ImGui::BeginTable("channel_hint_facts",2,ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableSetupColumn("项目",ImGuiTableColumnFlags_WidthFixed,ImGui::CalcTextSize("搜索").x+6*current_scale);
        ImGui::TableSetupColumn("内容",ImGuiTableColumnFlags_WidthStretch);
        const auto fact=[](const char* label,const std::string& value,const ImVec4& color) {
            ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ui_text::TextDisabled("%s",label);
            ImGui::TableSetColumnIndex(1); ImGui::PushStyleColor(ImGuiCol_Text,color); ui_text::TextWrapped("%s",value.c_str()); ImGui::PopStyleColor();
        };
        fact("搜索",state.status(),ui_theme::color(state.running()?"Info":"Muted"));
        if(!ui.search_name.empty()) fact("配置",ui.search_name,ImGui::GetStyleColorVec4(ImGuiCol_Text));
        if(!ui_message.empty() && ui_message!=state.status()) fact("消息",ui_message,ImGui::GetStyleColorVec4(ImGuiCol_Text));
        fact("按键",hotkey_name(app_settings.hotkey)+" 开关窗口",ui_theme::color("Muted"));
        ImGui::EndTable();
    }
    if(!ui.search_name.empty() && !same_search_options(ui.config.search,state.options()))
        ui_text::TextColored(ui_theme::color("Warning"),"搜索条件已改，下次搜索生效。");
    if(state.truncated()) ui_text::TextColored(ui_theme::color("Warning"),"本轮查询已达上限，结果可能不完整。");
    if (app_settings.show_debug) {
        ImGui::SeparatorText("调试日志与导出");
        bool enabled = state.debug_logging();
        if (ImGui::Checkbox("记录搜索日志", &enabled)) {
            if (!state.set_debug_logging(enabled)) ui_message = state.status();
            if (!matching_controller().set_debug_logging(enabled)) ui_message = matching_controller().status();
        }
        if (ImGui::Button("导出显示列表")) export_snapshot(state, &ui.config.display, ui.config.hide_invalid_counts, ui.config.keyword);
        ImGui::SameLine();
        if (ImGui::Button("导出全部")) export_snapshot(state, nullptr, false, "");
        if (ImGui::Button("打开记录文件夹")) {
            const auto directory = data_directory();
            std::error_code error;
            if (!directory.empty()) std::filesystem::create_directories(directory, error);
            if (directory.empty() || error || reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                ui_message = "无法打开记录目录。";
        }
        if (!state.log_path().empty()) ui_text::TextWrapped("%s", utf8_from_wide(state.log_path()).c_str());
    }
    ImGui::EndChild();
}

void draw_channel(Controller& state, float scale) {
    refresh_lobby_rows(state);
    // Filtering removes rows, not the inspected record. Keep its details and
    // explain the exclusion so successful acquisition never looks like deletion.
    if(selected_id && !state.catalog().records().count(selected_id))selected_id=0;
    if(!ImGui::BeginTable("channel_layout",2,ImGuiTableFlags_Resizable|ImGuiTableFlags_BordersInnerV))return;
    ImGui::TableSetupColumn("大厅",ImGuiTableColumnFlags_WidthStretch,.7f);ImGui::TableSetupColumn("筛选",ImGuiTableColumnFlags_WidthStretch,.3f);
    ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);
    ImGui::BeginChild("channel_left",ImVec2(0,0),false);
    const float span=(std::max)(1.f,ImGui::GetContentRegionAvail().y-6*scale-ImGui::GetStyle().ItemSpacing.y*2);
    ImGui::BeginChild("lobbies",ImVec2(0,span*app_settings.channel_list_ratio),true,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    draw_channel_list(state);ImGui::EndChild();
    room_ratio_splitter("##channel_list_split",app_settings.channel_list_ratio,span,false);
    ImGui::BeginChild("channel_bottom",ImVec2(0,0),false,ImGuiWindowFlags_NoScrollbar);
    const float width=(std::max)(1.f,ImGui::GetContentRegionAvail().x-6*scale-ImGui::GetStyle().ItemSpacing.x*2);
    ImGui::BeginChild("details",ImVec2(width*app_settings.channel_details_ratio,0),true,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    draw_channel_details(state,scale);ImGui::EndChild();ImGui::SameLine(0,0);
    room_ratio_splitter("##channel_details_split",app_settings.channel_details_ratio,width,true);ImGui::SameLine(0,0);
    ImGui::BeginChild("status_panel",ImVec2(0,0),true,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    draw_channel_status(state);ImGui::EndChild();ImGui::EndChild();ImGui::EndChild();
    ImGui::TableSetColumnIndex(1);ImGui::BeginChild("channel_right",ImVec2(0,0),false);
    auto heights=pane_heights(app_settings.channel_panes,ImGui::GetContentRegionAvail().y-12*scale-ImGui::GetStyle().ItemSpacing.y*5);
    ImGui::BeginChild("search_settings",ImVec2(0,heights[0]),true);
    ImGui::SeparatorText("基础大厅功能");draw_channel_search(scale);draw_channel_local(scale);ImGui::EndChild();
    pane_splitter("##channel_split_0",heights,app_settings.channel_panes,0);
    ImGui::BeginChild("type_panel",ImVec2(0,heights[1]),true);draw_channel_types();ImGui::EndChild();
    pane_splitter("##channel_split_1",heights,app_settings.channel_panes,1);
    ImGui::BeginChild("config_panel",ImVec2(0,heights[2]),true);draw_config_panel();ImGui::EndChild();sync_profile_changes();
    ImGui::EndChild();ImGui::EndTable();
}

// --- 设置弹窗与主窗口布局 ---
std::string hotkey_name(const Hotkey& hotkey) {
    std::string name;
    if (hotkey.control) name += "Ctrl+";
    if (hotkey.alt) name += "Alt+";
    if (hotkey.shift) name += "Shift+";
    if (hotkey.key >= VK_F1 && hotkey.key <= VK_F24) return name + "F" + std::to_string(hotkey.key - VK_F1 + 1);
    if ((hotkey.key >= 'A' && hotkey.key <= 'Z') || (hotkey.key >= '0' && hotkey.key <= '9')) return name + static_cast<char>(hotkey.key);
    wchar_t key_name[128]{};
    const UINT scan = MapVirtualKeyW(static_cast<UINT>(hotkey.key), MAPVK_VK_TO_VSC);
    if (scan && GetKeyNameTextW(static_cast<LONG>(scan << 16), key_name, static_cast<int>(std::size(key_name))) > 0)
        return name + utf8_from_wide(key_name);
    return name + "VK " + std::to_string(hotkey.key);
}

bool apply_settings(const AppSettings& settings) {
    const auto directory = local_directory();
    if (directory.empty() || !save_app_settings(std::filesystem::path(directory) / L"settings.json", settings,SaveMode::Deferred)) {
        ui.settings_message = "设置保存失败，请检查插件目录的写入权限。";
        return false;
    }
    app_settings = settings;
    channel_data().set_rate_limit_threshold(settings.server_rate_limit_threshold);
    channel_data().set_attempt_limit(settings.server_fetch_attempts);
    debug_log().configure(settings.show_debug,settings.debug_log_lines);
    if(!settings.show_debug)debug_window::close();
    set_time_zone(settings.timezone_offset_minutes);
    hotkey_code.store(encode_hotkey(settings.hotkey));
    hotkey_down_seen.store(false);
    ui.settings_message.clear();
    return true;
}

void draw_settings() {
    if(!ui.settings_open || !visible.load()) return;
    const float scale=current_scale;
    const auto parent_position=ImGui::GetWindowPos(),parent_size=ImGui::GetWindowSize();
    const ImVec2 size((std::min)(860*scale,parent_size.x-24*scale),(std::min)(590*scale,parent_size.y-32*scale));
    const ImVec2 position(parent_position.x+(parent_size.x-size.x)*.5f,parent_position.y+(parent_size.y-size.y)*.5f);
    // Keep the sheet inside its owner. Native modality also blocks clicks on
    // the underlying page, including the frame in which the sheet opens.
    if(!ImGui::IsPopupOpen("设置###LobbyScreeningSettings")) ImGui::OpenPopup("设置###LobbyScreeningSettings");
    ImGui::SetNextWindowPos(position); ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,9*scale);
    const auto flags=ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar;
    if(ImGui::BeginPopupModal("设置###LobbyScreeningSettings",&ui.settings_open,flags)) {
        const unsigned capture=captured_hotkey.exchange(0);
        if(capture==0x20000u) ui.settings_message="已取消设置快捷键。";
        else if(capture==0x10000u) ui.settings_message="该按键不可用，请换一个组合。";
        else if(capture) { auto updated=app_settings; updated.hotkey=decode_hotkey(capture); if(apply_settings(updated)) ui.settings_message="快捷键已保存。"; }
        ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("设置");
        ImGui::SameLine((std::max)(80*scale,ImGui::GetWindowContentRegionMax().x-ImGui::CalcTextSize("关闭").x-ImGui::GetStyle().FramePadding.x*2));
        if(ImGui::Button("关闭") || (!capturing_hotkey.load() && ImGui::IsKeyPressed(ImGuiKey_Escape))) { ui.settings_open=false; ImGui::CloseCurrentPopup(); }
        channel_widget("settings_close");
        ImGui::Separator();
        ImGui::BeginChild("settings_navigation",ImVec2(130*scale,0),false,ImGuiWindowFlags_NoScrollbar);
        const std::pair<const char*,int> categories[]={{"操作与显示",0},{"匹配参数",1},{"时间显示",2},{"文件目录",3},{"主题与背景",5},{"小窗口位置",6}};
        for(const auto& category:categories) if(ui_list::Choice(category.first,ui.settings_page==category.second)) ui.settings_page=category.second;
        ImGui::SetCursorPosY((std::max)(ImGui::GetCursorPosY(),ImGui::GetWindowHeight()-ImGui::GetStyle().WindowPadding.y-ImGui::GetFrameHeight()-2));
        if(ui_list::Choice("关于",ui.settings_page==4)) ui.settings_page=4;
        ImGui::EndChild(); ImGui::SameLine();
        ImGui::BeginChild("settings_content",ImVec2(0,0),true);
        ImGui::BeginChild("settings_scroll",ImVec2(0,-ImGui::GetFrameHeightWithSpacing()),false);
        if(ui.settings_page==0) {
            ImGui::SeparatorText("打开窗口");
            ui_text::Text("快捷键：%s",hotkey_name(app_settings.hotkey).c_str());
            if(ImGui::Button(capturing_hotkey.load()?"请按快捷键...":"设置快捷键")) { captured_hotkey.store(0); pending_hotkey.store(false); capturing_hotkey.store(true); ui.settings_message="按下新组合；Esc 取消。"; }
            same_line_if_fits("恢复默认");
            if(ImGui::Button("恢复默认")) { capturing_hotkey.store(false); auto updated=app_settings; updated.hotkey=Hotkey{}; if(apply_settings(updated)) ui.settings_message="已恢复默认快捷键。"; }
            ImGui::TextDisabled("支持 Ctrl / Alt / Shift 组合");
            ui_text::TextWrapped("控制台：lobbyshield [open / close / toggle]");
            if(command_registration.load()==CommandRegistration::NameConflict) ui_text::TextWrapped("命令名已被占用。");
            else if(command_registration.load()!=CommandRegistration::Registered) ui_text::TextWrapped("控制台命令尚未就绪。");
            ImGui::Spacing(); ImGui::SeparatorText("列表与调试");
            bool double_click=app_settings.double_click_join;
            if(ImGui::Checkbox("双击列表加入 / 匹配 / 加载配置",&double_click)) { auto updated=app_settings; updated.double_click_join=double_click; apply_settings(updated); }
            field_label("每页行数（1–10000）"); ui_text::InputInt("##page_size",&ui.page_size_input,0,0);
            if(ImGui::IsItemDeactivatedAfterEdit()) {
                if(ui.page_size_input>=1 && ui.page_size_input<=10000) { auto updated=app_settings; updated.list_page_size=ui.page_size_input; apply_settings(updated); }
                else { ui.settings_message="每页行数范围：1–10000。"; ui.page_size_input=app_settings.list_page_size; }
            }
            ImGui::TextDisabled("超出行数后显示分页，默认 1000 行。");
            bool debug=app_settings.show_debug;
            if(ImGui::Checkbox("显示调试日志与导出",&debug)) { auto updated=app_settings; updated.show_debug=debug; apply_settings(updated); }
            ImGui::TextDisabled("开启后可从提示框右上角打开日志；写入文件需另行开启。");
            if(debug) {
                field_label("日志保留条数（100–10000）");
                ui_text::InputInt("##debug_log_lines",&ui.debug_log_lines_input,0,0);
                channel_widget("debug_log_lines");
                if(ImGui::IsItemDeactivatedAfterEdit()) {
                    if(ui.debug_log_lines_input>=100 && ui.debug_log_lines_input<=10000) {
                        auto updated=app_settings;updated.debug_log_lines=ui.debug_log_lines_input;apply_settings(updated);
                    } else {ui.settings_message="日志条数范围：100–10000。";ui.debug_log_lines_input=app_settings.debug_log_lines;}
                }
            }
            ImGui::Spacing();ImGui::SeparatorText("后台活动");
            bool background=app_settings.background_running;
            if(ImGui::Checkbox("后台运行",&background)) {
                auto updated=app_settings;updated.background_running=background;
                if(!background)updated.background_compact=false;
                apply_settings(updated);
            }
            channel_widget("background_running");
            ImGui::SameLine();ImGui::BeginDisabled(!app_settings.background_running);
            bool compact=app_settings.background_compact;
            if(ImGui::Checkbox("后台小窗口",&compact)) {auto updated=app_settings;updated.background_compact=compact;apply_settings(updated);}
            channel_widget("background_compact");ImGui::EndDisabled();
            ImGui::TextDisabled("关闭窗口时继续任务；小窗口沿用位置和透明度设置。");
        } else if(ui.settings_page==1) {
            ImGui::SeparatorText("匹配时间与质量");
            if(!ui.match_settings_initialized) { ui.match_settings=app_settings.matching; ui.host_quality_seconds=app_settings.host_quality_seconds; ui.match_settings_initialized=true; }
            const auto input=[](const char* title,int& value) { ImGui::TableNextColumn(); ImGui::PushID(title); field_label(title); ui_text::InputInt("##value",&value,0,0); ImGui::PopID(); };
            if(ImGui::BeginTable("matching_settings",2,ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings)) {
                input("候选提示（秒）",ui.match_settings.candidate_seconds); input("候选冷却（秒）",ui.match_settings.cooldown_seconds);
                input("连接等待（秒）",ui.match_settings.connect_seconds); input("入房等待（秒）",ui.match_settings.loading_seconds);
                input("大厅匹配观察（秒）",ui.match_settings.quality_seconds); input("创建大厅观察（秒）",ui.host_quality_seconds);
                input("Ping 上限（毫秒）",ui.match_settings.max_ping_ms); input("丢包上限（%）",ui.match_settings.max_loss_percent);
                input("阻塞上限（%）",ui.match_settings.max_choke_percent); ImGui::EndTable();
            }
            ImGui::Spacing();
            if(ImGui::Button("保存匹配设置")) {
                if(!valid_match_settings(ui.match_settings) || ui.host_quality_seconds<1 || ui.host_quality_seconds>300) ui.settings_message="参数超出允许范围。";
                else { auto updated=app_settings; updated.matching=ui.match_settings; updated.host_quality_seconds=ui.host_quality_seconds; if(apply_settings(updated)) ui.settings_message="匹配设置已保存。"; }
            }
            ImGui::Spacing();ImGui::SeparatorText("服务器数据获取");
            field_label("每轮每个大厅最多获取（1–10000 次）");
            ui_text::InputInt("##server_fetch_attempts",&ui.server_fetch_attempts_input,0,0);
            channel_widget("server_fetch_attempts");
            if(ImGui::IsItemDeactivatedAfterEdit()) {
                if(ui.server_fetch_attempts_input>=1 && ui.server_fetch_attempts_input<=10000) {
                    auto updated=app_settings;updated.server_fetch_attempts=ui.server_fetch_attempts_input;
                    apply_settings(updated);
                } else {ui.settings_message="获取次数范围：1–10000。";ui.server_fetch_attempts_input=app_settings.server_fetch_attempts;}
            }
            ui_text::TextWrapped("默认最多 2 次，成功即结束；达到上限跳过，不再反复获取。");
            field_label("连续结果码 15 触发等待（1–10000 次）");
            ui_text::InputInt("##server_rate_limit_threshold",&ui.rate_limit_threshold_input,0,0);
            channel_widget("rate_limit_threshold");
            if(ImGui::IsItemDeactivatedAfterEdit()) {
                if(ui.rate_limit_threshold_input>=1 && ui.rate_limit_threshold_input<=10000) {
                    auto updated=app_settings;updated.server_rate_limit_threshold=ui.rate_limit_threshold_input;
                    apply_settings(updated);
                } else {ui.settings_message="触发次数范围：1–10000。";ui.rate_limit_threshold_input=app_settings.server_rate_limit_threshold;}
            }
            ui_text::TextWrapped("默认连续 50 次结果码 15 才等待；收到其他入厅结果码后重新计数。");
        } else if(ui.settings_page==2) {
            ImGui::SeparatorText("时区");
            const int offset=app_settings.timezone_offset_minutes; char label[64]{};
            if(offset==system_time_zone) std::snprintf(label,sizeof(label),"电脑本地时区");
            else if(offset==480) std::snprintf(label,sizeof(label),"北京 / 上海 · UTC+08:00");
            else std::snprintf(label,sizeof(label),"UTC%c%02d:%02d",offset<0?'-':'+',std::abs(offset)/60,std::abs(offset)%60);
            ImGui::SetNextItemWidth(-1);
            if(ImGui::BeginCombo("##time_zone",label)) {
                for(const auto& item:{std::make_pair("北京 / 上海 · UTC+08:00",480),{"电脑本地时区",system_time_zone},{"UTC",0}})
                    if(ImGui::Selectable(item.first,offset==item.second)) { auto updated=app_settings; updated.timezone_offset_minutes=item.second; apply_settings(updated); }
                ImGui::EndCombo();
            }
            static int custom_offset=480;
            field_label("自定义偏移（分钟，-720 至 840）"); ui_text::InputInt("##time_offset",&custom_offset,0,0);
            if(ImGui::Button("应用时区")) {
                if(custom_offset>=-720 && custom_offset<=840) { auto updated=app_settings; updated.timezone_offset_minutes=custom_offset; if(apply_settings(updated)) ui.settings_message="时区已更新。"; }
                else ui.settings_message="偏移范围：-720 至 840 分钟。";
            }
            ImGui::Spacing(); ImGui::SeparatorText("显示格式");
            ui_text::TextWrapped("今天：23:11:52\n本月：5天前-24号\n今年：11m28d\n往年：2025y04m");
        } else if(ui.settings_page==3) {
            ImGui::SeparatorText("本机文件");
            const auto root=std::filesystem::path(plugin_directory())/L"LobbyScreening";
            if(ImGui::Button("缓存配置目录")) {
                std::error_code error; std::filesystem::create_directories(root,error);
                if(error || reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",root.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32) ui.settings_message="无法打开目录。";
            }
            ImGui::Spacing(); ui_text::TextWrapped("%s",root.u8string().c_str());
            ImGui::Separator();
            ui_text::TextWrapped("user：筛选、匹配、建房和配色\nlocal：界面设置、服务器数据库\nlog：手动开启的调试记录\ntemp：待清除的收藏夹暂存");
        } else if(ui.settings_page==5) {
            theme_settings::draw(app_settings.double_click_join,scale,theme_background.error());
        } else if(ui.settings_page==6) {
            ImGui::SeparatorText("小窗口默认位置");
            auto placement=app_settings.compact_placement;
            const char* positions[]={"左上","中上","右上","左中","中间","右中","左下","中下","右下"};
            if(ImGui::BeginTable("compact_positions",3,ImGuiTableFlags_SizingStretchSame)) {
                for(int i=0;i<9;++i) { ImGui::TableNextColumn();
                    if(ImGui::RadioButton(positions[i],placement.preset==i)) { placement.preset=i; auto updated=app_settings; updated.compact_placement=placement; if(apply_settings(updated)) ui.compact_reset=true; }
                }
                ImGui::EndTable();
            }
            if(ImGui::RadioButton("自定义坐标",placement.preset==9)) { placement.preset=9; auto updated=app_settings; updated.compact_placement=placement; if(apply_settings(updated)) ui.compact_reset=true; }
            ImGui::BeginDisabled(placement.preset!=9);
            if(ImGui::BeginTable("compact_coordinates",2,ImGuiTableFlags_SizingStretchSame)) {
                const char* labels[]={"X","Y"}; int* coordinates[]={&placement.x,&placement.y};
                for(int i=0;i<2;++i) { ImGui::TableNextColumn(); ImGui::PushID(labels[i]); field_label(labels[i]);
                    if(ui_text::InputInt("##position",coordinates[i],0,0)) { *coordinates[i]=(std::clamp)(*coordinates[i],0,100000); auto updated=app_settings; updated.compact_placement=placement; if(apply_settings(updated)) ui.compact_reset=true; }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::EndDisabled();
            ui_text::TextWrapped("以游戏画面左上角为原点，单位为像素。超出画面会自动缩回。临时拖动不改变默认位置。");
        } else {
            ImGui::SeparatorText("LobbyScreening");
            ui_text::Text("版本：%s",version);
            ui_text::TextUnformatted("L4N 大厅与服务器筛选插件");
            ImGui::Spacing();
            if(ImGui::Button("打开 GitHub 项目")) ShellExecuteW(nullptr,L"open",L"https://github.com/waw255/l4n_plugin_lobbyshield",nullptr,nullptr,SW_SHOWNORMAL);
            ui_text::TextWrapped("https://github.com/waw255/l4n_plugin_lobbyshield");
        }
        ImGui::EndChild(); ImGui::Separator();
        if(!ui.settings_message.empty()) ui_text::TextUnformatted(ui.settings_message.c_str());
        ImGui::EndChild(); ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if(!ui.settings_open) { capturing_hotkey.store(false); captured_hotkey.store(0); }
}

void draw_maximize_button() {
    const ImVec2 position = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    const ImGuiStyle& style = ImGui::GetStyle();
    const float button_size = ImGui::GetFontSize();
    const ImVec2 button_position(position.x + size.x - style.WindowBorderSize - style.FramePadding.x -
                                     button_size * 2 - style.ItemInnerSpacing.x,
                                 position.y + style.FramePadding.y);
    const ImVec2 old_cursor = ImGui::GetCursorScreenPos();
    ImGui::PushClipRect(position, ImVec2(position.x + size.x, position.y + size.y), false);
    ImGui::SetCursorScreenPos(button_position);
    const bool pressed = ImGui::InvisibleButton("##maximize_title", ImVec2(button_size, button_size));
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (hovered) draw->AddRectFilled(button_position, ImVec2(button_position.x + button_size, button_position.y + button_size),
                                    ImGui::GetColorU32(ImGuiCol_ButtonHovered), style.FrameRounding);
    const float inset = button_size * 0.24f;
    const ImVec2 top_left(button_position.x + inset, button_position.y + inset);
    const ImVec2 bottom_right(button_position.x + button_size - inset, button_position.y + button_size - inset);
    const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
    if (ui.maximized) {
        const float offset = button_size * 0.17f;
        draw->AddRect(ImVec2(top_left.x + offset, top_left.y), ImVec2(bottom_right.x, bottom_right.y - offset), color);
        draw->AddRect(ImVec2(top_left.x, top_left.y + offset), ImVec2(bottom_right.x - offset, bottom_right.y), color);
    } else draw->AddRect(top_left, bottom_right, color);
    if (hovered) ImGui::SetTooltip(ui.maximized ? "还原窗口" : "最大化窗口");
    ImGui::PopClipRect();
    ImGui::SetCursorScreenPos(old_cursor);
    ui_help::TitleButton(ImVec2(button_position.x-button_size-style.ItemInnerSpacing.x,button_position.y),button_size,current_scale,ui.help);
    if (pressed) { ui.maximized = !ui.maximized; ui.apply_geometry = true; }
}

void draw_window() {
    initialize_config();
    Controller& state = controller();
    const auto display_size = ImGui::GetIO().DisplaySize;
    const float scale = current_scale;
    const ImVec2 minimum_size((std::min)(1080.0f*scale,display_size.x),(std::min)(720.0f*scale,display_size.y));
    if (ui.last_display.x != display_size.x || ui.last_display.y != display_size.y) {
        ui.last_display = display_size;
        ui.apply_geometry = true;
    }
    if (ui.apply_geometry) {
        ui.geometry.maximized = ui.maximized;
        ui.geometry = fit_window_geometry(ui.geometry, display_size.x, display_size.y);
        ui.geometry.width=(std::clamp)(ui.geometry.width,minimum_size.x,display_size.x);
        ui.geometry.height=(std::clamp)(ui.geometry.height,minimum_size.y,display_size.y);
        ui.geometry.x=(std::clamp)(ui.geometry.x,0.0f,display_size.x-ui.geometry.width);
        ui.geometry.y=(std::clamp)(ui.geometry.y,0.0f,display_size.y-ui.geometry.height);
        ui.maximized = ui.geometry.maximized;
        if (ui.maximized) {
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(display_size);
        } else {
            ImGui::SetNextWindowPos(ImVec2(ui.geometry.x, ui.geometry.y));
            ImGui::SetNextWindowSize(ImVec2(ui.geometry.width, ui.geometry.height));
        }
        ui.apply_geometry = false;
    }
    ImGui::SetNextWindowSizeConstraints(minimum_size, display_size);
    bool open = true;
    const auto flags = ImGuiWindowFlags_NoCollapse | (ui.maximized ? ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize : 0);
    if (ImGui::Begin("Lobby Screening - 大厅筛选###LobbyScreening", &open, flags)) {
        theme_background.draw(initialized_device,theme_settings::current(),std::filesystem::path(plugin_directory())/L"LobbyScreening");
        draw_maximize_button();
        if (!ui.maximized && !ui.apply_geometry) {
            const auto position = ImGui::GetWindowPos();
            const auto size = ImGui::GetWindowSize();
            ui.geometry = {position.x, position.y, size.x, size.y, false};
        }
        draw_sidebar(scale);
        ImGui::BeginChild("main_page", ImVec2(0, 0), false);
        if (ui.server_group_page) {
            draw_server_group_page(scale);
        } else if (ui.matching_page) {
            draw_matching_page(matching_controller(), scale);
        } else {
        ImGui::BeginDisabled(host_server_match.active());
        draw_channel(state, scale);
        ImGui::EndDisabled();
        }
        ImGui::EndChild();
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ui.apply_geometry) {
            ui.geometry.maximized = ui.maximized;
            const auto path = window_config_path();
            static WindowGeometry saved{};
            if (!path.empty() && (saved.x != ui.geometry.x || saved.y != ui.geometry.y || saved.width != ui.geometry.width || saved.height != ui.geometry.height || saved.maximized != ui.geometry.maximized)) {
                if (save_window_geometry(path, ui.geometry,SaveMode::Deferred)) saved = ui.geometry;
            }
        }
        draw_settings();
        draw_manual_join();
    }
    ImGui::End();
    if (!open) set_overlay_visible(false);
}

// --- 渲染生命周期 ---
// Present 串行推进控制器、消费输入并绘制；隐藏且无匹配任务时降低后台更新频率。
HRESULT STDMETHODCALLTYPE hook_present(IDirect3DDevice9* device, const RECT* source, const RECT* destination, HWND window, const RGNDATA* dirty) {
    if (initialize(device)) {
        DWORD foreground_process = 0;
        HWND foreground_window = GetForegroundWindow();
        if (foreground_window) GetWindowThreadProcessId(foreground_window, &foreground_process);
        const bool foreground = foreground_process == GetCurrentProcessId();
        const unsigned int code = hotkey_code.load();
        const bool modifiers_match = modifiers(true) == (code & 0x700u);
        const bool key_down = (GetAsyncKeyState(static_cast<int>(code & 0xffu)) & 0x8000) != 0;
        const bool message = pending_hotkey.exchange(false);
        const int release_key = captured_release_key.load();
        if (release_key && !(GetAsyncKeyState(release_key) & 0x8000)) captured_release_key.store(0);
        const bool suspended = capturing_hotkey.load() || captured_hotkey.load() != 0 || captured_release_key.load() != 0;
        if (suspended) hotkey_edge.update(false, false, false, false);
        else if (hotkey_edge.update(foreground, modifiers_match, key_down, message)) {
            set_overlay_visible(!visible.load());
            diagnostic(message ? "Hotkey triggered via window message" : "Hotkey triggered via key polling");
        }
        std::deque<ConsoleAction> pending_actions;
        { std::lock_guard<std::mutex> lock(console_mutex); pending_actions.swap(console_actions); }
        for (ConsoleAction action : pending_actions) {
            if (action == ConsoleAction::Open) set_overlay_visible(true);
            else if (action == ConsoleAction::Close) set_overlay_visible(false);
            else set_overlay_visible(!visible.load());
        }
        static std::uint64_t next_registration = 0;
        const auto now = GetTickCount64();
        const UINT registration_id = registration_message.load();
        if (command_registration.load() == CommandRegistration::Unavailable && registration_id && now >= next_registration &&
            !registration_pending.exchange(true)) {
            if (!PostMessageW(game_window, registration_id, 0, 0)) registration_pending.store(false);
            next_registration = now + 2000;
        }
        const auto current_proc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(game_window, GWLP_WNDPROC));
        if (current_proc != window_proc && !window_hook_changed_logged) {
            diagnostic("Game window procedure changed after initialization; mouse input may not reach the overlay");
            window_hook_changed_logged = true;
        }
        static std::uint64_t next_work = 0;
        const bool run_activities=activities_allowed();
        if(!run_activities && !activities_suspended) stop_all_activities();
        if(run_activities)activities_suspended=false;
        // Restore only our temporary native server override as one-shot
        // shutdown cleanup. It cannot restart searches or consume task results.
        if(shutdown_restore_inflight && native_lobby_bridge.take_result())shutdown_restore_inflight=false;
        if(shutdown_restore_pending && !native_lobby_bridge.busy()) {
            NativeLobbyRequest cleanup;cleanup.action=NativeLobbyAction::RestoreServer;
            if(native_lobby_bridge.request(cleanup)) {
                shutdown_restore_pending=false;shutdown_restore_inflight=true;
            }
        }
        const bool active = match_session.active() || host_server_match.active() || channel_entry.busy() || ui.host_creating || ui.host_closing || native_lobby_bridge.busy();
        const bool querying=controller().running() || controller().waiting() || matching_controller().running() || matching_controller().waiting() || channel_data().working() || static_cast<bool>(pending_native_entry) || server_groups().busy() || server_groups().clear_pending();
        const std::uint64_t work_interval=active?50:visible.load() || querying?100:2000;
        if(next_work>now+work_interval) next_work=now;
        if (run_activities && (visible.load() || now >= next_work)) {
            controller().tick(); matching_controller().tick();
            refresh_lobby_rows(controller());channel_data().tick(probe_environment());
            if(auto refreshed=channel_data().take_lobby_refresh()) {
                if(refreshed->lobby && controller().update_lobby(std::move(*refreshed->lobby))) {
                    ui.channel_verdicts.erase(refreshed->id);ui.lobby_rows_initialized=false;
                    ui_message="大厅信息已刷新。";
                }else if(controller().catalog().records().count(refreshed->id))ui_message="刷新大厅失败："+refreshed->message;
            }
            if(auto refreshed=channel_data().take_server_refresh()) {
                refresh_lobby_rows(controller());
                ui_message=refreshed->message;
                const auto hidden=channel_hidden_reason(controller(),refreshed->id);
                if(refreshed->success && !hidden.empty())ui_message+=" "+hidden+"；已从列表隐藏，详情保留。";
            }
            if(pending_native_entry && !channel_data().busy()){auto action=std::move(pending_native_entry);pending_native_entry={};action();}
            server_groups().tick();
            if(!shutdown_restore_inflight) {
                update_matching(matching_controller()); update_host_server_match(now); update_channel_entry(now);
            }
            if(ui.task_menu_retries) {
                if(!visible.load() && !compact_visible.load()) ui.task_menu_retries=0;
                else if(now>=ui.task_menu_after && game_connection.fresh(now) && game_connection.signon==6 &&
                        (visible.load() || compact_visible.load())) {
                    request_game_menu(); --ui.task_menu_retries; ui.task_menu_after=now+750;
                }
            }
            if(ui.host_success_pending && !ui.host_window_closed && !ui.restore_server_pending && !native_lobby_bridge.busy()) {
                ui.host_window_closed=true; ui.host_success_pending=false;
                if(ui.host_match_profile.auto_close) close_all_plugin_windows();
            }
            if (!match_session.active() && !host_server_match.active() && !ui.match_start_pending && !channel_entry.busy()) compact_visible.store(false);
            if(auto storage_error=take_storage_error()) { ui_message=*storage_error; ui.match_message=*storage_error; ui.settings_message=*storage_error; }
            const bool still_querying=controller().running() || controller().waiting() || matching_controller().running() || matching_controller().waiting() || channel_data().working() || static_cast<bool>(pending_native_entry) || server_groups().busy() || server_groups().clear_pending();
            next_work = now + (active ? 50 : visible.load() || still_querying ? 100 : 2000);
        }
        if(!run_activities && now>=next_work) {
            // Only drain cancelled callbacks. In particular a late successful
            // short JoinLobby still needs LeaveLobby, never another acquisition.
            if(controller().waiting())controller().tick();
            if(matching_controller().waiting())matching_controller().tick();
            channel_data().tick({});
            next_work=now+(channel_data().busy()?100:2000);
        }
        if (overlay_visible() || background_window_visible()) {
            const int result = activation_result.exchange(0);
            if (result < 0) { ui_message = activation_error; ui.match_message = activation_error; diagnostic("Could not execute gameui_activate"); }
            else if (result > 0) {
                if (ui_message == activation_error) ui_message.clear();
                diagnostic("Executed gameui_activate");
            }
            std::deque<InputMessage> pending;
            { std::lock_guard<std::mutex> lock(input_mutex); pending.swap(inputs); }
            for (const auto& item : pending) {
                if (item.message == WM_IME_CHAR) ImGui::GetIO().AddInputCharacterUTF16(static_cast<unsigned short>(item.wparam));
                else if (item.message == WM_UNICHAR) ImGui::GetIO().AddInputCharacter(static_cast<unsigned int>(item.wparam));
                else ImGui_ImplWin32_WndProcHandler(item.window, item.message, item.wparam, item.lparam);
            }
            ImGui_ImplDX9_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::GetIO().MouseDrawCursor = text_window_visible();
            const auto display = ImGui::GetIO().DisplaySize;
            const float scale = (std::clamp)((std::min)(display.x / 1920.0f, display.y / 1080.0f), 0.85f, 1.6f);
            if (std::fabs(scale - current_scale) > 0.01f) {
                current_scale = scale;
                ImGui::GetStyle() = base_style;
                ImGui::GetStyle().ScaleAllSizes(scale);
                ImGui::GetIO().FontGlobalScale = scale;
            }
            ImGui::NewFrame();
            ui_theme::apply(theme_settings::current());
            const bool foreground_frame=overlay_visible();
            if (visible.load()) draw_window();
            else if(compact_visible.load()) draw_compact_matching(matching_controller());
            debug_window::draw(current_scale);
            if(!foreground_frame && background_window_visible())draw_background_window();
            ImGui::EndFrame();
            {
                std::vector<RECT> regions;
                const auto& context=*ImGui::GetCurrentContext();
                for(const auto* panel:context.Windows) if(panel->Active && !panel->Hidden && !(panel->Flags&(ImGuiWindowFlags_NoMouseInputs|ImGuiWindowFlags_ChildWindow)))
                    regions.push_back({static_cast<LONG>(panel->Pos.x),static_cast<LONG>(panel->Pos.y),static_cast<LONG>(panel->Pos.x+panel->Size.x),static_cast<LONG>(panel->Pos.y+panel->Size.y)});
                { std::lock_guard<std::mutex> lock(regions_mutex); overlay_regions=std::move(regions); }
                overlay_modal.store(ImGui::GetTopMostPopupModal()!=nullptr);
                wants_keyboard.store(ImGui::GetIO().WantCaptureKeyboard);
            }
            update_ime_request(text_window_visible() && ImGui::GetIO().WantTextInput);
            ImGui::Render();
            const HRESULT begin_result = device->BeginScene();
            if (SUCCEEDED(begin_result)) {
                ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
                device->EndScene();
                if (!first_frame_logged) { diagnostic("First overlay frame rendered"); first_frame_logged = true; }
            } else if (!begin_scene_error_logged) {
                char message_text[80]{};
                std::snprintf(message_text, sizeof(message_text), "BeginScene failed: 0x%08lX", static_cast<unsigned long>(begin_result));
                diagnostic(message_text);
                begin_scene_error_logged = true;
            }
        }
    }
    if(ui.close_all_pending) {
        if(ImGui::GetCurrentContext()) ImGui::ClosePopupsOverWindow(nullptr,false);
        update_ime_request(false); wants_keyboard.store(false); overlay_modal.store(false);
        { std::lock_guard<std::mutex> lock(input_mutex); inputs.clear(); }
        { std::lock_guard<std::mutex> lock(regions_mutex); overlay_regions.clear(); }
        ui.close_all_pending=false;
    }
    return original_present(device, source, destination, window, dirty);
}

HRESULT STDMETHODCALLTYPE hook_reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* parameters) {
    if(device==initialized_device) theme_background.reset();
    if (imgui_initialized && device == initialized_device) ImGui_ImplDX9_InvalidateDeviceObjects();
    const HRESULT result = original_reset(device, parameters);
    if (SUCCEEDED(result) && imgui_initialized && device == initialized_device) ImGui_ImplDX9_CreateDeviceObjects();
    return result;
}

bool patch_slot(void** slot, void* replacement, void** previous) {
    DWORD old_protection = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old_protection)) return false;
    *previous = InterlockedExchangePointer(slot, replacement);
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(void*), old_protection, &ignored);
    return true;
}

}

#ifdef LOBBYSCREENING_UI_FIXTURE
// Only the offline fixture DLL exports these controls. Production exports are unchanged.
extern "C" __declspec(dllexport) void __cdecl HostingFixtureControl(int operation) {
    if(operation==1) {
        initialize_matching_page(matching_controller()); ui.matching_page=true; ui.server_group_page=false;
        create_hosted_lobby(matching_controller(),HostProfile{});
    } else if(operation==2) {
        if(!host_settings_ready())std::fprintf(stderr,"Host start blocked: %s\n",host_settings_block_reason());
        begin_host_server_match(group_rows(true));
    }
    else if(operation==3) { ui.create_profile.observe_quality=true; ui.create_profile.auto_close=true; }
    else if(operation==4) { std::string error; room().send("fixture chat",error); }
    else if(operation==5) server_groups().search(ServerSource::Group);
    else if(operation==6) server_groups().clear(ServerSource::Group);
    else if(operation==7) { app_settings.room_width_ratio=.75f; app_settings.hosting_panes={.1f,.05f,.85f}; }
    else if(operation==8) { app_settings.room_width_ratio=.5f; app_settings.hosting_panes={1,1,1}; }
    else if(operation==10) set_overlay_visible(!visible.load(),HideReason::Compact);
    else if(operation==11) {
        auto& selected=chosen_servers(ui.create_profile); selected.clear();
        const auto& rows=group_rows(true);
        for(std::size_t i=0;i<(std::min)(rows.size(),std::size_t{2});++i) selected.push_back(rows[i]->address());
        ui.force_group_server=false;
    }
    else if(operation==12) { chosen_servers(ui.create_profile).clear(); ui.force_group_server=false; }
    else if(operation==13) {
        ui.create_profile.observe_quality=true; ui.create_profile.auto_close=false;
        app_settings.host_quality_seconds=60;
    }
    else if(operation==14) create_default_lobby(matching_controller());
    else if(operation==15) load_default_profiles();
    else if(operation==16) {
        auto profile=current_host_profile(); profile.difficulty="easy"; profile.host_campaign="L4D2C4"; profile.chapter=1;
        update_host_gameplay(profile);
    }
    else if(operation==17) load_matching_profile(matching_controller(),false,default_profile_selection);
    else if(operation==18) recover_host_task("fixture unknown state");
    else if(operation==19) app_settings.matching.connect_seconds=60;
    else if(operation==20) app_settings.matching.connect_seconds=20;
    else if(operation==21) { app_settings.matching.connect_seconds=2; app_settings.matching.loading_seconds=1; app_settings.host_quality_seconds=1; }
    else if(operation==30) controller().start(false);
    else if(operation==31) server_groups().search(ServerSource::Internet);
    else if(operation==32) { controller().stop(); server_groups().stop_search(); }
    else if(operation>=100) request_host_action(static_cast<HostTaskAction>(operation-100));
}
extern "C" __declspec(dllexport) unsigned __cdecl HostingFixtureInspect() {
    unsigned value=(visible.load()?1:0)|(compact_visible.load()?2:0)|(lobby_present()?4:0)|(lobby_is_host()?8:0)|
        (host_server_match.active()?16:0)|(host_server_match.phase()==HostMatchPhase::Complete?32:0);
    if(auto* context=ImGui::GetCurrentContext()) for(const auto* panel:context->Windows)
        if(panel->Active && !panel->Hidden && std::strstr(panel->Name,"matching_room")) value|=64;
    if(!room().messages().empty()) value|=128;
    if(fixture_footer_clipped) value|=512;
    if(host_server_match.admitted()) value|=1024;
    if(host_server_match.entered_game()) value|=2048;
    if(lobby_context.context().stage==LobbyStage::Admitting) value|=4096;
    if(lobby_context.context().stage==LobbyStage::Abnormal) value|=8192;
    return value;
}
extern "C" __declspec(dllexport) std::uint64_t __cdecl HostingFixtureQueue(int field) {
    return field==0?host_server_match.target():field==1?host_server_match.count():field==2?ui.host_frozen_rows.size():
        field==3?host_server_match.remaining_ms(GetTickCount64()):field==4?static_cast<std::uint64_t>(host_server_match.phase()):
        field==5?static_cast<std::uint64_t>(std::llround(app_settings.room_width_ratio*1000000)):field==7?fixture_host_enabled_actions:fixture_host_actions;
}
extern "C" __declspec(dllexport) void __cdecl ChannelFixtureControl(int operation,std::uint64_t lobby) {
    initialize_config(); ui.matching_page=ui.server_group_page=false;
    if(operation==1) { ui.config.verify_entry=true; join_channel_lobby(lobby); }
    else if(operation==2) leave_channel_entry();
    else if(operation==3) skip_channel_entry();
    else if(operation==4) { app_settings.matching.connect_seconds=1; app_settings.matching.loading_seconds=1; app_settings.matching.quality_seconds=1; }
    else if(operation==5) { ui.config.verify_entry=false; join_channel_lobby(lobby); }
    else if(operation==6) { app_settings.matching.connect_seconds=20; app_settings.matching.loading_seconds=30; app_settings.matching.quality_seconds=10; }
    else if(operation==7) { app_settings.channel_panes={1,1,1}; }
    else if(operation==10){
        channel_data().set_profile_reader(+[](L4d2JoinProfile& p,std::string& e){p={2243,0,"00000000"};e.clear();return true;});
        ui.config={};ui.config.fetch_server_data=true;ui.config.hide_without_server_data=true;
        ui.config.type_filters_enabled=true;ui.config.type_filters={{FilterType::Metadata,true,"Game.mode == \"versus\""}};
        start_search(controller(),false);
    }
    else if(operation==11)controller().stop();
    else if(operation==12)channel_data().stop();
    else if(operation==13){ui.config.type_filters.clear();ui.lobby_rows_initialized=false;}
    else if(operation==14){ui.config.type_filters={{FilterType::Ip,true,"198.51.100.8:27015"}};}
    else if(operation==15){ui.config.type_filters={{FilterType::JoinData,true,"contains(Settings.Server.adronline,\"27015\")"}};}
    else if(operation==16){ui.maximized=false;ui.geometry={0,0,918,612,false};ui.apply_geometry=true;}
    else if(operation==17){ui.maximized=true;ui.apply_geometry=true;}
    else if(operation==18){ui.config.type_filters.push_back({FilterType::Metadata,true,"invalid ="});}
    else if(operation==19){
        ui.config.verify_entry=ui.config.hide_invalid_counts=true;ui.config.keyword="fixture";
        ui.config.search.mode="versus";ui.config.search.use_near=true;ui.config.search.near_key="Members:numPlayers";
        ui.config.search.string_filters={{true,"Game:mode","versus",0}};
        ui.channel_add_type=2;
    }
    else if(operation==20){
        clear_channel_view();ui.config={};ui.config.fetch_server_data=true;
        start_search(controller(),false);
    }
    else if(operation==21){auto settings=app_settings;settings.show_debug=true;apply_settings(settings);}
    else if(operation==22){auto settings=app_settings;settings.show_debug=false;apply_settings(settings);}
    else if(operation==23){ui.settings_open=true;ui.settings_page=1;}
    else if(operation==24){ui.settings_open=true;ui.settings_page=0;}
    else if(operation==25){auto settings=app_settings;settings.background_running=lobby!=0;settings.background_compact=lobby>1;apply_settings(settings);}
    else if(operation==26){auto settings=app_settings;settings.compact_placement={9,55,75};apply_settings(settings);}
    else if(operation==27)debug_window::open();
    else if(operation==28)debug_window::close();
    else if(operation==30)std::fprintf(stderr,"Channel data: %zu/%zu failed=%zu armed=%d busy=%d fetch=%d search=%d waiting=%d remaining=%zu background=%d/%d visible=%d/%d status=%s block=%s\n",channel_data().received(),channel_data().total(),channel_data().failed(),channel_data().armed(),channel_data().busy(),channel_data().fetching(),controller().running(),controller().waiting(),controller().remaining(),app_settings.background_running,app_settings.background_compact,visible.load(),compact_visible.load(),channel_data().status().c_str(),probe_join_block(probe_environment()).c_str());
}
extern "C" __declspec(dllexport) std::uint64_t __cdecl ChannelFixtureInspect(int field) {
    if(field==0) return static_cast<unsigned>(channel_entry.phase());
    if(field==1) return channel_entry.lobby();
    if(field==2) return channel_entry.busy();
    if(field==3) return visible.load();
    if(field==4) return ui.channel_entry_cleanup;
    if(field==5) return ui.help.open;
    if(field==6) return ui.help.selected+1;
    if(field==7) return (channel_entry.can_leave()?1u:0u)|(channel_entry.can_skip()?2u:0u);
    if(field==8)return compact_visible.load();
    if(field==9)return channel_entry.remaining_close_ms(GetTickCount64());
    if(field==10)return channel_data().received();
    if(field==11)return channel_data().total();
    if(field==12)return channel_data().busy();
    if(field==13)return ui.lobby_rows.size();
    if(field==14)return ui.channel_candidates.size();
    if(field==15)return ui.channel_expected.ip;
    if(field==16)return ui.channel_expected.port;
    if(field==17)return selected_id;
    if(field==18)return channel_data().armed();
    if(field==19)return ui.channel_add_type;
    if(field==20){const auto* data=channel_data().data(selected_id);return data?data->members.size():0;}
    if(field==21){const auto* data=channel_data().data(selected_id);return data && data->players?*data->players:~0ULL;}
    if(field==22)return channel_data().fetching() || (channel_data().armed() && (controller().running() || controller().waiting()));
    if(field==23)return channel_data().refreshing_lobby();
    if(field==24){const auto* data=channel_data().data(selected_id);return data?data->revision:0;}
    if(field==25){const auto found=controller().catalog().records().find(selected_id);return found==controller().catalog().records().end()?0:found->second.observations;}
    if(field==26){const auto* data=channel_data().data(selected_id);return data && !data->refresh_error.empty();}
    if(field==27)return !channel_hidden_reason(controller(),selected_id).empty();
    if(field==28)return ui_message.find("命中 IP 排除规则")!=std::string::npos;
    if(field==29)return fixture_channel_failed_rows;
    if(field==30){const auto* data=channel_data().data(selected_id);return data && data->unavailable;}
    if(field==31)return channel_data().failed();
    if(field==32)return channel_data().cooldown_remaining_ms();
    if(field==33){auto* window=ImGui::FindWindowByName("日志###LobbyShieldDebugLog");return debug_window::visible() && window && window->Active;}
    if(field==34){auto* window=ImGui::FindWindowByName("日志###LobbyShieldDebugLog");return window?static_cast<std::uint64_t>(window->Pos.x):0;}
    if(field==35){auto* window=ImGui::FindWindowByName("日志###LobbyShieldDebugLog");return window?static_cast<std::uint64_t>(window->Pos.y):0;}
    if(field==36){auto* window=ImGui::FindWindowByName("日志###LobbyShieldDebugLog");return window?static_cast<std::uint64_t>(window->Size.x):0;}
    if(field==37){auto* window=ImGui::FindWindowByName("日志###LobbyShieldDebugLog");return window?static_cast<std::uint64_t>(window->Size.y):0;}
    if(field==38)return static_cast<std::uint64_t>(ImGui::GetIO().MousePos.x);
    if(field==39)return static_cast<std::uint64_t>(ImGui::GetIO().MousePos.y);
    if(field==40){auto* window=ImGui::FindWindowByName("日志###LobbyShieldDebugLog");return window?window->Flags:0;}
    if(field==41)return channel_data().attempt_limit();
    if(field==42)return app_settings.background_running;
    if(field==43)return app_settings.background_compact;
    if(field==44){auto* w=ImGui::FindWindowByName("后台运行###LobbyShieldBackground");return background_window_visible() && w && w->Active && !w->Hidden;}
    if(field==45)return controller().running();
    if(field==46){auto* w=ImGui::FindWindowByName("后台运行###LobbyShieldBackground");return w?w->Flags:0;}
    if(field==47){auto* w=ImGui::FindWindowByName("后台运行###LobbyShieldBackground");return w?static_cast<std::uint64_t>(w->WindowBorderSize*1000):1;}
    if(field==48){auto* w=ImGui::FindWindowByName("后台运行###LobbyShieldBackground");return w?static_cast<std::uint64_t>(w->Pos.x):0;}
    if(field==49){auto* w=ImGui::FindWindowByName("后台运行###LobbyShieldBackground");return w?static_cast<std::uint64_t>(w->Pos.y):0;}
    if(field==50)return static_cast<std::uint64_t>(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg).w*1000);
    if(field==51){auto* w=ImGui::FindWindowByName("后台运行###LobbyShieldBackground");return w && w->DrawList->VtxBuffer.Size?(w->DrawList->VtxBuffer[0].col>>24):0;}
    if(field==52)return server_groups().busy();
    if(field==53)return channel_data().fetching();
    if(field==54)return host_settings_ready();
    return 0;
}
extern "C" __declspec(dllexport) float __cdecl ChannelFixtureRect(const char* name,int field) {
    const auto named=std::string(name?name:"");
    if(named=="main_window" || named=="task_window") {
        auto* window=ImGui::FindWindowByName(named=="main_window"?"Lobby Screening - 大厅筛选###LobbyScreening":
            channel_entry.busy()?"加入大厅###LobbyScreeningChannelEntry":"大厅匹配状态###LobbyScreeningCompact");
        if(window)return field==0?window->Pos.x:field==1?window->Pos.y:field==2?window->Size.x:window->Size.y;
    }
    const auto found=channel_widget_bounds.find(name?name:"");if(found==channel_widget_bounds.end())return 0;
    const auto r=found->second;return field==0?r.x:field==1?r.y:field==2?r.z:r.w;
}
extern "C" __declspec(dllexport) void __cdecl ChannelFixtureReveal(const char* name) {
    auto it=channel_widget_owners.find(name?name:"");if(it==channel_widget_owners.end())return;
    const auto r=channel_widget_bounds.at(name);auto* owner=it->second;
    ImGui::SetScrollFromPosY(owner,r.y-owner->Pos.y+owner->Scroll.y,.5f);
}
extern "C" __declspec(dllexport) std::uint64_t __cdecl ServerBrowserFixtureInspect(int field) {
    const auto& view=ui.server_views[static_cast<unsigned>(browser_source())];
    if(field==0) return static_cast<std::uint64_t>(browser_source());
    if(field==1) return static_cast<std::uint64_t>(view.sort);
    if(field==2) return view.descending;
    if(field==3) { const auto& rows=group_rows(); return rows.empty()?0:rows.front()->key(); }
    if(field==4) return view.page.index;
    return view.selected;
}
#endif

bool install_overlay(IDirect3DDevice9* device, bool dxvk) {
    if (!device) { diagnostic("L4N provided a null D3D9 device"); return false; }
    if (installed.exchange(true)) return true;
    dxvk_active = dxvk;
    void** table = *reinterpret_cast<void***>(device);
    if (!table) { installed.store(false); diagnostic("D3D9 vtable unavailable"); return false; }
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&hook_present), &module)) {
        installed.store(false);
        diagnostic("Unable to pin plugin for D3D9 callbacks");
        return false;
    }
    original_reset = reinterpret_cast<ResetFunction>(table[16]);
    original_present = reinterpret_cast<PresentFunction>(table[17]);
    void* previous_reset = nullptr;
    if (!patch_slot(&table[16], reinterpret_cast<void*>(&hook_reset), &previous_reset)) {
        installed.store(false);
        diagnostic("Unable to attach D3D9 Reset handler");
        return false;
    }
    original_reset = reinterpret_cast<ResetFunction>(previous_reset);
    void* previous_present = nullptr;
    if (!patch_slot(&table[17], reinterpret_cast<void*>(&hook_present), &previous_present)) {
        void* ignored = nullptr;
        patch_slot(&table[16], previous_reset, &ignored);
        installed.store(false);
        diagnostic("Unable to attach D3D9 Present handler");
        return false;
    }
    original_present = reinterpret_cast<PresentFunction>(previous_present);
    diagnostic(dxvk_active ? "D3D9 overlay attached (DXVK)" : "D3D9 overlay attached");
    return true;
}

}
