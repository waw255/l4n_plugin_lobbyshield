#include "overlay.h"
#include "config.h"
#include "game_ui.h"
#include "ime.h"
#include "steam.h"
#include "version.h"
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <imgui_impl_dx9.h>
#include <imgui_impl_win32.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>
#include <shellapi.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace lobbyscreening {
namespace {
using PresentFunction = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using ResetFunction = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

struct InputMessage { HWND window; UINT message; WPARAM wparam; LPARAM lparam; };
std::atomic<bool> visible{false};
std::atomic<bool> installed{false};
std::atomic<bool> pending_hotkey{false};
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
std::mutex input_mutex;
std::deque<InputMessage> inputs;
std::mutex console_mutex;
std::deque<ConsoleAction> console_actions;
ImeSession ime_session;
AppSettings app_settings;
PresentFunction original_present = nullptr;
ResetFunction original_reset = nullptr;
WNDPROC original_window_proc = nullptr;
HWND game_window = nullptr;
IDirect3DDevice9* initialized_device = nullptr;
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
constexpr char activation_error[] = "无法执行 gameui_activate，请先关闭插件窗口，再按 Esc 打开游戏菜单。";

struct OverlayState {
    FilterConfig config;
    FilterConfig loaded_config;
    std::string loaded_name = "内置默认";
    std::string search_name;
    std::filesystem::path profile_path;
    std::filesystem::path delete_path;
    bool builtin_profile = true;
    bool settings_open = false;
    WindowGeometry geometry;
    bool initialized = false;
    bool apply_geometry = true;
    bool maximized = false;
    std::vector<std::filesystem::path> configs;
    int selected_config = -1;
    std::string save_name;
    std::string settings_message;
    ImVec2 last_display{};
    float settings_content_height = 0;
};

OverlayState ui;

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
    if (value.empty()) return "未知";
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0) > 0) return value;
    return "[非 UTF-8 数据，原始字节已保存在记录中]";
}

bool input_message(UINT message) {
    return (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) ||
           (message >= WM_KEYFIRST && message <= WM_KEYLAST) || message == WM_MOUSELEAVE ||
           message == WM_SETFOCUS || message == WM_KILLFOCUS;
}

void queue_input(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    std::lock_guard<std::mutex> lock(input_mutex);
    if (inputs.size() < 4096) inputs.push_back({window, message, wparam, lparam});
}

