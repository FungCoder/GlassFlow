#pragma once
#include "platform.h"
#include "telemetry.h"
#include "render.h"
#include <shellapi.h>

namespace gf {
class App {
public:
    explicit App(bool smokeTest = false);
    int run(HINSTANCE instance, int show);
private:
    Settings settings_;
    Telemetry telemetry_;
    Renderer renderer_;
    VisualState visual_;
    HWND compact_ = nullptr, panel_ = nullptr;
    HINSTANCE instance_ = nullptr;
    bool panelVisible_ = false, pinned_ = false, menuOpen_ = false;
    bool smoke_ = false, dragging_ = false;
    ULONGLONG leaveTime_ = 0;
    UINT taskbarCreated_ = 0;
    NOTIFYICONDATAW tray_{};
    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT message(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    void applyStyle(HWND hwnd);
    bool verifySurface();
    void updateVisual();
    void refresh();
    void tray(bool add);
    void menu(POINT point);
    void command(UINT id);
    void showPanel(bool pin = false);
    void hidePanel();
    void positionPanel();
    void fitCompact(bool snap);
    void persistPosition();
    void showError(const std::wstring& error);
    void enableRanking();
    void diagnostics();
};
}
