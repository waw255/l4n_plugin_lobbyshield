#pragma once
#include "ui/theme/theme.h"
#include <imgui.h>

namespace lobbyscreening::ui_theme {
ThemeConfig preset(int index);
void apply(const ThemeConfig& theme);
ImVec4 color(const char* name);
const std::map<std::string,const char*>& labels();
}
