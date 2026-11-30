#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace lobbyscreening {
// Immediate 是手动操作的写入屏障；Deferred 只提交快照，不让绘制等待磁盘。
enum class SaveMode { Immediate, Deferred };
struct WritePolicy {
    std::uint64_t quiet_ms = 600, cooldown_ms = 2000, max_wait_ms = 3000;
};
inline constexpr WritePolicy config_write_policy{};
inline constexpr WritePolicy cache_write_policy{1000,5000,6000};
inline constexpr WritePolicy log_write_policy{600,2000,2000};

// Owns immutable snapshots. A single consumer serializes all writes; replacing
// the same path coalesces snapshots, while appended records retain their order.
class FileWriteQueue {
public:
    using Clock = std::function<std::uint64_t()>;
    using Writer = std::function<bool(const std::filesystem::path&,const std::string&,bool,std::string&)>;
    explicit FileWriteQueue(Clock clock, Writer writer);
    bool write(const std::filesystem::path& path, std::string text, bool append, SaveMode mode, WritePolicy policy, std::string& error);
    bool process();
    bool flush(const std::optional<std::filesystem::path>& path, std::string& error);
    std::optional<std::string> snapshot(const std::filesystem::path& path) const;
    std::optional<std::string> take_error();
    std::size_t pending() const;
    std::uint64_t completed() const;
private:
    struct Pending {
        std::filesystem::path path;
        std::string text;
        bool append = false;
        WritePolicy policy;
        std::uint64_t first = 0, changed = 0, order = 0, retry = 0, revision = 0;
    };
    struct History { std::uint64_t written = 0; std::optional<std::string> text; };
    std::wstring key(const std::filesystem::path& path) const;
    bool commit(std::map<std::wstring,Pending>::iterator item,std::uint64_t now,std::string& error);
    Clock clock_;
    Writer writer_;
    std::mutex writer_mutex_;
    mutable std::mutex mutex_;
    std::map<std::wstring,Pending> pending_;
    std::map<std::wstring,History> history_;
    std::wstring writing_;
    std::uint64_t next_order_ = 0, next_revision_ = 0, next_write_ = 0, completed_ = 0;
    std::size_t pending_bytes_ = 0;
    std::optional<std::string> error_;
};

bool write_storage_file(const std::filesystem::path& path, std::string content, std::string& error,
                        SaveMode mode = SaveMode::Immediate, WritePolicy policy = config_write_policy, bool append = false);
bool read_storage_file(const std::filesystem::path& path, std::string& content, std::size_t limit, std::string& error);
bool flush_storage(std::string& error, const std::optional<std::filesystem::path>& path = {});
std::optional<std::string> take_storage_error();
std::uint64_t storage_writes_completed();
}
