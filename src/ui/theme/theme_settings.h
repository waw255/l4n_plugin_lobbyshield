#pragma once
#include "ui/theme/theme.h"

namespace lobbyscreening::theme_settings {
void initialize(const std::filesystem::path& root);
const ThemeConfig& current();
void draw(bool double_click,float scale,const std::string& image_error);
}
