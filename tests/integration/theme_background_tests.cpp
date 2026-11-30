#include "ui/theme/theme_background.h"
#include <imgui.h>
#include <cassert>
#include <fstream>
#include <iostream>
#include <windows.h>
using namespace lobbyscreening;
int main() {
    const auto root=std::filesystem::temp_directory_path()/(L"LobbyImage-"+std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(root);
    BITMAPFILEHEADER file{}; BITMAPINFOHEADER info{};
    file.bfType=0x4d42; file.bfOffBits=sizeof(file)+sizeof(info); file.bfSize=file.bfOffBits+200*100*4;
    info.biSize=sizeof(info); info.biWidth=200; info.biHeight=100; info.biPlanes=1; info.biBitCount=32; info.biCompression=BI_RGB;
    { std::ofstream out(root/L"背景.bmp",std::ios::binary); out.write(reinterpret_cast<char*>(&file),sizeof(file)); out.write(reinterpret_cast<char*>(&info),sizeof(info));
      std::vector<std::uint32_t> data(200*100,0xff1e638f); out.write(reinterpret_cast<char*>(data.data()),data.size()*4); }
    auto instance=GetModuleHandleW(nullptr); WNDCLASSW klass{}; klass.hInstance=instance; klass.lpfnWndProc=DefWindowProcW; klass.lpszClassName=L"LobbyThemeImageTest";
    assert(RegisterClassW(&klass)); HWND window=CreateWindowW(klass.lpszClassName,L"Image test",WS_OVERLAPPEDWINDOW,0,0,640,480,nullptr,nullptr,instance,nullptr); assert(window);
    auto* d3d=Direct3DCreate9(D3D_SDK_VERSION); assert(d3d);
    D3DPRESENT_PARAMETERS parameters{}; parameters.Windowed=TRUE; parameters.SwapEffect=D3DSWAPEFFECT_DISCARD; parameters.hDeviceWindow=window;
    IDirect3DDevice9* device=nullptr;
    const auto created=d3d->CreateDevice(D3DADAPTER_DEFAULT,D3DDEVTYPE_HAL,window,D3DCREATE_SOFTWARE_VERTEXPROCESSING,&parameters,&device);
    if(FAILED(created)) { d3d->Release(); DestroyWindow(window); return 77; }
    ImGui::CreateContext(); auto& io=ImGui::GetIO(); io.IniFilename=nullptr; io.DisplaySize={640,480}; io.DeltaTime=.016f;
    unsigned char* pixels; int w,h; io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h);
    ThemeBackground background; ThemeConfig theme; theme.background="背景.bmp"; theme.image_opacity=.4f;
    const auto frame=[&] {
        ImGui::NewFrame(); ImGui::SetNextWindowSize({400,300}); ImGui::Begin("Image"); background.draw(device,theme,root); ImGui::End(); ImGui::Render();
        IDirect3DTexture9* found=nullptr;
        for(int i=0;i<ImGui::GetDrawData()->CmdListsCount;++i) for(const auto& command:ImGui::GetDrawData()->CmdLists[i]->CmdBuffer)
            if(command.TextureId) found=static_cast<IDirect3DTexture9*>(command.TextureId);
        return found;
    };
    IDirect3DTexture9* image=nullptr;
    for(int i=0;i<200 && !(image=frame());++i) Sleep(10);
    assert(image && background.error().empty());
    D3DSURFACE_DESC desc{}; assert(SUCCEEDED(image->GetLevelDesc(0,&desc)) && desc.Width==200 && desc.Height==100 && desc.Format==D3DFMT_A8R8G8B8);
    background.reset(); assert(frame()); // Device reset can rebuild the texture from decoded pixels.
    theme.background.clear(); assert(!frame());
    theme.background="missing.png";
    for(int i=0;i<200 && background.error().empty();++i) { frame(); Sleep(10); }
    assert(!background.error().empty() && !frame());
    background.reset(); ImGui::DestroyContext(); device->Release(); d3d->Release(); DestroyWindow(window);
    std::filesystem::remove_all(root); std::cout<<"WIC Unicode image decode, D3D texture creation, reset, removal and invalid image handling passed\n";
}
