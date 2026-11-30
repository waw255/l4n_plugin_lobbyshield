#include "ui/widgets/ui_list.h"
#include <imgui_internal.h>
#include <cassert>
#include <iostream>
using namespace lobbyscreening;
int main() {
    ListPage page;
    assert(!page.range(0,1000).controls());
    assert(!page.range(1000,1000).controls());
    auto range=page.range(1001,1000); assert(range.pages==2 && range.size()==1000);
    page.select(1); range=page.range(1001,1000); assert(range.begin==1000 && range.end==1001);
    page.select(999); range=page.range(1001,1000); assert(page.index==1 && range.size()==1);
    range=page.range(2,1000); assert(page.index==0 && !range.controls());
    page.select(2); range=page.range(10,3); assert(page.index==0 && range.end==3); // New limit resets page.
    page.select(3); range=page.range(10,3); assert(range.begin==9 && range.size()==1);

    ImGui::CreateContext(); auto& io=ImGui::GetIO(); io.IniFilename=nullptr; io.DisplaySize=ImVec2(700,480); io.DeltaTime=.08f;
    unsigned char* pixels; int width,height; io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
    bool enabled=true,disabled=false; int selected=0,activated=0; ImVec2 point; ImRect next_rect;
    ListPage browser; float browser_width=680;
    const auto frame=[&] {
        ImGui::NewFrame(); ImGui::SetNextWindowPos(ImVec2(0,0)); ImGui::SetNextWindowSize(ImVec2(browser_width,440));
        ImGui::Begin("Paged list",nullptr,ImGuiWindowFlags_NoResize);
        const auto current=browser.range(50001,1000);
        if(ImGui::BeginTable("rows",2,ImGuiTableFlags_ScrollY,ImVec2(0,ui_list::TableHeight(current)))) {
            ImGui::TableSetupColumn("Mark"); ImGui::TableSetupColumn("Name"); ImGui::TableSetupScrollFreeze(0,1); ImGui::TableHeadersRow();
            ImGui::TableNextRow(0,25); ImGui::TableSetColumnIndex(0); point=ImVec2(ImGui::GetCursorScreenPos().x+400,ImGui::GetCursorScreenPos().y+10);
            ImGui::BeginDisabled(disabled);
            const auto action=ui_list::Row(ImGui::GetCursorScreenPos(),25,false,enabled);
            selected+=action==ui_list::RowAction::Select; activated+=action==ui_list::RowAction::Activate;
            const auto vertices=ImGui::GetWindowDrawList()->VtxBuffer.Size;
            ui_list::FavoriteMark(true); assert(ImGui::GetWindowDrawList()->VtxBuffer.Size>vertices);
            ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted("server"); ImGui::EndDisabled(); ImGui::EndTable();
        }
        ui_list::Footer(browser,current); next_rect=ImGui::GetCurrentContext()->LastItemData.Rect;
        ImGui::End(); ImGui::Render();
    };
    const auto click=[&](ImVec2 at) { io.AddMousePosEvent(at.x,at.y); io.AddMouseButtonEvent(0,true); frame(); io.AddMouseButtonEvent(0,false); frame(); };
    frame(); frame(); click(point); click(point); assert(selected==1 && activated==1);
    for(int i=0;i<5;++i) frame(); enabled=false; click(point); click(point); assert(activated==1);
    for(int i=0;i<5;++i) frame(); disabled=true; const auto before=selected; click(point); click(point); assert(selected==before && activated==1);
    disabled=false; for(int i=0;i<5;++i) frame();
    io.AddMousePosEvent(point.x,point.y); io.AddMouseButtonEvent(0,true); frame();
    io.AddMousePosEvent(point.x+60,point.y); frame(); io.AddMouseButtonEvent(0,false); frame();
    assert(activated==1 && selected==before); // Drag selection does not activate a row.
    const auto footer=next_rect; click(next_rect.GetCenter()); frame();
    assert(browser.index==1 && browser.range(5001,1000).begin==1000 && next_rect.Min.y==footer.Min.y);
    for(const float width:{680.0f,400.0f,220.0f}) {
        browser_width=width; frame(); const auto position=next_rect.Min;
        for(const std::size_t index:{0u,1u,5u,20u,49u,50u}) {
            browser.select(index); frame(); assert(next_rect.Min.x==position.x && next_rect.Min.y==position.y);
        }
    }

    // Profile rows share the same double-click gate as server/lobby rows.
    int profile_select=0,profile_load=0; bool allow_profile_double=true; ImVec2 profile_point;
    const auto profile_frame=[&] {
        ImGui::NewFrame(); ImGui::SetNextWindowPos(ImVec2(0,0)); ImGui::SetNextWindowSize(ImVec2(500,300)); ImGui::Begin("Profiles");
        const auto action=ui_list::ProfileChoice("Profile",true,allow_profile_double);
        profile_select+=action==ui_list::RowAction::Select; profile_load+=action==ui_list::RowAction::Activate;
        profile_point=ImGui::GetItemRectMin(); profile_point.x+=30; profile_point.y+=10;
        ImGui::End(); ImGui::Render();
    };
    const auto profile_click=[&] { io.AddMousePosEvent(profile_point.x,profile_point.y); io.AddMouseButtonEvent(0,true); profile_frame(); io.AddMouseButtonEvent(0,false); profile_frame(); };
    profile_frame(); profile_frame(); profile_click(); profile_click(); assert(profile_select==1 && profile_load==1);
    for(int i=0;i<6;++i) profile_frame(); allow_profile_double=false;
    profile_click(); profile_click(); assert(profile_select==3 && profile_load==1);
    ImGui::DestroyContext(); std::cout<<"Pagination bounds, fixed footer navigation, font-free favorite mark and gated row double-click passed\n";
}
