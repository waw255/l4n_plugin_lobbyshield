#include "ui/widgets/ui_help.h"
#include "ui/widgets/ui_text.h"
#include "ui/theme/ui_theme.h"
#include <algorithm>
#include <imgui_internal.h>
#include <array>
#include <windows.h>

namespace lobbyscreening::ui_help {
namespace {
struct Tip { const char* category; const char* title; const char* body; };
constexpr Tip tips[]={
    {"操作","双击就能加入","大厅和服务器列表支持双击加入。建房后的服务器列表支持双击指定目标；设置里可以关闭双击功能。"},
    {"操作","表头也有菜单","右键表头可以调整列宽；点击表头切换升序和降序。分页不会缩小本轮建房选服的范围。"},
    {"筛选","搜索条件与显示筛选","Steam 搜索条件在下次请求时生效。本地显示筛选立即生效，只调整已搜到的结果。"},
    {"筛选","字符串比较完整值","字符串的等于和不等于按完整字段比较。要查某个字段，先到大厅详情查看它实际返回的值。"},
    {"筛选","接近值只负责排序","接近值排序用于数字字段，让 Steam 优先返回靠近目标值的大厅，不会排除较远的数值。"},
    {"配置","临时配置会自动记住","修改已加载的配置后会切换到临时配置。保存后自动切换到新配置；默认玩法会记住上次开始游戏时的设置。"},
    {"操作","按 ID 找朋友的大厅","大厅匹配页的“加入大厅”支持输入完整大厅 ID。本次游戏输入过的 ID 会留在历史列表，双击可再次加入。"},
    {"入厅","随时查看入厅进度","频道页开启“有效入厅”后，会持续显示入厅、地图加载和网络信息。提示区可以离开大厅，也可以跳过检查直接进入。"},
    {"地图","存在不等于启用","地图列表和大厅详情中的“本机地图存在”只表示找到了文件。附加内容是否启用，还要在游戏里确认。"},
    {"地图","多选用于匹配，单选用于建房","未创建大厅时可以选择多张候选地图；成为房主后，地图列表用于选择创建大厅的地图。"},
    {"服务器","连接端口和查询端口","一台服务器可能使用不同的连接端口和查询端口。插件按 IP 与连接端口去重，获取信息时使用 Steam 返回的查询端口。"},
    {"服务器","玩家列表需要单独查询","服务器列表返回的是概要。想看玩家名字、在线时长和服务器规则，选中服务器后点击“获取详情”。"},
    {"服务器","未回应不代表关服","查询包可能丢失，也可能被服务器限制。插件保留上次信息；手动刷新可以再试，不会一直在后台查询。"},
    {"收藏","可以直接添加地址","切换到收藏夹，在清除列表后的输入框填写 IP:端口，点击添加即可收藏，并尝试刷新一次。"},
    {"历史","加载中也会记录","游戏连接取得服务器 IP 和端口后就会记录游玩历史，不必等退出服务器。切换到历史标签默认按最近游玩排序。"},
    {"筛选","每个服务器标签单独记忆","Steam 组、互联网、游玩历史和收藏夹各自保存筛选条件。历史与收藏夹的名单规则默认关闭，可按需开启。"},
    {"组服务器","Steam 组与互联网范围不同","Steam 组标签按本账号已加入的组查找服务器；互联网标签查询更广的 L4D2 服务器，不附加组条件。"},
    {"建房","最佳服务器可以指定目标","最佳服务器未勾选目标时交给游戏找服；勾选后按当前列表顺序尝试。Steam 官方和本地服务器不使用下方列表。"},
    {"建房","开局后队列会冻结","开始游戏时会记住当前筛选、排序和选择。之后其他页面刷新缓存，不会改变本轮尝试顺序。"},
    {"网络","Ping 只是网络的一部分","延迟低也可能丢包或阻塞。插件的网络信息会显示这些指标；未读到的数据用三个短横线占位。"},
    {"大厅","等待大厅还不是游戏服务器","Steam 大厅负责聚集玩家和交换信息，真正的游戏连接通常在房主开局后建立。进入大厅不代表地图已经开始加载。"},
    {"操作","文字可以选中复制","列表、详情和提示中的文字支持拖动选择，按 Ctrl+C 或右键复制。可编辑输入框还能右键粘贴。"},
    {"窗口","分隔线可以拖动","频道页列表与详情之间、右侧各个框之间都可以调高度。大厅匹配页还会分别记住建房和匹配时的比例。"},
    {"窗口","快捷键可以改","设置里的快捷键支持自定义。也可以在游戏控制台输入 lobbyshield open、close 或 toggle 控制窗口。"},
    {"资源","任务结束后会降频","窗口收起且没有匹配任务时，插件会减少后台更新。服务器搜索与批量刷新需要手动启动。"}
};
void next(State& state) {
    if(!state.random) state.random=static_cast<std::uint32_t>(GetTickCount64())^0x9e3779b9u;
    state.random^=state.random<<13; state.random^=state.random>>17; state.random^=state.random<<5;
    const int count=static_cast<int>(std::size(tips));
    state.selected=state.selected<0?static_cast<int>(state.random%count):
        (state.selected+1+static_cast<int>(state.random%(count-1)))%count;
}
}
void TitleButton(const ImVec2& position,float size,float scale,State& state) {
    const auto cursor=ImGui::GetCursorScreenPos(); const auto parent=ImGui::GetWindowPos(),parent_size=ImGui::GetWindowSize();
    ImGui::PushClipRect(parent,ImVec2(parent.x+parent_size.x,parent.y+parent_size.y),false);
    ImGui::SetCursorScreenPos(position);
    if(ImGui::InvisibleButton("##title_help",ImVec2(size,size))) { next(state); state.open=true; }
    auto* draw=ImGui::GetWindowDrawList();
    if(ImGui::IsItemHovered()) {
        draw->AddRectFilled(position,ImVec2(position.x+size,position.y+size),ImGui::GetColorU32(ImGuiCol_ButtonHovered),4*scale);
        ImGui::SetTooltip("使用小贴士 · 再点换一条");
    }
    const auto text=ImGui::CalcTextSize("?");
    const ImVec2 label(position.x+(size-text.x)*.5f,position.y+(size-text.y)*.5f);
    draw->AddText(label,ImGui::GetColorU32(ImGuiCol_Text),"?");
    draw->AddText(ImVec2(label.x+.8f*scale,label.y),ImGui::GetColorU32(ImGuiCol_Text),"?");
    ImGui::PopClipRect(); ImGui::SetCursorScreenPos(cursor);
    if(!state.open || state.selected<0) return;
    const auto display=ImGui::GetIO().DisplaySize;
    const ImVec2 panel((std::min)(360*scale,display.x-16*scale),(std::min)(254*scale,display.y-16*scale));
    const ImVec2 anchor((std::clamp)(position.x+size-panel.x,8*scale,(std::max)(8*scale,display.x-panel.x-8*scale)),
        (std::clamp)(position.y+size+8*scale,8*scale,(std::max)(8*scale,display.y-panel.y-8*scale)));
    ImGui::SetNextWindowPos(anchor); ImGui::SetNextWindowSize(panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,9*scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(14*scale,12*scale));
    ImGui::PushStyleColor(ImGuiCol_WindowBg,ImGui::GetStyleColorVec4(ImGuiCol_PopupBg));
    if(ImGui::Begin("使用小贴士###LobbyHelp",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        const auto& tip=tips[state.selected];
        ui_text::TextColored(ui_theme::color("Info"),"%s · 小贴士",tip.category);
        const float footer=34*scale;
        ImGui::BeginChild("help_content",ImVec2(0,(std::max)(1.f,ImGui::GetContentRegionAvail().y-footer-ImGui::GetStyle().ItemSpacing.y)),false);
        ui_text::TextWrapped("%s",tip.title); ImGui::Spacing();
        ui_text::TextWrapped("%s",tip.body); ImGui::EndChild();
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,7*scale);
        if(ImGui::Button("关闭",ImVec2(-1,footer))) state.open=false;
        ImGui::PopStyleVar();
    }
    ImGui::End(); ImGui::PopStyleColor(); ImGui::PopStyleVar(2);
}
}
