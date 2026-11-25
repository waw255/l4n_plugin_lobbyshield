#include "overlay.h"
#include "config.h"
#include "steam.h"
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
std::mutex input_mutex;
std::deque<InputMessage> inputs;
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
bool input_disabled = false;
bool clip_saved = false;
RECT previous_clip{};
void* input_system = nullptr;

struct OverlayState {
    FilterConfig config;
    WindowGeometry geometry;
    bool initialized = false;
    bool apply_geometry = true;
    bool maximized = false;
    std::vector<std::filesystem::path> configs;
    int selected_config = -1;
    std::string save_name;
    ImVec2 last_display{};
};

OverlayState ui;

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

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && wparam == VK_F10 &&
        (GetKeyState(VK_SHIFT) & 0x8000) && !(lparam & (1L << 30))) {
        pending_hotkey.store(true);
        return 0;
    }
    if (visible.load() && message == WM_INPUT) return DefWindowProcW(window, message, wparam, lparam);
    if (visible.load() && input_message(message)) {
        {
            std::lock_guard<std::mutex> lock(input_mutex);
            if (inputs.size() < 4096) inputs.push_back({window, message, wparam, lparam});
        }
        if (message == WM_KEYUP && (wparam == VK_SHIFT || wparam == VK_LSHIFT || wparam == VK_RSHIFT)) {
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
        if (!font_path.empty()) io.Fonts->AddFontFromFileTTF(font_path.c_str(), 17.0f, nullptr, io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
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
    initialized_device = device;
    imgui_initialized = true;
    diagnostic("Overlay initialized; toggle with Shift+F10");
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
    ui.configs.clear();
    ui.selected_config = -1;
    const auto directory = config_directory();
    if (directory.empty()) return;
    std::error_code error;
    std::filesystem::directory_iterator iterator(directory, error), end;
    if (error) { ui_message = "无法读取配置目录。"; return; }
    for (; iterator != end; iterator.increment(error)) {
        if (error) { ui_message = "配置列表读取不完整。"; break; }
        if (iterator->is_regular_file(error) && iterator->path().extension() == L".cfg") ui.configs.push_back(iterator->path());
        if (error) { error.clear(); }
    }
    std::sort(ui.configs.begin(), ui.configs.end());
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
    if (std::filesystem::exists(last, error) && !error) {
        if (!load_filter_config(last, ui.config, message)) ui_message = "上次配置读取失败，已使用默认值：" + message;
    } else if (std::filesystem::exists(defaults, error) && !error && !load_filter_config(defaults, ui.config, message))
        ui_message = "默认配置读取失败，已使用内置默认值：" + message;
    refresh_config_list();
    const auto geometry_path = window_config_path();
    if (!geometry_path.empty() && load_window_geometry(geometry_path, ui.geometry)) ui.maximized = ui.geometry.maximized;
}

void set_game_input(bool enabled) {
    if (!input_system) {
        HMODULE module = GetModuleHandleW(L"inputsystem.dll");
        if (module) {
            using Factory = void* (__cdecl*)(const char*, int*);
            auto factory = reinterpret_cast<Factory>(GetProcAddress(module, "CreateInterface"));
            if (factory) input_system = factory("InputSystemVersion001", nullptr);
        }
    }
    if (input_system) {
        using EnableInput = void (__thiscall*)(void*, bool);
        auto table = *reinterpret_cast<void***>(input_system);
        reinterpret_cast<EnableInput>(table[7])(input_system, enabled);
        input_disabled = !enabled;
    }
}

void set_overlay_visible(bool show) {
    if (show == visible.load()) return;
    if (show) {
        ui.apply_geometry = true;
        clip_saved = GetClipCursor(&previous_clip) != 0;
        if (GetCapture() == game_window) ReleaseCapture();
        ClipCursor(nullptr);
        set_game_input(false);
    } else {
        if (controller().running()) controller().stop();
        if (input_disabled) set_game_input(true);
        if (clip_saved && GetForegroundWindow() == game_window) ClipCursor(&previous_clip);
        else ClipCursor(nullptr);
        clip_saved = false;
        ui.geometry.maximized = ui.maximized;
        const auto path = window_config_path();
        if (!path.empty() && ui.initialized) save_window_geometry(path, ui.geometry);
        std::lock_guard<std::mutex> lock(input_mutex);
        inputs.clear();
    }
    visible.store(show);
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
    ImGui::TextDisabled("仅勾选的条件参与下一次搜索；多个条件同时满足。");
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
        if (load_filter_config(ui.configs[ui.selected_config], ui.config, error)) ui_message = "配置已加载；搜索条件将在下次搜索时生效。";
        else ui_message = "加载失败：" + error;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("还原默认")) { ui.config = FilterConfig{}; ui_message = "已还原默认筛选条件。"; }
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
                    ui_message = "配置已保存。";
                    ImGui::CloseCurrentPopup();
                } else ui_message = "保存失败：" + error;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("取消")) ImGui::CloseCurrentPopup();
        if (!ui_message.empty()) ImGui::TextWrapped("%s", ui_message.c_str());
        ImGui::EndPopup();
    }
}

