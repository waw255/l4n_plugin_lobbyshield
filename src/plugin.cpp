#include "l4n_plugin.h"
#include "config.h"
#include "overlay.h"
#include "steam.h"
#include "version.h"
#include <windows.h>

namespace {
class LobbyScreeningPlugin final : public IL4NPlugin {
public:
    unsigned int GetInterfaceVersion() override { return 1; }
    const char* GetName() override { return "LobbyScreening"; }
    const char* GetVersion() override { return lobbyscreening::version; }
    void OnGameLaunch() override {
        std::string error;
        if (!lobbyscreening::ensure_default_config(lobbyscreening::config_directory(), error)) lobbyscreening::diagnostic(error);
    }
    void OnD3DDeviceCreated(void* device, bool dxvk) override {
        lobbyscreening::install_overlay(static_cast<IDirect3DDevice9*>(device), dxvk);
    }
};
}

extern "C" __declspec(dllexport) IL4NPlugin* GetL4NPluginInstance() {
    static LobbyScreeningPlugin plugin;
    return &plugin;
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(module);
    return TRUE;
}
