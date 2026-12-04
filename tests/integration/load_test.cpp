#include "plugin/l4n_plugin.h"
#include "version.h"
#include <cstdio>
#include <cstring>
#include <windows.h>

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    HMODULE module = LoadLibraryW(argv[1]);
    if (!module) { std::fprintf(stderr, "LoadLibrary failed: %lu\n", GetLastError()); return 3; }
    using Factory = IL4NPlugin* (__cdecl*)();
    auto factory = reinterpret_cast<Factory>(GetProcAddress(module, "GetL4NPluginInstance"));
    if (!factory) return 4;
    if (GetProcAddress(module,"HostingFixtureControl") || GetProcAddress(module,"HostingFixtureInspect") || GetProcAddress(module,"ServerBrowserFixtureInspect") || GetProcAddress(module,"ChannelFixtureControl") || GetProcAddress(module,"ChannelFixtureInspect")) return 6;
    if (GetProcAddress(module,"ChannelFixtureRect") || GetProcAddress(module,"ChannelFixtureReveal")) return 6;
    IL4NPlugin* plugin = factory();
    if (!plugin || plugin->GetInterfaceVersion() != 1 || std::strcmp(plugin->GetName(), "LobbyScreening") != 0 ||
        std::strcmp(plugin->GetVersion(), lobbyscreening::version) != 0) return 5;
    std::printf("L4N factory loaded: %s v%s\n", plugin->GetName(), plugin->GetVersion());
    FreeLibrary(module);
    return 0;
}
