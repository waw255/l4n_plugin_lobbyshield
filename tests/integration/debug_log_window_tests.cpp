#include "core/debug_log.h"
#include "ui/debug_log_window.h"
#define IMGUI_DEFINE_MATH_OPERATORS
#include <cassert>
#include <cmath>
#include <cstdio>
#include <imgui_internal.h>
#include <string>
#include <thread>
#include <vector>

using namespace lobbyscreening;
int main() {
  auto &log = debug_log();
  log.append("disabled");
  assert(log.snapshot().empty() && !debug_window::open());
  log.configure(true, 1500);
  for (int i = 0; i < 1510; ++i)
    log.append("line " + std::to_string(i));
  assert(log.snapshot().size() == 1500 && log.snapshot().front() == "line 10");
  assert(log.view().first_line == 10);
  ImGui::CreateContext();
  auto &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = {1280, 800};
  io.DeltaTime = .05f;
  unsigned char *pixels;
  int width, height;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
  std::string clipboard;
  io.ClipboardUserData = &clipboard;
  io.GetClipboardTextFn = [](void *value) {
    return static_cast<std::string *>(value)->c_str();
  };
  io.SetClipboardTextFn = [](void *value, const char *text) {
    *static_cast<std::string *>(value) = text;
  };
  bool main_open = true;
  const auto frame = [&] {
    ImGui::NewFrame();
    if (main_open) {
      ImGui::SetNextWindowPos({0, 0});
      ImGui::SetNextWindowSize({300, 200});
      ImGui::Begin("Main");
      ImGui::End();
    }
    debug_window::draw(1);
    ImGui::Render();
  };
  const auto frames = [&](int count) {
    for (int i = 0; i < count; ++i)
      frame();
  };
  const auto click = [&](ImVec2 point, int button = 0) {
    io.AddMousePosEvent(point.x, point.y);
    io.AddMouseButtonEvent(button, true);
    frame();
    io.AddMouseButtonEvent(button, false);
    frame();
  };
  const auto chord = [&](ImGuiKey key) {
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddKeyEvent(key, true);
    frame();
    io.AddKeyEvent(key, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frame();
  };
  assert(debug_window::open());
  frames(3);
  auto *window = ImGui::FindWindowByName("日志###LobbyShieldDebugLog");
  assert(window && window->Active);
  const auto text_id = window->GetID("##log_body");
  const auto body = [&]() -> ImGuiWindow * {
    for (auto *child : ImGui::GetCurrentContext()->Windows)
      if (child->ChildId == text_id && child->ParentWindow == window)
        return child;
    return nullptr;
  };
  assert(body());
  click(body()->Pos + ImVec2(80, 30));
  chord(ImGuiKey_A);
  chord(ImGuiKey_C);
  assert(clipboard.find("line 10\n") == 0 &&
         clipboard.find("line 1509\n") != std::string::npos);
  const auto selected = clipboard;
  log.append("中文日志：Steam 冷却 30 秒");
  frames(8);
  chord(ImGuiKey_C);
  assert(clipboard == selected);
  click(body()->Pos + ImVec2(80, 30), 1);
  frame();
  assert(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
  io.AddKeyEvent(ImGuiKey_Escape, true);
  frame();
  io.AddKeyEvent(ImGuiKey_Escape, false);
  frame();
  frames(3);
  click(window->Pos + ImVec2(130, 8));
  frames(3);
  click(body()->Pos + ImVec2(100, 40));
  frames(8);
  chord(ImGuiKey_A);
  chord(ImGuiKey_C);
  if (clipboard.find("中文日志") == std::string::npos ||
      clipboard.find("line 10\n") != std::string::npos) {
    const auto *state = ImGui::GetInputTextState(text_id);
    std::fprintf(
        stderr,
        "Log update: copied=%zu active=%u selected=%d popup=%d tail=%s\n",
        clipboard.size(), ImGui::GetActiveID(),
        state ? state->HasSelection() : -1,
        ImGui::GetCurrentContext()->OpenPopupStack.Size,
        clipboard.substr(clipboard.size() > 90 ? clipboard.size() - 90 : 0)
            .c_str());
    auto *hovered = ImGui::GetCurrentContext()->HoveredWindow;
    std::fprintf(stderr,
                 "Geometry: body %.0f,%.0f %.0f,%.0f mouse %.0f,%.0f hover %s "
                 "flags=%u\n",
                 body()->Pos.x, body()->Pos.y, body()->Size.x, body()->Size.y,
                 io.MousePos.x, io.MousePos.y, hovered ? hovered->Name : "none",
                 window->Flags);
  }
  assert(clipboard.find("中文日志") != std::string::npos &&
         clipboard.find("line 10\n") == std::string::npos);
  // The overlay remains interactive with the main plugin sheet absent.
  main_open = false;
  frames(3);
  assert(window->Active && debug_window::visible());
  click(body()->Pos + ImVec2(100, 40));
  const auto original = window->Pos;
  const auto title = window->Pos + ImVec2(130, 8);
  io.AddMousePosEvent(title.x, title.y);
  io.AddMouseButtonEvent(0, true);
  frame();
  io.AddMousePosEvent(title.x + 55, title.y + 25);
  frame();
  io.AddMouseButtonEvent(0, false);
  frame();
  assert(window->Pos.x > original.x + 40 && window->Pos.y > original.y + 15);
  ImGui::SetWindowSize(window, {520, 310});
  frames(3);
  assert(window->Size.x == 520 && window->Size.y == 310);
  log.configure(true, 100);
  log.append("tail");
  frames(8);
  click(body()->Pos + ImVec2(50, 20));
  chord(ImGuiKey_A);
  chord(ImGuiKey_C);
  assert(log.snapshot().size() == 100 &&
         clipboard.find("tail\n") != std::string::npos);
  click(window->Pos +
        ImVec2(window->Size.x - ImGui::GetStyle().FramePadding.x -
                   ImGui::GetFontSize() * .5f,
               ImGui::GetFontSize() * .5f + ImGui::GetStyle().FramePadding.y));
  assert(!debug_window::visible());
  frames(2);
  assert(!window->Active);
  log.append("hidden tail");
  frames(6);
  assert(!window->Active);
  assert(debug_window::open());
  frames(8);
  assert(window->Active);
  const auto header_point = [&](int button) {
    const auto &style = ImGui::GetStyle();
    const float height = ImGui::GetFrameHeight();
    const float checkbox_width =
        height + style.ItemInnerSpacing.x + ImGui::CalcTextSize("跟随最新").x;
    const float copy_width =
        ImGui::CalcTextSize("复制全部").x + style.FramePadding.x * 2;
    float x = height * .5f;
    if (button == 1)
      x = checkbox_width + style.ItemSpacing.x + copy_width * .5f;
    if (button == 2)
      x = checkbox_width + style.ItemSpacing.x + copy_width +
          style.ItemSpacing.x +
          (ImGui::CalcTextSize("清除日志").x + style.FramePadding.x * 2) * .5f;
    return window->DC.CursorStartPos + ImVec2(x, height * .5f);
  };
  // Clearing affects only memory, immediately empties the displayed snapshot,
  // and keeps logging enabled for subsequent callbacks.
  const auto before_clear = log.view();
  click(header_point(2));
  frames(4);
  assert(log.enabled() && log.snapshot().empty() &&
         log.view().generation != before_clear.generation);
  click(header_point(1));
  assert(clipboard.empty());
  log.configure(true, 1500);
  for (int i = 0; i < 1510; ++i)
    log.append("anchored " + std::to_string(i));
  frames(8);
  assert(body()->Scroll.y >= body()->ScrollMax.y - 1);
  // A checked follow toggle must follow new entries even after a manual scroll.
  const float line_height = ImGui::GetTextLineHeight();
  ImGui::SetScrollY(body(), 200 * line_height + 3);
  frames(3);
  assert(body()->Scroll.y < body()->ScrollMax.y - 100);
  log.append("anchored 1510");
  frames(8);
  assert(body()->Scroll.y >= body()->ScrollMax.y - 1);
  // Turning follow off pins the visible line, compensating exactly for the
  // ring-buffer head moving past 1500 entries (including fractional scroll).
  click(header_point(0));
  ImGui::SetScrollY(body(), 200 * line_height + 3);
  frames(3);
  const float pinned_scroll = body()->Scroll.y;
  click(header_point(1));
  const auto before_rollover = clipboard;
  for (int i = 1511; i < 1531; ++i)
    log.append("anchored " + std::to_string(i));
  frames(8);
  assert(std::abs(body()->Scroll.y - (pinned_scroll - 20 * line_height)) < 1);
  click(header_point(1));
  assert(clipboard != before_rollover && clipboard.find("anchored 31\n") == 0);
  const auto pinned_snapshot = clipboard;
  const float pinned_after_rollover = body()->Scroll.y;
  // Once the inspected rows expire, retain the bounded visible snapshot;
  // never substitute unrelated rows from the live ring under the user's eyes.
  for (int i = 1531; i < 4000; ++i)
    log.append("anchored " + std::to_string(i));
  frames(8);
  click(header_point(1));
  assert(clipboard == pinned_snapshot &&
         body()->Scroll.y == pinned_after_rollover &&
         log.snapshot().size() == 1500);
  // Re-enabling follow must immediately replace the held snapshot and jump
  // to the latest entry even without another append.
  click(header_point(0));
  frames(8);
  assert(body()->Scroll.y >= body()->ScrollMax.y - 1);
  click(header_point(1));
  assert(clipboard.find("anchored 3999\n") != std::string::npos &&
         clipboard.find("anchored 31\n") == std::string::npos);
  click(header_point(0));
  click(header_point(2));
  frames(4);
  click(header_point(1));
  assert(clipboard.empty() && log.snapshot().empty() && body()->Scroll.y == 0);
  log.append("after clear");
  frames(8);
  click(header_point(1));
  assert(clipboard == "after clear\n");
  log.configure(false, 1500);
  frame();
  assert(!debug_window::visible() && log.snapshot().empty());
  ImGui::DestroyContext();
  log.configure(true, 1500);
  std::vector<std::thread> writers;
  for (int i = 0; i < 4; ++i)
    writers.emplace_back([&] {
      for (int n = 0; n < 700; ++n)
        log.append("callback");
    });
  for (auto &writer : writers)
    writer.join();
  assert(log.snapshot().size() == 1500);
  log.configure(false, 1500);
}
