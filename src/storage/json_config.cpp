#include "storage/json_config.h"
#include <nlohmann/json.hpp>
#include <limits>
#include <fstream>

namespace lobbyscreening {
namespace {
using Json = nlohmann::ordered_json;
void require(bool condition) { if (!condition) throw std::runtime_error("配置类型或字段无效。"); }
template<class T> void field(const Json& object, const char* name, T& value) {
    require(object.is_object());
    const auto it=object.find(name); if(it==object.end()) return;
    if constexpr(std::is_same_v<T,int>) {
        require(it->is_number_integer());
        if(it->is_number_unsigned()) { const auto number=it->get<std::uint64_t>(); require(number<=INT_MAX); value=static_cast<int>(number); }
        else { const auto number=it->get<std::int64_t>(); require(number>=INT_MIN && number<=INT_MAX); value=static_cast<int>(number); }
    } else if constexpr(std::is_same_v<T,bool>) { require(it->is_boolean()); value=it->get<bool>(); }
    else if constexpr(std::is_same_v<T,std::string>) { require(it->is_string()); value=it->get<std::string>(); }
    else value=it->get<T>();
}
Json header(const char* type) { return {{"schema",1},{"type",type}}; }
Json document(const std::string& text,const char* type) {
    const auto root=Json::parse(text); require(root.is_object());
    require(root.at("schema").is_number_integer() && root.at("schema")==1 && root.at("type")==type);
    return root;
}
template<class F> bool parse(std::string& error,F action) {
    try { action(); error.clear(); return true; }
    catch(const std::exception&) { error="JSON 配置格式、类型或版本无效。"; return false; }
}
Json search_json(const SearchOptions& s) {
    Json out={{"mode",s.mode},{"state",s.state},{"difficulty",s.difficulty},{"distance",s.distance},
        {"result_limit",s.result_limit},{"available_slots",s.available_slots},
        {"near",{{"enabled",s.use_near},{"key",s.near_key},{"value",s.near_value}}},
        {"string_filters",Json::array()},{"numerical_filters",Json::array()}};
    for(const auto& f:s.string_filters) out["string_filters"].push_back({{"enabled",f.enabled},{"key",f.key},{"comparison",f.comparison},{"value",f.value}});
    for(const auto& f:s.numerical_filters) out["numerical_filters"].push_back({{"enabled",f.enabled},{"key",f.key},{"comparison",f.comparison},{"value",f.value}});
    return out;
}
void read_search(const Json& j,SearchOptions& s) {
    require(j.is_object());
    field(j,"mode",s.mode); field(j,"state",s.state); field(j,"difficulty",s.difficulty);
    field(j,"distance",s.distance); field(j,"result_limit",s.result_limit); field(j,"available_slots",s.available_slots);
    if(j.contains("near")) { const auto& n=j.at("near"); field(n,"enabled",s.use_near); field(n,"key",s.near_key); field(n,"value",s.near_value); }
    const auto filters=[&](const char* name,auto& list) {
        if(!j.contains(name)) return;
        const auto& rows=j.at(name); require(rows.is_array() && rows.size()<=32);
        for(const auto& row:rows) {
            typename std::decay_t<decltype(list)>::value_type f;
            field(row,"enabled",f.enabled); field(row,"key",f.key); field(row,"comparison",f.comparison); field(row,"value",f.value);
            list.push_back(std::move(f));
        }
    };
    filters("string_filters",s.string_filters); filters("numerical_filters",s.numerical_filters);
}
void strings(const Json& j,const char* name,std::vector<std::string>& value,std::size_t maximum) {
    if(!j.contains(name)) return;
    require(j.at(name).is_array() && j.at(name).size()<=maximum);
    value=j.at(name).get<std::vector<std::string>>();
}
std::string dump(Json root) { return root.dump(2)+'\n'; }
}
std::string config_json(const FilterConfig& v,const std::string& source) {
    auto j=header("screening"); j["source_config"]=source; j["search"]=search_json(v.search); j["verify_entry"]=v.verify_entry;
    j["display"]={{"campaign_filter",static_cast<int>(v.display.campaign_filter)},{"state",v.display.state},
        {"difficulty",v.display.difficulty},{"hide_invalid_counts",v.hide_invalid_counts},{"keyword",v.keyword}};
    j["fetch_server_data"]=v.fetch_server_data;j["hide_without_server_data"]=v.hide_without_server_data;
    j["type_filters"]={{"enabled",v.type_filters_enabled},{"rules",Json::array()}};
    for(const auto& r:v.type_filters)j["type_filters"]["rules"].push_back({{"type",static_cast<int>(r.type)},{"enabled",r.enabled},{"text",r.text}});
    return dump(j);
}
bool parse_config_json(const std::string& text,FilterConfig& v,std::string& error,std::string* source) {
    return parse(error,[&] { const auto j=document(text,"screening"); FilterConfig loaded; std::string origin;
        field(j,"source_config",origin); field(j,"verify_entry",loaded.verify_entry); read_search(j.at("search"),loaded.search);
        field(j,"fetch_server_data",loaded.fetch_server_data);field(j,"hide_without_server_data",loaded.hide_without_server_data);
        if(j.contains("type_filters")){const auto& t=j.at("type_filters");field(t,"enabled",loaded.type_filters_enabled);
            if(t.contains("rules")){require(t.at("rules").is_array() && t.at("rules").size()<=128);
                for(const auto& r:t.at("rules")){TypedFilterRule rule;int type=0;field(r,"type",type);require(type>=0 && type<=2);rule.type=static_cast<FilterType>(type);
                    field(r,"enabled",rule.enabled);field(r,"text",rule.text);loaded.type_filters.push_back(std::move(rule));}}}
        if(j.contains("display")) { const auto& d=j.at("display"); int campaign=0; field(d,"campaign_filter",campaign);
            loaded.display.campaign_filter=static_cast<CampaignFilter>(campaign); field(d,"state",loaded.display.state);
            field(d,"difficulty",loaded.display.difficulty); field(d,"hide_invalid_counts",loaded.hide_invalid_counts); field(d,"keyword",loaded.keyword); }
        v=std::move(loaded); if(source) *source=std::move(origin);
    });
}
std::string config_json(const WindowGeometry& v) {
    auto j=header("window"); j["position"]={v.x,v.y}; j["size"]={v.width,v.height}; j["maximized"]=v.maximized; return dump(j);
}
bool parse_config_json(const std::string& text,WindowGeometry& v,std::string& error) {
    return parse(error,[&] { const auto j=document(text,"window"); WindowGeometry loaded;
        const auto position=j.at("position").get<std::array<float,2>>(), size=j.at("size").get<std::array<float,2>>();
        loaded.x=position[0]; loaded.y=position[1]; loaded.width=size[0]; loaded.height=size[1]; field(j,"maximized",loaded.maximized); v=loaded;
    });
}
std::string config_json(const AppSettings& v) {
    auto j=header("settings");
    j["hotkey"]={{"key",v.hotkey.key},{"control",v.hotkey.control},{"alt",v.hotkey.alt},{"shift",v.hotkey.shift}};
    j["show_debug"]=v.show_debug; j["double_click_join"]=v.double_click_join; j["list_page_size"]=v.list_page_size;
    j["background_running"]=v.background_running; j["background_compact"]=v.background_compact;
    j["debug_log_lines"]=v.debug_log_lines;
    j["server_rate_limit_threshold"]=v.server_rate_limit_threshold;
    j["server_fetch_attempts"]=v.server_fetch_attempts;
    const auto& m=v.matching;
    j["matching"]={{"candidate_seconds",m.candidate_seconds},{"connect_seconds",m.connect_seconds},{"loading_seconds",m.loading_seconds},
        {"quality_seconds",m.quality_seconds},{"cooldown_seconds",m.cooldown_seconds},{"max_ping_ms",m.max_ping_ms},
        {"max_loss_percent",m.max_loss_percent},{"max_choke_percent",m.max_choke_percent}};
    j["host_quality_seconds"]=v.host_quality_seconds; j["timezone_offset_minutes"]=v.timezone_offset_minutes;
    j["matching_panes"]=v.matching_panes; j["server_panes"]=v.server_panes;
    j["matching_left_panes"]=v.matching_left_panes; j["channel_panes"]=v.channel_panes;
    j["hosting_panes"]=v.hosting_panes; j["hosting_left_panes"]=v.hosting_left_panes;
    j["channel_list_ratio"]=v.channel_list_ratio;
    j["channel_details_ratio"]=v.channel_details_ratio;
    j["room_width_ratio"]=v.room_width_ratio; j["room_players_ratio"]=v.room_players_ratio;
    j["compact_position"]={{"preset",v.compact_placement.preset},{"x",v.compact_placement.x},{"y",v.compact_placement.y}};
    return dump(j);
}
bool parse_config_json(const std::string& text,AppSettings& v,std::string& error) {
    return parse(error,[&] { const auto j=document(text,"settings"); AppSettings loaded;
        const auto& h=j.at("hotkey"); field(h,"key",loaded.hotkey.key); field(h,"control",loaded.hotkey.control); field(h,"alt",loaded.hotkey.alt); field(h,"shift",loaded.hotkey.shift);
        field(j,"show_debug",loaded.show_debug); field(j,"double_click_join",loaded.double_click_join); field(j,"list_page_size",loaded.list_page_size);
        field(j,"background_running",loaded.background_running); field(j,"background_compact",loaded.background_compact);
        if(!loaded.background_running) loaded.background_compact=false;
        field(j,"debug_log_lines",loaded.debug_log_lines);
        field(j,"server_rate_limit_threshold",loaded.server_rate_limit_threshold);
        field(j,"server_fetch_attempts",loaded.server_fetch_attempts);
        if(j.contains("matching")) { const auto& m=j.at("matching");
            field(m,"candidate_seconds",loaded.matching.candidate_seconds); field(m,"connect_seconds",loaded.matching.connect_seconds);
            field(m,"loading_seconds",loaded.matching.loading_seconds); field(m,"quality_seconds",loaded.matching.quality_seconds);
            field(m,"cooldown_seconds",loaded.matching.cooldown_seconds); field(m,"max_ping_ms",loaded.matching.max_ping_ms);
            field(m,"max_loss_percent",loaded.matching.max_loss_percent); field(m,"max_choke_percent",loaded.matching.max_choke_percent); }
        field(j,"host_quality_seconds",loaded.host_quality_seconds); field(j,"timezone_offset_minutes",loaded.timezone_offset_minutes);
        field(j,"matching_panes",loaded.matching_panes); field(j,"server_panes",loaded.server_panes);
        field(j,"matching_left_panes",loaded.matching_left_panes); field(j,"channel_panes",loaded.channel_panes);
        field(j,"hosting_panes",loaded.hosting_panes); field(j,"hosting_left_panes",loaded.hosting_left_panes);
        field(j,"channel_list_ratio",loaded.channel_list_ratio);
        field(j,"channel_details_ratio",loaded.channel_details_ratio);
        field(j,"room_width_ratio",loaded.room_width_ratio); field(j,"room_players_ratio",loaded.room_players_ratio);
        if(j.contains("compact_position")) { const auto& p=j.at("compact_position");
            field(p,"preset",loaded.compact_placement.preset); field(p,"x",loaded.compact_placement.x); field(p,"y",loaded.compact_placement.y); }
        v=loaded;
    });
}
std::string config_json(const MatchProfile& v) {
    auto j=header("matching"); j["search"]=search_json(v.search); j["campaigns"]=v.campaigns;
    j["auto_join"]=v.auto_join; j["compact_on_match"]=v.compact_on_match; j["auto_close"]=v.auto_close; return dump(j);
}
bool parse_config_json(const std::string& text,MatchProfile& v,std::string& error) {
    return parse(error,[&] { const auto j=document(text,"matching"); MatchProfile loaded;
        read_search(j.at("search"),loaded.search); strings(j,"campaigns",loaded.campaigns,256); field(j,"auto_join",loaded.auto_join);
        field(j,"compact_on_match",loaded.compact_on_match); field(j,"auto_close",loaded.auto_close); v=std::move(loaded);
    });
}
std::string config_json(const HostProfile& v) {
    auto j=header("hosting"); j["mode"]=v.mode; j["difficulty"]=v.difficulty; j["host_campaign"]=v.host_campaign;
    j["server_type"]=v.server_type; j["chapter"]=v.chapter; j["server_source"]=v.server_source;
    j["auto_close"]=v.auto_close; j["observe_quality"]=v.observe_quality;
    j["servers"]={{"group",v.group_servers},{"internet",v.other_servers[0]},{"history",v.other_servers[1]},{"favorites",v.other_servers[2]}};
    return dump(j);
}
bool parse_config_json(const std::string& text,HostProfile& v,std::string& error) {
    return parse(error,[&] { const auto j=document(text,"hosting"); HostProfile loaded;
        field(j,"mode",loaded.mode); field(j,"difficulty",loaded.difficulty); loaded.host_campaign=j.at("host_campaign").get<std::string>();
        field(j,"server_type",loaded.server_type); field(j,"chapter",loaded.chapter); field(j,"server_source",loaded.server_source);
        field(j,"auto_close",loaded.auto_close); field(j,"observe_quality",loaded.observe_quality);
        if(j.contains("servers")) { const auto& s=j.at("servers"); strings(s,"group",loaded.group_servers,5000);
            strings(s,"internet",loaded.other_servers[0],5000); strings(s,"history",loaded.other_servers[1],5000); strings(s,"favorites",loaded.other_servers[2],5000); }
        v=std::move(loaded);
    });
}
std::string config_json(const GroupFilters& v) {
    auto j=header("server_filters"); j["keyword_rules"]={{"enabled",v.use_keywords},{"whitelist",v.keyword_whitelist},{"items",v.keywords}};
    j["ip_rules"]={{"enabled",v.use_ips},{"whitelist",v.whitelist},{"items",v.ip_list}};
    j["mode"]=v.mode; j["difficulty"]=v.difficulty; j["name"]=v.name; j["map"]=v.map; j["map_filter"]=static_cast<int>(v.map_filter); return dump(j);
}
bool parse_config_json(const std::string& text,GroupFilters& v,std::string& error) {
    return parse(error,[&] { const auto j=document(text,"server_filters"); GroupFilters loaded;
        const auto rules=[&](const char* name,bool ip) { if(!j.contains(name)) return; const auto& r=j.at(name);
            field(r,"enabled",ip?loaded.use_ips:loaded.use_keywords); field(r,"whitelist",ip?loaded.whitelist:loaded.keyword_whitelist);
            std::vector<std::string> values; strings(r,"items",values,128);
            for(auto& rule:values) require(add_group_rule(ip?loaded.ip_list:loaded.keywords,std::move(rule),ip,error)); };
        rules("keyword_rules",false); rules("ip_rules",true); field(j,"mode",loaded.mode); field(j,"difficulty",loaded.difficulty);
        field(j,"name",loaded.name); field(j,"map",loaded.map); int map=0; field(j,"map_filter",map); require(map>=0 && map<=4);
        loaded.map_filter=static_cast<CampaignFilter>(map); v=std::move(loaded);
    });
}
}
