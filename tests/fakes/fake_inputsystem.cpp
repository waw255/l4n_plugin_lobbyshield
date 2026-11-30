#include <cstring>

namespace {
class FakeInputSystem {
public:
    virtual void Connect() {}
    virtual void Disconnect() {}
    virtual void QueryInterface() {}
    virtual void Init() {}
    virtual void Shutdown() {}
    virtual void AttachToWindow() {}
    virtual void DetachFromWindow() {}
    virtual void EnableInput(bool value) { enabled = value; ++changes; }
    bool enabled = true;
    int changes = 0;
};
FakeInputSystem instance;
}

extern "C" __declspec(dllexport) void* __cdecl CreateInterface(const char* name, int*) {
    return std::strcmp(name, "InputSystemVersion001") == 0 ? &instance : nullptr;
}

extern "C" __declspec(dllexport) bool __cdecl FakeInputEnabled() { return instance.enabled; }
extern "C" __declspec(dllexport) int __cdecl FakeInputChanges() { return instance.changes; }
