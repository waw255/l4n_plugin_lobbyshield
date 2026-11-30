#include "storage/storage.h"
#include "storage/server_database.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cwctype>
#include <fstream>
#include <thread>
#include <vector>
#include <windows.h>

namespace lobbyscreening {
namespace {
constexpr std::size_t max_pending_bytes = 64 * 1024 * 1024;
constexpr std::size_t small_file = 64 * 1024;
bool disk_write(const std::filesystem::path& path,const std::string& text,bool append,std::string& error) {
    if(is_server_database(path)) {
        if(append) { error="服务器数据库不支持追加文件。"; return false; }
        return write_server_database(path,text,error);
    }
    std::error_code ec;
    if(!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(),ec);
    if(ec) { error="无法创建保存目录。"; return false; }
    auto destination=path;
    if(!append) destination+=L".tmp-"+std::to_wstring(GetCurrentProcessId());
    bool ok=false;
    std::streamoff append_start=-1;
    { std::ofstream output(destination,std::ios::binary | (append?std::ios::app | std::ios::ate:std::ios::trunc));
      if(append && output) append_start=output.tellp();
      ok=output && output.write(text.data(),static_cast<std::streamsize>(text.size())) && output.flush(); }
    if(!ok) {
        error="无法写入文件。";
        if(!append) std::filesystem::remove(destination,ec);
        else if(append_start>=0) std::filesystem::resize_file(path,static_cast<std::uintmax_t>(append_start),ec);
        return false;
    }
    if(!append && !MoveFileExW(destination.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error="无法替换保存文件。"; std::filesystem::remove(destination,ec); return false;
    }
    error.clear(); return true;
}
// Deliberately process-lifetime, like the live Steam callback service. L4N has
// no unload callback, and DllMain must never wait on a thread doing file I/O.
// The pinned plugin flushes from WM_CLOSE/WM_DESTROY, outside the loader lock.
struct StorageWorker {
    FileWriteQueue queue{[] { return GetTickCount64(); },disk_write};
    std::mutex mutex;
    std::condition_variable wake;
    std::atomic<std::uint64_t> signal{0};
    StorageWorker() {
        HMODULE owner=nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&disk_write),&owner);
        std::thread([this] {
            std::uint64_t observed=0;
            for(;;) {
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    const auto delay=std::chrono::milliseconds(queue.pending()?250:30000);
                    wake.wait_for(lock,delay,[&] { return signal.load()!=observed; });
                    observed=signal.load();
                }
                queue.process();
            }
        }).detach();
    }
};
StorageWorker& worker() { static auto* value=new StorageWorker; return *value; }
}
FileWriteQueue::FileWriteQueue(Clock clock,Writer writer):clock_(std::move(clock)),writer_(std::move(writer)) {}
std::wstring FileWriteQueue::key(const std::filesystem::path& path) const {
    std::error_code ec; auto absolute=std::filesystem::absolute(path,ec);
    if(ec) absolute=path;
    auto name=absolute.lexically_normal().wstring();
    std::transform(name.begin(),name.end(),name.begin(),[](wchar_t c) { return static_cast<wchar_t>(std::towlower(c==L'/'?L'\\':c)); });
    return name;
}
bool FileWriteQueue::write(const std::filesystem::path& path,std::string text,bool append,SaveMode mode,WritePolicy policy,std::string& error) {
    if(path.empty()) { error="保存路径为空。"; return false; }
    std::unique_lock<std::mutex> writer_lock(writer_mutex_,std::defer_lock);
    if(mode==SaveMode::Immediate) writer_lock.lock();
    std::lock_guard<std::mutex> lock(mutex_);
    const auto name=key(path); const auto now=clock_();
    auto found=pending_.find(name);
    if(mode==SaveMode::Immediate) {
        // A synchronous replacement supersedes every older pending snapshot.
        // Append barriers drain prior appends first so no line is reordered.
        if(append && found!=pending_.end() && !commit(found,now,error)) return false;
        if(!writer_(path,text,append,error)) { error_="保存失败："+path.u8string()+"；"+error; return false; }
        if(!append && found!=pending_.end()) { pending_bytes_-=found->second.text.size(); pending_.erase(found); }
        auto& history=history_[name]; history.written=now;
        history.text=!append && text.size()<=small_file?std::optional<std::string>(text):std::nullopt;
        ++completed_; next_write_=now+250; error.clear(); return true;
    }
    const auto history=history_.find(name);
    if(!append && found!=pending_.end() && !found->second.append && found->second.text==text) { error.clear(); return true; }
    if(!append && writing_!=name && history!=history_.end() && history->second.text && *history->second.text==text) {
        if(found!=pending_.end()) { pending_bytes_-=found->second.text.size(); pending_.erase(found); }
        error.clear(); return true;
    }
    const auto old=found==pending_.end()?0:found->second.text.size();
    const auto required=append && found!=pending_.end()?old+text.size():text.size();
    if(pending_bytes_-old+required>max_pending_bytes || (found==pending_.end() && pending_.size()>=128)) { error="待保存数据过多，请检查目录是否可写。"; return false; }
    if(found!=pending_.end() && found->second.append!=append) { error="同一路径不能混用追加与覆盖。"; return false; }
    if(found==pending_.end()) {
        Pending value; value.path=path; value.text=std::move(text); value.append=append; value.policy=policy;
        value.first=value.changed=now; value.order=++next_order_; value.revision=++next_revision_;
        pending_bytes_+=value.text.size(); pending_.emplace(name,std::move(value));
    } else {
        pending_bytes_-=old;
        if(append) found->second.text+=text; else found->second.text=std::move(text);
        found->second.changed=now; found->second.policy=policy;
        found->second.revision=++next_revision_;
        pending_bytes_+=found->second.text.size();
    }
    error.clear(); return true;
}
bool FileWriteQueue::commit(std::map<std::wstring,Pending>::iterator item,std::uint64_t now,std::string& error) {
    if(!writer_(item->second.path,item->second.text,item->second.append,error)) {
        item->second.retry=now+5000; next_write_=now+250;
        error_="保存失败，稍后重试："+item->second.path.u8string()+"；"+error;
        return false;
    }
    auto& history=history_[item->first]; history.written=now;
    history.text=!item->second.append && item->second.text.size()<=small_file?std::optional<std::string>(item->second.text):std::nullopt;
    pending_bytes_-=item->second.text.size(); pending_.erase(item); ++completed_; next_write_=now+250;
    error.clear(); return true;
}
bool FileWriteQueue::process() {
    std::lock_guard<std::mutex> writer_lock(writer_mutex_);
    std::unique_lock<std::mutex> lock(mutex_);
    const auto now=clock_(); if(now<next_write_) return false;
    auto selected=pending_.end();
    for(auto it=pending_.begin();it!=pending_.end();++it) {
        const auto& item=it->second;
        const auto found=history_.find(it->first);
        const auto cooled=found==history_.end()?0:found->second.written+item.policy.cooldown_ms;
        const auto due=(std::max)({cooled,(std::min)(item.changed+item.policy.quiet_ms,item.first+item.policy.max_wait_ms),item.retry});
        if(now>=due && (selected==pending_.end() || item.order<selected->second.order)) selected=it;
    }
    if(selected==pending_.end()) return false;
    const auto name=selected->first;
    const auto snapshot=selected->second;
    writing_=name;
    // Keep the pending entry readable and editable while the disk is busy.
    // Only explicit saves and shutdown flushes wait for the writer lock.
    lock.unlock();
    std::string error;
    const bool ok=writer_(snapshot.path,snapshot.text,snapshot.append,error);
    lock.lock();
    writing_.clear();
    const auto finished=clock_();
    const auto current=pending_.find(name);
    next_write_=finished+250;
    if(!ok) {
        current->second.retry=finished+5000;
        error_="保存失败，稍后重试："+snapshot.path.u8string()+"；"+error;
        return false;
    }
    auto& history=history_[name]; history.written=finished;
    history.text=!snapshot.append && snapshot.text.size()<=small_file?std::optional<std::string>(snapshot.text):std::nullopt;
    if(current->second.revision==snapshot.revision || (!snapshot.append && current->second.text==snapshot.text)) {
        pending_bytes_-=current->second.text.size(); pending_.erase(current);
    } else if(snapshot.append) {
        // New log lines arrived during I/O; only consume the prefix just saved.
        current->second.text.erase(0,snapshot.text.size()); pending_bytes_-=snapshot.text.size();
    }
    ++completed_;
    return true;
}
bool FileWriteQueue::flush(const std::optional<std::filesystem::path>& path,std::string& error) {
    std::lock_guard<std::mutex> writer_lock(writer_mutex_);
    std::lock_guard<std::mutex> lock(mutex_);
    const auto name=path?std::optional<std::wstring>(key(*path)):std::nullopt;
    bool ok=true; std::vector<std::wstring> ordered;
    for(const auto& item:pending_) if(!name || *name==item.first) ordered.push_back(item.first);
    std::sort(ordered.begin(),ordered.end(),[&](const auto& a,const auto& b) { return pending_.at(a).order<pending_.at(b).order; });
    for(const auto& id:ordered) { std::string failure; if(!commit(pending_.find(id),clock_(),failure)) { ok=false; error=failure; } }
    if(ok) error.clear(); return ok;
}
std::optional<std::string> FileWriteQueue::snapshot(const std::filesystem::path& path) const {
    std::lock_guard<std::mutex> lock(mutex_); const auto found=pending_.find(key(path));
    return found!=pending_.end() && !found->second.append?std::optional<std::string>(found->second.text):std::nullopt;
}
std::optional<std::string> FileWriteQueue::take_error() { std::lock_guard<std::mutex> lock(mutex_); auto result=std::move(error_); error_.reset(); return result; }
std::size_t FileWriteQueue::pending() const { std::lock_guard<std::mutex> lock(mutex_); return pending_.size(); }
std::uint64_t FileWriteQueue::completed() const { std::lock_guard<std::mutex> lock(mutex_); return completed_; }
bool write_storage_file(const std::filesystem::path& path,std::string content,std::string& error,SaveMode mode,WritePolicy policy,bool append) {
    const bool result=worker().queue.write(path,std::move(content),append,mode,policy,error);
    if(result && mode==SaveMode::Deferred) { ++worker().signal; worker().wake.notify_one(); }
    return result;
}
bool read_storage_file(const std::filesystem::path& path,std::string& content,std::size_t limit,std::string& error) {
    if(auto pending=worker().queue.snapshot(path)) {
        if(pending->size()>limit) { error="文件内容过大。"; return false; }
        content=std::move(*pending); error.clear(); return true;
    }
    if(is_server_database(path)) return read_server_database(path,content,limit,error);
    std::ifstream input(path,std::ios::binary | std::ios::ate);
    const auto size=input.tellg();
    if(!input || size<0 || static_cast<std::uint64_t>(size)>limit) { error="文件不存在、无法读取或过大。"; return false; }
    std::string value(static_cast<std::size_t>(size),'\0'); input.seekg(0);
    if(!input.read(value.data(),static_cast<std::streamsize>(value.size()))) { error="读取文件失败。"; return false; }
    content=std::move(value); error.clear(); return true;
}
bool flush_storage(std::string& error,const std::optional<std::filesystem::path>& path) { return worker().queue.flush(path,error); }
std::optional<std::string> take_storage_error() { return worker().queue.take_error(); }
std::uint64_t storage_writes_completed() { return worker().queue.completed(); }
}
