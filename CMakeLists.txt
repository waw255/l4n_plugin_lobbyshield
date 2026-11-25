cmake_minimum_required(VERSION 3.24)
project(LobbyScreening LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "LobbyScreening requires 32-bit MSVC on Windows")
endif()

if(CMAKE_GENERATOR MATCHES "^Ninja")
    get_filename_component(msvc_binary_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    if(EXISTS "${msvc_binary_dir}/1033/clui.dll")
        set(CMAKE_CL_SHOWINCLUDES_PREFIX "Note: including file:")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${CMAKE_COMMAND};-E;env;VSLANG=1033")
    elseif(EXISTS "${msvc_binary_dir}/2052/clui.dll")
        set(CMAKE_CL_SHOWINCLUDES_PREFIX "注意: 包含文件:")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${CMAKE_COMMAND};-E;env;VSLANG=2052")
    endif()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/W4 /utf-8 /EHsc)
add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)

include(FetchContent)
FetchContent_Declare(imgui
    URL https://codeload.github.com/ocornut/imgui/zip/refs/tags/v1.90.9
    URL_HASH SHA256=4fa247c7abbb00fc255631479004de549b86a41f49fddd7d44cd2cf8d647c5a7
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(imgui)

add_library(lobby_core STATIC src/core.cpp src/config.cpp src/installed_maps.cpp)
target_include_directories(lobby_core PUBLIC src)

add_library(LobbyScreening SHARED
    src/plugin.cpp src/steam.cpp src/overlay.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx9.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp)
target_include_directories(LobbyScreening PRIVATE src ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(LobbyScreening PRIVATE lobby_core d3d9 user32 gdi32 shell32 dwmapi imm32)
set_target_properties(LobbyScreening PROPERTIES PREFIX "" OUTPUT_NAME "LobbyScreening")

enable_testing()
add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests PRIVATE lobby_core)
target_compile_options(core_tests PRIVATE /UNDEBUG)
add_test(NAME core_tests COMMAND core_tests)
add_executable(config_tests tests/config_tests.cpp)
target_link_libraries(config_tests PRIVATE lobby_core)
target_compile_options(config_tests PRIVATE /UNDEBUG)
add_test(NAME config_tests COMMAND config_tests)
add_executable(load_test tests/load_test.cpp)
target_include_directories(load_test PRIVATE src)
add_test(NAME load_test COMMAND load_test $<TARGET_FILE:LobbyScreening>)
add_library(fake_steam SHARED tests/fake_steam.cpp)
target_include_directories(fake_steam PRIVATE src)
set_target_properties(fake_steam PROPERTIES OUTPUT_NAME steam_api RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/fake_steam")
add_executable(steam_integration tests/steam_integration.cpp src/steam.cpp)
target_link_libraries(steam_integration PRIVATE lobby_core)
target_compile_options(steam_integration PRIVATE /UNDEBUG)
set_target_properties(steam_integration PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/integration/neko/plugins")
add_test(NAME steam_integration COMMAND steam_integration $<TARGET_FILE:fake_steam>)
add_executable(d3d_host tests/d3d_host.cpp)
target_include_directories(d3d_host PRIVATE src)
target_link_libraries(d3d_host PRIVATE d3d9 user32)
add_library(fake_inputsystem SHARED tests/fake_inputsystem.cpp)
set_target_properties(fake_inputsystem PROPERTIES OUTPUT_NAME inputsystem RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/fake_inputsystem")
add_test(NAME d3d_host COMMAND d3d_host $<TARGET_FILE:LobbyScreening> $<TARGET_FILE:fake_inputsystem>)
set_tests_properties(d3d_host PROPERTIES SKIP_RETURN_CODE 77)
