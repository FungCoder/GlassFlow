#include "app.h"
#include "version.h"
#include <dwmapi.h>
#include <windowsx.h>
#include <sstream>
#ifdef GLASSFLOW_DEVELOPMENT_TOOLS
#include <filesystem>
#include <fstream>
#endif

namespace gf {
namespace {
constexpr wchar_t compactClass[] = L"GlassFlow.Compact";
constexpr wchar_t panelClass[] = L"GlassFlow.Panel";
constexpr UINT trayMessage = WM_APP + 1;
constexpr UINT tick = 1, hoverTick = 2, smokeTick = 3;
enum : UINT { Show = 100, Topmost, Lock, Startup, FullStartup, AutoTheme, Dark, Light, Opaque,
    Rank, Pin, Diagnostic, Hide, Exit, Reset, Blog, StartupOff, AdapterPhysical = 200, AdapterAll, AdapterFirst = 1000 };
int pixels(HWND hwnd, int value) { return MulDiv(value, GetDpiForWindow(hwnd), 96); }
bool pointerIn(HWND hwnd, POINT point) {
    RECT rect{}; return IsWindowVisible(hwnd) && GetWindowRect(hwnd, &rect) && PtInRect(&rect, point);
}
}
App::App(bool smokeTest) : settings_(loadSettings()), smoke_(smokeTest) {
    if (smoke_) { settings_.opaque = false; settings_.topmost = true; }
    updateVisual();
}
void App::updateVisual() {
    visual_.light = settings_.autoTheme ? systemLightTheme() : settings_.light;
    visual_.opaque = settings_.opaque || !systemTransparency();
}
int App::run(HINSTANCE instance, int show) {
    instance_ = instance;
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_DBLCLKS; wc.lpfnWndProc = procedure; wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon; wc.lpszClassName = compactClass;
    if (!RegisterClassExW(&wc)) throw std::runtime_error("Cannot register window class");
    wc.lpszClassName = panelClass;
    if (!RegisterClassExW(&wc)) throw std::runtime_error("Cannot register panel class");
    compact_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED, compactClass, L"GlassFlow · 浮光流量",
        WS_POPUP, CW_USEDEFAULT, CW_USEDEFAULT, layout::compactWidth, layout::compactHeight, nullptr, nullptr, instance, this);
    if (!compact_) throw std::runtime_error("Cannot create floating window");
    panel_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, panelClass, L"GlassFlow · 实时应用排行",
        WS_POPUP, 0, 0, pixels(compact_, layout::panelWidth), pixels(compact_, layout::panelHeight), compact_, nullptr, instance, this);
    if (!panel_) throw std::runtime_error("Cannot create ranking panel");
    applyStyle(compact_); applyStyle(panel_);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(compact_, MONITOR_DEFAULTTOPRIMARY), &monitor);
    const int x = smoke_ ? 530 : settings_.x == INT_MIN ? monitor.rcWork.right - pixels(compact_, layout::compactWidth + 24) : settings_.x;
    const int y = smoke_ ? 390 : settings_.y == INT_MIN ? monitor.rcWork.top + pixels(compact_, 32) : settings_.y;
    SetWindowPos(compact_, settings_.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
        x, y, pixels(compact_, layout::compactWidth), pixels(compact_, layout::compactHeight), SWP_NOACTIVATE);
    fitCompact(false);
    if (!smoke_) tray(true);
    telemetry_.start(settings_.adapter);
    SetTimer(compact_, tick, 1000, nullptr);
    renderer_.paint(compact_, false, visual_);
    ShowWindow(compact_, show == SW_HIDE ? SW_SHOWNOACTIVATE : show);
    UpdateWindow(compact_);
    if (smoke_) { showPanel(true); SetTimer(compact_, smokeTick, 4500, nullptr); }
    MSG msg{};
    BOOL result;
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    telemetry_.stop();
    return result == -1 ? 1 : static_cast<int>(msg.wParam);
}
void App::applyStyle(HWND hwnd) {
    const BOOL dark = !visual_.light;
    const DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_DONOTROUND;
    const COLORREF border = DWMWA_COLOR_NONE;
    const DWMNCRENDERINGPOLICY nonClient = DWMNCRP_DISABLED;
    // The layered surface owns its actual per-pixel outline and alpha.
    // Disable the rectangular DWM backdrop, frame, and compositor shadow.
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
    const DWM_SYSTEMBACKDROP_TYPE backdrop = DWMSBT_NONE;
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
    const MARGINS margins{}; DwmExtendFrameIntoClientArea(hwnd, &margins);
    DwmSetWindowAttribute(hwnd, DWMWA_NCRENDERING_POLICY, &nonClient, sizeof(nonClient));
    SetWindowPos(hwnd, settings_.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
        SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
}
bool App::verifySurface() {
    hidePanel();
    renderer_.paint(compact_, false, visual_);
    const auto surface = renderer_.surfaceMetrics(compact_);
    const bool corners = std::all_of(surface.cornerAlpha.begin(), surface.cornerAlpha.end(),
        [](unsigned char alpha) { return alpha == 0; });
    const bool transparency = visual_.opaque ? surface.bodyAlpha == 255 : surface.bodyAlpha >= 160 && surface.bodyAlpha < 245;
    const auto style = GetWindowLongPtrW(compact_, GWL_STYLE);
    const auto extended = GetWindowLongPtrW(compact_, GWL_EXSTYLE);
    const bool noShadowFrame = (extended & WS_EX_LAYERED) && !(style & (WS_THICKFRAME | WS_CAPTION)) &&
        !(GetClassLongPtrW(compact_, GCL_STYLE) & CS_DROPSHADOW);
#ifdef GLASSFLOW_DEVELOPMENT_TOOLS
    const auto filename = visual_.light ? L"window-smoke-light.txt" : L"window-smoke-dark.txt";
    std::ofstream report(std::filesystem::path(executablePath()).parent_path() / filename);
    report << "WidthPixels=" << surface.width << "\nHeightPixels=" << surface.height
        << "\nDpi=" << GetDpiForWindow(compact_) << "\nCornerAlpha=";
    for (const auto alpha : surface.cornerAlpha) report << static_cast<int>(alpha) << ' ';
    report << "\nBodyAlpha=" << static_cast<int>(surface.bodyAlpha) << "\nTransparencyVerified=" << transparency
        << "\nShadowFrameDisabled=" << noShadowFrame << '\n';
    if (!report.good()) return false;
#endif
    return corners && transparency && noShadowFrame;
}
void App::refresh() {
    visual_.data = telemetry_.snapshot();
    InvalidateRect(compact_, nullptr, FALSE);
    if (panelVisible_) InvalidateRect(panel_, nullptr, FALSE);
    if (!smoke_) tray(false);
}
void App::tray(bool add) {
    tray_.cbSize = sizeof(tray_); tray_.hWnd = compact_; tray_.uID = 1;
    tray_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP; tray_.uCallbackMessage = trayMessage;
    tray_.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(1));
    const auto down = formatSpeed(visual_.data.total.down), up = formatSpeed(visual_.data.total.up);
    const auto tip = L"GlassFlow 浮光流量\n下载 " + down.number + L" " + down.unit + L"\n上传 " + up.number + L" " + up.unit;
    wcsncpy_s(tray_.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(add ? NIM_ADD : NIM_MODIFY, &tray_);
}
void App::positionPanel() {
    RECT compact{}; GetWindowRect(compact_, &compact);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(compact_, MONITOR_DEFAULTTONEAREST), &monitor);
    const int gap = pixels(compact_, 8);
    // Scale the entire panel uniformly when a small work area cannot fit its natural size.
    const int height = std::min(pixels(compact_, layout::panelHeight), static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top - gap * 2));
    const int width = std::min(MulDiv(height, layout::panelWidth, layout::panelHeight), static_cast<int>(monitor.rcWork.right - monitor.rcWork.left));
    int x = compact.right - width, y = compact.bottom + gap;
    if (y + height > monitor.rcWork.bottom) y = compact.top - height - gap;
    x = std::max<int>(monitor.rcWork.left, std::min<int>(x, monitor.rcWork.right - width));
    y = std::max<int>(monitor.rcWork.top, std::min<int>(y, monitor.rcWork.bottom - height));
    SetWindowPos(panel_, settings_.topmost ? HWND_TOPMOST : HWND_TOP, x, y, width, height, SWP_NOACTIVATE);
}
void App::showPanel(bool pin) {
    pinned_ = pinned_ || pin; updateVisual();
    positionPanel();
    if (!panelVisible_) {
        panelVisible_ = true;
        renderer_.paint(panel_, true, visual_);
        ShowWindow(panel_, SW_SHOWNOACTIVATE);
    }
    leaveTime_ = 0;
    SetTimer(compact_, hoverTick, 100, nullptr);
    InvalidateRect(panel_, nullptr, FALSE);
}
void App::hidePanel() {
    panelVisible_ = false; pinned_ = false;
    KillTimer(compact_, hoverTick); ShowWindow(panel_, SW_HIDE);
}
void App::fitCompact(bool snap) {
    RECT rect{}; GetWindowRect(compact_, &rect);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST), &monitor);
    const auto& work = monitor.rcWork;
    int x = std::clamp(rect.left, work.left, std::max(work.left, work.right - (rect.right - rect.left)));
    int y = std::clamp(rect.top, work.top, std::max(work.top, work.bottom - (rect.bottom - rect.top)));
    if (snap) {
        const int distance = pixels(compact_, 14), inset = pixels(compact_, 8);
        if (abs(x - work.left) < distance) x = work.left + inset;
        if (abs(x + rect.right - rect.left - work.right) < distance) x = work.right - (rect.right - rect.left) - inset;
        if (abs(y - work.top) < distance) y = work.top + inset;
        if (abs(y + rect.bottom - rect.top - work.bottom) < distance) y = work.bottom - (rect.bottom - rect.top) - inset;
    }
    SetWindowPos(compact_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (panelVisible_) positionPanel();
}
void App::persistPosition() {
    RECT rect{}; GetWindowRect(compact_, &rect);
    settings_.x = rect.left; settings_.y = rect.top;
    if (!smoke_) saveSettings(settings_);
}
void App::showError(const std::wstring& error) {
    MessageBoxW(compact_, error.c_str(), L"GlassFlow", MB_OK | MB_ICONINFORMATION);
}
void App::enableRanking() {
    if (isElevated()) {
        showError(L"应用采集发生错误，请查看诊断信息后退出并重新启动软件。\n" + visual_.data.traceError);
        return;
    }
    persistPosition();
    std::wstring error;
    if (!launchElevated(compact_, L"--takeover", error)) showError(error);
}
void App::diagnostics() {
    const auto& data = visual_.data;
    std::wostringstream report;
    report << L"GlassFlow " << applicationVersion << L"\n\n管理员权限：" << (isElevated() ? L"是" : L"否")
        << L"\n网络接口：" << data.adapterLabel << L"\n网络错误：" << data.networkError
        << L"\nETW 状态：" << static_cast<int>(data.traceState)
        << L"\nETW 错误：" << data.traceError << L"\n收到网络事件：" << data.events
        << L"\n解析失败或容量丢弃：" << data.decodeErrors << L"\nETW 丢失事件：" << data.lostEvents
        << L"\n\n总速度按所选网卡统计，应用排行为全系统 TCP/UDP。"
        << L"\nVPN、代理、回环和协议开销会使两种口径不同。"
        << L"\n普通模式启动时，应用排行需要手动授权。";
    showError(report.str());
}
void App::menu(POINT point) {
    menuOpen_ = true;
    HMENU root = CreatePopupMenu(), theme = CreatePopupMenu(), adapters = CreatePopupMenu();
    HMENU position = CreatePopupMenu(), startup = CreatePopupMenu();
    auto item = [](HMENU target, UINT id, const wchar_t* label, bool checked = false) {
        AppendMenuW(target, MF_STRING | (checked ? MF_CHECKED : 0), id, label);
    };
    const bool visible = IsWindowVisible(compact_) != FALSE;
    item(root, visible ? Hide : Show, visible ? L"隐藏悬浮窗" : L"显示悬浮窗");
    item(root, Pin, L"固定排行面板", pinned_);
    item(root, Topmost, L"始终置顶", settings_.topmost);
    item(position, Lock, L"锁定位置", settings_.locked);
    item(position, Reset, L"恢复默认位置");
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(position), L"窗口位置");
    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    item(theme, AutoTheme, L"跟随系统", settings_.autoTheme);
    item(theme, Dark, L"烟灰玻璃", !settings_.autoTheme && !settings_.light);
    item(theme, Light, L"冰川玻璃", !settings_.autoTheme && settings_.light);
    AppendMenuW(theme, MF_SEPARATOR, 0, nullptr); item(theme, Opaque, L"实色背景（提高可读性）", settings_.opaque);
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(theme), L"外观");
    item(adapters, AdapterPhysical, L"已连接物理网卡（默认）", settings_.adapter == 0);
    item(adapters, AdapterAll, L"全部网卡（可能重复计数）", settings_.adapter == UINT64_MAX);
    AppendMenuW(adapters, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < visual_.data.adapters.size() && i < 128; ++i) {
        const auto& adapter = visual_.data.adapters[i];
        item(adapters, AdapterFirst + static_cast<UINT>(i), adapter.name.c_str(), settings_.adapter == adapter.id);
    }
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(adapters), L"统计网卡");
    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    const bool advanced = elevatedStartupEnabled(), normal = startupEnabled();
    item(startup, StartupOff, L"关闭", !advanced && !normal);
    item(startup, Startup, L"普通启动", normal && !advanced);
    item(startup, FullStartup, L"启动并启用应用排行…", advanced);
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(startup), L"登录启动");
    if (!isElevated()) item(root, Rank, L"启用应用排行…");
    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    item(root, Diagnostic, L"诊断信息");
    item(root, Exit, L"退出 GlassFlow");
    SetForegroundWindow(compact_);
    const UINT choice = TrackPopupMenu(root, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, compact_, nullptr);
    DestroyMenu(root); PostMessageW(compact_, WM_NULL, 0, 0);
    menuOpen_ = false;
    if (choice) command(choice);
}
void App::command(UINT id) {
    std::wstring error;
    switch (id) {
    case Show: ShowWindow(compact_, SW_SHOWNORMAL); fitCompact(false); break;
    case Topmost: settings_.topmost = !settings_.topmost; break;
    case Lock: settings_.locked = !settings_.locked; break;
    case Startup:
    case StartupOff: {
        const bool normal = id == Startup;
        if (elevatedStartupEnabled()) {
            if (!isElevated()) {
                if (!launchElevated(compact_, normal ? L"--startup-mode normal" : L"--startup-mode off", error)) showError(error);
                break;
            }
            if (!setElevatedStartup(false, error)) { showError(error); break; }
        }
        if (!setStartup(normal, error)) showError(error);
        break;
    }
    case FullStartup:
        if (elevatedStartupEnabled()) break;
        if (!isElevated()) {
            if (!launchElevated(compact_, L"--configure-startup", error)) showError(error);
        } else {
            if (!setElevatedStartup(true, error)) showError(error);
            else if (!setStartup(false, error)) showError(L"高级启动已配置，但普通启动项移除失败：" + error);
        }
        break;
    case AutoTheme: settings_.autoTheme = true; break;
    case Dark: settings_.autoTheme = false; settings_.light = false; break;
    case Light: settings_.autoTheme = false; settings_.light = true; break;
    case Opaque: settings_.opaque = !settings_.opaque; break;
    case Rank: enableRanking(); break;
    case Pin: if (pinned_) hidePanel(); else showPanel(true); break;
    case Diagnostic: diagnostics(); break;
    case Blog: {
        const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(compact_, L"open", L"https://www.fungj.com", nullptr, nullptr, SW_SHOWNORMAL));
        if (result <= 32) showError(L"无法打开默认浏览器，请访问 www.fungj.com。");
        break;
    }
    case Hide: hidePanel(); ShowWindow(compact_, SW_HIDE); break;
    case Exit: DestroyWindow(compact_); return;
    case Reset: {
        MONITORINFO monitor{sizeof(monitor)}; GetMonitorInfoW(MonitorFromWindow(compact_, MONITOR_DEFAULTTOPRIMARY), &monitor);
        SetWindowPos(compact_, nullptr, monitor.rcWork.right - pixels(compact_, layout::compactWidth + 24), monitor.rcWork.top + pixels(compact_, 32), 0, 0, SWP_NOZORDER | SWP_NOSIZE);
        fitCompact(false); break;
    }
    default:
        if (id == AdapterPhysical) settings_.adapter = 0;
        else if (id == AdapterAll) settings_.adapter = UINT64_MAX;
        else if (id >= AdapterFirst && id - AdapterFirst < visual_.data.adapters.size())
            settings_.adapter = visual_.data.adapters[id - AdapterFirst].id;
        telemetry_.selectAdapter(settings_.adapter);
    }
    updateVisual(); applyStyle(compact_); applyStyle(panel_); persistPosition();
    InvalidateRect(compact_, nullptr, FALSE); InvalidateRect(panel_, nullptr, FALSE);
}
LRESULT CALLBACK App::procedure(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) {
        try { return self->message(hwnd, msg, wp, lp); }
        catch (const std::exception&) {
            logError(L"窗口操作失败。");
            if (msg == WM_PAINT) { ValidateRect(hwnd, nullptr); self->renderer_.discard(); return 0; }
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
LRESULT App::message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    const bool panel = hwnd == panel_;
    if (taskbarCreated_ && msg == taskbarCreated_) { if (!smoke_) tray(true); return 0; }
    switch (msg) {
    case WM_NCCALCSIZE: if (wp) return 0; break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{}; BeginPaint(hwnd, &paint);
        try { renderer_.paint(hwnd, panel, visual_); } catch (...) { EndPaint(hwnd, &paint); throw; }
        EndPaint(hwnd, &paint); return 0;
    }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE | TME_HOVER, hwnd, 300}; TrackMouseEvent(&tracking);
        if (!visual_.hovered) { visual_.hovered = true; InvalidateRect(hwnd, nullptr, FALSE); }
        if (panel) {
            RECT client{}; GetClientRect(hwnd, &client);
            const float x = GET_X_LPARAM(lp) * static_cast<float>(layout::panelWidth) / std::max(1L, client.right);
            const float y = GET_Y_LPARAM(lp) * static_cast<float>(layout::panelHeight) / std::max(1L, client.bottom);
            const auto link = layout::blogLink;
            const bool hovered = x >= link.left && x <= link.right && y >= link.top && y <= link.bottom;
            if (hovered != visual_.footerHovered) { visual_.footerHovered = hovered; InvalidateRect(hwnd, nullptr, FALSE); }
            SetCursor(LoadCursorW(nullptr, hovered ? IDC_HAND : IDC_ARROW));
        }
        if (panelVisible_) leaveTime_ = 0;
        return 0;
    }
    case WM_MOUSEHOVER: if (!panel && !dragging_) showPanel(); return 0;
    case WM_MOUSELEAVE: visual_.hovered = false; visual_.footerHovered = false; InvalidateRect(hwnd, nullptr, FALSE); return 0;
    case WM_LBUTTONDBLCLK: if (!panel) { if (pinned_) hidePanel(); else showPanel(true); } return 0;
    case WM_LBUTTONDOWN:
        if (!panel && !settings_.locked) {
            dragging_ = true; hidePanel(); ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, lp);
            dragging_ = false; return 0;
        }
        if (!panel) { showPanel(true); return 0; }
        else {
            RECT client{}; GetClientRect(hwnd, &client);
            const float x = GET_X_LPARAM(lp) * static_cast<float>(layout::panelWidth) / std::max(1L, client.right);
            const float y = GET_Y_LPARAM(lp) * static_cast<float>(layout::panelHeight) / std::max(1L, client.bottom);
            const auto button = layout::permissionButton;
            const auto link = layout::blogLink;
            if (y >= button.top && y <= button.bottom && x >= button.left && x <= button.right && visual_.data.traceState != TraceState::Running) enableRanking();
            else if (y >= link.top && y <= link.bottom && x >= link.left && x <= link.right) command(Blog);
            else if (y <= 38 && x >= 235) { POINT point{}; GetCursorPos(&point); menu(point); }
            return 0;
        }
    case WM_CONTEXTMENU: {
        POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (point.x == -1 && point.y == -1) { RECT rect{}; GetWindowRect(hwnd, &rect); point = {rect.left + 20, rect.top + 20}; }
        menu(point); return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) hidePanel();
        if (wp == VK_RETURN || wp == VK_SPACE) showPanel(true);
        if (wp == VK_F10) { POINT point{}; GetCursorPos(&point); menu(point); }
        return 0;
    case WM_TIMER:
        if (wp == tick) refresh();
        if (wp == hoverTick && !pinned_ && !menuOpen_) {
            POINT cursor{}; GetCursorPos(&cursor);
            if (pointerIn(compact_, cursor) || pointerIn(panel_, cursor)) leaveTime_ = 0;
            else if (!leaveTime_) leaveTime_ = GetTickCount64();
            else if (GetTickCount64() - leaveTime_ >= 450) hidePanel();
        }
        if (wp == smokeTick) {
            // Exercise the same layout/style code on both themes before closing the smoke run.
            const bool firstThemePassed = verifySurface();
            settings_.autoTheme = false; settings_.light = !visual_.light;
            updateVisual(); applyStyle(compact_); applyStyle(panel_);
            RECT rect{}; GetClientRect(compact_, &rect);
            const bool passed = rect.right == pixels(compact_, layout::compactWidth) &&
                rect.bottom == pixels(compact_, layout::compactHeight) && visual_.data.sampled && verifySurface() && firstThemePassed;
            DestroyWindow(compact_);
            if (!passed) PostQuitMessage(2);
        }
        return 0;
    case WM_EXITSIZEMOVE: fitCompact(true); persistPosition(); return 0;
    case WM_DISPLAYCHANGE: if (compact_) fitCompact(false); return 0;
    case WM_SIZE: InvalidateRect(hwnd, nullptr, FALSE); return 0;
    case WM_DPICHANGED:
        if (!panel) {
            const RECT suggested = *reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd, nullptr, suggested.left, suggested.top, MulDiv(layout::compactWidth, HIWORD(wp), 96), MulDiv(layout::compactHeight, HIWORD(wp), 96), SWP_NOZORDER | SWP_NOACTIVATE);
            fitCompact(false);
        }
        renderer_.discard(); return 0;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        updateVisual();
        if (compact_ && panel_) { applyStyle(compact_); applyStyle(panel_); InvalidateRect(compact_, nullptr, FALSE); InvalidateRect(panel_, nullptr, FALSE); }
        return 0;
    case trayMessage:
        if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) { POINT point{}; GetCursorPos(&point); menu(point); }
        else if (lp == WM_LBUTTONUP) { ShowWindow(compact_, SW_SHOWNORMAL); showPanel(true); }
        return 0;
    case WM_CLOSE: if (!panel) DestroyWindow(hwnd); else hidePanel(); return 0;
    case WM_DESTROY:
        if (!panel) {
            if (!smoke_) { persistPosition(); Shell_NotifyIconW(NIM_DELETE, &tray_); }
            if (panel_) DestroyWindow(panel_);
            PostQuitMessage(0);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}
