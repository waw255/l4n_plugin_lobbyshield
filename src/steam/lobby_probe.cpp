#include "steam/lobby_probe.h"
#include "steam/probe_route.h"
#include <algorithm>
#include <charconv>
#include <cstddef>

namespace lobbyscreening {
namespace {
struct LobbyEnter { std::uint64_t lobby; std::uint32_t permissions; bool locked; std::uint32_t response; };
struct LobbyDataUpdate { std::uint64_t lobby, member; std::uint8_t success; };
struct LobbyChatUpdate { std::uint64_t lobby, user, actor; std::uint32_t change; };
struct LobbyGameCreated { std::uint64_t lobby, server; std::uint32_t ip; std::uint16_t port; };
struct LobbyChatMessage { std::uint64_t lobby, user; std::uint8_t type; std::uint32_t index; };
std::uint64_t monotonic_clock() { return GetTickCount64(); }
std::string steam_failure(int reason) {
    switch (reason) {
    case -1: return "Steam 未报告调用失败";
    case 0: return "Steam 客户端连接已断开";
    case 1: return "Steam 网络通信失败";
    case 2: return "调用句柄无效或结果已被读取";
    case 3: return "回调类型或数据大小不匹配";
    default: return "未能读取失败原因";
    }
}
static_assert(sizeof(LobbyEnter) == 24 && offsetof(LobbyEnter, response) == 16, "LobbyEnter_t ABI");
static_assert(sizeof(LobbyChatMessage) == 24 && offsetof(LobbyChatMessage, index) == 20, "LobbyChatMsg_t ABI");
// MSVC x86 aligns the data block after a vptr to the largest member alignment.
// A uint64 member in this standalone callback shifts flags/id to 8/12; Steam
// requires 4/8. Keep generation in the controller, outside the callback ABI.
static_assert(offsetof(ProbeCallback, flags) == 4 && offsetof(ProbeCallback, callback_id) == 8,
              "CCallbackBase ABI: flags/id must remain at 4/8 on x86");
static_assert(sizeof(LobbyGameCreated) == 24 && offsetof(LobbyGameCreated, ip) == 16 &&
              offsetof(LobbyGameCreated, port) == 20, "LobbyGameCreated_t ABI");
template<typename T> bool resolve(HMODULE module, T& function, const char* name, std::string& error) {
    function = reinterpret_cast<T>(GetProcAddress(module, name));
    if (!function) error = std::string("Steam 接口不可用：") + name;
    return function != nullptr;
}
}

std::string probe_join_block(const ProbeEnvironment& environment) {
    if (environment.task_running) return "请先停止建房、匹配或入厅检查任务。";
    if (environment.native_lobby) return "请先退出原生大厅，再测试 Steam 入厅。";
    if (environment.connected) return "请先退出当前游戏连接，再测试 Steam 入厅。";
    if (!environment.known) return "正在确认原生大厅和连接状态。";
    return {};
}

ProbeCallback::ProbeCallback(ProbeController* owner, int callback, int size)
    : callback_id(callback), owner_(owner), size_(size) {}
void ProbeCallback::Run(void* data) { Run(data, false, 0); }
void ProbeCallback::Run(void* data, bool failed, std::uint64_t call) {
    owner_->receive(callback_id, data, failed, call, callback_id == 504 ? owner_->pending_generation_.load() : owner_->generation_.load());
}
int ProbeCallback::GetCallbackSizeBytes() { return size_; }

ProbeController::ProbeController(Clock clock)
    : clock_(clock ? clock : &monotonic_clock), entered_(this, 504, sizeof(LobbyEnter)),
      data_(this, 505, sizeof(LobbyDataUpdate)), members_(this, 506, sizeof(LobbyChatUpdate)),
      game_created_(this, 509, sizeof(LobbyGameCreated)), chat_(this, 507, sizeof(LobbyChatMessage)) {}
ProbeController::~ProbeController() {
    if (GetModuleHandleW(L"steam_api.dll")) {
        if (pending_call_ && unregister_result_) unregister_result_(&entered_, pending_call_);
        if (joined_lobby_ && leave_) leave_(matchmaking_, joined_lobby_);
        if (listening_ && unregister_) {
            unregister_(&data_); unregister_(&members_); unregister_(&game_created_); unregister_(&chat_);
        }
    }
    if (target_lobby_ && pending_call_) probe_route::release(target_lobby_);
    if (joined_lobby_) probe_route::release(joined_lobby_);
}

bool ProbeController::listen(std::string& error) {
    if (!steam_.load(error)) return false;
    const auto module = GetModuleHandleW(L"steam_api.dll");
    failure_reason_ = reinterpret_cast<FailureReason>(GetProcAddress(module,"SteamAPI_ISteamUtils_GetAPICallFailureReason"));
    SteamFunctions::Interface friends_interface = nullptr;
    if (!resolve(module, join_, "SteamAPI_ISteamMatchmaking_JoinLobby", error) ||
        !resolve(module, leave_, "SteamAPI_ISteamMatchmaking_LeaveLobby", error) ||
        !resolve(module, request_data_, "SteamAPI_ISteamMatchmaking_RequestLobbyData", error) ||
        !resolve(module, owner_, "SteamAPI_ISteamMatchmaking_GetLobbyOwner", error) ||
        !resolve(module, member_, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex", error) ||
        !resolve(module, local_id_, "SteamAPI_ISteamUser_GetSteamID", error) ||
        !resolve(module, friends_interface, "SteamAPI_SteamFriends_v017", error) ||
        !resolve(module, persona_, "SteamAPI_ISteamFriends_GetFriendPersonaName", error) ||
        !resolve(module, send_chat_, "SteamAPI_ISteamMatchmaking_SendLobbyChatMsg", error) ||
        !resolve(module, read_chat_, "SteamAPI_ISteamMatchmaking_GetLobbyChatEntry", error) ||
        !resolve(module, register_, "SteamAPI_RegisterCallback", error) ||
        !resolve(module, unregister_, "SteamAPI_UnregisterCallback", error) ||
        !resolve(module, register_result_, "SteamAPI_RegisterCallResult", error) ||
        !resolve(module, unregister_result_, "SteamAPI_UnregisterCallResult", error)) return false;
    matchmaking_ = steam_.matchmaking_interface();
    friends_ = friends_interface();
    if (!friends_ || !matchmaking_ || !steam_.logged_on(steam_.user_interface()) ||
        steam_.app_id(steam_.utils_interface()) != 550) {
        error = "Steam 会话未就绪或应用 ID 不是 550。"; return false;
    }
    if (!listening_) {
        register_(&data_, 505); register_(&members_, 506); register_(&game_created_, 509); register_(&chat_, 507);
        listening_ = true;
    }
    error.clear(); return true;
}
bool ProbeController::ready(std::uint64_t lobby, std::string& error) {
    if (!lobby) { error = "请输入完整数字大厅 ID。"; return false; }
    return listen(error);
}

ProbeLobbyData& ProbeController::record(std::uint64_t lobby) {
    // Inspections are temporary and bounded independently of the search catalog.
    if (!records_.count(lobby) && records_.size() >= 128) {
        for (auto it = records_.begin(); it != records_.end(); ++it)
            if (it->first != joined_lobby_ && it->first != target_lobby_ && it->first != query_lobby_) {
                records_.erase(it); break;
            }
    }
    auto& value = records_[lobby]; value.lobby.id = lobby; return value;
}
const ProbeLobbyData* ProbeController::data(std::uint64_t lobby) const {
    const auto found = records_.find(lobby);
    if (found != records_.end()) return &found->second;
    const auto result = fetch_results_.find(lobby);
    return result == fetch_results_.end() ? nullptr : &result->second.snapshot;
}
void ProbeController::add_log(std::string message, int callback, std::uint64_t lobby,
                            std::uint64_t call, const std::string& timestamp, std::uint64_t generation) {
    diagnostic((lobby?"大厅 "+std::to_string(lobby)+" ":"")+message);
    log_.push_back({timestamp.empty() ? now_timestamp() : timestamp, std::move(message), callback,
                    lobby, call, generation ? generation : generation_.load()});
    ++log_revision_;
    if (log_.size() > 512) log_.pop_front();
}
std::string ProbeController::copy_log() const {
    std::string result;
    for (const auto& entry : log_) {
        result += dynamic_time(entry.timestamp) + " | " + entry.message;
        if (entry.callback) result += " | callback=" + std::to_string(entry.callback);
        if (entry.lobby) result += " | lobby=" + std::to_string(entry.lobby);
        if (entry.call) result += " | call=" + std::to_string(entry.call);
        result += " | generation=" + std::to_string(entry.generation) + '\n';
    }
    return result;
}

bool ProbeController::join(std::uint64_t lobby, const ProbeEnvironment& environment, std::string& error) {
    error = probe_join_block(environment);
    if (!error.empty()) return false;
    if (busy()) { error = "请先离开临时取数大厅，或等待取消入厅完成。"; return false; }
    return begin_join(lobby, error);
}
bool ProbeController::begin_join(std::uint64_t lobby, std::string& error) {
    if (!ready(lobby, error)) return false;
    pending_generation_ = ++generation_;
    target_lobby_ = lobby; cancelled_ = false; enter_received_ = false; enter_response_ = 0;
    server_sequence_.store(0);
    auto& value = record(lobby); value.server_event = {}; value.server_events = 0; value.session = {};
    handshake_started_ = handshake_next_ = 0;
    fetch_handshake_error_.clear();
    probe_route::acquire(lobby);
    receiving_lobby_.store(lobby);
    pending_call_ = join_(matchmaking_, lobby);
    if (!pending_call_) {
        probe_route::release(lobby); receiving_lobby_.store(0);
        phase_ = ProbePhase::Failed; status_ = error = "Steam 未接受入厅请求。";
        add_log(status_, 0, lobby); return false;
    }
    phase_ = ProbePhase::Joining; status_ = "等待 Steam 入厅结果。";
    add_log("JoinLobby：已发出请求", 0, lobby, pending_call_);
    register_result_(&entered_, pending_call_);
    return true;
}
void ProbeController::leave() {
    if (fetch_.active) { stop_fetch(); return; }
    leave_current();
}
void ProbeController::leave_current() {
    ++generation_;
    receiving_lobby_.store(0);
    if (joined_lobby_) record(joined_lobby_).session.pending = false;
    if (pending_call_) {
        // JoinLobby has no cancellation API. Keep its call result registered
        // and the lobby reserved so a late success can only leave that lobby.
        cancelled_ = true; phase_ = ProbePhase::Cancelling;
        status_ = "已取消入厅，等待 Steam 返回后清理。";
        add_log(status_, 0, target_lobby_, pending_call_);
        return;
    }
    if (joined_lobby_) {
        leave_(matchmaking_, joined_lobby_);
        add_log("LeaveLobby：已离开，保留最后数据", 0, joined_lobby_);
        probe_route::release(joined_lobby_); joined_lobby_ = 0;
    }
    phase_ = ProbePhase::Left; status_ = "已离开临时取数大厅；数据已保留。";
}

bool ProbeController::request_data(std::uint64_t lobby, std::string& error) {
    if (fetch_.active) { error = "批量获取时不读取大厅元数据。"; return false; }
    if (query_lobby_) { error = "等待上一条大厅数据请求返回。"; return false; }
    if (!ready(lobby, error)) return false;
    query_lobby_ = lobby; query_started_ = clock_(); receiving_query_.store(lobby);
    auto& value = record(lobby); value.query_pending = true; value.query_replied = false; value.metadata_received = false; value.query_status = "等待大厅数据。";
    add_log("RequestLobbyData：请求大厅数据", 0, lobby);
    if (!request_data_(matchmaking_, lobby)) {
        query_lobby_ = 0; receiving_query_.store(0); value.query_pending = false;
        value.query_status = error = "Steam 未接受大厅数据请求。";
        add_log(error, 0, lobby); return false;
    }
    return true;
}
void ProbeController::cancel_data_request() {
    if(query_lobby_) record(query_lobby_).query_pending=false;
    query_lobby_=0; receiving_query_.store(0);
}
void ProbeController::read_metadata(std::uint64_t lobby) {
    auto& value = record(lobby);
    auto& output = value.lobby;
    output.metadata.clear(); output.metadata_errors = 0;
    const int count = (std::clamp)(steam_.get_data_count(matchmaking_, lobby), 0, 1024);
    for (int index = 0; index < count; ++index) {
        char key[256]{}, text[8192]{};
        if (steam_.get_data(matchmaking_, lobby, index, key, sizeof(key), text, sizeof(text)))
            output.metadata.emplace_back(key, text);
        else ++output.metadata_errors;
    }
    output.members = steam_.get_members(matchmaking_, lobby);
    output.limit = steam_.get_limit(matchmaking_, lobby);
    value.owner = owner_(matchmaking_, lobby);
    value.timestamp = now_timestamp(); value.metadata_received = true;
}
void ProbeController::read_members(std::uint64_t lobby) {
    auto& value = record(lobby); value.members.clear();
    const int count = (std::clamp)(steam_.get_members(matchmaking_, lobby), 0, 250);
    for (int index = 0; index < count; ++index) {
        const auto id = member_(matchmaking_, lobby, index);
        if (!id) continue;
        const char* name = persona_(friends_, id);
        value.members.push_back({id, name ? name : ""});
    }
    value.lobby.members = count; value.owner = owner_(matchmaking_, lobby);
}
bool ProbeController::refresh_members(std::uint64_t lobby, std::string& error) {
    if (fetch_.active) { error = "请等待批量获取结束。"; return false; }
    if (!ready(lobby, error)) return false;
    read_members(lobby); next_members_ = clock_() + 1000;
    add_log("GetNumLobbyMembers / GetLobbyMemberByIndex：读取成员", 0, lobby);
    return true;
}
bool ProbeController::read_server(std::uint64_t lobby, std::string& error) {
    if (fetch_.active) { error = "请等待批量获取结束。"; return false; }
    if (!ready(lobby, error)) return false;
    ProbeServerData value; value.timestamp = now_timestamp();
    value.available = steam_.get_server(matchmaking_, lobby, &value.ip, &value.port, &value.server);
    record(lobby).server_read = value;
    add_log(value.available ? "GetLobbyGameServer：有服务器数据" :
        "GetLobbyGameServer：未设置标准服务器字段；L4D2 地址另由入厅握手返回。", 0, lobby);
    return true;
}

bool ProbeController::request_handshake(std::string& error) {
    error.clear();
    if (fetch_.active) { error = "批量获取正在运行。"; return false; }
    if (!joined_lobby_) { error = "请先测试入厅。"; return false; }
    return send_handshake(joined_lobby_, error);
}
bool ProbeController::send_handshake(std::uint64_t lobby, std::string& error) {
    const auto now = clock_();
    if (now < handshake_next_) { error = "请稍后再请求握手。"; return false; }
    handshake_next_ = now + 1000;
    auto& session = record(lobby).session;
    L4d2JoinProfile profile;
    if (!profile_reader_ || !profile_reader_(profile, error)) {
        if (error.empty()) error = "尚未提供经校验的本机 L4D2 握手身份。";
        session.pending = false; session.status = error; add_log(error, 0, lobby); return false;
    }
    const auto user = local_id_(steam_.user_interface());
    const auto owner = owner_(matchmaking_, lobby);
    record(lobby).owner = owner;
    if (!owner || owner == user) {
        error = owner ? "当前是临时取数大厅所有者，没有远端房主可返回入厅握手。" : "尚未取得大厅所有者。";
        session.pending = false; session.status = error; return false;
    }
    std::vector<std::uint8_t> packet;
    const char* name = persona_(friends_, user);
    if (!make_l4d2_join_request(profile, user, name ? name : "", packet, error)) {
        session.status = error; return false;
    }
    if (!send_chat_(matchmaking_, lobby, packet.data(), static_cast<int>(packet.size()))) {
        session.pending = false; session.status = error = "Steam 未接受 L4D2 入厅握手消息。";
        add_log(error, 0, lobby); return false;
    }
    // A re-request does not invent a fresh room or connect to a game server.
    session.pending = true; session.accepted = session.accepted && session.owner == owner;
    session.version = profile.version; session.owner = owner;
    session.status = "等待房主返回 L4D2 入厅数据。";
    if(!fetch_.active)handshake_started_ = now;
    status_ = "已进入 Steam 大厅，正在请求 L4D2 入厅数据。";
    add_log("SysSession::RequestJoinData：已发送；版本 " + std::to_string(profile.version), 0, lobby);
    return true;
}

void ProbeController::read_session_message(const Event& event) {
    if (!joined_lobby_) return;
    auto& session = record(event.lobby).session;
    if (!session.version) return;
    // Only the current owner may supply a reply/update for this membership.
    const auto owner = owner_(matchmaking_, event.lobby);
    if (event.packet.empty() || event.chat_type != 1 || event.sender != event.member ||
        !owner || event.sender != owner || (session.owner && owner != session.owner)) return;
    session.owner = owner;
    L4d2SessionMessage message; std::string error;
    if (!parse_l4d2_message(event.packet.data(), event.packet.size(), session.version, message, error)) return;
    const bool reply = message.name == "SysSession::ReplyJoinData";
    if (reply && message.recipient != local_id_(steam_.user_interface())) return;
    if (!reply && !session.accepted) return;
    if (reply) {
        ++session.replies; session.pending = false;
        if (!message.error.empty()) {
            session.accepted = false; session.status = "房主拒绝 L4D2 入厅：" + message.error;
            add_log(session.status, 507, event.lobby, 0, event.timestamp);
            if (fetch_.active) finish_fetch_item(ProbeFetchPhase::Rejected, session.status, event.received_ms);
            return;
        }
        const bool settings = std::any_of(message.objects.begin(), message.objects.end(), [](const auto& path) { return _stricmp(path.c_str(), "Settings") == 0; });
        if (!settings) {
            session.status = "房主返回的入厅消息缺少 Settings。";
            if (fetch_.active) finish_fetch_item(ProbeFetchPhase::Failed, session.status, event.received_ms);
            return;
        }
        session.accepted = true; session.fields = message.fields;
    } else {
        ++session.updates;
        const auto erase = [&](const std::string& path) {
            const auto prefix = path + '/';
            session.fields.erase(std::remove_if(session.fields.begin(), session.fields.end(), [&](const auto& field) {
                return _stricmp(field.first.c_str(), path.c_str()) == 0 || _strnicmp(field.first.c_str(), prefix.c_str(), prefix.size()) == 0;
            }), session.fields.end());
        };
        const auto merge = [&](const std::pair<std::string,std::string>& field, bool borrow) {
            const auto path = "Settings/" + field.first.substr(7);
            auto existing = std::find_if(session.fields.begin(), session.fields.end(), [&](const auto& value) { return _stricmp(value.first.c_str(), path.c_str()) == 0; });
            if (existing != session.fields.end()) existing->second = field.second;
            else if (!borrow && session.fields.size() < 512) session.fields.emplace_back(path, field.second);
        };
        // Native MergeFrom applies Update, then Delete, then Borrow. A deleted
        // server must not retain its old address when a host returns to lobby.
        for (const auto& field : message.fields) if (_strnicmp(field.first.c_str(), "Update/", 7) == 0) merge(field, false);
        for (const auto& object : message.objects) if (_strnicmp(object.c_str(), "Delete/", 7) == 0) erase("Settings/" + object.substr(7));
        for (const auto& field : message.fields) if (_strnicmp(field.first.c_str(), "Delete/", 7) == 0) erase("Settings/" + field.first.substr(7));
        for (const auto& field : message.fields) if (_strnicmp(field.first.c_str(), "Borrow/", 7) == 0) merge(field, true);
    }
    session.timestamp = event.timestamp;
    const auto field = [&](const char* path) -> std::string {
        const auto value = std::find_if(session.fields.begin(), session.fields.end(), [&](const auto& item) { return _stricmp(item.first.c_str(), path) == 0; });
        return value == session.fields.end() ? "" : value->second;
    };
    session.server_name = field("Settings/Server/name");
    session.address = field("Settings/Server/adronline"); session.local_address = field("Settings/Server/adrlocal");
    session.server = {}; session.server.timestamp = event.timestamp;
    // Parse an address as data only. Nothing here invokes a connection command.
    const auto address = session.address.empty() ? session.local_address : session.address;
    std::uint32_t parts[5]{}; std::size_t begin = 0; bool valid = true;
    for (int i = 0; i < 5 && valid; ++i) {
        const auto end = i == 4 ? address.size() : address.find(i == 3 ? ':' : '.', begin);
        if (end == std::string::npos || end == begin) { valid = false; break; }
        const auto result = std::from_chars(address.data() + begin, address.data() + end, parts[i]);
        valid = result.ec == std::errc{} && result.ptr == address.data() + end && parts[i] <= (i == 4 ? 65535u : 255u);
        begin = end + 1;
    }
    if (valid && parts[4]) {
        session.server.ip = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
        session.server.port = static_cast<std::uint16_t>(parts[4]); session.server.available = session.server.ip != 0;
    }
    session.status = session.server.available ? "L4D2 入厅握手成功，已取得服务器地址；保持大厅观察。" : "L4D2 入厅握手成功，房主尚未公布服务器地址。";
    status_ = session.status;
    add_log(message.name + "：已收到房主会话数据" + (session.server.available ? "；服务器 " + address : "；暂无服务器地址"), 507, event.lobby, 0, event.timestamp);
    if (reply && fetch_.active) finish_fetch_item(ProbeFetchPhase::Received, session.status, event.received_ms);
}

void ProbeController::receive(int callback, const void* data, bool failed, std::uint64_t call, std::uint64_t generation) {
    if (callback == 505 && skip_metadata_.load()) return;
    Event event; event.callback = callback; event.failed = failed || !data;
    int chat_index = 0;
    event.received_ms = clock_();
    event.call = call; event.generation = generation;
    if (callback == 504 && failed && call && failure_reason_)
        event.failure_reason = failure_reason_(steam_.utils_interface(),call);
    if (data && callback == 504) {
        const auto& value = *static_cast<const LobbyEnter*>(data);
        event.lobby = value.lobby; event.permissions = value.permissions;
        event.locked = value.locked; event.value = value.response;
    } else if (data && callback == 505) {
        const auto& value = *static_cast<const LobbyDataUpdate*>(data);
        event.lobby = value.lobby; event.member = value.member; event.value = value.success;
    } else if (data && callback == 506) {
        const auto& value = *static_cast<const LobbyChatUpdate*>(data);
        event.lobby = value.lobby; event.member = value.user; event.value = value.change;
    } else if (data && callback == 509) {
        const auto& value = *static_cast<const LobbyGameCreated*>(data);
        event.lobby = value.lobby; event.server = value.server; event.ip = value.ip; event.port = value.port;
    } else if (data && callback == 507) {
        const auto& value = *static_cast<const LobbyChatMessage*>(data);
        event.lobby = value.lobby; event.member = value.user; chat_index = static_cast<int>(value.index);
    } else if (!failed) return;
    if (callback != 504 && (!event.lobby || (event.lobby != receiving_lobby_.load() && event.lobby != receiving_query_.load()))) return;
    if (callback == 507 && !event.failed) {
        // Steam documents m_iChatID as valid only inside LobbyChatMsg_t's
        // callback. Copy the bytes now; queued work never retains that index.
        std::array<std::uint8_t,4096> buffer{};
        const int size = read_chat_ ? read_chat_(matchmaking_, event.lobby, chat_index, &event.sender,
            buffer.data(), static_cast<int>(buffer.size()), &event.chat_type) : 0;
        if (size <= 0 || size > static_cast<int>(buffer.size())) return;
        event.packet.assign(buffer.begin(), buffer.begin() + size);
    }
    event.timestamp = now_timestamp();
    std::lock_guard<std::mutex> lock(mutex_);
    if (callback == 509 && event.lobby == receiving_lobby_.load()) event.sequence = ++server_sequence_;
    // A terminal call result must never be lost behind a burst of data updates.
    if (events_.size() >= 512) {
        ++dropped_events_;
        const auto oldest = std::find_if(events_.begin(), events_.end(), [](const Event& item) { return item.callback != 504; });
        if (oldest != events_.end()) events_.erase(oldest);
        else if (callback == 504) events_.pop_front();
        else return;
    }
    events_.push_back(std::move(event));
}
void ProbeController::finish_join(const Event& event) {
    if (!pending_call_ || event.call != pending_call_ || event.generation != pending_generation_) return;
    const auto call = pending_call_; pending_call_ = 0;
    unregister_result_(&entered_, call);
    enter_received_ = !event.failed; enter_response_ = event.value;
    const auto failure=steam_failure(event.failure_reason)+"（原因码 "+std::to_string(event.failure_reason)+"，回调 504，数据 "+std::to_string(sizeof(LobbyEnter))+" 字节）";
    add_log(event.failed ? "LobbyEnter_t："+failure : "LobbyEnter_t：结果码 " + std::to_string(event.value) +
            "；locked=" + (event.locked ? "true" : "false") + "；permissions=" + std::to_string(event.permissions),
            504, event.lobby ? event.lobby : target_lobby_, call, event.timestamp, event.generation);
    const bool success = !event.failed && event.value == 1 && event.lobby == target_lobby_;
    if (cancelled_ || !success) {
        if (success) leave_(matchmaking_, target_lobby_);
        probe_route::release(target_lobby_); receiving_lobby_.store(0);
        phase_ = cancelled_ ? ProbePhase::Left : ProbePhase::Failed;
        status_ = cancelled_ ? "入厅已取消，迟到结果已清理。" : event.failed ? failure :
            event.value == 1 ? "Steam 返回的大厅 ID 与请求不符。" : "Steam 入厅失败，结果码：" + std::to_string(event.value);
        const bool limited=!cancelled_ && !event.failed && event.value==15;
        if(limited)status_="Steam 入厅过于频繁（结果码 15）。";
        if (fetch_.active && !fetch_item_finished_) finish_fetch_item(limited?ProbeFetchPhase::RateLimited:ProbeFetchPhase::Failed, status_, event.received_ms);
        return;
    }
    joined_lobby_ = target_lobby_; phase_ = ProbePhase::Joined;
    status_ = "已进入 Steam 大厅，停留观察。";
    // Fast fetch sends immediately after LobbyEnter. No RequestLobbyData,
    // LobbyDataUpdate readback, member enumeration or standard server read.
    if (fetch_.active) {
        auto& result = fetch_results_.at(fetch_.current);
        result.join_ms = event.received_ms >= fetch_join_started_ ? event.received_ms - fetch_join_started_ : 0;
        // Admission and a readable owner/chat route need not become ready in
        // the same Steam callback. Retry within one fixed reply window.
        handshake_started_ = event.received_ms;
        result.phase = ProbeFetchPhase::WaitingReply;
        result.status = "已入厅，等待 ReplyJoinData。";
        try_fetch_handshake();
        return;
    }
    std::string error;
    if (profile_reader_) send_handshake(joined_lobby_, error);
    read_metadata(joined_lobby_); read_members(joined_lobby_); next_members_ = clock_() + 1000;
    read_server(joined_lobby_, error);
    if (auto_leave_ && record(joined_lobby_).server_events) leave();
}
void ProbeController::tick() {
    std::deque<Event> events;
    { std::lock_guard<std::mutex> lock(mutex_); events.swap(events_); }
    for (const auto& event : events) {
        if (event.callback == 504) { finish_join(event); continue; }
        if (event.generation != generation_.load() && !(event.callback == 505 && event.lobby == query_lobby_)) continue;
        const bool current = event.lobby && (event.lobby == joined_lobby_ || (pending_call_ && !cancelled_ && event.lobby == target_lobby_));
        if (event.callback == 505 && !fetch_.active && (event.lobby == query_lobby_ || current)) {
            auto& value = record(event.lobby);
            const bool lobby_data = event.member == 0 || event.member == event.lobby;
            if (lobby_data) {
                if (event.value && !event.failed) read_metadata(event.lobby);
                if (event.lobby == query_lobby_) {
                    value.query_replied = !event.failed;
                    value.query_pending = false; value.query_status = event.value && !event.failed ? "大厅数据已返回。" : "大厅数据读取失败。";
                    query_lobby_ = 0; receiving_query_.store(0);
                }
            }
            add_log("LobbyDataUpdate_t：" + std::string(event.value && !event.failed ? "数据更新" : "读取失败"), 505, event.lobby, 0, event.timestamp, event.generation);
        } else if (event.callback == 506 && current) {
            add_log("LobbyChatUpdate_t：成员 " + std::to_string(event.member) + "；变化标记 " + std::to_string(event.value), 506, event.lobby, 0, event.timestamp, event.generation);
            if (!fetch_.active) read_members(event.lobby);
            if (event.member == local_id_(steam_.user_interface()) && (event.value & 30u)) {
                receiving_lobby_.store(0);
                if (pending_call_) { cancelled_ = true; phase_ = ProbePhase::Cancelling; }
                else { probe_route::release(event.lobby); joined_lobby_ = 0; phase_ = ProbePhase::Left; }
                status_ = "已退出或失去临时取数大厅连接；数据已保留。"; ++generation_;
                if (fetch_.active && !fetch_item_finished_) finish_fetch_item(ProbeFetchPhase::Failed, status_);
            }
        } else if (event.callback == 509 && current && !event.failed) {
            auto& value = record(event.lobby);
            value.server_event = {true, event.server, event.ip, event.port, event.timestamp};
            value.server_events = static_cast<std::size_t>(event.sequence);
            add_log("LobbyGameCreated_t：server=" + std::to_string(event.server) + "；IP=" +
                    (event.ip ? ip_text(event.ip) : "---") + "；port=" + (event.port ? std::to_string(event.port) : "---"),
                    509, event.lobby, 0, event.timestamp, event.generation);
            if (auto_leave_ && joined_lobby_ && !fetch_.active) leave();
        } else if (event.callback == 507 && current && !event.failed) {
            read_session_message(event);
        }
    }
    const auto now = clock_();
    if (query_lobby_ && timed_out(query_started_, now, 20000)) {
        auto& value = record(query_lobby_); value.query_pending = false; value.query_status = "大厅数据请求未返回。";
        add_log(value.query_status, 0, query_lobby_); query_lobby_ = 0; receiving_query_.store(0);
    }
    if (joined_lobby_ && !fetch_.active && now >= next_members_) {
        next_members_ = now + 1000; read_members(joined_lobby_);
    }
    if (joined_lobby_ && !fetch_.active) {
        auto& session = record(joined_lobby_).session;
        const auto owner = record(joined_lobby_).owner;
        if (session.owner && owner && session.owner != owner) {
            session = {}; handshake_next_ = 0;
            std::string error; request_handshake(error);
        }
        if (session.pending && timed_out(handshake_started_, now, 15000)) {
            session.pending = false;
            status_ = session.status = "房主尚未返回 L4D2 入厅数据；可重新请求握手或离开大厅。";
            add_log(session.status, 0, joined_lobby_);
        }
    }
    tick_fetch();
}

}
