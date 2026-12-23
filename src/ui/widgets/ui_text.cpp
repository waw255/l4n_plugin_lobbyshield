#include "ui/widgets/ui_text.h"
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
#include <cstdarg>
#include <charconv>
#include <cstdio>
#include <vector>

namespace lobbyscreening::ui_text {
namespace {
struct ClipboardContext {
    ImGuiID owner = 0, focus = 0;
    int start = 0, end = 0;
    std::string selection, full;
};
ClipboardContext clipboard;
std::string formatted(const char* format, va_list args) {
    va_list copy; va_copy(copy,args); const int count = std::vsnprintf(nullptr,0,format,copy); va_end(copy);
    if (count < 0 || count > 1024 * 1024) return {};
    std::vector<char> buffer(static_cast<std::size_t>(count)+1);
    std::vsnprintf(buffer.data(),buffer.size(),format,args); return {buffer.data(),static_cast<std::size_t>(count)};
}
int byte_position(ImGuiInputTextState& state, int position, int limit) {
    return (std::clamp)(ImTextCountUtf8BytesFromStr(state.TextW.Data,state.TextW.Data + (std::clamp)(position,0,state.CurLenW)),0,limit);
}
bool context_menu(ImGuiID id, const std::string& display, const std::string& raw, std::string* editable,ImVec2 padding=ImVec2(-1,-1)) {
    bool changed = false;
    const auto rect=ImGui::GetCurrentContext()->LastItemData.Rect;
    ImGui::PushID(static_cast<int>(id));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        clipboard.owner = id; clipboard.full = raw; clipboard.selection.clear();
        clipboard.start = clipboard.end = static_cast<int>(display.size());
        if (auto* state = ImGui::GetInputTextState(id); state && !state->TextW.empty()) {
            int start = state->HasSelection() ? state->GetSelectionStart() : state->GetCursorPos();
            int end = state->HasSelection() ? state->GetSelectionEnd() : state->GetCursorPos();
            if (start > end) std::swap(start,end);
            clipboard.start = byte_position(*state,start,static_cast<int>(display.size()));
            clipboard.end = byte_position(*state,end,static_cast<int>(display.size()));
            clipboard.selection = display.substr(clipboard.start,clipboard.end-clipboard.start);
        }
        ImGui::OpenPopup("文本菜单");
    }
    if(clipboard.owner==id && !clipboard.selection.empty() && ImGui::IsPopupOpen("文本菜单")) {
        // Popup focus deactivates InputText. Keep the captured selection
        // visible on its source while the copy/paste menu is open.
        if(padding.x<0) padding=ImGui::GetStyle().FramePadding;
        auto* draw=ImGui::GetWindowDrawList(); draw->PushClipRect(rect.Min,rect.Max,true);
        const auto* state=ImGui::GetInputTextState(id); const float scroll=state?state->ScrollX:0;
        auto color=ImGui::GetStyleColorVec4(ImGuiCol_TextSelectedBg); color.w=(std::min)(.38f,color.w);
        std::size_t line_start=0; int line=0;
        while(line_start<=display.size()) {
            const auto newline=display.find('\n',line_start),line_end=newline==std::string::npos?display.size():newline;
            const auto begin=(std::max)(line_start,static_cast<std::size_t>(clipboard.start));
            const auto end=(std::min)(line_end,static_cast<std::size_t>(clipboard.end));
            if(begin<end) {
                const float x=rect.Min.x+padding.x-scroll+ImGui::CalcTextSize(display.data()+line_start,display.data()+begin).x;
                const float y=rect.Min.y+padding.y+line*ImGui::GetTextLineHeight();
                draw->AddRectFilled(ImVec2(x,y),ImVec2(x+ImGui::CalcTextSize(display.data()+begin,display.data()+end).x,y+ImGui::GetTextLineHeight()),ImGui::GetColorU32(color));
            }
            if(newline==std::string::npos) break; line_start=newline+1; ++line;
        }
        draw->PopClipRect();
    }
    ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(1,1,1,1));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled,ImVec4(.55f,.55f,.55f,1));
    if (ImGui::BeginPopup("文本菜单")) {
        if (ImGui::MenuItem("复制所选", "Ctrl+C", false, !clipboard.selection.empty())) ImGui::SetClipboardText(clipboard.selection.c_str());
        if (ImGui::MenuItem("复制全部")) ImGui::SetClipboardText(clipboard.full.c_str());
        const char* pasted = ImGui::GetClipboardText();
        if (ImGui::MenuItem("粘贴", "Ctrl+V", false, editable && pasted && *pasted)) {
            auto value = std::string(pasted); value.erase(std::remove(value.begin(),value.end(),'\r'),value.end());
            std::replace(value.begin(),value.end(),'\n',' ');
            if (value.size() <= 65536 && editable->size() + value.size() <= 65536) {
                const auto start = (std::min)(static_cast<std::size_t>(clipboard.start),editable->size());
                const auto end = (std::min)(static_cast<std::size_t>(clipboard.end),editable->size());
                editable->replace(start,end-start,value);
                if (auto* state = ImGui::GetInputTextState(id)) {
                    state->ReloadUserBuf = true;
                    state->ReloadSelectionStart = state->ReloadSelectionEnd = ImTextCountCharsFromUtf8(editable->data(),editable->data()+start+value.size());
                }
                clipboard.focus = id; changed = true;
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopID(); return changed;
}
std::string wrapped(const std::string& value, float width) {
    std::string result;
    const auto* position = value.data(); const auto* end = position + value.size();
    auto* font = ImGui::GetFont(); const float scale = ImGui::GetFontSize() / font->FontSize;
    while (position < end) {
        auto* next = font->CalcWordWrapPositionA(scale,position,end,(std::max)(1.0f,width));
        if (next == position) { unsigned int ch; next += (std::max)(1,ImTextCharFromUtf8(&ch,position,end)); }
        result.append(position,next);
        position = next;
        if (position < end) {
            if (*position == '\r') ++position;
            if (position < end && *position == '\n') ++position;
            else while (position < end && (*position == ' ' || *position == '\t')) ++position;
            result += '\n';
        }
    }
    return result;
}
void draw(const std::string& raw, bool wrap) {
    if (raw.empty()) { ImGui::Dummy(ImVec2(0,ImGui::GetTextLineHeight())); return; }
    if (ImGui::GetCurrentWindow()->Flags & ImGuiWindowFlags_Tooltip) {
        if(wrap) ImGui::TextWrapped("%s",raw.c_str()); else ImGui::TextUnformatted(raw.c_str());
        return;
    }
    const auto position = ImGui::GetCursorPos();
    char label[96]{}; std::snprintf(label,sizeof(label),"##text_%.1f_%.1f",position.x,position.y);
    const auto id = ImGui::GetID(label);
    float width = (std::max)(1.0f,ImGui::GetContentRegionAvail().x);
    std::string display = wrap ? wrapped(raw,width-2) : raw;
    const int lines = 1 + static_cast<int>(std::count(display.begin(),display.end(),'\n'));
    const bool multiline = lines > 1;
    if (!multiline) width = (std::min)(width,ImGui::CalcTextSize(display.c_str()).x + 2);
    // A data row uses the same baseline as a framed control. Zero padding in
    // one cell used to shift later columns and disagree with the row clipper.
    const auto* table=ImGui::GetCurrentTable();
    const auto& dc=ImGui::GetCurrentWindow()->DC;
    const float padding=table && table->RowMinHeight>=ImGui::GetFrameHeight()?ImGui::GetStyle().FramePadding.y:
        dc.CurrLineTextBaseOffset;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(0,padding));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0);
    ImGui::PushStyleColor(ImGuiCol_FrameBg,ImVec4(0,0,0,0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg,ImVec4(0,0,0,0));
    const auto flags = ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_NoUndoRedo | ImGuiInputTextFlags_NoHorizontalScroll;
    if (multiline) ImGui::InputTextMultiline(label,display.data(),display.size()+1,ImVec2(width,lines*ImGui::GetTextLineHeight()+padding*2+1),flags);
    else { ImGui::SetNextItemWidth(width); ImGui::InputText(label,display.data(),display.size()+1,flags); }
    ImGui::PopStyleColor(2); ImGui::PopStyleVar(2);
    context_menu(id,display,raw,nullptr,ImVec2(0,padding));
}
}
void FieldLabel(const char* text) { ImGui::AlignTextToFramePadding(); ImGui::TextDisabled("%s",text); ImGui::SetNextItemWidth(-1); }
void Text(const char* format, ...) { va_list args; va_start(args,format); const auto value = formatted(format,args); va_end(args); draw(value,false); }
void TextWrapped(const char* format, ...) { va_list args; va_start(args,format); const auto value = formatted(format,args); va_end(args); draw(value,true); }
void TextUnformatted(const char* text, const char* end) { draw(text ? std::string(text,end ? end : text+std::char_traits<char>::length(text)) : std::string{},false); }
void TextDisabled(const char* format, ...) { va_list args; va_start(args,format); const auto value = formatted(format,args); va_end(args); ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)); draw(value,false); ImGui::PopStyleColor(); }
void TextColored(const ImVec4& color, const char* format, ...) { va_list args; va_start(args,format); const auto value = formatted(format,args); va_end(args); ImGui::PushStyleColor(ImGuiCol_Text,color); draw(value,false); ImGui::PopStyleColor(); }
bool InputTextWithHint(const char* label, const char* hint, std::string* value, ImGuiInputTextFlags flags) {
    const auto id = ImGui::GetID(label);
    if (clipboard.focus == id) { ImGui::SetKeyboardFocusHere(); clipboard.focus = 0; }
    const bool changed = ImGui::InputTextWithHint(label,hint,value,flags);
    const bool pasted = context_menu(id,*value,*value,flags & ImGuiInputTextFlags_ReadOnly ? nullptr : value);
    // Pasting must not act like Enter in chat, profile names or rule inputs.
    return changed || (pasted && !(flags & ImGuiInputTextFlags_EnterReturnsTrue));
}
bool InputText(const char* label, std::string* value, ImGuiInputTextFlags flags) { return InputTextWithHint(label,nullptr,value,flags); }
bool InputTextMultiline(const char* label,std::string* value,ImVec2 size,ImGuiInputTextFlags flags) {
    const auto id=ImGui::GetID(label);
    const bool changed=ImGui::InputTextMultiline(label,value,size,flags);
    auto padding=ImGui::GetStyle().FramePadding;
    for(const auto* body:ImGui::GetCurrentContext()->Windows)
        if(body->ChildId==id && body->ParentWindow==ImGui::GetCurrentWindow()){padding.y-=body->Scroll.y;break;}
    return context_menu(id,*value,*value,flags&ImGuiInputTextFlags_ReadOnly?nullptr:value,padding) || changed;
}
bool InputInt(const char* label, int* value, int step, int step_fast, ImGuiInputTextFlags flags) {
    const auto id=ImGui::GetID(label);
    if(clipboard.focus==id) { ImGui::SetKeyboardFocusHere(); clipboard.focus=0; }
    bool changed=ImGui::InputInt(label,value,step,step_fast,flags);
    std::string text=std::to_string(*value);
    if(!step && context_menu(id,text,text,flags&ImGuiInputTextFlags_ReadOnly?nullptr:&text)) {
        int parsed=0; const auto result=std::from_chars(text.data(),text.data()+text.size(),parsed);
        if(result.ec==std::errc{} && result.ptr==text.data()+text.size()) { changed=parsed!=*value; *value=parsed; }
    }
    return changed;
}
}
