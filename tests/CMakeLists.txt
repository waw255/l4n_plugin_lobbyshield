# Unit tests use in-memory data or temporary files, without live Steam/game services.
function(add_lobby_unit_test name)
    add_executable(${name} unit/${name}.cpp)
    target_link_libraries(${name} PRIVATE ${ARGN})
    target_compile_options(${name} PRIVATE /UNDEBUG)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

add_lobby_unit_test(core_tests lobby_core)
add_lobby_unit_test(type_filter_tests lobby_core)
add_lobby_unit_test(l4d2_protocol_tests lobby_core)
add_lobby_unit_test(matching_tests lobby_core)
add_lobby_unit_test(hosting_tests lobby_core)
add_lobby_unit_test(entry_check_tests lobby_core)
add_lobby_unit_test(lobby_context_tests lobby_core)
add_lobby_unit_test(game_connection_tests lobby_core)
add_lobby_unit_test(campaign_tests lobby_core)
add_lobby_unit_test(server_group_tests lobby_core)
add_lobby_unit_test(config_tests lobby_core)
add_lobby_unit_test(storage_tests lobby_core)
add_lobby_unit_test(server_database_tests lobby_core)
add_lobby_unit_test(time_format_tests lobby_core)
add_lobby_unit_test(theme_tests lobby_core lobby_widgets user32 shell32 imm32)
add_lobby_unit_test(ui_layout_tests lobby_widgets user32 shell32 imm32)
add_lobby_unit_test(ui_text_tests lobby_widgets user32 shell32 imm32)
add_lobby_unit_test(ui_help_tests lobby_core lobby_widgets user32 shell32 imm32)
add_lobby_unit_test(ui_list_tests lobby_widgets user32 shell32 imm32)

set(plugin_sources "${PROJECT_SOURCE_DIR}/src")

# Same overlay/driver, with test-only native adapters; never installed into the game.
get_target_property(fixture_sources LobbyScreening SOURCES)
set(absolute_fixture_sources)
foreach(source IN LISTS fixture_sources)
    if(IS_ABSOLUTE "${source}")
        list(APPEND absolute_fixture_sources "${source}")
    else()
        list(APPEND absolute_fixture_sources "${plugin_sources}/${source}")
    endif()
