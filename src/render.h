#pragma once
#include "model.h"
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <unordered_map>
#include <memory>

namespace gf {
namespace layout {
inline constexpr int compactWidth = 84, compactHeight = 44;
inline constexpr int panelWidth = 280, panelHeight = 352;
inline constexpr int compactRadius = 10, panelRadius = 15;
inline constexpr D2D1_RECT_F permissionButton{35, 216, 245, 250};
inline constexpr D2D1_RECT_F blogLink{12, 322, 268, 349};
}
struct VisualState {
    Snapshot data;
    bool light = false, opaque = false, hovered = false, footerHovered = false;
};
struct SurfaceMetrics {
    int width = 0, height = 0;
    std::array<unsigned char, 4> cornerAlpha{};
    unsigned char bodyAlpha = 0;
};
class Renderer {
public:
    Renderer();
    ~Renderer();
    void paint(HWND window, bool panel, const VisualState& state);
    void discard();
#ifdef GLASSFLOW_DEVELOPMENT_TOOLS
    void exportPreview(const std::wstring& path, bool panel, const VisualState& state);
#endif
    SurfaceMetrics surfaceMetrics(HWND window) const;
private:
    struct Surface;
    Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
    Microsoft::WRL::ComPtr<IDWriteFactory> write_;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic_;
    std::unordered_map<HWND, std::unique_ptr<Surface>> targets_;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<IWICBitmap>> icons_;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<IDWriteTextFormat>> fonts_;
    void draw(ID2D1RenderTarget* target, bool panel, const VisualState& state);
    float text(ID2D1RenderTarget* target, const std::wstring& value, D2D1_RECT_F rect,
              float size, D2D1_COLOR_F color, bool bold = false, bool mono = false,
              DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING,
              float leadingWidth = 0);
    void icon(ID2D1RenderTarget* target, const AppRate& app, D2D1_RECT_F rect, bool light);
};
#ifdef GLASSFLOW_DEVELOPMENT_TOOLS
VisualState previewState();
#endif
}
