#pragma once
#include <imgui.h>
#include <string>

namespace lobbyscreening::ui_text {
// 统一接管划词选择和右键菜单；各页面复用，避免颜色与选区行为不一致。
void FieldLabel(const char* text);
void Text(const char* format, ...);
void TextWrapped(const char* format, ...);
void TextDisabled(const char* format, ...);
void TextColored(const ImVec4& color, const char* format, ...);
void TextUnformatted(const char* text, const char* end = nullptr);
bool InputText(const char* label, std::string* value, ImGuiInputTextFlags flags = 0);
bool InputTextMultiline(const char* label, std::string* value, ImVec2 size, ImGuiInputTextFlags flags = 0);
bool InputTextWithHint(const char* label, const char* hint, std::string* value, ImGuiInputTextFlags flags = 0);
bool InputInt(const char* label, int* value, int step = 0, int step_fast = 0, ImGuiInputTextFlags flags = 0);
}
