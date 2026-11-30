#pragma once
#include <imgui.h>

namespace lobbyscreening::ui_tabs {
inline bool SelectionTabs(const char* id, int& selected, int& last_seen, const char* const* labels, int count) {
    const int requested = selected;
    const bool synchronize = last_seen != requested;
    if (ImGui::BeginTabBar(id, ImGuiTabBarFlags_NoCloseWithMiddleMouseButton)) {
        for (int i = 0; i < count; ++i) {
            const auto flags = synchronize && requested == i ? ImGuiTabItemFlags_SetSelected : 0;
            if (ImGui::BeginTabItem(labels[i], nullptr, flags)) {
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
