#include "plugin/l4n_plugin.h"
#include "storage/config.h"
#include "ui/overlay.h"
#include "steam/steam.h"
#include "version.h"
#include <windows.h>

namespace {
// 入口只处理 L4N 生命周期；Steam 会话由游戏持有，界面由 D3D9 回调驱动。
class LobbyScreeningPlugin final : public IL4NPlugin {
public:
    unsigned int GetInterfaceVersion() override { return 1; }
    const char* GetName() override { return "LobbyScreening"; }
    const char* GetVersion() override { return lobbyscreening::version; }
    void OnGameLaunch() override {
        std::string error;
        if (!lobbyscreening::prepare_storage(error)) lobbyscreening::diagnostic(error);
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
