#pragma once
#include "ui/theme/theme.h"
#include <d3d9.h>
#include <future>
#include <vector>
struct ImDrawList;
struct ImDrawCmd;

namespace lobbyscreening {
// 解码在异步任务中完成；D3D 纹理创建、绘制和 reset 仍由渲染线程负责。
class ThemeBackground {
public:
    void draw(IDirect3DDevice9* device,const ThemeConfig& theme,const std::filesystem::path& root);
    void reset();
    const std::string& error() const { return error_; }
private:
    struct Pixels { unsigned width=0,height=0; std::vector<unsigned char> bytes; std::string error; };
    static Pixels decode(const std::filesystem::path& path);
    static void wrap_sampler(const ImDrawList*,const ImDrawCmd*);
    static void restore_sampler(const ImDrawList*,const ImDrawCmd*);
    std::future<Pixels> loading_;
    std::filesystem::path desired_,requested_,loaded_;
    Pixels pixels_;
    IDirect3DTexture9* texture_=nullptr;
    std::string error_;
    IDirect3DDevice9* device_=nullptr;
    DWORD sampler_u_=D3DTADDRESS_WRAP,sampler_v_=D3DTADDRESS_WRAP;
    bool texture_failed_=false;
};
}
