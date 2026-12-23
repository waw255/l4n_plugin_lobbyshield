#pragma once
#include <imgui.h>
#include "core/window_placement.h"

namespace lobbyscreening::ui_panel {
struct CompactState { float content_height = 0; float reserved_height = 500; float action_height = 0; };
// Body scrolls independently; actions drawn after EndCompactBody stay visible.
ImVec2 CompactPosition(ImVec2 display,ImVec2 size,float margin,const CompactPlacement& placement);
void BeginCompact(const char* title, CompactState& state, float width, float scale, bool reset,const CompactPlacement& placement = {},bool* open = nullptr);
void EndCompactBody(CompactState& state);
void EndCompact();
}
