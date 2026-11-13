#include "app.h"
#include <shellapi.h>
#include <sstream>
#ifdef GLASSFLOW_DEVELOPMENT_TOOLS
#include <filesystem>
#include <fstream>
#include <thread>
#include <chrono>
#endif

namespace {
#ifdef GLASSFLOW_DEVELOPMENT_TOOLS
int diagnose(const std::wstring& path) {
    gf::Telemetry telemetry;
    telemetry.start(0);
    std::this_thread::sleep_for(std::chrono::seconds(5));
    const auto sample = telemetry.snapshot();
    telemetry.stop();
    std::wostringstream report;
    report << L"GlassFlow diagnostics\nElevated=" << gf::isElevated()
        << L"\nSampled=" << sample.sampled << L"\nAdapters=" << sample.adapters.size()
        << L"\nDownloadBytesPerSecond=" << sample.total.down << L"\nUploadBytesPerSecond=" << sample.total.up
        << L"\nTraceState=" << static_cast<int>(sample.traceState)
        << L"\nEvents=" << sample.events << L"\nDecodeErrors=" << sample.decodeErrors
        << L"\nLostEvents=" << sample.lostEvents << L"\nNetworkError=" << sample.networkError
        << L"\nTraceError=" << sample.traceError << L"\n";
    report << L"TCPv4=" << sample.protocolEvents[0] << L"\nTCPv6=" << sample.protocolEvents[1]
        << L"\nUDPv4=" << sample.protocolEvents[2] << L"\nUDPv6=" << sample.protocolEvents[3] << L"\n";
    for (const auto& row : sample.downloads) report << L"DownloadPID=" << row.pid << L" BytesPerSecond=" << row.rate.down << L"\n";
    for (const auto& row : sample.uploads) report << L"UploadPID=" << row.pid << L" BytesPerSecond=" << row.rate.up << L"\n";
    std::ofstream file(std::filesystem::path(path), std::ios::binary);
    if (!file) return 3;
    file << gf::toUtf8(report.str());
    if (!file) return 3;
    return sample.sampled && sample.networkError.empty() ? 0 : 2;
}
#endif
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int count = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    const std::wstring mode = count > 1 ? args[1] : L"";
    const std::wstring argument = count > 2 ? args[2] : L"";
    if (args) LocalFree(args);
    HANDLE singleton = nullptr;
    int result = 0;
    try {
#ifdef GLASSFLOW_DEVELOPMENT_TOOLS
        if (mode == L"--preview") {
            if (argument.empty()) throw std::runtime_error("Preview output directory required");
            std::filesystem::create_directories(argument);
            gf::Renderer renderer;
            auto state = gf::previewState();
            renderer.exportPreview(argument + L"\\panel-dark.png", true, state);
            renderer.exportPreview(argument + L"\\compact-dark.png", false, state);
            state.light = true;
            renderer.exportPreview(argument + L"\\panel-light.png", true, state);
            renderer.exportPreview(argument + L"\\compact-light.png", false, state);
            state.light = false; state.data.traceState = gf::TraceState::NeedsAdmin;
            renderer.exportPreview(argument + L"\\panel-permission.png", true, state);
        } else if (mode == L"--diagnose") {
            if (argument.empty()) throw std::runtime_error("Diagnostic output path required");
            result = diagnose(argument);
        } else
#endif
        if (mode == L"--configure-startup" || mode == L"--startup-mode") {
            std::wstring error;
            const bool advanced = mode == L"--configure-startup";
            if (!advanced && argument != L"normal" && argument != L"off") throw std::invalid_argument("Invalid startup mode");
            bool success = gf::setElevatedStartup(advanced, error);
            if (success) success = gf::setStartup(!advanced && argument == L"normal", error);
            const wchar_t* message = advanced ? L"已启用登录启动与应用排行。请保持程序路径不变。"
                : argument == L"normal" ? L"已切换为普通登录启动。" : L"已关闭登录启动。";
            MessageBoxW(nullptr, success ? message : error.c_str(),
                L"GlassFlow", MB_OK | (success ? MB_ICONINFORMATION : MB_ICONERROR));
            result = success ? 0 : 1;
        } else {
            if (!mode.empty() && mode != L"--startup" && mode != L"--takeover" && mode != L"--smoke-test")
                throw std::invalid_argument("Unsupported command line option");
            if (mode == L"--takeover" && gf::isElevated()) {
                if (HWND old = FindWindowW(L"GlassFlow.Compact", nullptr)) {
                    DWORD oldPid = 0;
                    GetWindowThreadProcessId(old, &oldPid);
                    HANDLE oldProcess = OpenProcess(SYNCHRONIZE, FALSE, oldPid);
                    SendMessageTimeoutW(old, WM_CLOSE, 0, 0, SMTO_ABORTIFHUNG, 3000, nullptr);
                    if (oldProcess) {
                        const DWORD waited = WaitForSingleObject(oldProcess, 6000);
                        CloseHandle(oldProcess);
                        if (waited != WAIT_OBJECT_0) throw std::runtime_error("Previous instance did not shut down; retry after closing it");
                    }
                }
            }
            if (mode == L"--takeover" && argument == L"--transparent") {
                auto settings = gf::loadSettings();
                settings.opaque = false;
                gf::saveSettings(settings);
            }
            const auto mutexName = mode == L"--smoke-test"
                ? L"Local\\GlassFlow.Smoke." + std::to_wstring(GetCurrentProcessId())
                : std::wstring(L"Local\\GlassFlow.Desktop.Instance");
            singleton = CreateMutexW(nullptr, TRUE, mutexName.c_str());
            if (!singleton) throw std::runtime_error("Cannot create application mutex");
            if (GetLastError() == ERROR_ALREADY_EXISTS) {
                if (HWND old = FindWindowW(L"GlassFlow.Compact", nullptr)) {
                    ShowWindow(old, SW_SHOWNORMAL); SetForegroundWindow(old);
                }
            } else {
                gf::App app(mode == L"--smoke-test");
                result = app.run(instance, show);
            }
        }
    } catch (const std::exception& error) {
        const std::string message = error.what();
        const std::wstring text(message.begin(), message.end());
        gf::logError(text);
        bool interactiveError = mode != L"--smoke-test";
#ifdef GLASSFLOW_DEVELOPMENT_TOOLS
        interactiveError = interactiveError && mode != L"--diagnose" && mode != L"--preview";
#endif
        if (interactiveError)
            MessageBoxW(nullptr, (L"GlassFlow 无法启动：\n" + text).c_str(), L"GlassFlow", MB_OK | MB_ICONERROR);
        result = 1;
    }
    if (singleton) CloseHandle(singleton);
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
