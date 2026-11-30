#include "ui/theme/ui_theme.h"
#include <algorithm>

namespace lobbyscreening::ui_theme {
namespace {
std::map<std::string,ThemeColor> semantic={
    {"Success",{.45f,.87f,.65f,1}}, {"Warning",{1,.78f,.35f,1}}, {"Error",{1,.42f,.38f,1}},
    {"Info",{.65f,.82f,.95f,1}}, {"Muted",{.65f,.68f,.72f,1}}, {"Chip",{.39f,.40f,.42f,.86f}},
    {"ChipSelected",{.24f,.49f,.66f,1}}, {"ProfileSelected",{.36f,.36f,.36f,1}},
    {"ProfileHovered",{.44f,.44f,.44f,1}}, {"ProfileActive",{.5f,.5f,.5f,1}},
    {"Favorite",{1,.8f,.25f,1}}, {"MatchCurrent",{.45f,.87f,1,1}}, {"MatchBlocked",{1,.48f,.44f,1}},
    {"ActionBorder",{1,.8f,.25f,1}}, {"QualityCard",{.18f,.20f,.22f,.75f}},
    {"Sidebar",{.22f,.22f,.22f,1}}, {"SidebarSelected",{.26f,.43f,.57f,1}}
};
ThemeColor array(ImVec4 c) { return {c.x,c.y,c.z,c.w}; }
}
ThemeConfig preset(int index) {
    ImGuiStyle style; ImGui::StyleColorsDark(&style);
    if(index==4) ImGui::StyleColorsLight(&style);
    ThemeConfig t;
    // Explicit keys cover every ImGui color, including tables, selection,
    // scrollbars, popup dimming, disabled text and alpha channels.
    for(int i=0;i<ImGuiCol_COUNT;++i) t.colors[ImGui::GetStyleColorName(i)]=array(style.Colors[i]);
    const auto set=[&](ImGuiCol color,ThemeColor value) { t.colors[ImGui::GetStyleColorName(color)]=value; };
    set(ImGuiCol_ModalWindowDimBg,{0,0,0,.4f});
    set(ImGuiCol_Tab,{.25f,.26f,.28f,1}); set(ImGuiCol_TabUnfocused,{.25f,.26f,.28f,1});
    set(ImGuiCol_TabHovered,{.37f,.44f,.51f,1}); set(ImGuiCol_TabActive,{.27f,.48f,.66f,1}); set(ImGuiCol_TabUnfocusedActive,{.27f,.48f,.66f,1});
    for(const auto& [key,c]:semantic) t.colors[key]=c;
    // Reset semantic values independently of whichever custom theme is active.
    const ThemeColor good{.45f,.87f,.65f,1},warn{1,.78f,.35f,1},bad{1,.42f,.38f,1},info{.65f,.82f,.95f,1};
    t.colors["Success"]=good; t.colors["Warning"]=warn; t.colors["Error"]=bad; t.colors["Info"]=info;
    t.colors["Chip"]={.39f,.40f,.42f,.86f}; t.colors["ChipSelected"]={.24f,.49f,.66f,1};
    t.colors["ProfileSelected"]={.36f,.36f,.36f,1}; t.colors["ProfileHovered"]={.44f,.44f,.44f,1}; t.colors["ProfileActive"]={.5f,.5f,.5f,1};
    t.colors["Muted"]={.65f,.68f,.72f,1}; t.colors["Favorite"]={1,.8f,.25f,1}; t.colors["ActionBorder"]={1,.8f,.25f,1};
    t.colors["MatchCurrent"]={.45f,.87f,1,1}; t.colors["MatchBlocked"]=bad; t.colors["QualityCard"]={.18f,.20f,.22f,.75f};
    t.colors["Sidebar"]={.22f,.22f,.22f,1}; t.colors["SidebarSelected"]={.26f,.43f,.57f,1};
    if(index>=1 && index<=3) {
        const ThemeColor accent=index==1?ThemeColor{.16f,.65f,.48f,1}:index==2?ThemeColor{.57f,.42f,.82f,1}:ThemeColor{.80f,.52f,.18f,1};
        set(ImGuiCol_FrameBg,{accent[0]*.35f,accent[1]*.35f,accent[2]*.35f,.75f});
        set(ImGuiCol_FrameBgHovered,{accent[0]*.7f,accent[1]*.7f,accent[2]*.7f,.8f});
        set(ImGuiCol_SliderGrabActive,accent);
        for(auto id:{ImGuiCol_Button,ImGuiCol_Header,ImGuiCol_FrameBgActive,ImGuiCol_TabActive,ImGuiCol_TabUnfocusedActive,ImGuiCol_TitleBgActive,ImGuiCol_SliderGrab,ImGuiCol_PlotHistogram,ImGuiCol_CheckMark}) {
            auto c=accent; if(id==ImGuiCol_Button || id==ImGuiCol_Header) c[3]=.65f; set(id,c);
        }
        for(auto id:{ImGuiCol_ButtonHovered,ImGuiCol_HeaderHovered,ImGuiCol_TabHovered,ImGuiCol_ButtonActive,ImGuiCol_HeaderActive}) { auto c=accent; for(int k=0;k<3;++k)c[k]=(std::min)(1.0f,c[k]*1.15f); set(id,c); }
        t.colors["Info"]=accent; t.colors["MatchCurrent"]=accent; t.colors["ActionBorder"]=accent; t.colors["ChipSelected"]=accent; t.colors["SidebarSelected"]=accent;
    }
    if(index==4) {
        t.colors["Success"]={.08f,.45f,.22f,1}; t.colors["Warning"]={.6f,.35f,.03f,1}; t.colors["Error"]={.8f,.10f,.1f,1};
        t.colors["Info"]={.1f,.35f,.6f,1}; t.colors["Muted"]={.4f,.42f,.45f,1}; t.colors["Chip"]={.72f,.74f,.77f,.9f};
        t.colors["ProfileSelected"]={.65f,.73f,.83f,1}; t.colors["ProfileHovered"]={.77f,.81f,.86f,1}; t.colors["ProfileActive"]={.6f,.7f,.82f,1};
        t.colors["Sidebar"]={.84f,.86f,.88f,1}; t.colors["SidebarSelected"]={.6f,.74f,.87f,1};
        t.colors["QualityCard"]={.7f,.74f,.78f,.7f}; t.colors["MatchCurrent"]={.08f,.4f,.68f,1}; t.colors["MatchBlocked"]={.78f,.12f,.12f,1};
    }
    return t;
}
void apply(const ThemeConfig& theme) {
    for(int i=0;i<ImGuiCol_COUNT;++i) {
        const auto it=theme.colors.find(ImGui::GetStyleColorName(i));
        if(it!=theme.colors.end()) { const auto& c=it->second; ImGui::GetStyle().Colors[i]={c[0],c[1],c[2],c[3]}; }
    }
    for(auto& [key,c]:semantic) { const auto it=theme.colors.find(key); if(it!=theme.colors.end()) c=it->second; }
}
ImVec4 color(const char* key) {
    const auto it=semantic.find(key); if(it==semantic.end()) return ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const auto& c=it->second; return {c[0],c[1],c[2],c[3]};
}
const std::map<std::string,const char*>& labels() {
    static const std::map<std::string,const char*> names={
        {"Text","文字"},{"TextDisabled","次要文字"},{"WindowBg","窗口背景"},{"ChildBg","组件背景"},{"PopupBg","弹窗背景"},{"Border","边框"},
        {"Button","按钮"},{"ButtonHovered","按钮悬停"},{"ButtonActive","按钮按下"},{"Header","选中行"},{"HeaderHovered","行悬停"},{"HeaderActive","行按下"},
        {"FrameBg","输入框"},{"FrameBgHovered","输入框悬停"},{"FrameBgActive","输入框激活"},{"TextSelectedBg","划词背景"},{"Tab","未选标签"},{"TabActive","当前标签"},
        {"TitleBg","标题栏"},{"TitleBgActive","激活标题栏"},{"CheckMark","勾选标记"},{"Success","正常 / 成功"},{"Warning","警告"},{"Error","错误"},{"Info","信息强调"},
        {"Muted","未获取 / 灰字"},{"Chip","灰色气泡"},{"ChipSelected","选中气泡"},{"Favorite","收藏标记"},{"MatchCurrent","当前匹配大厅"},{"MatchBlocked","临时黑名单大厅"},
        {"ActionBorder","关键按钮动画"},{"ProfileSelected","配置选中"},{"ProfileHovered","配置悬停"},{"ProfileActive","配置按下"},{"QualityCard","网络信息卡"},
        {"Sidebar","菜单按钮"},{"SidebarSelected","选中菜单"}
    }; return names;
}
}
