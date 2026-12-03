#pragma once
#include <imgui_internal.h>

namespace lobbyscreening::ui_locale {
inline void Chinese() {
    static const ImGuiLocEntry entries[]={
        {ImGuiLocKey_TableSizeOne,"按内容调整此列###SizeOne"},
        {ImGuiLocKey_TableSizeAllFit,"按内容调整全部列###SizeAll"},
        {ImGuiLocKey_TableSizeAllDefault,"恢复默认列宽###SizeAll"},
        {ImGuiLocKey_TableResetOrder,"恢复默认列序###ResetOrder"},
        {ImGuiLocKey_WindowingMainMenuBar,"（主菜单）"},
        {ImGuiLocKey_WindowingPopup,"（弹出窗口）"},
        {ImGuiLocKey_WindowingUntitled,"（无标题）"}
    };
    ImGui::LocalizeRegisterEntries(entries,IM_ARRAYSIZE(entries));
}
}
