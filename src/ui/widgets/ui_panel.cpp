#include "ui/widgets/ui_panel.h"
#include <imgui_internal.h>
#include <algorithm>

namespace lobbyscreening::ui_panel {
ImVec2 CompactPosition(ImVec2 display,ImVec2 size,float margin,const CompactPlacement& placement) {
    const float right=(std::max)(margin,display.x-margin-size.x),bottom=(std::max)(margin,display.y-margin-size.y);
    ImVec2 position(static_cast<float>(placement.x),static_cast<float>(placement.y));
    if(placement.preset>=0 && placement.preset<=8) {
        const float xs[]={margin,(margin+right)*.5f,right},ys[]={margin,(margin+bottom)*.5f,bottom};
        position={xs[placement.preset%3],ys[placement.preset/3]};
    }
    position.x=(std::clamp)(position.x,margin,right); position.y=(std::clamp)(position.y,margin,bottom);
    return position;
}
void BeginCompact(const char* title, CompactState& state, float width, float scale, bool reset,const CompactPlacement& placement,bool* open) {
    const auto display=ImGui::GetIO().DisplaySize;
    const auto& style=ImGui::GetStyle();
    const float margin=(std::min)(12*scale,(std::min)(display.x,display.y)*.02f);
    const float title_height=ImGui::GetFontSize()+style.FramePadding.y*2;
    const float actions=(std::max)(ImGui::GetFrameHeight(),state.action_height*scale)+style.ItemSpacing.y;
    const float maximum=(std::max)(1.0f,display.y-margin*2);
    const float body=state.reserved_height*scale;
    const ImVec2 size((std::min)(width,display.x-margin*2),
        (std::min)(maximum,body+title_height+style.WindowPadding.y*2+actions));
    auto* previous=ImGui::FindWindowByName(title);
    ImVec2 position=CompactPosition(display,size,margin,placement);
    if(!reset && previous) position=previous->Pos;
    position.x=(std::clamp)(position.x,margin,(std::max)(margin,display.x-margin-size.x));
    position.y=(std::clamp)(position.y,margin,(std::max)(margin,display.y-margin-size.y));
    // ImGui's default clamp only keeps the title bar on screen. Calculate the
    // entire upcoming size here, so a longer candidate cannot hide its buttons.
    ImGui::SetNextWindowPos(position);
    ImGui::SetNextWindowSize(size);
    ImGui::Begin(title,open,ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar);
    ImGui::BeginChild("compact_body",ImVec2(0,-actions),false);
}
void EndCompactBody(CompactState& state) {
    state.content_height=(std::max)(ImGui::GetTextLineHeight(),ImGui::GetCursorPosY());
    ImGui::EndChild();
}
void EndCompact() { ImGui::End(); }
}