void update_ime_request(bool active) {
    if (wants_text_input.exchange(active) == active) return;
    const UINT message = ime_message.load();
    if (message) PostMessageW(game_window, message, 0, 0);
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    const UINT ui_message_id = activation_message.load();
    if (ui_message_id && message == ui_message_id) {
        const auto generation = static_cast<unsigned int>(wparam);
        if (visible.load() && generation == activation_generation.load()) {
            const bool activated = activate_game_ui();
            if (visible.load() && generation == activation_generation.load()) activation_result.store(activated ? 1 : -1);
        }
        return 0;
    }
    const UINT ime_message_id = ime_message.load();
    if (ime_message_id && message == ime_message_id) {
        ime_session.update(window, visible.load() && wants_text_input.load());
        return 0;
    }
    const UINT registration_id = registration_message.load();
    if (registration_id && message == registration_id) {
        command_registration.store(register_lobby_command(queue_console_action));
        registration_pending.store(false);
        return 0;
    }
    if (message == WM_DESTROY) ime_session.update(window, false);
    if ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && !(lparam & (1L << 30))) {
        if (visible.load() && capturing_hotkey.load()) {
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
        const unsigned int code = hotkey_code.load();
        if (wparam == (code & 0xffu) && modifiers(false) == (code & 0x700u)) {
            pending_hotkey.store(true);
            return 0;
        }
    }
    if (visible.load() && message == WM_INPUT) return DefWindowProcW(window, message, wparam, lparam);
    if (visible.load() && message == WM_UNICHAR) {
        if (wparam == UNICODE_NOCHAR) return TRUE;
        queue_input(window, message, wparam, lparam);
        return 0;
    }
    if (visible.load() && message == WM_IME_CHAR) {
        queue_input(window, message, wparam, lparam);
        return 0;
    }
    if (visible.load() && wants_text_input.load()) {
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
    if (visible.load() && message == WM_INPUTLANGCHANGE) {
        queue_input(window, message, wparam, lparam);
        if (wants_text_input.load() && ime_message_id) PostMessageW(window, ime_message_id, 0, 0);
    }
    if (visible.load() && input_message(message)) {
        queue_input(window, message, wparam, lparam);
        if (message == WM_SETFOCUS && wants_text_input.load() && ime_message_id) PostMessageW(window, ime_message_id, 0, 0);
        if ((message == WM_KEYUP || message == WM_SYSKEYUP) && modifier_key(wparam)) {
            return CallWindowProcW(original_window_proc, window, message, wparam, lparam);
        }
        if (message != WM_SETFOCUS && message != WM_KILLFOCUS) return 0;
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
    const auto settings_directory = config_directory();
    if (!settings_directory.empty()) {
        const auto settings_path = std::filesystem::path(settings_directory).parent_path() / L"settings.cfg";
        load_app_settings(settings_path, app_settings);
    }
    hotkey_code.store(encode_hotkey(app_settings.hotkey));
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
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
    initialized_device = device;
    imgui_initialized = true;
    diagnostic("Overlay initialized");
    return true;
}

void export_snapshot(const Controller& state, const SearchOptions* display, bool hide_invalid, const std::string& text) {
    const auto directory = data_directory();
    if (directory.empty()) { ui_message = "无法找到记录目录。"; return; }
    std::error_code directory_error;
    const auto sessions = std::filesystem::path(directory) / L"sessions";
    std::filesystem::create_directories(sessions, directory_error);
    if (directory_error) { ui_message = "无法创建记录目录。"; return; }
    SYSTEMTIME time{};
    GetSystemTime(&time);
    wchar_t name[96]{};
    swprintf_s(name, L"snapshot-%04u%02u%02u-%02u%02u%02u-%03u.jsonl", time.wYear, time.wMonth, time.wDay,
               time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);
    const std::wstring path = (sessions / name).wstring();
    Batch batch;
    batch.status = display ? "snapshot_visible" : "snapshot_all";
    batch.timestamp = now_utc();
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
    ui_message = append_batch(path, batch, error) ? "列表已导出到 sessions 文件夹。" : "导出失败：" + error;
}

void draw_lobby(const LobbyRecord& record) {
    const Lobby& lobby = record.lobby;
    ImGui::Text("大厅 ID: %s", std::to_string(lobby.id).c_str());
    ImGui::Text("首次/最近: %s / %s", record.first_seen.c_str(), record.last_seen.c_str());
    ImGui::Text("观察次数: %zu", record.observations);
    ImGui::Text("Steam 成员数 / 上限: %s / %s", lobby.members > 0 ? std::to_string(lobby.members).c_str() : "未知",
                lobby.limit > 0 ? std::to_string(lobby.limit).c_str() : "未知");
    const auto type = campaign_type(lobby);
    ImGui::Text("战役类型: %s", type == CampaignType::Official ? "官方" : type == CampaignType::Addon ? "附加" : "未知");
    if (type == CampaignType::Addon) ImGui::Text("本机地图状态: %s", lobby.install_state == InstallState::Installed ? "已找到（不代表已启用）" : lobby.install_state == InstallState::NotInstalled ? "可能未安装" : "未知");
    if (lobby.server_available) {
        ImGui::Text("服务器 IP: %s", lobby.server_ip ? ip_text(lobby.server_ip).c_str() : "未知");
        ImGui::Text("连接端口: %s", lobby.server_port ? std::to_string(lobby.server_port).c_str() : "未知");
        if (lobby.server_address_source != ServerAddressSource::Unknown)
            ImGui::Text("地址来源: %s", lobby.server_address_source == ServerAddressSource::Steam ? "Steam 服务器接口" : "大厅元数据（未验证）");
        ImGui::Text("服务器 Steam ID: %s", lobby.server_id ? std::to_string(lobby.server_id).c_str() : "未知");
    } else ImGui::TextUnformatted("服务器信息: 未提供");
    if (lobby.metadata_errors) ImGui::Text("读取失败的字段: %d", lobby.metadata_errors);
    ImGui::SeparatorText("全部 Steam 元数据");
    if (ImGui::BeginTable("metadata", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("字段", ImGuiTableColumnFlags_WidthFixed, 220.0f);
        ImGui::TableSetupColumn("值");
        ImGui::TableHeadersRow();
        for (const auto& item : lobby.metadata) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(readable(item.first).c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::TextWrapped("%s", readable(item.second).c_str());
        }
        ImGui::EndTable();
    }
}

std::filesystem::path window_config_path() {
    const auto directory = config_directory();
    return directory.empty() ? std::filesystem::path{} : std::filesystem::path(directory).parent_path() / L"window.cfg";
}

void refresh_config_list() {
    const auto selected = ui.selected_config >= 0 && static_cast<std::size_t>(ui.selected_config) < ui.configs.size()
        ? ui.configs[ui.selected_config] : std::filesystem::path{};
    ui.configs.clear();
    ui.selected_config = -1;
    const auto directory = config_directory();
    if (directory.empty()) return;
    std::error_code error;
    std::filesystem::directory_iterator iterator(directory, error), end;
    if (error) { ui_message = "无法读取配置目录。"; return; }
    for (; iterator != end; iterator.increment(error)) {
        if (error) { ui_message = "配置列表读取不完整。"; break; }
        if (iterator->is_regular_file(error) && iterator->path().extension() == L".cfg" &&
            _wcsicmp(iterator->path().filename().c_str(), L"last.cfg") != 0) ui.configs.push_back(iterator->path());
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
    return save_filter_config(std::filesystem::path(directory) / L"last.cfg", ui.config, error, source, true);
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
    if (!ensure_default_config(folder, message)) { ui_message = message; return; }
    const auto defaults = folder / L"default.cfg";
    const auto last = folder / L"last.cfg";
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

void set_overlay_visible(bool show) {
    if (show == visible.load()) return;
    const unsigned int generation = ++activation_generation;
    activation_result.store(0);
    if (show) {
        ui.apply_geometry = true;
        visible.store(true);
        const UINT message = activation_message.load();
        if (!message || !PostMessageW(game_window, message, generation, 0)) activation_result.store(-1);
    } else {
        visible.store(false);
        ui.settings_open = false;
        capturing_hotkey.store(false);
        captured_hotkey.store(0);
        captured_release_key.store(0);
        update_ime_request(false);
        if (controller().running()) controller().stop();
        ui.geometry.maximized = ui.maximized;
        const auto path = window_config_path();
        if (!path.empty() && ui.initialized) save_window_geometry(path, ui.geometry);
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

void filter_rows(SearchOptions& search, float scale) {
    static const int comparisons[] = {-2, -1, 0, 1, 2, 3};
    if (ImGui::Button("+ 字符串条件") && search.string_filters.size() < 32) search.string_filters.push_back({});
    ImGui::SameLine();
    if (ImGui::Button("+ 数字条件") && search.numerical_filters.size() < 32) search.numerical_filters.push_back({});
    ImGui::TextDisabled("仅勾选的条件参与下一次搜索；字符串 = 和 != 比较完整值。");
    for (std::size_t index = 0; index < search.string_filters.size();) {
        auto& filter = search.string_filters[index];
        ImGui::PushID(static_cast<int>(index));
        ImGui::Checkbox("##enabled_string", &filter.enabled); ImGui::SameLine();
        ImGui::BeginDisabled(!filter.enabled);
        ImGui::SetNextItemWidth(190 * scale); ImGui::InputTextWithHint("##string_key", "字符串字段", &filter.key); ImGui::SameLine();
        int comparison = 2;
        for (int candidate = 0; candidate < 6; ++candidate) if (comparisons[candidate] == filter.comparison) comparison = candidate;
        ImGui::SetNextItemWidth(75 * scale);
        if (ImGui::Combo("##string_op", &comparison, "<=\0<\0=\0>\0>=\0!=\0")) filter.comparison = comparisons[comparison];
        ImGui::SameLine();
        ImGui::SetNextItemWidth(190 * scale); ImGui::InputTextWithHint("##string_value", "值", &filter.value);
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool remove = ImGui::SmallButton("删除##string");
        ImGui::PopID();
        if (remove) search.string_filters.erase(search.string_filters.begin() + index); else ++index;
    }
    for (std::size_t index = 0; index < search.numerical_filters.size();) {
        auto& filter = search.numerical_filters[index];
        ImGui::PushID(static_cast<int>(index));
        ImGui::Checkbox("##enabled_number", &filter.enabled); ImGui::SameLine();
        ImGui::BeginDisabled(!filter.enabled);
        ImGui::SetNextItemWidth(190 * scale); ImGui::InputTextWithHint("##number_key", "数字字段", &filter.key); ImGui::SameLine();
        int comparison = 2;
        for (int candidate = 0; candidate < 6; ++candidate) if (comparisons[candidate] == filter.comparison) comparison = candidate;
        ImGui::SetNextItemWidth(75 * scale);
        if (ImGui::Combo("##number_op", &comparison, "<=\0<\0=\0>\0>=\0!=\0")) filter.comparison = comparisons[comparison];
        ImGui::SameLine();
        ImGui::SetNextItemWidth(190 * scale); ImGui::InputInt("##number_value", &filter.value, 0, 0);
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool remove = ImGui::SmallButton("删除##number");
        ImGui::PopID();
        if (remove) search.numerical_filters.erase(search.numerical_filters.begin() + index); else ++index;
    }
}

void draw_config_panel() {
    ImGui::SeparatorText("筛选配置");
    if (ImGui::Button("保存配置")) { ui.save_name.clear(); ImGui::OpenPopup("保存筛选配置"); }
    ImGui::SameLine();
    ImGui::BeginDisabled(ui.selected_config < 0 || static_cast<std::size_t>(ui.selected_config) >= ui.configs.size());
    if (ImGui::Button("加载所选")) {
        std::string error;
        FilterConfig loaded;
        const auto path = ui.configs[ui.selected_config];
        if (load_filter_config(path, loaded, error)) {
            controller().reset_for_config();
            selected_id = 0;
            ui.config = std::move(loaded);
            ui.loaded_config = ui.config;
            ui.loaded_name = utf8_from_wide(path.stem().wstring());
            ui.profile_path = path;
            ui.builtin_profile = false;
            ui.search_name.clear();
            ui.settings_content_height = 0;
            ui_message = "配置已加载：" + ui.loaded_name + "；旧搜索已停止并清空，请重新搜索。";
            if (!remember_profile(error, profile_source())) ui_message += " 上次配置保存失败：" + error;
        } else ui_message = "加载失败：" + error;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("还原默认")) {
        controller().reset_for_config();
        selected_id = 0;
        ui.config = FilterConfig{};
        ui.loaded_config = ui.config;
        ui.loaded_name = "内置默认";
        ui.profile_path.clear();
        ui.builtin_profile = true;
        ui.search_name.clear();
        ui.selected_config = -1;
        ui.settings_content_height = 0;
        ui_message = "已还原默认条件并清空旧结果，请重新搜索。";
        std::string error;
        if (!remember_profile(error, profile_source())) ui_message += " 上次配置保存失败：" + error;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(ui.selected_config < 0 || static_cast<std::size_t>(ui.selected_config) >= ui.configs.size());
    if (ImGui::Button("删除配置")) {
        ui.delete_path = ui.configs[ui.selected_config];
        ImGui::OpenPopup("确认删除配置");
    }
    ImGui::EndDisabled();
    ImGui::TextWrapped("配置已加载：%s", ui.loaded_name.c_str());
    if (ImGui::BeginListBox("##saved_configs", ImVec2(-1, -1))) {
        for (std::size_t index = 0; index < ui.configs.size(); ++index) {
            const auto name = utf8_from_wide(ui.configs[index].stem().wstring());
            if (ImGui::Selectable(name.c_str(), ui.selected_config == static_cast<int>(index))) ui.selected_config = static_cast<int>(index);
        }
        ImGui::EndListBox();
    }
    if (ImGui::BeginPopupModal("保存筛选配置", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputTextWithHint("配置名称", "例如：合作模式", &ui.save_name);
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
        ImGui::SameLine();
        if (ImGui::Button("取消")) ImGui::CloseCurrentPopup();
        if (!ui_message.empty()) ImGui::TextWrapped("%s", ui_message.c_str());
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(320.0f * current_scale, 0), ImGui::GetIO().DisplaySize);
    if (ImGui::BeginPopupModal("确认删除配置", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const auto name = utf8_from_wide(ui.delete_path.stem().wstring());
        ImGui::TextWrapped("确定删除配置“%s”吗？", name.c_str());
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
        ImGui::SameLine();
        if (ImGui::Button("不删")) ImGui::CloseCurrentPopup();
        if (!ui_message.empty()) ImGui::TextWrapped("%s", ui_message.c_str());
        ImGui::EndPopup();
    }
}

void start_search(Controller& state, bool continuous) {
    if (!state.start(continuous, ui.config.search)) return;
    selected_id = 0;
    ui.search_name = ui.loaded_name;
    std::string error;
    if (!remember_profile(error, profile_source()))
        ui_message = "搜索已开始，但上次配置保存失败：" + error;
    else { ui_message.clear(); refresh_config_list(); }
}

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
    const auto directory = config_directory();
    if (directory.empty() || !save_app_settings(std::filesystem::path(directory).parent_path() / L"settings.cfg", settings)) {
        ui.settings_message = "设置保存失败，请检查插件目录的写入权限。";
        return false;
    }
    app_settings = settings;
    hotkey_code.store(encode_hotkey(settings.hotkey));
    ui.settings_message.clear();
    return true;
}

void draw_settings() {
    if (!ui.settings_open || !visible.load()) return;
    const auto display = ImGui::GetIO().DisplaySize;
    const float scale = current_scale;
    ImGui::SetNextWindowSize(ImVec2((std::min)(650.0f * scale, display.x), (std::min)(255.0f * scale, display.y)), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2((std::min)(520.0f * scale, display.x), (std::min)(180.0f * scale, display.y)), display);
    if (ImGui::Begin("设置###LobbyScreeningSettings", &ui.settings_open, ImGuiWindowFlags_NoCollapse)) {
        const unsigned int capture = captured_hotkey.exchange(0);
        if (capture == 0x20000u) ui.settings_message = "已取消设置快捷键。";
        else if (capture == 0x10000u) ui.settings_message = "该按键不可用，请换一个组合。";
        else if (capture) {
            auto updated = app_settings;
            updated.hotkey = decode_hotkey(capture);
            if (apply_settings(updated)) ui.settings_message = "快捷键已保存。";
        }
        if (ImGui::BeginTable("settings_columns", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("设置", ImGuiTableColumnFlags_WidthStretch, 0.64f);
        ImGui::TableSetupColumn("关于", ImGuiTableColumnFlags_WidthStretch, 0.36f);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::SeparatorText("打开 / 关闭窗口");
        ImGui::Text("当前快捷键：%s", hotkey_name(app_settings.hotkey).c_str());
        if (ImGui::Button(capturing_hotkey.load() ? "请按快捷键..." : "设置快捷键")) {
            captured_hotkey.store(0);
            pending_hotkey.store(false);
            capturing_hotkey.store(true);
            ui.settings_message = "请按下按键组合；Esc 取消。";
        }
        ImGui::SameLine();
        if (ImGui::Button("恢复默认快捷键")) {
            capturing_hotkey.store(false);
            auto updated = app_settings;
            updated.hotkey = Hotkey{};
            if (apply_settings(updated)) ui.settings_message = "已恢复默认快捷键。";
        }
        ImGui::TextDisabled("支持 Ctrl、Alt、Shift 组合；请避免与游戏按键冲突。");
        ImGui::SeparatorText("显示");
        bool show_debug = app_settings.show_debug;
        if (ImGui::Checkbox("显示调试日志与导出", &show_debug)) {
            auto updated = app_settings;
            updated.show_debug = show_debug;
            apply_settings(updated);
        }
        ImGui::TextDisabled("显示调试区不会自动开启日志记录。");
        ImGui::TextWrapped("控制台：lobbyshield [open / close / toggle]");
        if (command_registration.load() == CommandRegistration::NameConflict) ImGui::TextWrapped("控制台命令未注册：已有同名命令。");
        else if (command_registration.load() != CommandRegistration::Registered) ImGui::TextWrapped("控制台命令尚未就绪。 ");
        if (!ui.settings_message.empty()) ImGui::TextWrapped("%s", ui.settings_message.c_str());
        ImGui::TableSetColumnIndex(1);
        ImGui::SeparatorText("关于");
        ImGui::TextUnformatted("LobbyScreening");
        ImGui::Text("版本：%s", version);
        ImGui::TextWrapped("L4N 大厅筛选插件");
        ImGui::EndTable();
        }
    }
    ImGui::End();
    if (!ui.settings_open) { capturing_hotkey.store(false); captured_hotkey.store(0); }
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
    if (pressed) { ui.maximized = !ui.maximized; ui.apply_geometry = true; }
}

void draw_window() {
    initialize_config();
    Controller& state = controller();
    const auto display_size = ImGui::GetIO().DisplaySize;
    const float scale = current_scale;
    if (ui.last_display.x != display_size.x || ui.last_display.y != display_size.y) {
        ui.last_display = display_size;
        ui.apply_geometry = true;
    }
    if (ui.apply_geometry) {
        ui.geometry.maximized = ui.maximized;
        ui.geometry = fit_window_geometry(ui.geometry, display_size.x, display_size.y);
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
    ImGui::SetNextWindowSizeConstraints(ImVec2((std::min)(620.0f * scale, display_size.x), (std::min)(440.0f * scale, display_size.y)), display_size);
    bool open = true;
    const auto flags = ImGuiWindowFlags_NoCollapse | (ui.maximized ? ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize : 0);
    if (ImGui::Begin("Lobby Screening - 大厅筛选###LobbyScreening", &open, flags)) {
        draw_maximize_button();
        if (!ui.maximized && !ui.apply_geometry) {
            const auto position = ImGui::GetWindowPos();
            const auto size = ImGui::GetWindowSize();
            ui.geometry = {position.x, position.y, size.x, size.y, false};
        }
        if (!state.running()) {
            ImGui::BeginDisabled(state.waiting());
            if (ImGui::Button("搜索一轮")) start_search(state, false);
            ImGui::SameLine();
            if (ImGui::Button("持续搜索")) start_search(state, true);
            ImGui::EndDisabled();
        } else if (ImGui::Button("停止搜索")) state.stop();
        ImGui::SameLine();
        if (ImGui::Button("清除结果")) { state.clear_results(); selected_id = 0; ui_message = "当前列表已清除。"; }
        const float button_width = 62 * scale;
        const float max_position = ImGui::GetWindowContentRegionMax().x - button_width;
        if (max_position > ImGui::GetCursorPosX()) {
            ImGui::SameLine(max_position);
            if (ImGui::Button("设置", ImVec2(button_width, 0))) ui.settings_open = true;
        } else {
            ImGui::SameLine();
            if (ImGui::Button("设置")) ui.settings_open = true;
        }
        ImGui::TextWrapped("%s  %s 打开/关闭；关闭窗口自动停止搜索。", state.status().c_str(), hotkey_name(app_settings.hotkey).c_str());
        if (!ui_message.empty()) ImGui::TextWrapped("%s", ui_message.c_str());
        if (!ui.search_name.empty()) {
            ImGui::TextWrapped("列表对应配置：%s%s", ui.search_name.c_str(),
                same_search_options(ui.config.search, state.options()) ? "" : "；搜索条件已修改，重新搜索后生效。");
        }
        const float available_height = ImGui::GetContentRegionAvail().y;
        const float desired_height = ui.settings_content_height > 0 ? ui.settings_content_height : 260.0f * scale;
        const float max_height = (std::max)(1.0f, (std::min)(available_height * 0.55f, available_height - 180.0f * scale));
        const float top_height = (std::min)(desired_height, max_height);
        if (ImGui::BeginTable("settings_layout", 2, ImGuiTableFlags_Resizable)) {
            ImGui::TableSetupColumn("搜索设置", ImGuiTableColumnFlags_WidthStretch, 0.65f);
            ImGui::TableSetupColumn("配置", ImGuiTableColumnFlags_WidthStretch, 0.35f);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::BeginChild("search_settings", ImVec2(0, top_height), true, ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::SeparatorText("Steam 搜索条件（下次搜索生效）");
            static const char* modes[] = {"", "coop", "realism", "versus", "survival", "scavenge"};
            static const char* states[] = {"", "lobby", "playing"};
            static const char* difficulties[] = {"", "easy", "normal", "hard", "impossible"};
            combo_string("模式", ui.config.search.mode, modes, 6, "任意\0战役\0写实\0对抗\0生存\0清道夫\0", 125 * scale); ImGui::SameLine();
            combo_string("状态##search", ui.config.search.state, states, 3, "游戏与大厅\0仅大厅\0仅游戏\0", 125 * scale); ImGui::SameLine();
            combo_string("难度##search", ui.config.search.difficulty, difficulties, 5, "任意\0简单\0中等\0困难\0专家\0", 105 * scale);
            ImGui::SetNextItemWidth(125 * scale); ImGui::Combo("距离", &ui.config.search.distance, "近\0默认\0远\0全球\0"); ImGui::SameLine();
            ImGui::SetNextItemWidth(90 * scale); ImGui::InputInt("上限 1-50", &ui.config.search.result_limit, 0, 0); ImGui::SameLine();
            ImGui::SetNextItemWidth(90 * scale); ImGui::InputInt("最少空位", &ui.config.search.available_slots, 0, 0);
            filter_rows(ui.config.search, scale);
            ImGui::Checkbox("接近值排序", &ui.config.search.use_near); ImGui::SameLine();
            ImGui::BeginDisabled(!ui.config.search.use_near);
            ImGui::SetNextItemWidth(190 * scale); ImGui::InputTextWithHint("##near_key", "数字字段", &ui.config.search.near_key); ImGui::SameLine();
            ImGui::SetNextItemWidth(100 * scale); ImGui::InputInt("目标值", &ui.config.search.near_value, 0, 0);
            ImGui::EndDisabled();
            ImGui::TextDisabled("接近值只改变排序，不排除房间。");
            ImGui::SeparatorText("本地显示筛选（即时生效）");
            int campaign = static_cast<int>(ui.config.display.campaign_filter);
            ImGui::SetNextItemWidth(145 * scale);
            if (ImGui::Combo("战役", &campaign, "任意\0官方战役\0附加战役\0已安装的附加战役\0可能未安装的附加战役\0"))
                ui.config.display.campaign_filter = static_cast<CampaignFilter>(campaign);
            ImGui::SameLine();
            combo_string("状态##display", ui.config.display.state, states, 3, "游戏与大厅\0仅大厅\0仅游戏\0", 125 * scale);
            ImGui::SameLine();
            combo_string("难度##display", ui.config.display.difficulty, difficulties, 5, "任意\0简单\0中等\0困难\0专家\0", 105 * scale);
            ImGui::SetNextItemWidth(220 * scale); ImGui::InputTextWithHint("##keyword", "战役 / 作者 / 大厅 ID", &ui.config.keyword); ImGui::SameLine();
            ImGui::Checkbox("隐藏声明人数超过容量", &ui.config.hide_invalid_counts);
            ui.settings_content_height = ImGui::GetCursorPosY() + ImGui::GetStyle().WindowPadding.y +
                                         (ImGui::GetScrollMaxX() > 0 ? ImGui::GetStyle().ScrollbarSize : 0);
            ImGui::EndChild();
            sync_profile_changes();
            ImGui::TableSetColumnIndex(1);
            ImGui::BeginChild("config_panel", ImVec2(0, top_height), true);
            draw_config_panel();
            ImGui::EndChild();
            ImGui::EndTable();
        }
        if (app_settings.show_debug) {
            ImGui::SeparatorText("调试日志与导出");
            bool enabled = state.debug_logging();
            if (ImGui::Checkbox("记录搜索日志", &enabled) && !state.set_debug_logging(enabled)) ui_message = state.status();
            ImGui::SameLine();
            if (ImGui::Button("导出显示列表")) export_snapshot(state, &ui.config.display, ui.config.hide_invalid_counts, ui.config.keyword);
            ImGui::SameLine();
            if (ImGui::Button("导出全部")) export_snapshot(state, nullptr, false, "");
            ImGui::SameLine();
            if (ImGui::Button("打开记录文件夹")) {
                const auto directory = data_directory();
                if (directory.empty()) ui_message = "无法找到记录目录。";
                else {
                    const auto folder = std::filesystem::path(directory) / L"sessions";
                    std::error_code error;
                    std::filesystem::create_directories(folder, error);
                    if (error || reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                        ui_message = "无法打开记录目录。";
                }
            }
            ImGui::TextWrapped("默认不记录搜索日志；导出可随时手动使用。%s", state.log_path().empty() ? "" : utf8_from_wide(state.log_path()).c_str());
        }
        std::size_t displayed = 0;
        for (const auto& entry : state.catalog().records())
            if (matches_display(entry.second.lobby, ui.config.display, ui.config.hide_invalid_counts, ui.config.keyword)) ++displayed;
        ImGui::Text("显示 %zu / %zu  |  批次 %zu  |  待查 %zu  |  达到上限 %zu",
                    displayed, state.catalog().records().size(), state.batches(), state.remaining(), state.saturated());
        if (state.truncated()) ImGui::TextUnformatted("本轮查询达到安全上限，结果可能不完整。");
        if (selected_id) {
            const auto selected = state.catalog().records().find(selected_id);
            if (selected == state.catalog().records().end() ||
                !matches_display(selected->second.lobby, ui.config.display, ui.config.hide_invalid_counts, ui.config.keyword)) selected_id = 0;
        }
        if (ImGui::BeginTable("results_layout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
            ImGui::TableSetupColumn("大厅列表", ImGuiTableColumnFlags_WidthStretch, 0.55f);
            ImGui::TableSetupColumn("大厅详情", ImGuiTableColumnFlags_WidthStretch, 0.45f);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::BeginChild("lobbies", ImVec2(0, 0), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            if (ImGui::BeginTable("lobby_list", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
                ImGui::TableSetupColumn("大厅 ID");
                ImGui::TableSetupColumn("战役");
                ImGui::TableSetupColumn("状态");
                ImGui::TableSetupColumn("难度");
                ImGui::TableSetupColumn("人数/容量");
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableHeadersRow();
                for (const auto& entry : state.catalog().records()) {
                    const Lobby& lobby = entry.second.lobby;
                    if (!matches_display(lobby, ui.config.display, ui.config.hide_invalid_counts, ui.config.keyword)) continue;
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    const auto id = std::to_string(lobby.id);
                    if (ImGui::Selectable(id.c_str(), selected_id == lobby.id, ImGuiSelectableFlags_SpanAllColumns)) selected_id = lobby.id;
                    ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(readable(campaign_name(lobby)).c_str());
                    ImGui::TableSetColumnIndex(2);
                    const auto room_state = lobby.value("Game:state");
                    ImGui::TextUnformatted(_stricmp(room_state.c_str(), "lobby") == 0 ? "大厅" : _stricmp(room_state.c_str(), "game") == 0 || _stricmp(room_state.c_str(), "finale") == 0 ? "游戏" : readable(room_state).c_str());
                    ImGui::TableSetColumnIndex(3);
                    const auto difficulty = lobby.value("Game:difficulty");
                    ImGui::TextUnformatted(_stricmp(difficulty.c_str(), "easy") == 0 ? "简单" : _stricmp(difficulty.c_str(), "normal") == 0 ? "中等" : _stricmp(difficulty.c_str(), "hard") == 0 ? "困难" : _stricmp(difficulty.c_str(), "impossible") == 0 ? "专家" : readable(difficulty).c_str());
                    ImGui::TableSetColumnIndex(4);
                    ImGui::Text("%s / %s", readable(lobby.value("Members:numPlayers")).c_str(), readable(lobby.value("Members:numSlots")).c_str());
                }
                ImGui::EndTable();
            }
            ImGui::EndChild();
            ImGui::TableSetColumnIndex(1);
            ImGui::BeginChild("details", ImVec2(0, 0), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            auto found = state.catalog().records().find(selected_id);
            const bool selected = found != state.catalog().records().end();
            float pulse = 0;
            if (selected) {
                pulse = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 4.0f);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f + 0.18f * pulse, 0.32f + 0.28f * pulse, 0.58f + 0.30f * pulse, 1.0f));
            }
            ImGui::BeginDisabled(!selected);
            if (ImGui::Button("加入游戏", ImVec2(100.0f * scale, 0))) {
                if (state.running()) state.stop();
                const auto url = lobby_join_url(selected_id);
                const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
                if (result > 32) { ui_message = "已交由 Steam 加入所选大厅。"; open = false; }
                else ui_message = "无法打开 Steam 大厅链接，请检查 Steam 是否运行。";
            }
            ImGui::EndDisabled();
            if (selected) {
                const auto minimum = ImGui::GetItemRectMin();
                const auto maximum = ImGui::GetItemRectMax();
                const auto border = ImGui::GetColorU32(ImVec4(1.0f, 0.65f + 0.25f * pulse, 0.10f + 0.20f * pulse, 0.65f + 0.35f * pulse));
                ImGui::GetWindowDrawList()->AddRect(ImVec2(minimum.x - scale, minimum.y - scale),
                                                    ImVec2(maximum.x + scale, maximum.y + scale), border,
                                                    ImGui::GetStyle().FrameRounding, 0, 1.5f * scale);
                ImGui::PopStyleColor();
            }
            ImGui::BeginChild("lobby_details_scroll", ImVec2(0, 0), false);
            if (found != state.catalog().records().end()) draw_lobby(found->second);
            else ImGui::TextWrapped("选择左侧大厅查看详情。");
            ImGui::EndChild();
            ImGui::EndChild();
            ImGui::EndTable();
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ui.apply_geometry) {
            ui.geometry.maximized = ui.maximized;
            const auto path = window_config_path();
            static WindowGeometry saved{};
            if (!path.empty() && (saved.x != ui.geometry.x || saved.y != ui.geometry.y || saved.width != ui.geometry.width || saved.height != ui.geometry.height || saved.maximized != ui.geometry.maximized)) {
                if (save_window_geometry(path, ui.geometry)) saved = ui.geometry;
            }
        }
    }
    ImGui::End();
    if (!open) set_overlay_visible(false);
    draw_settings();
}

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
        if (visible.load()) {
            const int result = activation_result.exchange(0);
            if (result < 0) { ui_message = activation_error; diagnostic("Could not execute gameui_activate"); }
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
            const auto display = ImGui::GetIO().DisplaySize;
            const float scale = (std::clamp)((std::min)(display.x / 1920.0f, display.y / 1080.0f), 0.85f, 1.6f);
            if (std::fabs(scale - current_scale) > 0.01f) {
                current_scale = scale;
                ui.settings_content_height = 0;
                ImGui::GetStyle() = base_style;
                ImGui::GetStyle().ScaleAllSizes(scale);
                ImGui::GetIO().FontGlobalScale = scale;
            }
            ImGui::NewFrame();
            draw_window();
            ImGui::EndFrame();
            update_ime_request(visible.load() && ImGui::GetIO().WantTextInput);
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
        controller().tick();
    }
    return original_present(device, source, destination, window, dirty);
}

HRESULT STDMETHODCALLTYPE hook_reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* parameters) {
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
