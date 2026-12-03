#include "ui/widgets/ui_help.h"
#include "ui/widgets/ui_locale.h"
#include <imgui_internal.h>
#include <cassert>
#include <cstring>
#include <iostream>
using namespace lobbyscreening;
int main() {
    ImGui::CreateContext(); ui_locale::Chinese();
    assert(!std::strcmp(ImGui::LocalizeGetMsg(ImGuiLocKey_TableSizeOne),"按内容调整此列###SizeOne"));
    assert(!std::strcmp(ImGui::LocalizeGetMsg(ImGuiLocKey_TableSizeAllDefault),"恢复默认列宽###SizeAll"));
    auto& io=ImGui::GetIO(); io.IniFilename=nullptr; io.DisplaySize={800,600}; io.DeltaTime=1.f/60;
    unsigned char* pixels; int width,height; io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
    ui_help::State state; state.random=1234;
    const auto frame=[&] {
        ImGui::NewFrame(); ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize({640,400});
        ImGui::Begin("main",nullptr,ImGuiWindowFlags_NoMove);
        ui_help::TitleButton({560,5},20,1,state); ImGui::End(); ImGui::Render();
    };
    const auto click=[&](ImVec2 point) { io.AddMousePosEvent(point.x,point.y); io.AddMouseButtonEvent(0,true); frame(); io.AddMouseButtonEvent(0,false); frame(); frame(); };
    frame(); frame(); frame(); click({570,15}); assert(state.open && state.selected>=0);
    const auto first=state.selected;
    auto* help=ImGui::FindWindowByName("使用小贴士###LobbyHelp"); assert(help && help->Active);
    const auto original_height=help->Size.y;
    for(int i=0;i<12;++i) {
        const auto previous=state.selected; click({570,15}); assert(state.open && state.selected!=previous && help->Size.y==original_height);
    }
    assert(state.selected>=0 && first>=0);
    const ImVec2 close(help->Pos.x+help->Size.x*.5f,help->Pos.y+help->Size.y-12-17);
    click(close); assert(!state.open);
    click({570,15}); assert(state.open);
    io.DisplaySize={500,280}; frame(); frame();
    assert(help->Pos.x>=0 && help->Pos.y>=0 && help->Pos.x+help->Size.x<=io.DisplaySize.x && help->Pos.y+help->Size.y<=io.DisplaySize.y);
    ImGui::DestroyContext();
    std::cout<<"Chinese table actions, refreshing help cards, fixed close button and viewport fit passed\n";
}
