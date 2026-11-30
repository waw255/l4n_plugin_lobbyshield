#include "ui/theme/theme.h"
#include "ui/theme/ui_theme.h"
#include <imgui.h>
#include <cassert>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <windows.h>
using namespace lobbyscreening;
int main() {
    const auto directory=std::filesystem::temp_directory_path()/(L"LobbyTheme-"+std::to_wstring(GetCurrentProcessId()));
    const auto path=directory/L"中文配色.json";
    ImGui::CreateContext();
    const auto initial=ui_theme::preset(0);
    assert(initial.colors.size()>ImGuiCol_COUNT);
    for(int i=0;i<ImGuiCol_COUNT;++i) assert(initial.colors.count(ImGui::GetStyleColorName(i)));
    std::string error; ThemeConfig loaded;
    for(int preset=0;preset<5;++preset) {
        auto t=ui_theme::preset(preset); t.colors["WindowBg"][3]=.47f;
        t.background="user/theme/images/背景.png"; t.image_opacity=.31f; t.image_fit=BackgroundFit::Contain;
        assert(valid_theme(t) && save_theme(path,t,error) && load_theme(path,loaded,error));
        assert(loaded.colors==t.colors && loaded.background==t.background && loaded.image_fit==t.image_fit);
        ui_theme::apply(loaded); assert(ImGui::GetStyle().Colors[ImGuiCol_WindowBg].w==.47f);
    }
    ui_theme::apply(ui_theme::preset(2)); assert(ui_theme::preset(0).colors==initial.colors); // Presets never inherit the active custom palette.
    const auto selected=directory/L"delete-me.json",current=directory/L"current.json";
    assert(save_theme(current,initial,error));
    assert(save_theme(selected,loaded,error,SaveMode::Deferred));
    assert(delete_theme(selected,error) && !std::filesystem::exists(selected));
    ThemeConfig kept; assert(load_theme(current,kept,error) && kept.colors==initial.colors);
    assert(!delete_theme(selected,error));
    assert(save_theme(selected,loaded,error) && std::filesystem::exists(selected));
    auto broken=loaded;
    broken.colors["Text"][0]=std::numeric_limits<float>::quiet_NaN(); assert(!save_theme(path,broken,error));
    broken=loaded; broken.background="../outside.png"; assert(!valid_theme(broken));
    broken.background="C:/outside.png"; assert(!valid_theme(broken));
    broken=loaded; broken.image_fit=static_cast<BackgroundFit>(99); assert(!valid_theme(broken));
    { std::ofstream(path)<<"{\"schema\":2,\"type\":\"theme\"}"; } assert(!load_theme(path,loaded,error));
    auto p=background_placement(200,100,100,100,BackgroundFit::Cover); assert(p.width==200 && p.height==100 && p.x==-50);
    p=background_placement(200,100,100,100,BackgroundFit::Contain); assert(p.width==100 && p.height==50 && p.y==25);
    p=background_placement(200,100,100,100,BackgroundFit::Stretch); assert(p.width==100 && p.height==100);
    p=background_placement(20,10,100,100,BackgroundFit::Tile); assert(p.u1==5 && p.v1==10);
    p=background_placement(20,10,100,100,BackgroundFit::Center); assert(p.x==40 && p.y==45);
    std::uint64_t id;
    assert(parse_lobby_id(" 109775241300000123 ",id) && id==109775241300000123ULL);
    for(const auto* invalid:{"","123","76561198000000000","109775241300000123x","18446744073709551616","-109775241300000123"}) assert(!parse_lobby_id(invalid,id) && !id);
    ImGui::DestroyContext(); std::filesystem::remove_all(directory);
    std::cout<<"Theme presets, complete colors, JSON round trip, alpha, image fits, validation and lobby ID parsing passed\n";
}
