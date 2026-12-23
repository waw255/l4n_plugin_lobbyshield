#pragma once
#include "steam/steam.h"
#include "steam/l4d2_protocol.h"
#include <atomic>
#include <array>
#include <map>
#include <memory>
#include <set>

namespace lobbyscreening {

struct ProbeEnvironment {
    bool native_lobby = false;
    bool connected = false;
    bool task_running = false;
    // A stale native sample cannot establish that it is safe to join a regular lobby.
    bool known = true;
};
std::string probe_join_block(const ProbeEnvironment& environment);

enum class ProbePhase { Idle, Joining, Joined, Cancelling, Left, Failed };
struct ProbeServerData {
    bool available = false;
    std::uint64_t server = 0;
    std::uint32_t ip = 0;
    std::uint16_t port = 0;
    std::string timestamp;
};
struct ProbeMember { std::uint64_t id = 0; std::string name; };
struct ProbeSessionData {
    bool pending = false, accepted = false;
    std::uint32_t version = 0;
    std::uint64_t owner = 0;
    std::size_t replies = 0, updates = 0;
    std::string status, timestamp, server_name, address, local_address;
    ProbeServerData server;
    std::vector<std::pair<std::string, std::string>> fields;
};
struct ProbeLobbyData {
    Lobby lobby;
    std::uint64_t owner = 0;
    std::vector<ProbeMember> members;
    bool metadata_received = false;
    bool query_pending = false;
    bool query_replied = false;
    std::string timestamp, query_status;
    ProbeServerData server_read, server_event;
    std::size_t server_events = 0;
    ProbeSessionData session;
};
enum class ProbeFetchMode { FastJoin };
enum class ProbeFetchPhase { Queued, Joining, WaitingReply, Received, Rejected, Failed, TimedOut, Cancelled, RateLimited };
struct ProbeFetchResult {
    ProbeFetchPhase phase = ProbeFetchPhase::Queued;
    std::string status;
    std::uint64_t elapsed_ms = 0, join_ms = 0, reply_ms = 0;
    ProbeLobbyData snapshot;
};
struct ProbeFetchProgress {
    bool active = false, stopping = false;
    ProbeFetchMode mode = ProbeFetchMode::FastJoin;
    std::size_t total = 0, finished = 0, received = 0, rejected = 0, failed = 0;
    std::uint64_t current = 0;
    std::size_t in_flight = 0, concurrency = 1;
};
struct ProbeLogEntry {
    std::string timestamp, message;
    int callback = 0;
    std::uint64_t lobby = 0, call = 0, generation = 0;
};

class ProbeController;
// Same callback ABI as CCallbackBase. A call result and a global callback are
// separate objects; the global LobbyEnter stream never drives this controller.
class ProbeCallback {
public:
    ProbeCallback(ProbeController* owner, int callback, int size);
    virtual void Run(void* data);
    virtual void Run(void* data, bool failed, std::uint64_t call);
    virtual int GetCallbackSizeBytes();
    unsigned char flags = 0;
    int callback_id = 0;
private:
    ProbeController* owner_;
    int size_;
};

// Steam-only transport. A read-only local title-profile provider is injected by
// the overlay. No native session, readiness, URL or server-connection actions.
// Actions/tick run on the overlay thread; callbacks only enqueue value copies.
class ProbeController {
public:
    using Clock = std::uint64_t (*)();
    using ProfileReader = bool (*)(L4d2JoinProfile&, std::string&);
    explicit ProbeController(Clock clock = nullptr);
    ~ProbeController();
    ProbeController(const ProbeController&) = delete;
    ProbeController& operator=(const ProbeController&) = delete;
    bool join(std::uint64_t lobby, const ProbeEnvironment& environment, std::string& error);
    void leave();
    bool request_data(std::uint64_t lobby, std::string& error);
    void cancel_data_request();
    bool read_server(std::uint64_t lobby, std::string& error);
    bool refresh_members(std::uint64_t lobby, std::string& error);
    void set_profile_reader(ProfileReader reader) { profile_reader_ = reader; }
    bool request_handshake(std::string& error);
    bool fetch(const std::vector<std::uint64_t>& lobbies,
               const ProbeEnvironment& environment, std::string& error);
    void stop_fetch();
    const ProbeFetchProgress& fetch_progress() const { return fetch_; }
    const ProbeFetchResult* fetch_result(std::uint64_t lobby) const;
    std::string server_address(std::uint64_t lobby) const;
    void tick();
    void receive(int callback, const void* data, bool failed, std::uint64_t call, std::uint64_t generation);
    void clear_log() { log_.clear(); ++log_revision_; }
    std::string copy_log() const;
    void set_auto_leave(bool enabled) { auto_leave_ = enabled; }
    bool auto_leave() const { return auto_leave_; }
    bool busy() const { return pending_call_ || joined_lobby_ || fetch_.active; }
    bool working() const { return busy() || query_lobby_; }
    bool joining() const { return pending_call_ != 0; }
    std::uint64_t lobby() const { return joined_lobby_; }
    std::uint64_t target() const { return target_lobby_; }
    ProbePhase phase() const { return phase_; }
    unsigned int enter_response() const { return enter_response_; }
    bool enter_received() const { return enter_received_; }
    const std::string& status() const { return status_; }
    const ProbeLobbyData* data(std::uint64_t lobby) const;
    const std::deque<ProbeLogEntry>& log() const { return log_; }
    std::uint64_t log_revision() const { return log_revision_; }
    std::size_t dropped_events() const { return dropped_events_.load(); }
private:
    friend class ProbeCallback;
    struct Event {
        int callback = 0;
        int failure_reason = -2;
        bool failed = false, locked = false;
        std::uint64_t lobby = 0, call = 0, generation = 0, member = 0, server = 0, sequence = 0;
        std::uint64_t received_ms = 0;
        std::uint64_t sender = 0;
        int chat_type = 0;
        std::vector<std::uint8_t> packet;
        std::uint32_t value = 0, permissions = 0, ip = 0;
        std::uint16_t port = 0;
        std::string timestamp;
    };
    bool listen(std::string& error);
    bool ready(std::uint64_t lobby, std::string& error);
    ProbeLobbyData& record(std::uint64_t lobby);
    void read_metadata(std::uint64_t lobby);
    void read_members(std::uint64_t lobby);
    void add_log(std::string message, int callback = 0, std::uint64_t lobby = 0,
                 std::uint64_t call = 0, const std::string& timestamp = {}, std::uint64_t generation = 0);
    void finish_join(const Event& event);
    void read_session_message(const Event& event);
    bool begin_join(std::uint64_t lobby, std::string& error);
    bool send_handshake(std::uint64_t lobby, std::string& error);
    void try_fetch_handshake();
    void leave_current();
    void tick_fetch();
    void finish_fetch_item(ProbeFetchPhase phase, const std::string& message, std::uint64_t received_ms = 0);

