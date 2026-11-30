#include "ui/widgets/ui_text.h"
#include "ui/widgets/ui_panel.h"
#include "ui/widgets/ui_list.h"
#include <imgui_internal.h>
#include <cassert>
#include <cmath>
#include <iostream>
using namespace lobbyscreening;
int main() {
    ImGui::CreateContext(); auto& io=ImGui::GetIO(); io.IniFilename=nullptr; io.DisplaySize={900,800}; io.DeltaTime=1.0f/60;
    unsigned char* pixels; int width,height; io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
    ImGui::GetStyle().FramePadding={4,3}; ImGui::GetStyle().CellPadding={4,2};
    const auto frame=[&](bool clipped,float scroll) {
        ImGui::NewFrame(); ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize({850,750}); ImGui::Begin("layout");
        float label_y[3]{},control_y[3]{};
        if(ImGui::BeginTable("fields",3)) {
            for(int i=0;i<3;++i) { ImGui::TableNextColumn(); ImGui::PushID(i);
                ui_text::FieldLabel("Field"); label_y[i]=ImGui::GetItemRectMin().y;
                std::string value="Value"; ui_text::InputText("##value",&value); control_y[i]=ImGui::GetItemRectMin().y; ImGui::PopID(); }
            ImGui::EndTable();
        }
        for(int i=1;i<3;++i) { assert(label_y[i]==label_y[0]); assert(control_y[i]==control_y[0]); }
        auto* draw=ImGui::GetWindowDrawList();
        ImGui::AlignTextToFramePadding(); const int label_vertex=draw->VtxBuffer.Size;
        ui_text::Text("Selected maps");
        assert(draw->VtxBuffer.Size>label_vertex);
        const float label_baseline=draw->VtxBuffer[label_vertex].pos.y;
        ImGui::SameLine(); const int reference_vertex=draw->VtxBuffer.Size;
        ImGui::TextUnformatted("Selected maps");
        assert(draw->VtxBuffer.Size>reference_vertex);
        assert(std::abs(label_baseline-draw->VtxBuffer[reference_vertex].pos.y)<.5f);
        ImGui::SameLine(); ImGui::Button("Clear selection");
        float content_height=0;
        if(ImGui::BeginTable("map_rows",3,ImGuiTableFlags_ScrollY,ImVec2(0,400))) {
            auto* table=ImGui::GetCurrentTable(); ImGui::TableSetupScrollFreeze(0,1); ImGui::TableHeadersRow();
            if(scroll>=0) ImGui::SetScrollY(scroll);
            int last_index=-1; float last_bottom=0;
            const auto row=[&](int index) {
                assert(index>last_index); last_index=index;
                ImGui::PushID(index); ImGui::TableNextRow(0,ImGui::GetFrameHeight());
                float y[3]{};
                for(int c=0;c<3;++c) { ImGui::TableSetColumnIndex(c); ui_text::Text("Row %d",index); y[c]=ImGui::GetItemRectMin().y; }
                assert(y[0]==y[1] && y[1]==y[2]);
                last_bottom=ImGui::GetItemRectMax().y; ImGui::PopID();
            };
            if(clipped) { ui_list::BufferedClipper clipper; clipper.Begin(120); while(clipper.Step()) for(int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i) row(i); }
            else for(int i=0;i<120;++i) row(i);
            if(clipped) assert(last_index==119 || last_bottom>table->InnerClipRect.Max.y+ImGui::GetTextLineHeight());
            ImGui::EndTable(); content_height=table->InnerWindow->ContentSize.y;
        }
        ImGui::End(); ImGui::Render(); return content_height;
    };
    for(int i=0;i<3;++i) frame(false,0);
    const float reference=frame(false,0);
    for(int i=0;i<3;++i) frame(true,100000);
    const float clipped=frame(true,-1);
    // A virtual list must have exactly the content height of its real rows.
    // The old guessed frame+cell height left a growing blank tail.
    assert(reference>2000 && std::abs(reference-clipped)<=1);
    // Rapid scroll changes must cover the visible bottom plus buffered rows.
    for(int i=0;i<20;++i) { frame(true,i*91); frame(true,i*91); }
    ui_panel::CompactState compact;
    const float expected_x[]={10,310,610},expected_y[]={10,210,410};
    for(int i=0;i<9;++i) {
        const auto position=ui_panel::CompactPosition({900,800},{280,380},10,{i,0,0});
        assert(position.x==expected_x[i%3] && position.y==expected_y[i/3]);
    }
    auto custom=ui_panel::CompactPosition({900,800},{280,380},10,{9,123,234});
    assert(custom.x==123 && custom.y==234);
    custom=ui_panel::CompactPosition({900,800},{280,380},10,{9,9999,9999});
    assert(custom.x==610 && custom.y==410);
    ImRect bounds,action; float body_scroll_max=0;
    const auto compact_frame=[&](int lines,bool reset=false) {
        ImGui::NewFrame();
        ui_panel::BeginCompact("Match status",compact,470,1,reset);
        for(int i=0;i<lines;++i) ui_text::Text("Status line %d",i);
        body_scroll_max=ImGui::GetScrollMaxY();
        ui_panel::EndCompactBody(compact);
        ImGui::Button("Stop matching"); action={ImGui::GetItemRectMin(),ImGui::GetItemRectMax()};
        const auto position=ImGui::GetWindowPos(),size=ImGui::GetWindowSize();
        bounds={position,ImVec2(position.x+size.x,position.y+size.y)};
        assert(bounds.Min.x>=0 && bounds.Min.y>=0 && bounds.Max.x<=io.DisplaySize.x && bounds.Max.y<=io.DisplaySize.y);
        assert(bounds.Contains(action));
        ui_panel::EndCompact(); ImGui::Render();
    };
    io.DisplaySize={640,480};
    compact_frame(4,true); compact_frame(4); const auto short_height=bounds.GetHeight();
    // Status and warning changes retain the reserved body and action positions.
    compact_frame(70); compact_frame(70); compact_frame(70);
    assert(bounds.GetHeight()==short_height && body_scroll_max>0);
    const float button_bottom=action.Max.y;
    compact_frame(70); assert(action.Max.y==button_bottom);
    // A smaller display and a changed body cannot push the controls off screen.
    io.DisplaySize={500,360}; compact_frame(70); compact_frame(70);
    compact_frame(3); compact_frame(3); compact_frame(3);
    assert(bounds.GetHeight()<short_height+20);
    const auto title_point=ImVec2(bounds.Min.x+100,bounds.Min.y+8);
    io.AddMousePosEvent(title_point.x,title_point.y); compact_frame(3);
    io.AddMouseButtonEvent(0,true); compact_frame(3);
    io.AddMousePosEvent(title_point.x-100,title_point.y-50); compact_frame(3);
    io.AddMouseButtonEvent(0,false); compact_frame(3); compact_frame(3);
    const float margin=io.DisplaySize.y*.02f;
    assert(std::abs(bounds.Min.x-margin)<1); // Temporary drag is retained, within the screen.
    compact_frame(3,true); assert(bounds.Min.x>margin+1); // A new match resets position.
    ImGui::DestroyContext();
    std::cout<<"Field baselines, clipped-list height, growing status window, fixed actions and temporary drag passed\n";
}
