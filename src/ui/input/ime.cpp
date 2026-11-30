#include "ui/input/ime.h"
#include <utility>

namespace lobbyscreening {

bool read_ime_result(HIMC context, std::wstring& result, ImeReadComposition read) {
    result.clear();
    if (!context || !read) return false;
    const LONG size = read(context, GCS_RESULTSTR, nullptr, 0);
    if (size <= 0 || size > 65536 || size % sizeof(wchar_t) != 0) return false;
    std::wstring text(static_cast<std::size_t>(size) / sizeof(wchar_t), L'\0');
    if (read(context, GCS_RESULTSTR, text.data(), static_cast<DWORD>(size)) != size) return false;
    result = std::move(text);
    return true;
}

void ImeSession::update(HWND window, bool active) {
    if (!window) return;
    HIMC current = ImmGetContext(window);
    if (current) ImmReleaseContext(window, current);
    if (attached_ && (!active || current != attached_)) {
        if (current == attached_) {
            ImmAssociateContext(window, nullptr);
            current = ImmGetContext(window);
            if (current) ImmReleaseContext(window, current);
            if (current == attached_) return;
        }
        if (owned_) ImmDestroyContext(owned_);
        attached_ = nullptr;
        owned_ = nullptr;
    }
    if (!active || current) return;
    ImmAssociateContextEx(window, nullptr, IACE_DEFAULT);
    current = ImmGetContext(window);
    if (!current) {
        owned_ = ImmCreateContext();
        if (!owned_) return;
        ImmAssociateContext(window, owned_);
        current = ImmGetContext(window);
        if (current != owned_) {
            if (current) ImmReleaseContext(window, current);
            ImmDestroyContext(owned_);
            owned_ = nullptr;
            return;
        }
    }
    attached_ = current;
    ImmReleaseContext(window, current);
}

}
