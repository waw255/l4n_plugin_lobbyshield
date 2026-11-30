#include "ui/theme/theme.h"
#include "core/core.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <windows.h>

namespace lobbyscreening {
namespace {
bool valid_utf8(const std::string& value) {
    return value.find('\0')==std::string::npos && (value.empty() || MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0)>0);
}
}
BackgroundPlacement background_placement(float iw,float ih,float w,float h,BackgroundFit fit) {
    if(iw<=0 || ih<=0 || w<=0 || h<=0) return {};
    BackgroundPlacement p;
    if(fit==BackgroundFit::Stretch || fit==BackgroundFit::Tile) {
        p.width=w; p.height=h;
        if(fit==BackgroundFit::Tile) { p.u1=w/iw; p.v1=h/ih; }
    } else {
        const float scale=fit==BackgroundFit::Center?1:fit==BackgroundFit::Cover?(std::max)(w/iw,h/ih):(std::min)(w/iw,h/ih);
        p.width=iw*scale; p.height=ih*scale; p.x=(w-p.width)*.5f; p.y=(h-p.height)*.5f;
    }
    return p;
}
bool valid_theme(const ThemeConfig& t) {
    if(t.colors.size()>160 || !std::isfinite(t.image_opacity) || t.image_opacity<0 || t.image_opacity>1 ||
       static_cast<int>(t.image_fit)<0 || static_cast<int>(t.image_fit)>4 || t.background.size()>1024 || !valid_utf8(t.background)) return false;
    // Images are imported below the plugin's data directory; a shared preset
    // cannot make us load arbitrary external or parent paths.
    if(!t.background.empty()) {
        const auto p=std::filesystem::u8path(t.background);
        if(p.is_absolute() || p.has_root_name()) return false;
        for(const auto& part:p) if(part==L"..") return false;
    }
    for(const auto& [key,c]:t.colors) {
        if(key.empty() || key.size()>80 || !valid_utf8(key)) return false;
        for(float f:c) if(!std::isfinite(f) || f<0 || f>1) return false;
    }
    return true;
}
bool save_theme(const std::filesystem::path& path,const ThemeConfig& t,std::string& error,SaveMode mode) {
    if(!valid_theme(t)) { error="主题配置无效。"; return false; }
    try {
        nlohmann::json j={{"schema",1},{"type","theme"},{"colors",t.colors},
            {"background",{{"path",t.background},{"opacity",t.image_opacity},{"fit",static_cast<int>(t.image_fit)}}}};
        return write_storage_file(path,j.dump(2)+'\n',error,mode);
    } catch(const std::exception&) { error="主题保存失败。"; return false; }
}
bool load_theme(const std::filesystem::path& path,ThemeConfig& t,std::string& error) {
    std::string text; if(!read_storage_file(path,text,65536,error)) return false;
    try {
        const auto j=nlohmann::json::parse(text); ThemeConfig loaded;
        if(j.at("schema")!=1 || j.at("type")!="theme") throw std::runtime_error("schema");
        loaded.colors=j.at("colors").get<decltype(loaded.colors)>();
        if(j.contains("background")) {
            const auto& b=j.at("background"); loaded.background=b.at("path").get<std::string>();
            loaded.image_opacity=b.at("opacity").get<float>();
            if(!b.at("fit").is_number_integer()) throw std::runtime_error("fit");
            loaded.image_fit=static_cast<BackgroundFit>(b.at("fit").get<int>());
        }
        if(!valid_theme(loaded)) throw std::runtime_error("values");
        t=std::move(loaded); error.clear(); return true;
    } catch(const std::exception&) { error="主题 JSON 格式或数值无效。"; return false; }
}
bool delete_theme(const std::filesystem::path& path,std::string& error) {
    if(!flush_storage(error,path)) return false;
    std::error_code ec;
    if(!std::filesystem::remove(path,ec)) { error=ec?"配色删除失败。":"配色文件不存在。"; return false; }
    error.clear(); return true;
}
bool parse_lobby_id(const std::string& text,std::uint64_t& id) {
    id=0; const auto first=text.find_first_not_of(" \t\r\n"),last=text.find_last_not_of(" \t\r\n");
    if(first==std::string::npos) return false;
    const auto result=std::from_chars(text.data()+first,text.data()+last+1,id);
    if(result.ec!=std::errc{} || result.ptr!=text.data()+last+1 || (id>>56)!=1 || ((id>>52)&15)!=8 || !((id>>32)&0x40000) || !(id&0xffffffff)) { id=0; return false; }
    return true;
}
}
