#include "ui/theme/theme_background.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cstring>

namespace lobbyscreening {
ThemeBackground::Pixels ThemeBackground::decode(const std::filesystem::path& path) {
    Pixels out; std::error_code ec;
    if(!std::filesystem::is_regular_file(path,ec) || std::filesystem::file_size(path,ec)>64*1024*1024) { out.error="图片不存在或超过 64 MB。"; return out; }
    const auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    {
        using Microsoft::WRL::ComPtr;
        ComPtr<IWICImagingFactory> factory; ComPtr<IWICBitmapDecoder> decoder; ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICBitmapScaler> scaler; ComPtr<IWICFormatConverter> convert;
        bool ok=SUCCEEDED(hr) && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder)) &&
            SUCCEEDED(decoder->GetFrame(0,&frame)) && SUCCEEDED(frame->GetSize(&out.width,&out.height)) && out.width && out.height;
        IWICBitmapSource* source=frame.Get();
        if(ok && (out.width>4096 || out.height>4096)) {
            const auto ratio=4096.0f/(std::max)(out.width,out.height);
            out.width=(std::max)(1u,static_cast<unsigned>(out.width*ratio)); out.height=(std::max)(1u,static_cast<unsigned>(out.height*ratio));
            ok=SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && SUCCEEDED(scaler->Initialize(frame.Get(),out.width,out.height,WICBitmapInterpolationModeFant));
            source=scaler.Get();
        }
        if(ok) ok=SUCCEEDED(factory->CreateFormatConverter(&convert)) && SUCCEEDED(convert->Initialize(source,GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
        if(ok) { out.bytes.resize(static_cast<std::size_t>(out.width)*out.height*4); ok=SUCCEEDED(convert->CopyPixels(nullptr,out.width*4,static_cast<UINT>(out.bytes.size()),out.bytes.data())); }
        if(!ok) { out.bytes.clear(); out.error="图片无法读取，请使用 PNG、JPG 或 BMP。"; }
    }
    if(SUCCEEDED(hr)) CoUninitialize(); return out;
}
void ThemeBackground::reset() { if(texture_) { texture_->Release(); texture_=nullptr; } texture_failed_=false; }
void ThemeBackground::wrap_sampler(const ImDrawList*,const ImDrawCmd* command) {
    auto* self=static_cast<ThemeBackground*>(command->UserCallbackData);
    self->device_->GetSamplerState(0,D3DSAMP_ADDRESSU,&self->sampler_u_); self->device_->GetSamplerState(0,D3DSAMP_ADDRESSV,&self->sampler_v_);
    self->device_->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP); self->device_->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_WRAP);
}
void ThemeBackground::restore_sampler(const ImDrawList*,const ImDrawCmd* command) {
    auto* self=static_cast<ThemeBackground*>(command->UserCallbackData);
    self->device_->SetSamplerState(0,D3DSAMP_ADDRESSU,self->sampler_u_); self->device_->SetSamplerState(0,D3DSAMP_ADDRESSV,self->sampler_v_);
}
void ThemeBackground::draw(IDirect3DDevice9* device,const ThemeConfig& t,const std::filesystem::path& root) {
    device_=device;
    desired_=t.background.empty()?std::filesystem::path{}:root/std::filesystem::u8path(t.background);
    if(loading_.valid() && loading_.wait_for(std::chrono::milliseconds(0))==std::future_status::ready) {
        Pixels result;
        try { result=loading_.get(); } catch(const std::exception&) { result.error="图片解码失败。"; }
        if(requested_==desired_) { reset(); loaded_=requested_; pixels_=std::move(result); error_=pixels_.error; }
    }
    if(desired_.empty()) { reset(); pixels_={}; loaded_.clear(); return; }
    if(!loading_.valid() && loaded_!=desired_) {
        requested_=desired_; const auto path=requested_;
        loading_=std::async(std::launch::async,[path] { return decode(path); });
    }
    if(loaded_!=desired_ || pixels_.bytes.empty()) return;
    if(texture_failed_) return;
    if(!texture_) {
        D3DLOCKED_RECT lock{};
        if(FAILED(device->CreateTexture(pixels_.width,pixels_.height,1,D3DUSAGE_DYNAMIC,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&texture_,nullptr)) || FAILED(texture_->LockRect(0,&lock,nullptr,D3DLOCK_DISCARD))) { reset(); texture_failed_=true; error_="背景纹理创建失败。"; return; }
        for(unsigned y=0;y<pixels_.height;++y) std::memcpy(static_cast<char*>(lock.pBits)+y*lock.Pitch,pixels_.bytes.data()+y*pixels_.width*4,pixels_.width*4);
        texture_->UnlockRect(0);
    }
    auto pos=ImGui::GetWindowPos(),size=ImGui::GetWindowSize();
    const float title=ImGui::GetCurrentWindow()->TitleBarHeight; pos.y+=title; size.y-=title;
    const auto p=background_placement(static_cast<float>(pixels_.width),static_cast<float>(pixels_.height),size.x,size.y,t.image_fit);
    auto* draw=ImGui::GetWindowDrawList(); draw->PushClipRect(pos,ImVec2(pos.x+size.x,pos.y+size.y),true);
    if(t.image_fit==BackgroundFit::Tile) draw->AddCallback(wrap_sampler,this);
    draw->AddImage(texture_,ImVec2(pos.x+p.x,pos.y+p.y),ImVec2(pos.x+p.x+p.width,pos.y+p.y+p.height),ImVec2(0,0),ImVec2(p.u1,p.v1),IM_COL32(255,255,255,static_cast<int>(t.image_opacity*255)));
    if(t.image_fit==BackgroundFit::Tile) draw->AddCallback(restore_sampler,this);
    draw->PopClipRect();
}
}
