#include "ui/debug_log_window.h"
#include "core/debug_log.h"
#include "ui/widgets/ui_text.h"
#include <algorithm>
#include <atomic>
#include <imgui_internal.h>
#include <string>

namespace lobbyscreening::debug_window {
namespace {
std::atomic<bool> opened{false};
std::string display;
std::uint64_t revision = ~0ULL;
std::uint64_t first_line = 0, generation = ~0ULL;
double next_refresh = 0;
bool follow = true, focus = false;
int scroll_frames = 0;
ImGuiWindow *text_window(ImGuiID id) {
  for (auto *window : ImGui::GetCurrentContext()->Windows)
    if (window->ChildId == id &&
        window->ParentWindow == ImGui::GetCurrentWindow())
      return window;
  return nullptr;
}
} // namespace
bool open() {
  if (!debug_log().enabled())
    return false;
  if (!opened.exchange(true)) {
    focus = true;
    next_refresh = 0;
  }
  return true;
}
void close() { opened.store(false); }
bool visible() { return opened.load(); }
void draw(float scale) {
  if (!visible())
    return;
  if (!debug_log().enabled()) {
    close();
    return;
  }
  const auto screen = ImGui::GetIO().DisplaySize;
  const ImVec2 initial((std::min)(960.f * scale, screen.x - 24.f),
                       (std::min)(560.f * scale, screen.y - 24.f));
  ImGui::SetNextWindowSize(initial, ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(
      {(screen.x - initial.x) * .5f, (screen.y - initial.y) * .5f},
      ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints({(std::min)(400.f * scale, screen.x),
                                       (std::min)(240.f * scale, screen.y)},
                                      screen);
  if (focus) {
    ImGui::SetNextWindowFocus();
    focus = false;
  }
  ImGui::PushStyleColor(ImGuiCol_WindowBg, {.035f, .035f, .035f, 1});
  ImGui::PushStyleColor(ImGuiCol_ChildBg, {.035f, .035f, .035f, 1});
  ImGui::PushStyleColor(ImGuiCol_FrameBg, {.035f, .035f, .035f, 1});
  ImGui::PushStyleColor(ImGuiCol_Text, {.93f, .93f, .93f, 1});
  bool open = true;
  if (ImGui::Begin("日志###LobbyShieldDebugLog", &open,
                   ImGuiWindowFlags_NoCollapse |
                       ImGuiWindowFlags_NoSavedSettings)) {
    // Shares the plugin's frame/input; no native window or message thread.
    const bool follow_changed = ImGui::Checkbox("跟随最新", &follow);
    if (follow_changed) {
      scroll_frames = follow ? 2 : 0;
      next_refresh = 0;
    }
    ImGui::SameLine();
    const bool copy = ImGui::Button("复制全部");
    ImGui::SameLine();
    const bool cleared = ImGui::Button("清除日志");
    if (cleared) {
      debug_log().clear();
      next_refresh = 0;
      scroll_frames = 0;
    }
    ImGui::Separator();
    const auto id = ImGui::GetID("##log_body");
    auto *text = ImGui::GetInputTextState(id);
    const bool selected = !cleared && text && text->HasSelection() &&
                          (ImGui::GetActiveID() == id ||
                           !ImGui::GetCurrentContext()->OpenPopupStack.empty());
    auto *child = text_window(id);
    bool changed = false;
    bool reset = false;
    if (!selected && ImGui::GetTime() >= next_refresh) {
      next_refresh = ImGui::GetTime() + .2;
      const auto current = debug_log().revision();
      if (current != revision || (follow_changed && follow)) {
        const auto snapshot = debug_log().view();
        reset = snapshot.generation != generation;
        const auto removed = snapshot.first_line >= first_line
                                 ? snapshot.first_line - first_line
                                 : 0;
        const float shift =
            static_cast<float>(removed) * ImGui::GetTextLineHeight();
        // Preserve the same visible lines as the ring evicts its head. Once
        // those lines expire, keep this bounded display snapshot until the
        // user enables follow again; never replace the text being inspected.
        if (reset || follow || !child || shift <= child->Scroll.y) {
          if (child && !reset && !follow && removed)
            ImGui::SetScrollY(child, child->Scroll.y - shift);
          display.clear();
          for (const auto &line : snapshot.lines) {
            display += line;
            display += '\n';
          }
          first_line = snapshot.first_line;
          generation = snapshot.generation;
          changed = true;
        }
        revision = snapshot.revision;
      }
    }
    if (copy)
      ImGui::SetClipboardText(display.c_str());
    if (changed && text)
      text->CursorFollow = false;
    ui_text::InputTextMultiline(
        "##log_body", &display, ImGui::GetContentRegionAvail(),
        ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_NoUndoRedo);
    if (changed && follow)
      scroll_frames = 2;
    if (reset && !follow)
      if (auto *body = text_window(id))
        ImGui::SetScrollY(body, 0);
    if (scroll_frames && !selected)
      if (auto *body = text_window(id)) {
        ImGui::SetScrollY(body, body->ScrollMax.y);
        --scroll_frames;
      }
  }
  ImGui::End();
  ImGui::PopStyleColor(4);
  if (!open)
    close();
}
} // namespace lobbyscreening::debug_window
