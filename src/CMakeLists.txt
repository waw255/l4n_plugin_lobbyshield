# Data models, filtering, persistence and state machines. No live Steam session.
add_library(lobby_core STATIC
    core/core.cpp
    core/debug_log.cpp
    core/entry_check.cpp
    core/type_filter.cpp
    core/hosting.cpp
    core/matching.cpp
    core/time_format.cpp
    game/game_connection.cpp
    game/lobby_context.cpp
    steam/l4d2_protocol.cpp
    steam/probe_route.cpp
    maps/campaign_info.cpp
    maps/installed_maps.cpp
    server/server_group.cpp
    storage/config.cpp
    storage/json_config.cpp
    storage/server_database.cpp
    storage/storage.cpp
    ui/theme/theme.cpp)
target_include_directories(lobby_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(lobby_core SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party")

# Reusable ImGui controls; also exercised by the offline layout tests.
add_library(lobby_widgets STATIC
    ui/theme/ui_theme.cpp
    ui/widgets/ui_list.cpp
    ui/widgets/ui_help.cpp
    ui/widgets/ui_panel.cpp
    ui/widgets/ui_text.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp)
target_include_directories(lobby_widgets PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" ${imgui_SOURCE_DIR})

# L4N entry point, game/Steam adapters and the D3D9 overlay.
add_library(LobbyScreening SHARED
    plugin/plugin.cpp
    steam/room.cpp
    steam/lobby_probe.cpp
    steam/probe_fetch.cpp
    steam/channel_data.cpp
    steam/steam.cpp
    steam/steam_server_api.cpp
    game/game_connection_bridge.cpp
    game/game_connection_win.cpp
    game/game_ui.cpp
    game/native_lobby.cpp
    game/native_lobby_bridge.cpp
    ui/overlay.cpp
    ui/debug_log_window.cpp
    ui/input/ime.cpp
    ui/theme/theme_background.cpp
    ui/theme/theme_settings.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx9.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp)
target_include_directories(LobbyScreening PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${PROJECT_BINARY_DIR}/generated"
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends)
target_link_libraries(LobbyScreening PRIVATE
    lobby_core lobby_widgets d3d9 user32 gdi32 shell32 dwmapi imm32 bcrypt windowscodecs ole32 comdlg32)
set_target_properties(LobbyScreening PROPERTIES PREFIX "" OUTPUT_NAME "LobbyScreening")
