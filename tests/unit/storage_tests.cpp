#include "storage/storage.h"
#include "storage/config.h"
#include <cassert>
#include <condition_variable>
#include <fstream>
#include <future>
#include <iostream>
#include <thread>
#include <vector>
#include <windows.h>
using namespace lobbyscreening;
int main() {
    std::uint64_t now=1000;
    struct Write { std::string name,text; bool append; std::uint64_t time; };
    std::vector<Write> writes;
    bool fail=false;
    FileWriteQueue queue([&] { return now; },[&](const auto& path,const auto& text,bool append,std::string& error) {
        if(fail) { error="disk busy"; return false; }
        writes.push_back({path.filename().string(),text,append,now}); return true;
    });
    std::string error;
    const auto put=[&](const std::string& text) { assert(queue.write("test/cfg.cfg",text,false,SaveMode::Deferred,config_write_policy,error)); };
    put("a"); now=1200; put("b"); now=1400; put("c");
    assert(queue.snapshot("test/./cfg.cfg")=="c" && queue.pending()==1 && !queue.process());
    now=1999; assert(!queue.process()); now=2000; assert(queue.process() && writes.size()==1 && writes.back().text=="c");
    now=2100; put("c"); assert(queue.pending()==0); // No rewrite of unchanged content.
    put("d"); now=2700; assert(!queue.process()); now=3999; assert(!queue.process());
    now=4000; assert(queue.process() && writes.back().text=="d");
    // Reverting a pending edit cancels it instead of writing an older draft later.
    now=4100; put("draft"); put("d"); assert(queue.pending()==0);
    // Continuous edits have a maximum wait, even without an idle gap.
    for(now=5000;now<8000;now+=100) { put(std::to_string(now)); assert(!queue.process()); }
    assert(queue.process() && writes.back().text=="7900");
    // A manual replacement supersedes its queued predecessor and becomes a barrier.
    put("old"); assert(queue.write("test/cfg.cfg","manual",false,SaveMode::Immediate,config_write_policy,error));
    now+=10000; assert(!queue.process() && writes.back().text=="manual");
    // FIFO among due files, and a small global gap keeps simultaneous jobs apart.
    assert(queue.write("test/b.cfg","b",false,SaveMode::Deferred,config_write_policy,error));
    assert(queue.write("test/a.cfg","a",false,SaveMode::Deferred,config_write_policy,error));
    now+=600; assert(queue.process() && writes.back().name=="b.cfg"); assert(!queue.process());
    now+=250; assert(queue.process() && writes.back().name=="a.cfg");
    assert(queue.write("test/log.txt","first\n",true,SaveMode::Deferred,log_write_policy,error));
    assert(queue.write("test/log.txt","second\n",true,SaveMode::Deferred,log_write_policy,error));
    assert(queue.write("test/log.txt","third\n",true,SaveMode::Immediate,log_write_policy,error));
    assert(writes[writes.size()-2].text=="first\nsecond\n" && writes.back().text=="third\n" && queue.pending()==0);
    // Failure is retained, reported once, and not retried each UI frame.
    fail=true; put("retry"); now+=10000; assert(!queue.process() && queue.pending()==1);
    assert(queue.take_error() && !queue.take_error()); fail=false;
    now+=4999; assert(!queue.process()); ++now; assert(queue.process() && writes.back().text=="retry");
    put("safe pending"); fail=true;
    assert(!queue.write("test/cfg.cfg","failed manual",false,SaveMode::Immediate,config_write_policy,error));
    assert(queue.snapshot("test/cfg.cfg")=="safe pending"); fail=false;
    assert(queue.flush({},error) && writes.back().text=="safe pending");
    // Server cache uses the longer cooldown, and a shutdown flush bypasses it once.
    assert(queue.write("test/servers.cfg","1",false,SaveMode::Deferred,cache_write_policy,error));
    now+=1000; assert(queue.process());
    assert(queue.write("test/servers.cfg","2",false,SaveMode::Deferred,cache_write_policy,error));
    now+=4999; assert(!queue.process()); ++now; assert(queue.process());
    put("final"); assert(queue.flush({},error) && queue.pending()==0 && writes.back().text=="final");

    // A slow disk must not hold the UI's queue lock. Reverting to the previous
    // saved value while a replacement is in flight must still be persisted.
    std::uint64_t busy_now=1000;
    std::mutex disk_mutex;
    std::condition_variable disk_gate;
    bool stalled=false,entered=false,released=false;
    std::vector<std::string> slow_writes;
    FileWriteQueue responsive([&] { return busy_now; },[&](const auto&,const auto& text,bool,std::string&) {
        std::unique_lock<std::mutex> lock(disk_mutex);
        if(stalled) { entered=true; disk_gate.notify_all(); disk_gate.wait(lock,[&] { return released; }); }
        slow_writes.push_back(text); return true;
    });
    const auto while_writing=[&](auto update) {
        { std::lock_guard<std::mutex> lock(disk_mutex); stalled=true; entered=false; released=false; }
        std::thread consumer([&] { assert(responsive.process()); });
        { std::unique_lock<std::mutex> lock(disk_mutex); assert(disk_gate.wait_for(lock,std::chrono::seconds(3),[&] { return entered; })); }
        auto producer=std::async(std::launch::async,update);
        const bool ready=producer.wait_for(std::chrono::seconds(1))==std::future_status::ready;
        { std::lock_guard<std::mutex> lock(disk_mutex); released=true; stalled=false; }
        disk_gate.notify_all(); consumer.join(); producer.get(); assert(ready);
    };
    assert(responsive.write("busy/config.cfg","saved",false,SaveMode::Immediate,config_write_policy,error));
    assert(responsive.write("busy/config.cfg","replacement",false,SaveMode::Deferred,config_write_policy,error));
    busy_now+=2000;
    while_writing([&] {
        std::string failure;
        assert(responsive.write("busy/config.cfg","saved",false,SaveMode::Deferred,config_write_policy,failure));
        assert(responsive.snapshot("busy/config.cfg")=="saved" && responsive.pending()==1);
        assert(!responsive.take_error());
    });
    assert(responsive.pending()==1 && slow_writes.back()=="replacement");
    busy_now+=2000; assert(responsive.process() && slow_writes.back()=="saved");
    assert(responsive.write("busy/log.txt","first\n",true,SaveMode::Deferred,log_write_policy,error));
    busy_now+=600;
    while_writing([&] {
        std::string failure;
        assert(responsive.write("busy/log.txt","second\n",true,SaveMode::Deferred,log_write_policy,failure));
    });
    assert(slow_writes.back()=="first\n" && responsive.pending()==1);
    busy_now+=2000; assert(responsive.process() && slow_writes.back()=="second\n" && responsive.pending()==0);

    const auto directory=std::filesystem::temp_directory_path()/(L"LobbyScreeningStorage-"+std::to_wstring(GetCurrentProcessId()));
    const auto path=directory/L"settings.cfg";
    AppSettings settings; settings.matching.max_ping_ms=270;
    const auto before=storage_writes_completed();
    assert(save_app_settings(path,settings,SaveMode::Deferred));
    AppSettings loaded; assert(load_app_settings(path,loaded) && loaded.matching.max_ping_ms==270);
    assert(!std::filesystem::exists(path) && storage_writes_completed()==before); // Read your pending state without forcing disk I/O.
    for(int i=0;i<20;++i) { settings.matching.max_ping_ms=300+i; assert(save_app_settings(path,settings,SaveMode::Deferred)); }
    assert(storage_writes_completed()==before);
    for(int i=0;i<60 && storage_writes_completed()==before;++i) Sleep(50);
    assert(storage_writes_completed()==before+1 && std::filesystem::exists(path));
    { std::ifstream file(path); const std::string content((std::istreambuf_iterator<char>(file)),{}); assert(content.find("\"max_ping_ms\": 319")!=std::string::npos); }
    const auto modified=std::filesystem::last_write_time(path);
    assert(save_app_settings(path,settings,SaveMode::Deferred)); Sleep(100);
    assert(storage_writes_completed()==before+1 && std::filesystem::last_write_time(path)==modified);
    // An explicit save wins over an older queued autosave, even after the worker wakes.
    settings.matching.max_ping_ms=400; assert(save_app_settings(path,settings,SaveMode::Deferred));
    settings.matching.max_ping_ms=500; assert(save_app_settings(path,settings));
    assert(flush_storage(error) && load_app_settings(path,loaded) && loaded.matching.max_ping_ms==500);
    std::filesystem::remove_all(directory);
    std::cout<<"Debounce, cooldown, max wait, dedup, FIFO, append barriers, retries, read-your-writes and real worker persistence passed\n";
}
