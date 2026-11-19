#include "render.h"
#include <shellapi.h>
#include <stdexcept>

using Microsoft::WRL::ComPtr;
namespace gf {
namespace {
void check(HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("Direct2D rendering failed"); }
D2D1_COLOR_F color(UINT32 rgb, float alpha = 1) { return D2D1::ColorF(rgb, alpha); }
ComPtr<ID2D1SolidColorBrush> brush(ID2D1RenderTarget* target, D2D1_COLOR_F value) {
    ComPtr<ID2D1SolidColorBrush> result; check(target->CreateSolidColorBrush(value, &result)); return result;
}
void line(ID2D1RenderTarget* target, float x1, float y1, float x2, float y2, D2D1_COLOR_F value, float width = 1) {
    auto b = brush(target, value); target->DrawLine({x1, y1}, {x2, y2}, b.Get(), width);
}
void round(ID2D1RenderTarget* target, D2D1_RECT_F rect, float radius, D2D1_COLOR_F fill,
           D2D1_COLOR_F stroke = color(0, 0)) {
    auto b = brush(target, fill); const auto shape = D2D1::RoundedRect(rect, radius, radius);
    target->FillRoundedRectangle(shape, b.Get());
    if (stroke.a > 0) { b->SetColor(stroke); target->DrawRoundedRectangle(shape, b.Get(), 1); }
}
void surface(ID2D1RenderTarget* target, float width, float height, bool panel, bool light,
             bool opaque, bool hovered) {
    const float radius = static_cast<float>(panel ? layout::panelRadius : layout::compactRadius);
    // The layered window owns the outline; use a quiet rim instead of a glass gradient.
    round(target, {.5f, .5f, width - .5f, height - .5f}, radius,
          color(light ? 0xF5F6F8 : 0x161618, opaque ? 1.0f : .93f),
          color(light ? 0x26262B : 0xFFFFFF, hovered ? .24f : .14f));
}
void arrow(ID2D1RenderTarget* target, float x, float y, bool down, D2D1_COLOR_F value, float size = 12) {
    const float sign = down ? 1.0f : -1.0f;
    line(target, x, y - sign * size / 2, x, y + sign * size / 2, value, 1.6f);
    line(target, x, y + sign * size / 2, x - size / 3, y + sign * size / 6, value, 1.6f);
    line(target, x, y + sign * size / 2, x + size / 3, y + sign * size / 6, value, 1.6f);
}

}
struct Renderer::Surface {
    LONG width = 0, height = 0;
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    void* pixels = nullptr;
    ComPtr<IWICBitmap> image;
    ComPtr<ID2D1RenderTarget> target;
    ~Surface() {
        if (dc && previous) SelectObject(dc, previous);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
};
Renderer::Renderer() {
    check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf()));
    check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(write_.GetAddressOf())));
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_)));
}
Renderer::~Renderer() = default;
float Renderer::text(ID2D1RenderTarget* target, const std::wstring& value, D2D1_RECT_F rect,
                    float size, D2D1_COLOR_F tint, bool bold, bool mono, DWRITE_TEXT_ALIGNMENT alignment,
                    float leadingWidth) {
    const auto key = std::to_wstring(size) + (bold ? L"b" : L"r") + (mono ? L"m" : L"s");
    auto& format = fonts_[key];
    if (!format) {
        check(write_->CreateTextFormat(mono ? L"Bahnschrift" : L"Microsoft YaHei UI", nullptr,
            bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &format));
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    format->SetTextAlignment(alignment);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    ComPtr<IDWriteTextLayout> layout;
    check(write_->CreateTextLayout(value.c_str(), static_cast<UINT32>(value.size()), format.Get(),
        std::max(1.0f, rect.right - rect.left), std::max(1.0f, rect.bottom - rect.top), &layout));
    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(write_->CreateEllipsisTrimmingSign(format.Get(), &ellipsis))) layout->SetTrimming(&trim, ellipsis.Get());
    float groupLeft = rect.left;
    float textLeft = rect.left;
    if (leadingWidth > 0) {
        // Center the measured text and its leading icon together.
        DWRITE_TEXT_METRICS metrics{};
        check(layout->GetMetrics(&metrics));
        groupLeft += std::max(0.0f, (rect.right - rect.left - metrics.widthIncludingTrailingWhitespace - leadingWidth) / 2);
        textLeft = groupLeft + leadingWidth;
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }
    auto b = brush(target, tint);
    target->DrawTextLayout({textLeft, rect.top}, layout.Get(), b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    return groupLeft;
}
void Renderer::icon(ID2D1RenderTarget* target, const AppRate& app, D2D1_RECT_F rect, bool light) {
    if (!app.path.empty()) {
        auto found = icons_.find(app.path);
        if (found == icons_.end()) {
            if (icons_.size() > 128) icons_.clear();
            SHFILEINFOW info{};
            ComPtr<IWICBitmap> image;
            if (SHGetFileInfoW(app.path.c_str(), FILE_ATTRIBUTE_NORMAL, &info, sizeof(info), SHGFI_ICON | SHGFI_SMALLICON)) {
                wic_->CreateBitmapFromHICON(info.hIcon, &image); DestroyIcon(info.hIcon);
            }
            found = icons_.emplace(app.path, std::move(image)).first;
        }
        if (found->second) {
            ComPtr<ID2D1Bitmap> bitmap;
            if (SUCCEEDED(target->CreateBitmapFromWicBitmap(found->second.Get(), nullptr, &bitmap))) {
                target->DrawBitmap(bitmap.Get(), rect); return;
            }
        }
    }
    round(target, rect, 5, color(light ? 0xD8E2EC : 0x334454, .85f));
    text(target, app.name.empty() ? L"?" : app.name.substr(0, 1), rect, 10,
         color(light ? 0x2B475D : 0xC6E9F8), true, false, DWRITE_TEXT_ALIGNMENT_CENTER);
}
void Renderer::draw(ID2D1RenderTarget* target, bool panel, const VisualState& s) {
    const float width = static_cast<float>(panel ? layout::panelWidth : layout::compactWidth);
    const float height = static_cast<float>(panel ? layout::panelHeight : layout::compactHeight);
    const auto foreground = color(s.light ? 0x222228 : 0xF5F5F7);
    const auto muted = color(s.light ? 0x555761 : 0xB2B2BA);
    const auto down = color(s.light ? 0x005C9D : 0x70C4FF);
    const auto up = color(s.light ? 0x825300 : 0xF2BB69);
    target->Clear(color(0, 0));
    surface(target, width, height, panel, s.light, s.opaque, s.hovered);
    if (!panel) {
        auto speedRow = [&](bool download, float y) {
            const auto tint = download ? down : up;
            const auto speed = formatSpeed(download ? s.data.total.down : s.data.total.up);
            const auto value = s.data.sampled && s.data.networkError.empty()
                ? speed.number + L" " + speed.unit : L"— KB/s";
            const float left = text(target, value, {0, y, width, y + 20}, 11.5f, tint, false, true,
                DWRITE_TEXT_ALIGNMENT_CENTER, 12);
            arrow(target, left + 3, y + 10, download, tint, 8);
        };
        speedRow(false, 2); speedRow(true, 22);
        return;
    }
    text(target, L"浮光流量", {14, 9, 215, 34}, 14, foreground, true);
    text(target, L"···", {239, 8, 268, 35}, 18, muted, false, false, DWRITE_TEXT_ALIGNMENT_CENTER);
    const auto card = color(s.light ? 0xFFFFFF : 0x252528);
    const auto border = color(s.light ? 0x282830 : 0xFFFFFF, .09f);
    const auto track = color(s.light ? 0xDEE1E7 : 0x414147);
    const auto resourceCard = [&](float x, const wchar_t* title, std::optional<double> percent,
                                  const wchar_t* caption, D2D1_COLOR_F tint) {
        constexpr float cardWidth = 124;
        round(target, {x, 39, x + cardWidth, 98}, 10, card, border);
        wchar_t value[12] = L"—";
        if (percent) swprintf_s(value, L"%.0f%%", *percent);
        text(target, title, {x + 9, 43, x + 57, 65}, 11, muted, true);
        text(target, value, {x + 58, 41, x + cardWidth - 9, 66}, 17, foreground, true, true,
             DWRITE_TEXT_ALIGNMENT_TRAILING);
        text(target, caption, {x + 9, 65, x + cardWidth - 9, 84}, 10, muted);
        const float left = x + 9, right = x + cardWidth - 9;
        round(target, {left, 87, right, 90}, 1.5f, track);
        if (percent && *percent > 0) {
            const float filled = (right - left) * static_cast<float>(*percent / 100.0);
            round(target, {left, 87, left + filled, 90}, std::min(1.5f, filled / 2), tint);
        }
    };
    resourceCard(12, L"CPU", s.data.cpuPercent, s.data.cpuPercent ? L"处理器使用率" : L"等待读数",
                 color(s.light ? 0x006B9C : 0x64C8F4));
    wchar_t memoryCaption[48] = L"等待读数";
    std::optional<double> memoryPercent;
    if (const auto& memory = s.data.memory) {
        constexpr double gib = 1024.0 * 1024 * 1024;
        swprintf_s(memoryCaption, L"%.1f / %.1f GiB", static_cast<double>(memory->used) / gib,
                   static_cast<double>(memory->total) / gib);
        memoryPercent = memory->percent();
    }
    resourceCard(144, L"内存", memoryPercent, memoryCaption,
                 color(s.light ? 0x007854 : 0x77DFC0));
    auto section = [&](bool download, float y, const std::vector<AppRate>& rows) {
        const auto tint = download ? down : up;
        round(target, {12, y, 268, y + 100}, 10, card, border);
        text(target, download ? L"实时下载" : L"实时上传", {20, y + 1, 241, y + 25}, 12, tint, true);
        if (rows.empty()) {
            text(target, download ? L"当前没有下载活动" : L"当前没有上传活动",
                {20, y + 26, 260, y + 94}, 11, muted, false, false, DWRITE_TEXT_ALIGNMENT_CENTER);
            return;
        }
        const size_t count = std::min<size_t>(3, rows.size());
        for (size_t i = 0; i < count; ++i) {
            const auto& row = rows[i];
            const float top = y + 25 + static_cast<float>(i) * 23;
            const auto speed = formatSpeed(download ? row.rate.down : row.rate.up);
            icon(target, row, {20, top + 3, 36, top + 19}, s.light);
            text(target, row.name, {46, top, 167, top + 22}, 11, foreground);
            arrow(target, 181, top + 11, download, tint, 7);
            text(target, speed.number + L" " + speed.unit, {190, top, 260, top + 22},
                11, tint, false, true, DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
    };
    if (s.data.traceState == TraceState::Running) {
        section(false, 106, s.data.uploads);
        section(true, 213, s.data.downloads);
    } else {
        round(target, {12, 106, 268, 313}, 10, card, border);
        text(target, s.data.traceState == TraceState::Failed ? L"应用采集暂不可用" : L"应用排行需要管理员授权",
            {20, 137, 260, 171}, 13, foreground, false, false, DWRITE_TEXT_ALIGNMENT_CENTER);
        text(target, L"仅统计流量大小，不读取通信内容",
            {15, 175, 265, 200}, 10, muted, false, false, DWRITE_TEXT_ALIGNMENT_CENTER);
        round(target, layout::permissionButton, 6,
            color(s.light ? 0xE1EFFB : 0x233746), color(0x70C4FF, .26f));
        text(target, s.data.traceState == TraceState::Failed ? L"重新启动采集" : L"授权并启用排行",
            layout::permissionButton, 12, down, false, false, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    line(target, 12, 320, 268, 320, color(0x8FA0B2, .13f));
    const auto credit = s.footerHovered ? foreground : muted;
    text(target, L"风之翼灵'Blog · www.fungj.com", {12, 325, 268, 345}, 9, credit, false, false, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (!s.data.networkError.empty() || s.data.decodeErrors || s.data.lostEvents || !s.data.traceError.empty()) {
        auto warning = brush(target, up);
        target->FillEllipse(D2D1::Ellipse({227, 21}, 2, 2), warning.Get());
    }
}

void Renderer::paint(HWND window, bool panel, const VisualState& state) {
    RECT rect{}; GetClientRect(window, &rect);
    if (rect.right <= 0 || rect.bottom <= 0) return;
    auto& surface = targets_[window];
    if (!surface || surface->width != rect.right || surface->height != rect.bottom) {
        auto next = std::make_unique<Surface>();
        next->width = rect.right; next->height = rect.bottom;
        next->dc = CreateCompatibleDC(nullptr);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = rect.right; info.bmiHeader.biHeight = -rect.bottom;
        info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        next->bitmap = CreateDIBSection(next->dc, &info, DIB_RGB_COLORS, &next->pixels, nullptr, 0);
        if (!next->dc || !next->bitmap) throw std::runtime_error("Cannot allocate transparent window surface");
        next->previous = SelectObject(next->dc, next->bitmap);
        if (!next->previous || next->previous == HGDI_ERROR) {
            next->previous = nullptr;
            throw std::runtime_error("Cannot select transparent window bitmap");
        }
        check(wic_->CreateBitmap(rect.right, rect.bottom, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &next->image));
        const auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        check(factory_->CreateWicBitmapRenderTarget(next->image.Get(), properties, &next->target));
        next->target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        surface = std::move(next);
    }
    auto& target = surface->target;
    const float dpi = static_cast<float>(GetDpiForWindow(window));
    target->SetDpi(dpi, dpi);
    const float logicalWidth = static_cast<float>(panel ? layout::panelWidth : layout::compactWidth);
    const float logicalHeight = static_cast<float>(panel ? layout::panelHeight : layout::compactHeight);
    target->SetTransform(D2D1::Matrix3x2F::Scale(
        rect.right * 96.0f / dpi / logicalWidth, rect.bottom * 96.0f / dpi / logicalHeight));
    target->BeginDraw(); draw(target.Get(), panel, state);
    const HRESULT hr = target->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) { surface.reset(); return; }
    check(hr);
    const UINT stride = static_cast<UINT>(rect.right) * 4;
    check(surface->image->CopyPixels(nullptr, stride, stride * rect.bottom, static_cast<BYTE*>(surface->pixels)));
    RECT bounds{}; GetWindowRect(window, &bounds);
    POINT destination{bounds.left, bounds.top}, source{};
    SIZE size{rect.right, rect.bottom};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(window, nullptr, &destination, &size, surface->dc, &source, 0, &blend, ULW_ALPHA))
        throw std::runtime_error("Cannot present transparent window surface");
}
void Renderer::discard() { targets_.clear(); }
SurfaceMetrics Renderer::surfaceMetrics(HWND window) const {
    const auto found = targets_.find(window);
    if (found == targets_.end() || !found->second) throw std::runtime_error("Window has no rendered surface");
    const auto& surface = *found->second;
    const auto pixels = static_cast<const DWORD*>(surface.pixels);
    auto alpha = [&](int x, int y) { return static_cast<unsigned char>(pixels[y * surface.width + x] >> 24); };
    return {surface.width, surface.height,
        {alpha(1, 1), alpha(surface.width - 2, 1), alpha(1, surface.height - 2), alpha(surface.width - 2, surface.height - 2)},
        alpha(surface.width - 8, surface.height / 2)};
}
#ifdef GLASSFLOW_DEVELOPMENT_TOOLS
void Renderer::exportPreview(const std::wstring& path, bool panel, const VisualState& state) {
    const UINT width = panel ? layout::panelWidth : layout::compactWidth, height = panel ? layout::panelHeight : layout::compactHeight;
    ComPtr<IWICBitmap> bitmap;
    check(wic_->CreateBitmap(width * 2, height * 2, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap));
    ComPtr<ID2D1RenderTarget> target;
    auto properties = D2D1::RenderTargetProperties(); properties.dpiX = 192; properties.dpiY = 192;
    check(factory_->CreateWicBitmapRenderTarget(bitmap.Get(), properties, &target));
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->BeginDraw(); draw(target.Get(), panel, state); check(target->EndDraw());
    ComPtr<IWICStream> stream; check(wic_->CreateStream(&stream));
    check(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
    ComPtr<IWICBitmapEncoder> encoder;
    check(wic_->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    check(encoder->CreateNewFrame(&frame, nullptr)); check(frame->Initialize(nullptr));
    check(frame->SetSize(width * 2, height * 2));
    auto format = GUID_WICPixelFormat32bppBGRA; check(frame->SetPixelFormat(&format));
    check(frame->WriteSource(bitmap.Get(), nullptr)); check(frame->Commit()); check(encoder->Commit());
}
VisualState previewState() {
    VisualState state;
    state.data.sampled = true; state.data.traceState = TraceState::Running;
    state.data.total = {12.8 * 1024 * 1024, 328 * 1024};
    state.data.cpuPercent = 28;
    state.data.memory = MemoryUsage{103 * (1ULL << 30) / 10, 16ULL << 30};
    state.data.adapterLabel = L"Wi-Fi · 物理网卡";
    const wchar_t* names[]{L"Microsoft Edge", L"Steam", L"QQ 音乐", L"Windows 更新", L"GlassFlow"};
    for (int i = 0; i < 5; ++i) {
        state.data.downloads.push_back({static_cast<DWORD>(i), names[i], L"", {8.4 * 1024 * 1024 / (i * 3 + 1), 0}});
        state.data.uploads.push_back({static_cast<DWORD>(i), names[4 - i], L"", {0, 210.0 * 1024 / (i * 4 + 1)}});
    }
    return state;
}
#endif
}