endforeach()
add_library(hosting_ui_fixture SHARED ${absolute_fixture_sources})
target_compile_definitions(hosting_ui_fixture PRIVATE LOBBYSCREENING_UI_FIXTURE)
get_target_property(fixture_includes LobbyScreening INCLUDE_DIRECTORIES)
get_target_property(fixture_libraries LobbyScreening LINK_LIBRARIES)
target_include_directories(hosting_ui_fixture PRIVATE ${fixture_includes})
target_link_libraries(hosting_ui_fixture PRIVATE ${fixture_libraries})
set_target_properties(hosting_ui_fixture PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/fixtures")

# Test-only DLLs expose the ABI expected by the production adapters.
add_library(fake_steam SHARED fakes/fake_steam.cpp fakes/fake_steam_servers.cpp)
target_include_directories(fake_steam PRIVATE "${plugin_sources}")
set_target_properties(fake_steam PROPERTIES OUTPUT_NAME steam_api
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/fake_steam")
add_library(fake_inputsystem SHARED fakes/fake_inputsystem.cpp)
set_target_properties(fake_inputsystem PROPERTIES OUTPUT_NAME inputsystem
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/fake_inputsystem")
add_library(fake_vstdlib SHARED fakes/fake_vstdlib.cpp)
set_target_properties(fake_vstdlib PROPERTIES OUTPUT_NAME vstdlib
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/fake_vstdlib")

# Windows/Steam adapter checks. Each target links only the adapters under test.
add_executable(theme_background_tests integration/theme_background_tests.cpp
    "${plugin_sources}/ui/theme/theme_background.cpp")
target_link_libraries(theme_background_tests PRIVATE lobby_core lobby_widgets d3d9 user32 windowscodecs ole32)
target_compile_options(theme_background_tests PRIVATE /UNDEBUG)
add_test(NAME theme_background_tests COMMAND theme_background_tests)
set_tests_properties(theme_background_tests PROPERTIES SKIP_RETURN_CODE 77)

add_executable(game_bridge_tests integration/game_bridge_tests.cpp
    "${plugin_sources}/game/game_connection_bridge.cpp")
target_link_libraries(game_bridge_tests PRIVATE lobby_core user32)
target_compile_options(game_bridge_tests PRIVATE /UNDEBUG)
add_test(NAME game_bridge_tests COMMAND game_bridge_tests)
set_tests_properties(game_bridge_tests PROPERTIES TIMEOUT 10)

add_executable(debug_log_window_tests integration/debug_log_window_tests.cpp
    "${plugin_sources}/ui/debug_log_window.cpp")
target_link_libraries(debug_log_window_tests PRIVATE lobby_core lobby_widgets user32 shell32 imm32)
target_compile_options(debug_log_window_tests PRIVATE /UNDEBUG)
add_test(NAME debug_log_window_tests COMMAND debug_log_window_tests)
set_tests_properties(debug_log_window_tests PROPERTIES TIMEOUT 20)

add_executable(native_lobby_tests integration/native_lobby_tests.cpp
    "${plugin_sources}/game/native_lobby.cpp"
    "${plugin_sources}/game/native_lobby_bridge.cpp"
    "${plugin_sources}/game/game_connection_win.cpp"
    "${plugin_sources}/game/game_ui.cpp")
target_link_libraries(native_lobby_tests PRIVATE lobby_core user32 bcrypt)
target_compile_options(native_lobby_tests PRIVATE /UNDEBUG)
add_test(NAME native_lobby_tests COMMAND native_lobby_tests)
set_tests_properties(native_lobby_tests PROPERTIES TIMEOUT 10)

add_executable(engine_binary_check integration/engine_binary_check.cpp
    "${plugin_sources}/game/game_connection_win.cpp")
target_link_libraries(engine_binary_check PRIVATE lobby_core bcrypt)
target_compile_options(engine_binary_check PRIVATE /UNDEBUG)
if(EXISTS "${PROJECT_SOURCE_DIR}/../../bin/engine.dll"
   AND EXISTS "${PROJECT_SOURCE_DIR}/../../left4dead2/bin/matchmaking.dll"
   AND EXISTS "${PROJECT_SOURCE_DIR}/../../bin/GameUI.dll")
    add_test(NAME engine_binary_check COMMAND engine_binary_check
        "${PROJECT_SOURCE_DIR}/../../bin/engine.dll"
        "${PROJECT_SOURCE_DIR}/../../left4dead2/bin/matchmaking.dll"
        "${PROJECT_SOURCE_DIR}/../../bin/GameUI.dll")
endif()

add_executable(ime_tests integration/ime_tests.cpp "${plugin_sources}/ui/input/ime.cpp")
target_include_directories(ime_tests PRIVATE "${plugin_sources}")
target_link_libraries(ime_tests PRIVATE imm32 user32)
target_compile_options(ime_tests PRIVATE /UNDEBUG)
add_test(NAME ime_tests COMMAND ime_tests)

add_executable(load_test integration/load_test.cpp)
target_include_directories(load_test PRIVATE "${plugin_sources}" "${PROJECT_BINARY_DIR}/generated")
add_test(NAME load_test COMMAND load_test $<TARGET_FILE:LobbyScreening>)

add_executable(steam_integration integration/steam_integration.cpp "${plugin_sources}/steam/steam.cpp")
target_link_libraries(steam_integration PRIVATE lobby_core)
target_compile_options(steam_integration PRIVATE /UNDEBUG)
set_target_properties(steam_integration PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/integration/neko/plugins")
add_test(NAME steam_integration COMMAND steam_integration $<TARGET_FILE:fake_steam>)

add_executable(room_integration integration/room_integration.cpp "${plugin_sources}/steam/room.cpp")
target_link_libraries(room_integration PRIVATE lobby_core)
target_compile_options(room_integration PRIVATE /UNDEBUG)
add_test(NAME room_integration COMMAND room_integration $<TARGET_FILE:fake_steam>)

add_executable(steam_concurrency_tests integration/steam_concurrency_tests.cpp
    "${plugin_sources}/steam/steam.cpp" "${plugin_sources}/steam/room.cpp")
target_link_libraries(steam_concurrency_tests PRIVATE lobby_core)
target_compile_options(steam_concurrency_tests PRIVATE /UNDEBUG)
add_test(NAME steam_concurrency_tests COMMAND steam_concurrency_tests $<TARGET_FILE:fake_steam>)

add_executable(channel_data_tests integration/channel_data_tests.cpp
    "${plugin_sources}/steam/lobby_probe.cpp" "${plugin_sources}/steam/probe_fetch.cpp"
    "${plugin_sources}/steam/channel_data.cpp" "${plugin_sources}/steam/steam.cpp" "${plugin_sources}/steam/room.cpp")
target_link_libraries(channel_data_tests PRIVATE lobby_core)
target_compile_options(channel_data_tests PRIVATE /UNDEBUG)
add_test(NAME channel_data_tests COMMAND channel_data_tests $<TARGET_FILE:fake_steam>)

add_executable(server_api_tests integration/server_api_tests.cpp
    "${plugin_sources}/steam/steam_server_api.cpp" "${plugin_sources}/steam/steam.cpp")
target_link_libraries(server_api_tests PRIVATE lobby_core)
target_compile_options(server_api_tests PRIVATE /UNDEBUG)
add_test(NAME server_api_tests COMMAND server_api_tests $<TARGET_FILE:fake_steam>)

add_executable(console_tests integration/console_tests.cpp "${plugin_sources}/game/game_ui.cpp")
target_include_directories(console_tests PRIVATE "${plugin_sources}")
target_compile_options(console_tests PRIVATE /UNDEBUG)
add_test(NAME console_tests COMMAND console_tests $<TARGET_FILE:fake_vstdlib> normal)
add_test(NAME console_conflict COMMAND console_tests $<TARGET_FILE:fake_vstdlib> conflict)

# A standalone D3D9 host checks drawing, input and plugin exports without the game.
add_executable(d3d_host hosts/d3d_host.cpp)
target_include_directories(d3d_host PRIVATE "${plugin_sources}")
target_link_libraries(d3d_host PRIVATE lobby_core d3d9 user32 imm32)
set(host_arguments $<TARGET_FILE:LobbyScreening> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib>)
add_test(NAME d3d_host COMMAND d3d_host ${host_arguments})
add_test(NAME ime_integration COMMAND d3d_host $<TARGET_FILE:hosting_ui_fixture> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib> --ime)
add_test(NAME ime_integration_ansi COMMAND d3d_host $<TARGET_FILE:hosting_ui_fixture> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib> --ime-ansi)
add_test(NAME controls_ui COMMAND d3d_host ${host_arguments} --controls)
add_test(NAME hotkey_restart COMMAND d3d_host ${host_arguments} --hotkey-restart)
add_test(NAME maximize_restore COMMAND d3d_host ${host_arguments} --maximize-restore)
add_test(NAME layout_ui COMMAND d3d_host $<TARGET_FILE:hosting_ui_fixture> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib> --layout-check $<TARGET_FILE:fake_steam>)
add_test(NAME profile_ui COMMAND d3d_host $<TARGET_FILE:hosting_ui_fixture> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib> --profiles $<TARGET_FILE:fake_steam>)
add_test(NAME matching_ui COMMAND d3d_host ${host_arguments} --matching-check $<TARGET_FILE:fake_steam>)
add_test(NAME server_group_ui COMMAND d3d_host ${host_arguments} --group-check $<TARGET_FILE:fake_steam>)
add_test(NAME hosting_ui COMMAND d3d_host $<TARGET_FILE:hosting_ui_fixture> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib> --hosting-check $<TARGET_FILE:fake_steam>)
add_test(NAME hosting_recovery_ui COMMAND d3d_host $<TARGET_FILE:hosting_ui_fixture> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib> --hosting-recovery-check $<TARGET_FILE:fake_steam>)
add_test(NAME server_history_ui COMMAND d3d_host $<TARGET_FILE:hosting_ui_fixture> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib> --server-history-check $<TARGET_FILE:fake_steam>)
add_test(NAME search_scheduling_ui COMMAND d3d_host $<TARGET_FILE:hosting_ui_fixture> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib> --search-scheduling-check $<TARGET_FILE:fake_steam>)
add_test(NAME channel_entry_ui COMMAND d3d_host $<TARGET_FILE:hosting_ui_fixture> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib> --channel-entry-check $<TARGET_FILE:fake_steam>)
add_test(NAME channel_pipeline_ui COMMAND d3d_host $<TARGET_FILE:hosting_ui_fixture> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib> --channel-pipeline-check $<TARGET_FILE:fake_steam>)
add_test(NAME background_ui COMMAND d3d_host $<TARGET_FILE:hosting_ui_fixture> $<TARGET_FILE:fake_inputsystem> $<TARGET_FILE:fake_vstdlib> --background-check $<TARGET_FILE:fake_steam>)
set_tests_properties(d3d_host ime_integration ime_integration_ansi controls_ui hotkey_restart
    maximize_restore layout_ui profile_ui matching_ui server_group_ui hosting_ui hosting_recovery_ui server_history_ui search_scheduling_ui channel_entry_ui channel_pipeline_ui background_ui PROPERTIES SKIP_RETURN_CODE 77)

# Directory cleanup must not change where existing tests create their artifacts.
get_property(lobby_tests DIRECTORY PROPERTY TESTS)
set_tests_properties(${lobby_tests} PROPERTIES WORKING_DIRECTORY "${PROJECT_BINARY_DIR}")
