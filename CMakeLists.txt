cmake_minimum_required(VERSION 3.24)
project(LobbyScreening VERSION 1.3 LANGUAGES CXX)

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
        set(CMAKE_CXX_COMPILER_LAUNCHER "${CMAKE_COMMAND};-E;env;VSLANG=2052;cmd.exe;/d;/c;call;${CMAKE_CURRENT_SOURCE_DIR}/tools/msvc-utf8.cmd")
    endif()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# Keep DLL, host and fake-library paths stable when targets live in subdirectories.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
configure_file(src/plugin/version.h.in "${PROJECT_BINARY_DIR}/generated/version.h" @ONLY)
add_compile_options(/W4 /utf-8 /EHsc)
add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)

include(FetchContent)
FetchContent_Declare(imgui
    URL https://codeload.github.com/ocornut/imgui/zip/refs/tags/v1.90.9
    URL_HASH SHA256=4fa247c7abbb00fc255631479004de549b86a41f49fddd7d44cd2cf8d647c5a7
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(imgui)

# Production modules and test fixtures have separate target definitions.
add_subdirectory(src)
include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