void start_search(Controller& state, bool continuous) {
    if (!state.start(continuous, ui.config.search)) return;
    const auto directory = config_directory();
    std::string error;
    if (directory.empty() || !save_filter_config(std::filesystem::path(directory) / L"last.cfg", ui.config, error))
        ui_message = "搜索已开始，但上次配置保存失败：" + error;
    else { ui_message.clear(); refresh_config_list(); }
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
        if (!ui.maximized) {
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
        const float button_width = 90 * scale;
        const float max_position = ImGui::GetWindowContentRegionMax().x - button_width;
        if (max_position > ImGui::GetCursorPosX()) {
            ImGui::SameLine(max_position);
            if (ImGui::Button(ui.maximized ? "还原窗口" : "最大化", ImVec2(button_width, 0))) {
                ui.maximized = !ui.maximized;
                ui.apply_geometry = true;
            }
        } else {
            ImGui::SameLine();
            if (ImGui::Button(ui.maximized ? "还原窗口" : "最大化")) { ui.maximized = !ui.maximized; ui.apply_geometry = true; }
        }
        ImGui::TextWrapped("%s  Shift+F10 打开/关闭；关闭窗口自动停止搜索。", state.status().c_str());
        if (!ui_message.empty()) ImGui::TextWrapped("%s", ui_message.c_str());
        const float available_height = ImGui::GetContentRegionAvail().y;
        const float top_height = (std::min)((std::max)(available_height * 0.45f, 210.0f * scale), (std::max)(210.0f * scale, available_height - 150.0f * scale));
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
            ImGui::EndChild();
            ImGui::TableSetColumnIndex(1);
            ImGui::BeginChild("config_panel", ImVec2(0, top_height), true);
            draw_config_panel();
            ImGui::EndChild();
            ImGui::EndTable();
        }
        if (ImGui::CollapsingHeader("调试日志与导出")) {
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
        if (ImGui::BeginTable("results_layout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
            ImGui::TableSetupColumn("大厅列表", ImGuiTableColumnFlags_WidthStretch, 0.55f);
            ImGui::TableSetupColumn("大厅详情", ImGuiTableColumnFlags_WidthStretch, 0.45f);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::BeginChild("lobbies", ImVec2(0, 0), true);
            if (ImGui::BeginTable("lobby_list", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
                ImGui::TableSetupColumn("大厅 ID");
                ImGui::TableSetupColumn("战役");
                ImGui::TableSetupColumn("状态");
                ImGui::TableSetupColumn("难度");
                ImGui::TableSetupColumn("人数/容量");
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
            ImGui::BeginChild("details", ImVec2(0, 0), true);
            auto found = state.catalog().records().find(selected_id);
            ImGui::BeginDisabled(found == state.catalog().records().end());
            if (ImGui::Button("加入游戏")) {
                if (state.running()) state.stop();
                const auto url = lobby_join_url(selected_id);
                const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
                if (result > 32) { ui_message = "已交由 Steam 加入所选大厅。"; open = false; }
                else ui_message = "无法打开 Steam 大厅链接，请检查 Steam 是否运行。";
            }
            ImGui::EndDisabled();
            if (found != state.catalog().records().end()) draw_lobby(found->second);
            else ImGui::TextWrapped("选择左侧大厅查看详情。");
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
}

HRESULT STDMETHODCALLTYPE hook_present(IDirect3DDevice9* device, const RECT* source, const RECT* destination, HWND window, const RGNDATA* dirty) {
    if (initialize(device)) {
        DWORD foreground_process = 0;
        HWND foreground_window = GetForegroundWindow();
        if (foreground_window) GetWindowThreadProcessId(foreground_window, &foreground_process);
        const bool foreground = foreground_process == GetCurrentProcessId();
        const bool shift_down = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool key_down = (GetAsyncKeyState(VK_F10) & 0x8000) != 0;
        const bool message = pending_hotkey.exchange(false);
        if (hotkey_edge.update(foreground, shift_down, key_down, message)) {
            set_overlay_visible(!visible.load());
            diagnostic(message ? "Hotkey triggered via window message" : "Hotkey triggered via key polling");
        }
        const auto current_proc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(game_window, GWLP_WNDPROC));
        if (current_proc != window_proc && !window_hook_changed_logged) {
            diagnostic("Game window procedure changed after initialization; mouse input may not reach the overlay");
            window_hook_changed_logged = true;
        }
        if (visible.load()) {
            if (foreground) ClipCursor(nullptr);
            std::deque<InputMessage> pending;
            { std::lock_guard<std::mutex> lock(input_mutex); pending.swap(inputs); }
            for (const auto& item : pending) ImGui_ImplWin32_WndProcHandler(item.window, item.message, item.wparam, item.lparam);
            ImGui_ImplDX9_NewFrame();
            ImGui_ImplWin32_NewFrame();
            const auto display = ImGui::GetIO().DisplaySize;
            const float scale = (std::clamp)((std::min)(display.x / 1920.0f, display.y / 1080.0f), 0.85f, 1.6f);
            if (std::fabs(scale - current_scale) > 0.01f) {
                current_scale = scale;
                ImGui::GetStyle() = base_style;
                ImGui::GetStyle().ScaleAllSizes(scale);
                ImGui::GetIO().FontGlobalScale = scale;
            }
            ImGui::NewFrame();
            draw_window();
            ImGui::EndFrame();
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
