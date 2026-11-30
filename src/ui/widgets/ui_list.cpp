#include "ui/widgets/ui_list.h"
#include "ui/widgets/ui_text.h"
#include "ui/theme/ui_theme.h"
#include <imgui_internal.h>
#include <cmath>
#include <vector>

namespace lobbyscreening::ui_list {
void BufferedClipper::Begin(int count) { count_=count; submitted_=0; clipper_.Begin(count); }
bool BufferedClipper::Step() {
    if(!clipper_.Step()) return false;
    DisplayStart=(std::max)(clipper_.DisplayStart,submitted_);
    DisplayEnd=(std::min)(count_,clipper_.DisplayEnd+2);
    // Tell ImGui about the pre-rendered rows, including its height-measurement
    // pass, so the next range and final scroll extent remain exact.
    clipper_.DisplayEnd=DisplayEnd; submitted_=DisplayEnd;
    return true;
}
void Chips(const std::vector<std::string>& labels) {
    const float full=ImGui::GetContentRegionAvail().x;
    for(std::size_t i=0;i<labels.size();++i) {
        ImGui::PushID(static_cast<int>(i));
        const auto& label=labels[i]; const float inset=ImGui::GetStyle().FramePadding.x*2;
        const float wrap=(std::max)(1.0f,full-inset*2);
        const auto text_size=ImGui::CalcTextSize(label.c_str(),nullptr,false,wrap);
        const float width=(std::min)(full,text_size.x+inset*2),height=text_size.y+ImGui::GetStyle().FramePadding.y*2;
        if(i) { ImGui::SameLine(); if(ImGui::GetContentRegionAvail().x<width) ImGui::NewLine(); }
        const auto start=ImGui::GetCursorScreenPos(); ImGui::Dummy(ImVec2(width,height));
        auto* draw=ImGui::GetWindowDrawList(); const ImVec4 clip(start.x+inset,start.y,start.x+width-inset,start.y+height);
        draw->AddRectFilled(start,ImVec2(start.x+width,start.y+height),ImGui::GetColorU32(ui_theme::color("Chip")),ImGui::GetFrameHeight()*.5f);
        draw->AddText(ImGui::GetFont(),ImGui::GetFontSize(),ImVec2(start.x+inset,start.y+ImGui::GetStyle().FramePadding.y),ImGui::GetColorU32(ImGuiCol_Text),label.c_str(),nullptr,wrap,&clip);
        if(ImGui::BeginPopupContextItem("##map_chip")) { if(ImGui::MenuItem("复制")) ImGui::SetClipboardText(label.c_str()); ImGui::EndPopup(); }
        ImGui::PopID();
    }
}
bool Choice(const char* label,bool selected) {
    ImGui::PushID(label);
    const auto start=ImGui::GetCursorScreenPos();
    const float height=ImGui::GetFrameHeight()+2;
    const ImVec2 size((std::max)(1.0f,ImGui::GetContentRegionAvail().x),height);
    const bool pressed=ImGui::InvisibleButton("##choice",size);
    const bool hover=ImGui::IsItemHovered();
    auto* draw=ImGui::GetWindowDrawList();
    const float inset=ImGui::GetFontSize()*.5f;
    if(selected || hover) draw->AddRectFilled(start,ImVec2(start.x+size.x,start.y+size.y),
        ImGui::GetColorU32(selected?ImGuiCol_Header:ImGuiCol_HeaderHovered),ImGui::GetStyle().FrameRounding);
    const ImVec4 clip(start.x+inset,start.y,start.x+size.x-inset,start.y+height);
    draw->AddText(ImGui::GetFont(),ImGui::GetFontSize(),ImVec2(start.x+inset,start.y+(height-ImGui::GetFontSize())*.5f),
        ImGui::GetColorU32(ImGuiCol_Text),label,nullptr,0,&clip);
    ImGui::PopID(); return pressed;
}
RowAction ProfileChoice(const char* label,bool selected,bool allow_double_click) {
    const bool pressed=Choice(label,selected);
    if(!pressed) return RowAction::None;
    auto* store=ImGui::GetStateStorage(); const auto key=ImGui::GetID("##last_profile_row");
    const auto id=ImGui::GetID(label); const auto last=static_cast<ImGuiID>(store->GetInt(key)); store->SetInt(key,static_cast<int>(id));
    return allow_double_click && last==id && ImGui::GetIO().MouseClickedLastCount[0]==2?RowAction::Activate:RowAction::Select;
}
RowAction Row(const ImVec2& start,float height,bool selected,bool allow_double_click) {
    auto* table=ImGui::GetCurrentTable();
    const auto& work=table->WorkRect;
    ImRect area(ImVec2(work.Min.x,start.y),ImVec2(work.Max.x,start.y+height));
    // The current column clips text horizontally; the row spans every column.
    area.Min.y=(std::max)(area.Min.y,table->InnerClipRect.Min.y);
    area.Max.y=(std::min)(area.Max.y,table->InnerClipRect.Max.y);
    const auto& io=ImGui::GetIO();
    const bool hovered=area.Contains(io.MousePos) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    if(selected || hovered) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,ImGui::GetColorU32(selected?ImGuiCol_Header:ImGuiCol_HeaderHovered));
    if((ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) || !hovered ||
       !ImGui::IsMouseReleased(0) || !area.Contains(io.MouseClickedPos[0]) ||
       io.MouseDragMaxDistanceSqr[0]>=io.MouseDragThreshold*io.MouseDragThreshold) return RowAction::None;
    auto* state=ImGui::GetStateStorage(); const auto key=ImHashStr("last_clicked_row",0,table->ID);
    const auto row_id=ImGui::GetID("##row_target");
    const auto last=static_cast<ImGuiID>(state->GetInt(key));
    state->SetInt(key,static_cast<int>(row_id));
    if(io.MouseClickedLastCount[0]==2) return last!=row_id?RowAction::Select:allow_double_click?RowAction::Activate:RowAction::Select;
    return io.MouseClickedLastCount[0]==1?RowAction::Select:RowAction::None;
}
void FavoriteMark(bool favorite) {
    const float size=ImGui::GetFontSize(); const auto start=ImGui::GetCursorScreenPos();
    const float pad=ImGui::GetStyle().FramePadding.y;
    ImGui::Dummy(ImVec2(size,ImGui::GetFrameHeight()));
    if(!favorite) return;
    ImVec2 points[10]; const ImVec2 center(start.x+size*.5f,start.y+pad+size*.5f);
    for(int i=0;i<10;++i) {
        const float angle=-1.57079633f+i*.62831853f, radius=size*(i%2?.22f:.48f);
        points[i]=ImVec2(center.x+std::cos(angle)*radius,center.y+std::sin(angle)*radius);
    }
    auto* draw=ImGui::GetWindowDrawList();
    // Triangles support the concave five-point shape without any font glyph.
    const auto color=ImGui::GetColorU32(ui_theme::color("Favorite"));
    for(int i=0;i<10;++i) draw->AddTriangleFilled(center,points[i],points[(i+1)%10],color);
}
float TableHeight(const PageRange& range) {
    const float footer=range.controls()?ImGui::GetFrameHeightWithSpacing()+ImGui::GetStyle().ItemSpacing.y:0;
    return (std::max)(ImGui::GetFrameHeight()*2,ImGui::GetContentRegionAvail().y-footer);
}
void ResetScroll(ListPage& page) {
    if(page.scroll_reset) { ImGui::SetScrollY(0); page.scroll_reset=false; }
}
void Footer(ListPage& page,const PageRange& range) {
    if(!range.controls()) return;
    ImGui::PushID(&page); ImGui::Separator();
    const float height=ImGui::GetFrameHeight();
    const float available=ImGui::GetContentRegionAvail().x;
    const float gap=ImGui::GetStyle().ItemSpacing.x;
    const float cell=(std::max)(height,ImGui::CalcTextSize(std::to_string(range.pages).c_str()).x+ImGui::GetStyle().FramePadding.x*2);
    ImGui::BeginDisabled(page.index==0);
    if(ImGui::ArrowButton("previous",ImGuiDir_Left)) page.select(page.index-1);
    ImGui::EndDisabled();
    if(available<height*2+cell*5+gap*8+height*1.8f) {
        const auto start=ImGui::GetItemRectMin();
        ImGui::SameLine(); ImGui::AlignTextToFramePadding(); ImGui::Text("%zu / %zu",page.index+1,range.pages);
        ImGui::SameLine(); ImGui::SetCursorScreenPos(ImVec2(start.x+available-height,start.y)); ImGui::BeginDisabled(page.index+1>=range.pages);
        if(ImGui::ArrowButton("next",ImGuiDir_Right)) page.select(page.index+1);
        ImGui::EndDisabled(); ImGui::PopID(); return;
    }
    const auto start=ImGui::GetItemRectMin();
    const bool wide=available>=height*2+cell*7+gap*10+height*1.8f;
    const int slots=wide?7:5;
    const float next_x=start.x+height+gap+(cell+gap)*slots+height*1.8f+gap;
    std::vector<std::size_t> numbers{0};
    if(wide) for(std::size_t i=page.index>1?page.index-1:0;i<(std::min)(range.pages,page.index+2);++i) numbers.push_back(i);
    else numbers.push_back(page.index);
    numbers.push_back(range.pages-1);
    std::sort(numbers.begin(),numbers.end()); numbers.erase(std::unique(numbers.begin(),numbers.end()),numbers.end());
    std::size_t previous=0; bool first=true;
    for(const auto value:numbers) {
        if(!first && value>previous+1) { ImGui::SameLine(); ImGui::TextUnformatted("..."); }
        ImGui::SameLine(); const bool selected=value==page.index;
        if(selected) ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
        const auto label=std::to_string(value+1);
        if(ImGui::Button(label.c_str(),ImVec2(cell,0))) page.select(value);
        if(selected) ImGui::PopStyleColor();
        previous=value; first=false;
    }
    {
        ImGui::SameLine(); ImGui::SetCursorScreenPos(ImVec2(next_x-height*1.8f-gap,start.y)); ImGui::SetNextItemWidth(height*1.8f);
        if(ui_text::InputInt("##jump",&page.jump,0,0,ImGuiInputTextFlags_EnterReturnsTrue))
            page.select(static_cast<std::size_t>((std::clamp)(page.jump,1,static_cast<int>(range.pages))-1));
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("输入页码，回车跳转（共 %zu 页）",range.pages);
    }
    ImGui::SameLine(); ImGui::SetCursorScreenPos(ImVec2(next_x,start.y)); ImGui::BeginDisabled(page.index+1>=range.pages);
    if(ImGui::ArrowButton("next",ImGuiDir_Right)) page.select(page.index+1);
    ImGui::EndDisabled(); ImGui::PopID();
}
}
