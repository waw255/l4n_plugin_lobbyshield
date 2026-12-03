#pragma once
#include <imgui.h>

namespace lobbyscreening::ui_tabs {
inline bool SelectionTabs(const char* id, int& selected, int& last_seen, const char* const* labels, int count, int* clicked = nullptr) {
    const int requested = selected;
    const bool synchronize = last_seen != requested;
    if (ImGui::BeginTabBar(id, ImGuiTabBarFlags_NoCloseWithMiddleMouseButton)) {
        for (int i = 0; i < count; ++i) {
            const auto flags = synchronize && requested == i ? ImGuiTabItemFlags_SetSelected : 0;
            const bool open=ImGui::BeginTabItem(labels[i], nullptr, flags);
            if(clicked && ImGui::IsItemClicked(ImGuiMouseButton_Left)) *clicked=i;
            if (open) {
                // ImGui can report the previous tab during the frame that queues
                // an external selection. Keep the loaded profile's source intact.
                if (!synchronize || requested == i) selected = i;
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    last_seen = selected;
    return selected != requested;
}
}
