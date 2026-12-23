#include "steam/steam.h"
#include "core/debug_log.h"
#include "storage/config.h"
#include "storage/json_config.h"
#include <algorithm>
#include <atomic>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace lobbyscreening {
namespace {
// Steam 同时只能处理一个大厅搜索。频道与匹配共用这个请求槽，结果各自保存。
// 请求完成或超时后才释放，避免下一轮覆盖 GetLobbyByIndex 的当前结果。
std::mutex search_owner_mutex;
Controller* search_owner = nullptr;
bool search_slot(Controller* owner, bool acquire = false) {
    std::lock_guard<std::mutex> lock(search_owner_mutex);
    if (search_owner && search_owner != owner) return false;
    if (acquire) search_owner = owner;
    return true;
}
void release_search(Controller* owner) {
    std::lock_guard<std::mutex> lock(search_owner_mutex);
    if (search_owner == owner) search_owner = nullptr;
}

std::atomic<bool> diagnostics_enabled{false};

template<typename Function>
bool resolve(HMODULE module, Function& target, const char* name, std::string& error) {
    target = reinterpret_cast<Function>(GetProcAddress(module, name));
    if (!target) error = std::string("Steam API 缺少接口: ") + name;
    return target != nullptr;
}

std::uint64_t milliseconds() { return GetTickCount64(); }

}

std::wstring plugin_directory() {
    static const auto directory=[]() -> std::wstring {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&plugin_directory), &module)) return {};
    std::vector<wchar_t> buffer(32768);
    const DWORD length = GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!length || length >= buffer.size()) return {};
    return std::filesystem::path(buffer.data()).parent_path().wstring();
    }();
    return directory;
}

std::wstring data_directory() {
    const auto plugins = std::filesystem::path(plugin_directory());
    return plugins.empty() ? std::wstring{} : (plugins / L"LobbyScreening" / L"log").wstring();
}

std::wstring config_directory() {
    const auto plugins = std::filesystem::path(plugin_directory());
    return plugins.empty() ? std::wstring{} : (plugins / L"LobbyScreening" / L"user" / L"screening").wstring();
}

std::wstring local_directory() {
    const auto plugins = std::filesystem::path(plugin_directory());
    return plugins.empty() ? std::wstring{} : (plugins / L"LobbyScreening" / L"local").wstring();
}

bool prepare_storage(std::string& error) {
    static std::mutex mutex;
    static bool prepared=false;
    std::lock_guard<std::mutex> lock(mutex);
    if(prepared) { error.clear(); return true; }
    prepared=ensure_default_config(config_directory(),error);
    return prepared;
}

void diagnostic(const std::string& message) {
    debug_log().append(message);
    if (!diagnostics_enabled.load()) return;
    const auto directory = data_directory();
    if (directory.empty()) return;
    std::string error;
    write_storage_file(std::filesystem::path(directory)/L"diagnostic.log",now_timestamp()+" "+message+'\n',error,SaveMode::Deferred,log_write_policy,true);
}

SteamCallResult::SteamCallResult(Controller* instance) : owner(instance) {}
void SteamCallResult::Run(void* result) { owner->complete(result, false, 0); }
void SteamCallResult::Run(void* result, bool failed, std::uint64_t call) { owner->complete(result, failed, call); }
int SteamCallResult::GetCallbackSizeBytes() { return static_cast<int>(sizeof(std::uint32_t)); }

