#include "storage/server_database.h"
#include "server/server_group.h"
#include <windows.h>
#include <winsqlite/winsqlite3.h>
#include <map>
#include <stdexcept>

namespace lobbyscreening {
namespace {
// Windows ships x86 and x64 SQLite. Load the system copy explicitly; do not
// search the game's DLL directory or add another runtime DLL to the plugin.
struct SQLite {
    HMODULE module=LoadLibraryExW(L"winsqlite3.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&sqlite3_open_v2) open=nullptr;
    decltype(&sqlite3_close_v2) close=nullptr;
    decltype(&sqlite3_exec) exec=nullptr;
    decltype(&sqlite3_prepare_v2) prepare=nullptr;
    decltype(&sqlite3_step) step=nullptr;
    decltype(&sqlite3_finalize) finalize=nullptr;
    decltype(&sqlite3_reset) reset=nullptr;
    decltype(&sqlite3_clear_bindings) clear=nullptr;
    decltype(&sqlite3_bind_int64) bind_int64=nullptr;
    decltype(&sqlite3_bind_blob) bind_blob=nullptr;
    decltype(&sqlite3_column_int64) column_int64=nullptr;
    decltype(&sqlite3_column_blob) column_blob=nullptr;
    decltype(&sqlite3_column_bytes) column_bytes=nullptr;
    decltype(&sqlite3_errmsg) errmsg=nullptr;
    decltype(&sqlite3_busy_timeout) busy_timeout=nullptr;
    bool ready=false;
    SQLite() {
        if(!module) return;
#define LOAD(field,name) field=reinterpret_cast<decltype(field)>(GetProcAddress(module,"sqlite3_" name)); if(!field) return;
        LOAD(open,"open_v2") LOAD(close,"close_v2") LOAD(exec,"exec") LOAD(prepare,"prepare_v2") LOAD(step,"step")
        LOAD(finalize,"finalize") LOAD(reset,"reset") LOAD(clear,"clear_bindings") LOAD(bind_int64,"bind_int64") LOAD(bind_blob,"bind_blob")
        LOAD(column_int64,"column_int64") LOAD(column_blob,"column_blob") LOAD(column_bytes,"column_bytes") LOAD(errmsg,"errmsg") LOAD(busy_timeout,"busy_timeout")
#undef LOAD
        ready=true;
    }
};
SQLite& api() { static SQLite value; return value; }
void check(int code) { if(code!=0) throw std::runtime_error("SQLite operation failed"); }
struct Database {
    sqlite3* handle=nullptr;
    Database(const std::filesystem::path& path,bool writable) {
        if(!api().ready) throw std::runtime_error("系统 SQLite 接口不可用。");
        const auto name=std::filesystem::absolute(path).u8string();
        const int result=api().open(name.c_str(),&handle,writable?0x00000002|0x00000004:0x00000001,nullptr);
        if(result!=0) { if(handle) api().close(handle); handle=nullptr; throw std::runtime_error("无法打开服务器数据库。"); }
        api().busy_timeout(handle,1500);
    }
    ~Database() { if(handle) api().close(handle); }
    void sql(const char* text) { check(api().exec(handle,text,nullptr,nullptr,nullptr)); }
};
struct Statement {
    sqlite3_stmt* value=nullptr;
    Statement(Database& db,const char* sql) { check(api().prepare(db.handle,sql,-1,&value,nullptr)); }
    ~Statement() { if(value) api().finalize(value); }
    void integer(int index,std::uint64_t number) { check(api().bind_int64(value,index,static_cast<std::int64_t>(number))); }
    void bytes(int index,const std::string& text) { check(api().bind_blob(value,index,text.data(),static_cast<int>(text.size()),SQLITE_TRANSIENT)); }
    void execute() { if(api().step(value)!=101) throw std::runtime_error("无法更新服务器数据库。"); check(api().reset(value)); check(api().clear(value)); }
    bool row() { const int code=api().step(value); if(code!=100 && code!=101) throw std::runtime_error("无法读取服务器数据库。"); return code==100; }
    std::uint64_t number(int column) { return static_cast<std::uint64_t>(api().column_int64(value,column)); }
    std::string blob(int column) {
        const int count=api().column_bytes(value,column); const auto* bytes=static_cast<const char*>(api().column_blob(value,column));
        if(count<0 || count>32*1024*1024 || (count && !bytes)) throw std::runtime_error("服务器数据库记录过大。");
        return count?std::string(bytes,static_cast<std::size_t>(count)):std::string{};
    }
};
unsigned schema(Database& db) {
    Statement version(db,"PRAGMA user_version"); if(!version.row() || version.number(0)>1) throw std::runtime_error("服务器数据库版本不支持。");
    return static_cast<unsigned>(version.number(0));
}
}
bool is_server_database(const std::filesystem::path& path) { return path.extension()==L".sqlite3"; }
std::filesystem::path server_database_path(const std::filesystem::path& directory) {
    return directory.filename()==L"server"?directory.parent_path().parent_path()/L"local"/L"servers.sqlite3":directory/L"servers.sqlite3";
}
bool write_server_database(const std::filesystem::path& path,const std::string& snapshot,std::string& error) {
    std::map<std::uint64_t,GroupServer> records;
    if(!parse_group_servers(snapshot,records,error)) return false;
    try {
        std::filesystem::create_directories(path.parent_path());
        Database db(path,true); const auto version=schema(db);
        db.sql("PRAGMA synchronous=NORMAL; PRAGMA cache_size=-1024; PRAGMA journal_size_limit=1048576;");
        db.sql("BEGIN IMMEDIATE;");
        try {
            if(version==0) db.sql("CREATE TABLE servers (server_key INTEGER PRIMARY KEY,ip INTEGER NOT NULL,port INTEGER NOT NULL,query_port INTEGER NOT NULL,"
                "name BLOB NOT NULL,sources INTEGER NOT NULL,favorite INTEGER NOT NULL,played_at TEXT NOT NULL,refreshed TEXT NOT NULL,payload BLOB NOT NULL);"
                "CREATE INDEX servers_favorite ON servers(favorite); PRAGMA user_version=1;");
            std::map<std::uint64_t,std::string> previous;
            { Statement rows(db,"SELECT server_key,payload FROM servers"); while(rows.row()) previous.emplace(rows.number(0),rows.blob(1)); }
            Statement update(db,"INSERT INTO servers VALUES (?1,?2,?3,?4,?5,?6,?7,CAST(?8 AS TEXT),CAST(?9 AS TEXT),?10) "
                "ON CONFLICT(server_key) DO UPDATE SET ip=excluded.ip,port=excluded.port,query_port=excluded.query_port,name=excluded.name,"
                "sources=excluded.sources,favorite=excluded.favorite,played_at=excluded.played_at,refreshed=excluded.refreshed,payload=excluded.payload");
            for(const auto& pair:records) {
                const auto& s=pair.second; const auto payload=serialize_group_servers({pair});
                const auto old=previous.find(pair.first);
                if(old!=previous.end() && old->second==payload) { previous.erase(old); continue; }
                update.integer(1,s.key()); update.integer(2,s.ip); update.integer(3,s.port); update.integer(4,s.query_port);
                update.bytes(5,s.name); update.integer(6,s.sources); update.integer(7,s.favorite); update.bytes(8,s.played_at); update.bytes(9,s.refreshed); update.bytes(10,payload); update.execute();
                if(old!=previous.end()) previous.erase(old);
            }
            Statement remove(db,"DELETE FROM servers WHERE server_key=?1");
            for(const auto& pair:previous) { remove.integer(1,pair.first); remove.execute(); }
            db.sql("COMMIT;");
        } catch(...) { db.sql("ROLLBACK;"); throw; }
        error.clear(); return true;
    } catch(const std::exception& failure) { error=std::string("服务器数据库保存失败：")+failure.what(); return false; }
}
bool read_server_database(const std::filesystem::path& path,std::string& snapshot,std::size_t limit,std::string& error) {
    try {
        Database db(path,false); if(schema(db)!=1) throw std::runtime_error("服务器数据库未初始化。");
        Statement rows(db,"SELECT payload FROM servers ORDER BY server_key");
        std::string result="version 2\n"; std::size_t count=0;
        while(rows.row()) {
            auto payload=rows.blob(0);
            if(++count>5000 || payload.compare(0,10,"version 2\n")!=0 || result.size()+payload.size()-10>limit) throw std::runtime_error("服务器数据库内容无效或过大。");
            result.append(payload,10,std::string::npos);
        }
        snapshot=std::move(result); error.clear(); return true;
    } catch(const std::exception& failure) { error=std::string("服务器数据库读取失败：")+failure.what(); return false; }
}
}
