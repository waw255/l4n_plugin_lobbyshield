#pragma once
#include <windows.h>
#include <d3d9.h>

namespace lobbyscreening {
bool install_overlay(IDirect3DDevice9* device, bool dxvk);
}
