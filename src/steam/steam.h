#pragma once
#include "core/core.h"
#include "maps/installed_maps.h"
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <windows.h>

namespace lobbyscreening {

class Controller;

// Steam 回调对象的 ABI；flags、callback_id 和虚函数布局不可重排。
class SteamCallResult {
public:
    explicit SteamCallResult(Controller* owner);
    virtual void Run(void* result);
    virtual void Run(void* result, bool failed, std::uint64_t call);
    virtual int GetCallbackSizeBytes();
    unsigned char flags = 0;
    int callback_id = 510;
    Controller* owner;
};

struct SteamFunctions {
    using Interface = void* (__cdecl*)();
    using UserLoggedOn = bool (__cdecl*)(void*);
    using GetAppId = std::uint32_t (__cdecl*)(void*);
    using Distance = void (__cdecl*)(void*, int);
    using ResultCount = void (__cdecl*)(void*, int);
    using StringFilterFn = void (__cdecl*)(void*, const char*, const char*, int);
    using NumericalFilterFn = void (__cdecl*)(void*, const char*, int, int);
    using NearFilter = void (__cdecl*)(void*, const char*, int);
    using SlotsFilter = void (__cdecl*)(void*, int);
    using ItemState = std::uint32_t (__cdecl*)(void*, std::uint64_t);
    using Request = std::uint64_t (__cdecl*)(void*);
    using Register = void (__cdecl*)(SteamCallResult*, std::uint64_t);
    using GetLobby = std::uint64_t (__cdecl*)(void*, int);
    using GetInt = int (__cdecl*)(void*, std::uint64_t);
    using GetData = bool (__cdecl*)(void*, std::uint64_t, int, char*, int, char*, int);
    using GetServer = bool (__cdecl*)(void*, std::uint64_t, std::uint32_t*, std::uint16_t*, std::uint64_t*);

    Interface matchmaking_interface = nullptr;
    Interface user_interface = nullptr;
    Interface utils_interface = nullptr;
    UserLoggedOn logged_on = nullptr;
    GetAppId app_id = nullptr;
    Distance distance = nullptr;
    ResultCount result_count = nullptr;
    StringFilterFn string_filter = nullptr;
    NumericalFilterFn numerical_filter = nullptr;
    NearFilter near_filter = nullptr;
    SlotsFilter slots_filter = nullptr;
    Interface ugc_interface = nullptr;
    ItemState item_state = nullptr;
    Request request = nullptr;
    Register register_result = nullptr;
    Register unregister_result = nullptr;
    GetLobby get_lobby = nullptr;
    GetInt get_data_count = nullptr;
    GetData get_data = nullptr;
    GetInt get_members = nullptr;
    GetInt get_limit = nullptr;
    GetServer get_server = nullptr;
    bool load(std::string& error);
};

// start/stop/tick 和结果读取由渲染线程串行驱动。
// complete 在 Steam 回调中读取当前批次，再通过队列交给 tick 合并。
class Controller {
public:
    using Clock = std::uint64_t (*)();
    explicit Controller(Clock clock = nullptr, const Controller* inventory_source = nullptr, bool retain_results = false);
    bool start(bool continuous, const SearchOptions& options = {}, const std::vector<std::string>& selected_campaigns = {});
    void stop();
    // Close-window cancellation preserves rows but discards in-flight results.
    void cancel();
    void clear_results();
    void reset_for_config();
    bool set_debug_logging(bool enabled);
    bool debug_logging() const { return debug_logging_; }
    void tick();
    void complete(void* result, bool failed, std::uint64_t call);
    bool running() const { return running_; }
    bool continuous() const { return continuous_; }
    bool waiting() const;
    std::size_t batches() const { return batches_; }
    std::size_t remaining() const { return planner_.remaining(); }
    std::size_t saturated() const { return saturated_; }
    bool truncated() const { return planner_.truncated(); }
    const std::string& status() const { return status_; }
    const std::wstring& log_path() const { return log_path_; }
    const Catalog& catalog() const { return catalog_; }
    const SearchOptions& options() const { return options_; }
    const std::string& current_query() const { return current_query_text_; }
    bool maps_finished() const { return installed_maps_.finished(); }
    bool maps_complete() const { return installed_maps_.complete(); }
    InstalledMaps map_inventory() const { return installed_maps_; }
    std::set<std::string> installed_addons() const { return installed_maps_.addon_missions(); }
    std::vector<CampaignInfo> installed_campaigns() const { return installed_maps_.addon_campaigns(); }
    std::vector<CampaignInfo> official_campaigns() const { return installed_maps_.official_campaigns(); }
    void scan_installed_maps();
    bool lobby_server(std::uint64_t lobby, std::uint32_t& ip, std::uint16_t& port) const;
    bool update_lobby(Lobby lobby);
    void use_increasing_round_delay(bool enabled) { increasing_round_delay_=enabled; }
    unsigned int round_delay_seconds() const { return round_delay_seconds_; }
private:
    bool ready();
    bool issue(const Query& query);
    void handle_batch(Batch batch);
    Lobby read_lobby(int index);
    InstallState determine_install_state(const Lobby& lobby) const;
    bool ensure_log();
    bool write_log(const Batch& batch);

    SteamFunctions steam_;
    void* matchmaking_ = nullptr;
    SteamCallResult callback_;
    mutable std::mutex mutex_;
    std::deque<Batch> completed_;
    Query in_flight_query_;
    std::uint64_t in_flight_call_ = 0;
    bool discard_in_flight_ = false;
    std::uint64_t started_ms_ = 0;
    Planner planner_;
    SearchOptions options_;
    std::vector<std::string> selected_campaigns_;
    Catalog catalog_;
    // The channel keeps its in-memory history across explicit searches;
    // matching controllers still start with a fresh candidate catalog.
    bool retain_results_ = false;
    InstalledMaps installed_maps_;
    bool maps_refreshed_ = false;
    Query retry_query_;
    bool has_retry_ = false;
    bool running_ = false;
    bool continuous_ = false;
    bool increasing_round_delay_ = false;
    unsigned int round_delay_seconds_ = 0;
    bool debug_logging_ = false;
    std::uint64_t next_ms_ = 0;
    unsigned int failures_ = 0;
    std::size_t batches_ = 0;
    std::size_t saturated_ = 0;
    std::string status_ = "尚未开始搜索。";
    std::string current_query_text_;
    std::wstring log_path_;
    Clock clock_;
};

Controller& controller();
Controller& matching_controller();
void diagnostic(const std::string& message);
std::wstring plugin_directory();
std::wstring data_directory();
std::wstring config_directory();
std::wstring local_directory();
bool prepare_storage(std::string& error);

}
