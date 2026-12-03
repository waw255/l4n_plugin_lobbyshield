#pragma once
#include <imgui.h>
#include <cstdint>

namespace lobbyscreening::ui_help {
struct State { bool open=false; int selected=-1; std::uint32_t random=0; };
void TitleButton(const ImVec2& position,float size,float scale,State& state);
}