bool SteamFunctions::load(std::string& error) {
    HMODULE module = GetModuleHandleW(L"steam_api.dll");
    if (!module) { error = "游戏尚未加载 steam_api.dll。"; return false; }
    ugc_interface = reinterpret_cast<Interface>(GetProcAddress(module, "SteamAPI_SteamUGC_v016"));
    item_state = reinterpret_cast<ItemState>(GetProcAddress(module, "SteamAPI_ISteamUGC_GetItemState"));
    return resolve(module, matchmaking_interface, "SteamAPI_SteamMatchmaking_v009", error) &&
           resolve(module, user_interface, "SteamAPI_SteamUser_v021", error) &&
           resolve(module, utils_interface, "SteamAPI_SteamUtils_v010", error) &&
           resolve(module, logged_on, "SteamAPI_ISteamUser_BLoggedOn", error) &&
           resolve(module, app_id, "SteamAPI_ISteamUtils_GetAppID", error) &&
           resolve(module, distance, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter", error) &&
           resolve(module, result_count, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter", error) &&
           resolve(module, string_filter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter", error) &&
           resolve(module, numerical_filter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter", error) &&
           resolve(module, near_filter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListNearValueFilter", error) &&
           resolve(module, slots_filter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable", error) &&
           resolve(module, request, "SteamAPI_ISteamMatchmaking_RequestLobbyList", error) &&
           resolve(module, register_result, "SteamAPI_RegisterCallResult", error) &&
           resolve(module, unregister_result, "SteamAPI_UnregisterCallResult", error) &&
           resolve(module, get_lobby, "SteamAPI_ISteamMatchmaking_GetLobbyByIndex", error) &&
           resolve(module, get_data_count, "SteamAPI_ISteamMatchmaking_GetLobbyDataCount", error) &&
           resolve(module, get_data, "SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex", error) &&
           resolve(module, get_members, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", error) &&
           resolve(module, get_limit, "SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit", error) &&
           resolve(module, get_server, "SteamAPI_ISteamMatchmaking_GetLobbyGameServer", error);
}

Controller::Controller(Clock clock, const Controller* inventory_source, bool retain_results) : callback_(this), retain_results_(retain_results),
    installed_maps_(inventory_source ? inventory_source->installed_maps_ : InstalledMaps{}), clock_(clock ? clock : milliseconds) {}

void Controller::scan_installed_maps() {
    wchar_t executable[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    if (length && length < std::size(executable)) installed_maps_.start(std::filesystem::path(executable).parent_path());
}

bool Controller::ready() {
    if (!steam_.load(status_)) return false;
    void* user = steam_.user_interface();
    void* utils = steam_.utils_interface();
    matchmaking_ = steam_.matchmaking_interface();
    if (!user || !utils || !matchmaking_) { status_ = "Steam 接口尚未初始化，请稍后重试。"; return false; }
    if (steam_.app_id(utils) != 550) { status_ = "Steam 应用 ID 不是 550。"; return false; }
    if (!steam_.logged_on(user)) { status_ = "Steam 尚未登录或连接。"; return false; }
    return true;
}

bool Controller::ensure_log() {
    if (!log_path_.empty()) return true;
    const auto directory = data_directory();
    if (directory.empty()) { status_ = "无法找到日志目录。"; return false; }
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) { status_ = "无法创建日志目录，请检查权限。"; return false; }
    const auto stamp = local_time_filename();
    const auto name = std::wstring(stamp.begin(),stamp.end()) + L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(GetCurrentProcessId()) + L".jsonl";
    log_path_ = (std::filesystem::path(directory) / name).wstring();
    Batch start;
    start.timestamp = now_timestamp();
    start.status = "session_start";
    std::string write_error;
    if (!append_batch(log_path_, start, write_error)) { status_ = "无法创建日志文件。"; log_path_.clear(); return false; }
    return true;
}

bool Controller::set_debug_logging(bool enabled) {
    if (!enabled) {
        std::string error;
        bool saved=log_path_.empty() || flush_storage(error,std::filesystem::path(log_path_));
        std::string diagnostic_error;
        if(!flush_storage(diagnostic_error,std::filesystem::path(data_directory())/L"diagnostic.log")) {
            saved=false; error=diagnostic_error;
        }
        debug_logging_ = false;
        diagnostics_enabled.store(false);
        log_path_.clear();
        if(!saved) status_="调试日志保存失败："+error;
        return saved;
    }
    if (debug_logging_) return true;
    if (!ensure_log()) return false;
    debug_logging_ = true;
    diagnostics_enabled.store(true);
    diagnostic("Debug logging enabled");
    return true;
}

bool Controller::write_log(const Batch& batch) {
    if (!debug_logging_) return true;
    std::string error;
    if (append_batch(log_path_, batch, error, SaveMode::Deferred)) return true;
    diagnostic("Log write failed: " + error);
    set_debug_logging(false);
    status_ = "日志写入失败，已关闭调试日志：" + error;
    return false;
}

bool Controller::start(bool continuous, const SearchOptions& options, const std::vector<std::string>& selected_campaigns) {
    if (running_) { status_ = "搜索正在进行，请先停止。"; return false; }
    tick();
    if (waiting()) { status_ = "上次请求仍在等待，请稍候。"; return false; }
    if (!search_slot(this)) { status_ = "另一页面的 Steam 大厅请求尚未结束。"; return false; }
    if (!valid_search_options(options, status_) || !ready()) return false;
    if (selected_campaigns.size() > 256 || std::any_of(selected_campaigns.begin(), selected_campaigns.end(), [](const std::string& campaign) {
        return campaign.empty() || campaign.size() > 255 || campaign.find('\0') != std::string::npos;
    })) { status_ = "匹配地图条件无效。"; return false; }
    Batch start;
    start.timestamp = now_timestamp();
    start.status = "search_start";
    start.query.mode = options.mode;
    start.query.state = options.state;
    start.query.difficulty = options.difficulty;
    start.query.options = options;
    if (!write_log(start)) return false;
    scan_installed_maps();
    options_ = options;
    selected_campaigns_ = selected_campaigns;
    planner_.reset(options_, selected_campaigns_);
    if (!retain_results_) catalog_.clear();
    batches_ = 0;
    saturated_ = 0;
    current_query_text_.clear();
    maps_refreshed_ = false;
    continuous_ = continuous;
    round_delay_seconds_ = 0;
    running_ = true;
    has_retry_ = false;
    failures_ = 0;
    next_ms_ = 0;
    status_ = "已开始；请勿同时使用游戏原生大厅搜索。";
    diagnostic("Search started");
    return true;
}

void Controller::stop() {
    running_ = false;
    has_retry_ = false;
    status_ = waiting() ? "已停止新请求，正在等待当前请求。" : "搜索已停止。";
    diagnostic("Search stopped");
}

void Controller::cancel() {
    stop();
    std::lock_guard<std::mutex> lock(mutex_);
    completed_.clear();
    discard_in_flight_=in_flight_call_!=0;
    maps_refreshed_=true;
}

void Controller::clear_results() {
    std::lock_guard<std::mutex> lock(mutex_);
    catalog_.clear();
    completed_.clear();
    discard_in_flight_ = in_flight_call_ != 0;
}

void Controller::reset_for_config() {
    stop();
    clear_results();
    planner_ = Planner{};
    options_ = SearchOptions{};
    continuous_ = false;
    batches_ = 0;
    saturated_ = 0;
    failures_ = 0;
    next_ms_ = 0;
    current_query_text_.clear();
}

bool Controller::waiting() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return in_flight_call_ != 0;
}

bool Controller::issue(const Query& query) {
    if (waiting() || !search_slot(this, true)) return false;
    const auto& options = query.options;
    steam_.distance(matchmaking_, options.distance);
    steam_.result_count(matchmaking_, options.result_limit);
    if (options.available_slots > 0) steam_.slots_filter(matchmaking_, options.available_slots);
    for (const auto& filter : options.string_filters) if (filter.enabled) steam_.string_filter(matchmaking_, filter.key.c_str(), filter.value.c_str(), filter.comparison);
    for (const auto& filter : options.numerical_filters) if (filter.enabled) steam_.numerical_filter(matchmaking_, filter.key.c_str(), filter.value, filter.comparison);
    if (options.use_near) steam_.near_filter(matchmaking_, options.near_key.c_str(), options.near_value);
    if (!query.mode.empty()) steam_.string_filter(matchmaking_, "Game:mode", query.mode.c_str(), 0);
    if (!query.state.empty()) steam_.string_filter(matchmaking_, "Game:state", query.state.c_str(), 0);
    if (!query.difficulty.empty()) steam_.string_filter(matchmaking_, "Game:difficulty", query.difficulty.c_str(), 0);
    if (!query.campaign.empty()) steam_.string_filter(matchmaking_, query.campaign_key.c_str(), query.campaign.c_str(), 0);
    const std::uint64_t call = steam_.request(matchmaking_);
    if (!call) { release_search(this); return false; }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        in_flight_query_ = query;
        in_flight_call_ = call;
        discard_in_flight_ = false;
        started_ms_ = clock_();
    }
    current_query_text_ = query.label();
    steam_.register_result(&callback_, call);
    return true;
}

bool Controller::lobby_server(std::uint64_t lobby, std::uint32_t& ip, std::uint16_t& port) const {
    ip = 0;
    port = 0;
    std::uint64_t server = 0;
    if (!lobby || !matchmaking_ || !steam_.get_server || !steam_.get_server(matchmaking_, lobby, &ip, &port, &server)) {
        ip = 0;
        port = 0;
        return false;
    }
    return ip && port;
}

bool Controller::update_lobby(Lobby lobby) {
    lobby.install_state=determine_install_state(lobby);
    return catalog_.refresh(std::move(lobby),now_timestamp());
}
Lobby Controller::read_lobby(int index) {
    Lobby lobby;
    lobby.id = steam_.get_lobby(matchmaking_, index);
    if (!lobby.id) return lobby;
    lobby.members = steam_.get_members(matchmaking_, lobby.id);
    lobby.limit = steam_.get_limit(matchmaking_, lobby.id);
    lobby.server_available = steam_.get_server(matchmaking_, lobby.id, &lobby.server_ip, &lobby.server_port, &lobby.server_id);
    if (!lobby.server_available) { lobby.server_ip = 0; lobby.server_port = 0; lobby.server_id = 0; }
    if (lobby.server_ip && lobby.server_port) lobby.server_address_source = ServerAddressSource::Steam;
    int count = steam_.get_data_count(matchmaking_, lobby.id);
    if (count < 0) { ++lobby.metadata_errors; return lobby; }
    if (count > 4096) { ++lobby.metadata_errors; count = 4096; }
    for (int data_index = 0; data_index < count; ++data_index) {
        char key[256]{};
        char value[8192]{};
        if (steam_.get_data(matchmaking_, lobby.id, data_index, key, sizeof(key), value, sizeof(value))) {
            key[sizeof(key) - 1] = '\0';
            value[sizeof(value) - 1] = '\0';
            lobby.metadata.emplace_back(key, value);
        } else ++lobby.metadata_errors;
    }
    if ((!lobby.server_ip || !lobby.server_port) && parse_ipv4_endpoint(lobby.value("Server:adronline"), lobby.server_ip, lobby.server_port)) {
        lobby.server_available = true;
        lobby.server_address_source = ServerAddressSource::LobbyMetadata;
    }
    return lobby;
}

InstallState Controller::determine_install_state(const Lobby& lobby) const {
    if (campaign_type(lobby) != CampaignType::Addon) return InstallState::Unknown;
    const auto mission = lobby.value("Game:MissionInfo:MissionFile");
    const bool local_found = !mission.empty() && installed_maps_.contains(mission);
    const auto workshop = lobby.value("Game:MissionInfo:workshopid");
    std::uint64_t id = 0;
    const auto parsed = std::from_chars(workshop.data(), workshop.data() + workshop.size(), id);
    void* ugc = nullptr;
    if (id && parsed.ec == std::errc{} && parsed.ptr == workshop.data() + workshop.size() && steam_.ugc_interface && steam_.item_state) ugc = steam_.ugc_interface();
    const auto state = ugc ? steam_.item_state(ugc, id) : 0;
    return install_state_from_evidence(local_found, installed_maps_.complete(), !mission.empty(), ugc != nullptr, state);
}

void Controller::complete(void* result, bool failed, std::uint64_t call) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!in_flight_call_ || (call && call != in_flight_call_)) return;
    Batch batch;
    batch.query = in_flight_query_;
    batch.timestamp = now_timestamp();
    if (discard_in_flight_) {
        batch.status = "discarded";
        discard_in_flight_ = false;
    } else if (failed || !result) {
        batch.status = "failed";
        batch.error = "Steam callback failed or search was superseded";
    } else {
        batch.status = "success";
        batch.returned = *static_cast<std::uint32_t*>(result);
        const unsigned int readable = (std::min)(batch.returned, 1000u);
        if (readable != batch.returned) batch.error = "Result count exceeded safety limit";
        for (unsigned int index = 0; index < readable; ++index) {
            Lobby lobby = read_lobby(static_cast<int>(index));
            if (lobby.id) batch.lobbies.push_back(std::move(lobby));
            else batch.error = "At least one lobby ID was unavailable";
        }
    }
    in_flight_call_ = 0;
    release_search(this);
    completed_.push_back(std::move(batch));
}

void Controller::handle_batch(Batch batch) {
    if (batch.status == "discarded") {
        if (!running_) status_ = "搜索已停止。";
        return;
    }
    diagnostic("大厅搜索 "+batch.status+"：返回 "+std::to_string(batch.returned)+" 条"+(batch.error.empty()?"":"；"+batch.error));
    for (auto& lobby : batch.lobbies) lobby.install_state = determine_install_state(lobby);
    const bool saved = write_log(batch);
    ++batches_;
    if (batch.status == "success") {
        if (batch.returned >= static_cast<unsigned int>(batch.query.options.result_limit)) ++saturated_;
        catalog_.merge(batch);
        planner_.observe(batch);
        failures_ = 0;
        has_retry_ = false;
        if (running_ && saved) status_ = batch.returned >= static_cast<unsigned int>(batch.query.options.result_limit) ? "本批达到上限，可能有遗漏。" : "搜索中。";
        next_ms_ = clock_() + 1500;
    } else {
        if (running_) {
            retry_query_ = batch.query;
            has_retry_ = true;
            failures_ = (std::min)(failures_ + 1, 4u);
            next_ms_ = clock_() + (std::min)(5000u << (failures_ - 1), 40000u);
            if (saved) status_ = "搜索失败或被原生大厅打断，稍后重试。";
        }
        diagnostic(batch.error);
    }
    if (!running_ && saved && !waiting()) status_ = "搜索已停止。";
}

void Controller::tick() {
    if (!maps_refreshed_ && installed_maps_.finished()) {
        catalog_.update_install_states([this](const Lobby& lobby) { return determine_install_state(lobby); });
        if (debug_logging_ && !catalog_.records().empty()) {
            Batch refresh;
            refresh.query.options = options_;
            refresh.timestamp = now_timestamp();
            refresh.status = "install_state_refresh";
            for (const auto& entry : catalog_.records()) refresh.lobbies.push_back(entry.second.lobby);
            refresh.returned = static_cast<unsigned int>(refresh.lobbies.size());
            write_log(refresh);
        }
        maps_refreshed_ = true;
    }
    std::deque<Batch> ready_batches;
    std::uint64_t expired_call = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (in_flight_call_ && timed_out(started_ms_, clock_(), 25000)) expired_call = in_flight_call_;
    }
    if (expired_call) {
        steam_.unregister_result(&callback_, expired_call);
        std::lock_guard<std::mutex> lock(mutex_);
        if (in_flight_call_ == expired_call) {
            Batch batch;
            batch.query = in_flight_query_;
            batch.timestamp = now_timestamp();
            batch.status = discard_in_flight_ ? "discarded" : "timeout";
            if (!discard_in_flight_) batch.error = "No Steam callback within 25 seconds";
            discard_in_flight_ = false;
            in_flight_call_ = 0;
            release_search(this);
            completed_.push_back(std::move(batch));
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ready_batches.swap(completed_);
    }
    for (auto& batch : ready_batches) handle_batch(std::move(batch));
    if (!running_ || waiting() || !search_slot(this)) return;
    Query next;
    if (!has_retry_ && !planner_.remaining()) {
        if (!continuous_) { running_ = false; status_ = "本轮搜索完成。"; return; }
        planner_.reset(options_, selected_campaigns_);
        round_delay_seconds_=increasing_round_delay_?(std::min)(120u,round_delay_seconds_+5u):5u;
        next_ms_ = clock_() + round_delay_seconds_*1000ULL;
        status_ = "本轮结束，稍后开始下一轮。";
        return;
    }
    if (clock_() < next_ms_) return;
    if (has_retry_) next = retry_query_;
    else if (!planner_.next(next)) return;
    if (!issue(next)) {
        Batch failure;
        failure.query = next;
        failure.timestamp = now_timestamp();
        failure.status = "failed";
        failure.error = "Steam refused to start lobby search";
        handle_batch(std::move(failure));
    }
}

Controller& controller() {
    static Controller instance(nullptr, nullptr, true);
    instance.use_increasing_round_delay(true);
    return instance;
}
Controller& matching_controller() {
    static Controller instance(nullptr, &controller());
    return instance;
}

}
