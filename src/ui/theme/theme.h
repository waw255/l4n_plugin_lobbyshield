#pragma once
#include "storage/storage.h"
#include <array>
#include <filesystem>
#include <map>
#include <string>

namespace lobbyscreening {
using ThemeColor=std::array<float,4>;
enum class BackgroundFit { Cover, Contain, Stretch, Center, Tile };
struct ThemeConfig {
    std::map<std::string,ThemeColor> colors;
    std::string background;
    float image_opacity=.25f;
    BackgroundFit image_fit=BackgroundFit::Cover;
};
struct BackgroundPlacement { float x=0,y=0,width=0,height=0,u1=1,v1=1; };
BackgroundPlacement background_placement(float image_width,float image_height,float width,float height,BackgroundFit fit);
bool valid_theme(const ThemeConfig& theme);
bool save_theme(const std::filesystem::path& path,const ThemeConfig& theme,std::string& error,SaveMode mode=SaveMode::Immediate);
bool load_theme(const std::filesystem::path& path,ThemeConfig& theme,std::string& error);
bool delete_theme(const std::filesystem::path& path,std::string& error);
bool parse_lobby_id(const std::string& text,std::uint64_t& id);
}
