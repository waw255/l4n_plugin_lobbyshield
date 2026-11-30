#pragma once
#include "storage/config.h"
#include "server/server_group.h"

namespace lobbyscreening {
std::string config_json(const FilterConfig& value, const std::string& source = {});
std::string config_json(const WindowGeometry& value);
std::string config_json(const AppSettings& value);
std::string config_json(const MatchProfile& value);
std::string config_json(const HostProfile& value);
std::string config_json(const GroupFilters& value);
bool parse_config_json(const std::string& text, FilterConfig& value, std::string& error, std::string* source);
bool parse_config_json(const std::string& text, WindowGeometry& value, std::string& error);
bool parse_config_json(const std::string& text, AppSettings& value, std::string& error);
bool parse_config_json(const std::string& text, MatchProfile& value, std::string& error);
bool parse_config_json(const std::string& text, HostProfile& value, std::string& error);
bool parse_config_json(const std::string& text, GroupFilters& value, std::string& error);
template<class T> bool write_config_json(const std::filesystem::path& path, const T& value, std::string& error, SaveMode mode) {
    try { return write_storage_file(path,config_json(value),error,mode); }
    catch(const std::exception&) { error="配置含无效的 UTF-8 文字。"; return false; }
}
}
