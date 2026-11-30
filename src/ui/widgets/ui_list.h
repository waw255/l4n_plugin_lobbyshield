#pragma once
#include "core/pagination.h"
#include <imgui.h>
#include <vector>
#include <string>

namespace lobbyscreening::ui_list {
enum class RowAction { None, Select, Activate };
RowAction Row(const ImVec2& start,float height,bool selected,bool allow_double_click=true);
void FavoriteMark(bool favorite);
bool Choice(const char* label, bool selected);
RowAction ProfileChoice(const char* label,bool selected,bool allow_double_click);
void Chips(const std::vector<std::string>& labels);
// 预先提交可见区边缘行，减少快速滚动时列表尾部短暂露出空行。
class BufferedClipper {
public:
    void Begin(int count);
    bool Step();
    int DisplayStart=0,DisplayEnd=0;
private:
    ImGuiListClipper clipper_;
    int count_=0,submitted_=0;
};
float TableHeight(const PageRange& range);
void ResetScroll(ListPage& page);
void Footer(ListPage& page,const PageRange& range);
}