    using Join = std::uint64_t (__cdecl*)(void*, std::uint64_t);
    using Leave = void (__cdecl*)(void*, std::uint64_t);
    using RequestData = bool (__cdecl*)(void*, std::uint64_t);
    using GetId = std::uint64_t (__cdecl*)(void*, std::uint64_t);
    using Member = std::uint64_t (__cdecl*)(void*, std::uint64_t, int);
    using Name = const char* (__cdecl*)(void*, std::uint64_t);
    using LocalId = std::uint64_t (__cdecl*)(void*);
    using SendChat = bool (__cdecl*)(void*, std::uint64_t, const void*, int);
    using ReadChat = int (__cdecl*)(void*, std::uint64_t, int, std::uint64_t*, void*, int, int*);
    using Register = void (__cdecl*)(void*, int);
    using Unregister = void (__cdecl*)(void*);
    using RegisterResult = void (__cdecl*)(void*, std::uint64_t);
    using FailureReason = int (__cdecl*)(void*, std::uint64_t);
    SteamFunctions steam_;
    Join join_ = nullptr;
    Leave leave_ = nullptr;
    RequestData request_data_ = nullptr;
    GetId owner_ = nullptr;
    Member member_ = nullptr;
    Name persona_ = nullptr;
    LocalId local_id_ = nullptr;
    SendChat send_chat_ = nullptr;
    ReadChat read_chat_ = nullptr;
    Register register_ = nullptr;
    Unregister unregister_ = nullptr;
    RegisterResult register_result_ = nullptr, unregister_result_ = nullptr;
    FailureReason failure_reason_ = nullptr;
    void* matchmaking_ = nullptr;
    void* friends_ = nullptr;
    bool listening_ = false, cancelled_ = false, auto_leave_ = false, enter_received_ = false;
    unsigned int enter_response_ = 0;
    std::uint64_t joined_lobby_ = 0, target_lobby_ = 0, pending_call_ = 0;
    std::atomic<std::uint64_t> pending_generation_{0};
    std::uint64_t query_lobby_ = 0, query_started_ = 0, next_members_ = 0;
    std::atomic<std::uint64_t> generation_{0};
    std::atomic<std::uint64_t> receiving_lobby_{0}, receiving_query_{0};
    std::atomic<std::uint64_t> server_sequence_{0};
    ProbePhase phase_ = ProbePhase::Idle;
    std::string status_ = "选择大厅，或输入大厅 ID。";
    std::map<std::uint64_t, ProbeLobbyData> records_;
    std::deque<ProbeLogEntry> log_;
    std::uint64_t log_revision_ = 0;
    Clock clock_;
    ProfileReader profile_reader_ = nullptr;
    std::uint64_t handshake_started_ = 0, handshake_next_ = 0;
    std::string fetch_handshake_error_;
    ProbeFetchProgress fetch_;
    std::vector<std::uint64_t> fetch_queue_;
    std::map<std::uint64_t, ProbeFetchResult> fetch_results_;
    std::uint64_t fetch_started_ = 0, fetch_join_started_ = 0;
    bool fetch_item_finished_ = false;
    std::atomic<bool> skip_metadata_{false};
    std::mutex mutex_;
    std::deque<Event> events_;
    std::atomic<std::size_t> dropped_events_{0};
    ProbeCallback entered_, data_, members_, game_created_, chat_;
};

}
