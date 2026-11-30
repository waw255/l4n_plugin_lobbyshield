#include "ui/theme/theme_settings.h"
#include "ui/theme/ui_theme.h"
#include "ui/widgets/ui_text.h"
#include "ui/widgets/ui_list.h"
#include "storage/config.h"
#include <windows.h>
#include <commdlg.h>
#include <algorithm>

namespace lobbyscreening::theme_settings {
namespace {
ThemeConfig theme;
std::filesystem::path root;
std::filesystem::path delete_target;
std::vector<std::filesystem::path> files;
std::string message,name,color_query,loaded_name="深灰蓝";
int selected=-1;
std::uint64_t load_after=0;
void remember() { save_theme(root/L"local"/L"theme.json",theme,message,SaveMode::Deferred); }
void refresh() {
    files.clear(); std::error_code error; const auto directory=root/L"user"/L"theme";
    std::filesystem::create_directories(directory,error);
    if(!error) for(const auto& entry:std::filesystem::directory_iterator(directory,error)) if(entry.is_regular_file() && entry.path().extension()==L".json") files.push_back(entry.path());
    std::sort(files.begin(),files.end()); selected=files.empty()?-1:(std::clamp)(selected,0,static_cast<int>(files.size()-1));
}
void load(int index) {
    if(index<0 || index>=static_cast<int>(files.size()) || GetTickCount64()<load_after) return;
    load_after=GetTickCount64()+1000;
    ThemeConfig next;
    if(load_theme(files[index],next,message)) {
        const auto defaults=ui_theme::preset(0); for(const auto& [key,color]:defaults.colors) next.colors.try_emplace(key,color);
        theme=std::move(next); loaded_name=files[index].stem().u8string(); remember(); message="主题已加载。";
    }
}
void import_image(const std::filesystem::path& source) {
    std::error_code ec;
    if(!std::filesystem::is_regular_file(source,ec) || std::filesystem::file_size(source,ec)>64*1024*1024) { message="图片不存在或超过 64 MB。"; return; }
    const auto destination=root/L"user"/L"theme"/L"images"/(std::to_wstring(GetTickCount64())+source.extension().wstring());
    std::filesystem::create_directories(destination.parent_path(),ec);
    if(!ec) std::filesystem::copy_file(source,destination,std::filesystem::copy_options::none,ec);
    if(ec) { message="图片复制失败。"; return; }
    theme.background=destination.lexically_relative(root).generic_u8string(); remember(); message="背景已导入。";
}
}
void initialize(const std::filesystem::path& directory) {
    root=directory; theme=ui_theme::preset(0); ThemeConfig stored;
    if(load_theme(root/L"local"/L"theme.json",stored,message)) {
        for(const auto& [key,color]:theme.colors) stored.colors.try_emplace(key,color);
        theme=std::move(stored); loaded_name="上次配色";
    } else { message.clear(); remember(); }
    refresh();
}
const ThemeConfig& current() { return theme; }
void draw(bool double_click,float scale,const std::string& image_error) {
    ImGui::SeparatorText("主题配色");
    const char* presets[]={"深灰蓝","青绿","紫色","琥珀","浅色"};
    if(ImGui::BeginCombo("预设",loaded_name.c_str())) {
        for(int i=0;i<5;++i) if(ImGui::Selectable(presets[i])) { theme=ui_theme::preset(i); loaded_name=presets[i]; remember(); }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(-1); ui_text::InputTextWithHint("##theme_name","配置名",&name);
    if(ImGui::Button("保存配色")) {
        std::filesystem::path filename;
        if(!config_filename(name,filename)) message="请输入有效的配置名。";
        else if(save_theme(root/L"user"/L"theme"/filename,theme,message)) { loaded_name=name; refresh(); message="配色已保存。"; }
    }
    ImGui::SameLine(); ImGui::BeginDisabled(selected<0);
    if(ImGui::Button("加载所选")) load(selected);
    ImGui::SameLine();
    if(ImGui::Button("删除所选") && selected>=0 && selected<static_cast<int>(files.size())) { delete_target=files[selected]; ImGui::OpenPopup("删除配色"); }
    ImGui::EndDisabled();
    const auto parent_pos=ImGui::GetWindowPos(),parent_size=ImGui::GetWindowSize();
    ImGui::SetNextWindowPos(ImVec2(parent_pos.x+parent_size.x*.5f,parent_pos.y+parent_size.y*.5f),ImGuiCond_Appearing,ImVec2(.5f,.5f));
    ImGui::SetNextWindowSize(ImVec2(420*scale,0),ImGuiCond_Appearing);
    if(ImGui::BeginPopupModal("删除配色",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("删除配色“%s”？",delete_target.stem().u8string().c_str());
        if(ImGui::Button("确定要删除")) {
            if(delete_theme(delete_target,message)) { if(loaded_name==delete_target.stem().u8string()) loaded_name="自定义配色"; refresh(); message="配色已删除。"; }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(); if(ImGui::Button("不删")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PushStyleColor(ImGuiCol_FrameBg,ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    if(ImGui::BeginListBox("##theme_files",ImVec2(-1,80*scale))) {
        for(int i=0;i<static_cast<int>(files.size());++i) {
            const auto action=ui_list::ProfileChoice(files[i].stem().u8string().c_str(),selected==i,double_click);
            if(action!=ui_list::RowAction::None) selected=i;
            if(action==ui_list::RowAction::Activate) load(i);
        }
        ImGui::EndListBox();
    }
    ImGui::PopStyleColor();
    if(ImGui::CollapsingHeader("背景与透明度",ImGuiTreeNodeFlags_DefaultOpen)) {
        const char* backgrounds[]={"WindowBg","ChildBg","PopupBg"}; const char* captions[]={"窗口透明度","组件透明度","弹窗透明度"};
        for(int i=0;i<3;++i) { auto& color=theme.colors[backgrounds[i]]; if(ImGui::SliderFloat(captions[i],&color[3],0,1,"%.2f")) remember(); }
        if(ImGui::Button("选择图片")) {
            wchar_t path[32768]{}; OPENFILENAMEW dialog{sizeof(dialog)};
            dialog.hwndOwner=GetForegroundWindow(); dialog.lpstrFile=path; dialog.nMaxFile=32768;
            dialog.lpstrFilter=L"图片\0*.png;*.jpg;*.jpeg;*.bmp\0所有文件\0*.*\0";
            dialog.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
            if(GetOpenFileNameW(&dialog)) import_image(path);
        }
        ImGui::SameLine(); if(ImGui::Button("清除图片")) { theme.background.clear(); remember(); }
        int fit=static_cast<int>(theme.image_fit);
        if(ImGui::Combo("适应方式",&fit,"填充\0完整适应\0拉伸\0居中\0平铺\0")) { theme.image_fit=static_cast<BackgroundFit>(fit); remember(); }
        if(ImGui::SliderFloat("图片透明度",&theme.image_opacity,0,1,"%.2f")) remember();
        if(!theme.background.empty()) ui_text::TextWrapped("%s",theme.background.c_str());
        if(!image_error.empty()) ui_text::TextColored(ui_theme::color("Error"),"%s",image_error.c_str());
    }
    if(ImGui::CollapsingHeader("全部颜色")) {
        ImGui::SetNextItemWidth(-1); ui_text::InputTextWithHint("##color_search","搜索颜色名称",&color_query);
        for(auto& [key,color]:theme.colors) {
            const auto found=ui_theme::labels().find(key);
            const std::string caption=found==ui_theme::labels().end()?key:std::string(found->second)+" · "+key;
            if(!color_query.empty() && caption.find(color_query)==std::string::npos) continue;
            ImGui::PushID(key.c_str());
            if(ImGui::ColorEdit4(caption.c_str(),color.data(),ImGuiColorEditFlags_AlphaBar|ImGuiColorEditFlags_AlphaPreviewHalf|ImGuiColorEditFlags_DisplayHex)) { loaded_name="自定义配色"; remember(); }
            ImGui::PopID();
        }
    }
    if(!message.empty()) ui_text::TextWrapped("%s",message.c_str());
}
}
