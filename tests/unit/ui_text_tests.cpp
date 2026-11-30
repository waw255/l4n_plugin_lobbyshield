#include "ui/widgets/ui_text.h"
#include "ui/widgets/ui_tabs.h"
#include <imgui_internal.h>
#include <cassert>
#include <iostream>
using namespace lobbyscreening;
int main() {
    ImGui::CreateContext(); auto& io=ImGui::GetIO(); io.IniFilename=nullptr;
    io.DisplaySize=ImVec2(800,600); io.DeltaTime=1.0f/60;
    unsigned char* pixels; int width,height; io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
    std::string clipboard,edit="原来的配置",message="大厅 ID 中文 109775241234567890";
    const std::string multiline="中文字段：123\n第二行：test";
    io.ClipboardUserData=&clipboard;
    io.GetClipboardTextFn=[](void* user)->const char* { return static_cast<std::string*>(user)->c_str(); };
    io.SetClipboardTextFn=[](void* user,const char* text) { *static_cast<std::string*>(user)=text; };
    ImRect readonly_rect,edit_rect,multiline_rect;
    bool submitted = false;
    const auto frame=[&] {
        ImGui::NewFrame(); ImGui::SetNextWindowPos(ImVec2(0,0)); ImGui::SetNextWindowSize(ImVec2(640,400));
        ImGui::Begin("Copy and paste",nullptr,ImGuiWindowFlags_NoResize);
        ui_text::TextColored(ImVec4(.8f,.1f,.2f,1),"%s",message.c_str()); readonly_rect=ImRect(ImGui::GetItemRectMin(),ImGui::GetItemRectMax());
        ImGui::SetNextItemWidth(480); if (ui_text::InputText("输入",&edit,ImGuiInputTextFlags_EnterReturnsTrue)) submitted=true;
        edit_rect=ImRect(ImGui::GetItemRectMin(),ImGui::GetItemRectMax());
        ui_text::TextWrapped("%s",multiline.c_str()); multiline_rect=ImRect(ImGui::GetItemRectMin(),ImGui::GetItemRectMax());
        ImGui::End(); ImGui::Render();
    };
    const auto click=[&](const ImVec2& point,int button=0) { io.AddMousePosEvent(point.x,point.y); io.AddMouseButtonEvent(button,true); frame(); io.AddMouseButtonEvent(button,false); frame(); };
    const auto chord=[&](ImGuiKey key) { io.AddKeyEvent(ImGuiMod_Ctrl,true); io.AddKeyEvent(key,true); frame(); io.AddKeyEvent(key,false); io.AddKeyEvent(ImGuiMod_Ctrl,false); frame(); };
    frame(); click(readonly_rect.GetCenter()); chord(ImGuiKey_A); chord(ImGuiKey_C);
    assert(clipboard==message); // UTF-8 read-only values use real text selection.
    click(edit_rect.GetCenter()); chord(ImGuiKey_A);
    clipboard="新的配置 中文";
    click(edit_rect.GetCenter(),1);
    auto& popups=ImGui::GetCurrentContext()->OpenPopupStack; assert(!popups.empty() && popups.back().Window);
    auto* popup=popups.back().Window;
    const ImVec2 paste(popup->Pos.x+30,popup->Pos.y+popup->WindowPadding.y+(popup->Size.y-popup->WindowPadding.y*2)*5/6);
    click(paste); frame();
    assert(edit=="新的配置 中文" && !submitted); // Paste replaces the UTF-8 selection without submitting.
    message="alpha beta gamma"; frame();
    const float y=readonly_rect.GetCenter().y;
    const float x=readonly_rect.Min.x+ImGui::CalcTextSize("alpha ").x;
    io.AddMousePosEvent(x,y); io.AddMouseButtonEvent(0,true); frame();
    io.AddMousePosEvent(x+ImGui::CalcTextSize("beta").x,y); frame();
    io.AddMouseButtonEvent(0,false); frame(); chord(ImGuiKey_C);
    assert(clipboard=="beta");
    click(readonly_rect.GetCenter(),1); frame();
    const auto selection_color=ImGui::GetStyleColorVec4(ImGuiCol_TextSelectedBg);
    auto retained_color=selection_color; retained_color.w=(std::min)(.38f,retained_color.w);
    const auto* source_window=ImGui::FindWindowByName("Copy and paste");
    int highlight_vertices=0;
    for(const auto& vertex:source_window->DrawList->VtxBuffer) highlight_vertices+=vertex.col==ImGui::ColorConvertFloat4ToU32(retained_color);
    assert(highlight_vertices>=4); // Selection stays marked after right-click moves focus into the menu.
    click(ImVec2(630,390));
    click(multiline_rect.GetCenter()); chord(ImGuiKey_A); chord(ImGuiKey_C);
    assert(clipboard==multiline);
    click(readonly_rect.GetCenter(),1); frame();
    assert(!popups.empty() && popups.back().Window);
    int white=0,red=0;
    for(const auto& vertex:popups.back().Window->DrawList->VtxBuffer) {
        white+=(vertex.col&0xffffff)==0xffffff;
        red+=(vertex.col&0xffffff)==(ImGui::ColorConvertFloat4ToU32(ImVec4(.8f,.1f,.2f,1))&0xffffff);
    }
    assert(white>6 && red==0); // Context-menu text must not inherit the source color.
    click(ImVec2(630,390));
    const char* sources[]={"Steam group","Internet","History","Favorites"};
    int source=3,last_seen=-1;
    const auto tabs_frame=[&] {
        ImGui::NewFrame(); ImGui::SetNextWindowPos(ImVec2(0,0)); ImGui::SetNextWindowSize(ImVec2(640,400));
        ImGui::Begin("Server sources");
        ui_tabs::SelectionTabs("sources",source,last_seen,sources,4);
        ImGui::End(); ImGui::Render();
    };
    // A profile loaded before the first frame or while another tab is active
    // must retain its source, including the frame before ImGui selects that tab.
    for(const int requested:{3,1,2,0,3}) {
        source=requested;
        for(int i=0;i<3;++i) { tabs_frame(); assert(source==requested && last_seen==requested); }
        const auto* tab_bar=ImGui::GetCurrentContext()->TabBars.GetByIndex(0);
        assert(tab_bar && tab_bar->Tabs.Size==4);
        assert(tab_bar->SelectedTabId==tab_bar->Tabs[requested].ID);
    }
    ImGui::DestroyContext();
    std::cout<<"Read-only Unicode selection, drag-copy and context-menu paste passed without touching the OS clipboard\n";
}
