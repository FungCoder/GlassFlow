#include "model.h"
#include "telemetry.h"
#include "platform.h"
#include <objbase.h>
#include <winsock2.h>
#include <iostream>
#include <limits>
#include <thread>
#include <chrono>
#include <fstream>
#include <filesystem>
#include <stdexcept>

namespace {
int failures = 0;
void expect(bool condition, const char* message) {
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
}
void emitLocalTraffic() {
    WSADATA data{};
    expect(WSAStartup(MAKEWORD(2, 2), &data) == 0, "Winsock fixture initializes");
    SOCKET receiver = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    SOCKET sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in address{}; address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const bool bound = receiver != INVALID_SOCKET && sender != INVALID_SOCKET &&
        bind(receiver, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
    expect(bound, "local UDP fixture binds");
    if (bound) {
        int size = sizeof(address); getsockname(receiver, reinterpret_cast<sockaddr*>(&address), &size);
        char bytes[1024]{};
        expect(sendto(sender, bytes, sizeof(bytes), 0, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == sizeof(bytes),
            "local UDP fixture emits traffic");
    }
    if (receiver != INVALID_SOCKET) closesocket(receiver);
    if (sender != INVALID_SOCKET) closesocket(sender);
    WSACleanup();
}
}
int wmain(int count, wchar_t** arguments) {
    std::ofstream report;
    auto originalError = std::cerr.rdbuf();
    if (count > 1) {
        report.open(std::filesystem::path(arguments[1]));
        if (report) std::cerr.rdbuf(report.rdbuf());
    }
    using namespace gf;
    const auto executable = std::filesystem::path(arguments[0]).parent_path() / L"bin" / L"GlassFlow.exe";
    HMODULE release = LoadLibraryExW(executable.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    expect(release != nullptr, "release executable can be inspected as a data resource");
    if (release) {
        const auto license = FindResourceW(release, MAKEINTRESOURCEW(101), RT_RCDATA);
        const auto notices = FindResourceW(release, MAKEINTRESOURCEW(102), RT_RCDATA);
        expect(license && SizeofResource(release, license) > 500, "MIT license embedded in single executable");
        expect(notices && SizeofResource(release, notices) > 100, "source notice embedded in single executable");
        FreeLibrary(release);
    }
    const std::wstring testKey = L"Software\\GlassFlowTests-" + std::to_wstring(GetCurrentProcessId());
    const auto defaults = loadSettings(testKey.c_str());
    expect(defaults.x == INT_MIN && defaults.topmost && !defaults.opaque, "missing registry settings use defaults");
    Settings saved;
    saved.x = -1920; saved.y = -240; saved.adapter = UINT64_MAX;
    saved.topmost = false; saved.locked = true; saved.autoTheme = false; saved.light = true;
    saveSettings(saved, testKey.c_str());
    const auto restored = loadSettings(testKey.c_str());
    expect(restored.x == saved.x && restored.y == saved.y && restored.adapter == saved.adapter,
        "registry preserves negative coordinates and 64-bit adapter IDs");
    expect(!restored.topmost && restored.locked && !restored.autoTheme && restored.light,
        "registry preserves appearance and position flags");
    HKEY invalidKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, testKey.c_str(), 0, KEY_SET_VALUE, &invalidKey) == ERROR_SUCCESS) {
        const wchar_t invalid[] = L"not-a-number";
        RegSetValueExW(invalidKey, L"adapter", 0, REG_SZ, reinterpret_cast<const BYTE*>(invalid), sizeof(invalid));
        RegCloseKey(invalidKey);
        expect(loadSettings(testKey.c_str()).adapter == 0, "malformed registry data falls back safely");
    } else expect(false, "registry fixture is writable");
    expect(RegDeleteTreeW(HKEY_CURRENT_USER, testKey.c_str()) == ERROR_SUCCESS, "registry fixture is removed");
    expect(toUtf8(L"流量") == "\xE6\xB5\x81\xE9\x87\x8F", "Chinese diagnostics use UTF-8");
    expect(exceptionText(std::runtime_error("启动失败")) == L"启动失败", "Chinese exception text is decoded as UTF-8");
    expect(exceptionText(std::runtime_error("Startup failed")) == L"Startup failed", "ASCII exception text is preserved");
    expect(exceptionText(std::runtime_error("")) == L"未知错误", "empty exception text has a fallback");
    expect(exceptionText(std::runtime_error("\xFF")) == L"\uFFFD",
        "malformed UTF-8 exception text uses a replacement character");
    expect(formatSpeed(0).number == L"0.0" && formatSpeed(0).unit == L"KB/s", "idle uses KB/s");
    expect(formatSpeed(1024).number == L"1.0" && formatSpeed(1024).unit == L"KB/s", "kilobyte threshold");
    expect(formatSpeed(1024 * 1024).unit == L"MB/s", "megabyte threshold");
    expect(formatSpeed(1024.0 * 1024 * 1024).unit == L"GB/s", "gigabyte threshold");
    expect(formatSpeed(-2).number == L"0.0", "negative input");
    expect(formatSpeed(std::numeric_limits<double>::infinity()).number == L"0.0", "infinite input");
    expect(formatSpeed(std::numeric_limits<double>::quiet_NaN()).number == L"0.0", "NaN input");
    auto rate = calculateRate({100, 200}, {1100, 600}, 2);
    expect(rate.down == 500 && rate.up == 200, "elapsed time normalization");
    rate = calculateRate({2000, 3000}, {5, 7}, 1);
    expect(rate.down == 0 && rate.up == 0, "counter reset cannot underflow");
    expect(calculateRate({}, {5, 7}, 0).up == 0, "zero time guarded");
    const CpuTimes baseline{100, 200, 100};
    expect(cpuUsage(baseline, {150, 260, 140}) == 50.0, "CPU excludes idle from kernel time");
    expect(cpuUsage(baseline, {200, 300, 100}) == 0.0, "idle CPU is zero percent");
    expect(cpuUsage(baseline, {100, 250, 150}) == 100.0, "fully busy CPU is 100 percent");
    expect(!cpuUsage(baseline, baseline) && !cpuUsage(baseline, {99, 250, 150}) &&
        !cpuUsage(baseline, {200, 250, 150}), "invalid CPU deltas have no reading");
    expect(MemoryUsage{3, 4}.percent() == 75.0, "physical memory usage ratio");
    std::vector<AppRate> rows;
    for (int i = 0; i < 9; ++i) rows.push_back({static_cast<DWORD>(i), std::to_wstring(i), L"", {static_cast<double>(i), static_cast<double>(8 - i)}});
    auto uploads = rows;
    sortTop(rows, true); sortTop(uploads, false);
    expect(rows.size() == 5 && rows.front().pid == 8 && rows.back().pid == 4, "download top five ordering");
    expect(uploads.size() == 5 && uploads.front().pid == 0 && uploads.back().pid == 4, "upload ordering independent of download");
    rows = {{0, L"idle", L"", {}}}; sortTop(rows, true);
    expect(rows.empty(), "zero traffic omitted");
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Telemetry telemetry;
        telemetry.start(UINT64_MAX);
        emitLocalTraffic();
        std::this_thread::sleep_for(std::chrono::milliseconds(1250));
        auto snapshot = telemetry.snapshot();
        if (isElevated()) {
            for (int retry = 0; retry < 30 && snapshot.events == 0; ++retry) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                snapshot = telemetry.snapshot();
            }
        }
        expect(snapshot.sampled, "background sampler reaches second sample");
        expect(std::isfinite(snapshot.total.down) && snapshot.total.down >= 0, "real adapter rate valid");
        expect(snapshot.cpuPercent && *snapshot.cpuPercent >= 0 && *snapshot.cpuPercent <= 100,
            "live CPU usage is valid without enabling ranking");
        expect(snapshot.memory && snapshot.memory->total > 0 && snapshot.memory->used <= snapshot.memory->total,
            "live physical memory usage is valid without enabling ranking");
        if (!isElevated()) expect(snapshot.traceState == TraceState::NeedsAdmin, "unprivileged mode reports permission requirement");
        else {
            expect(snapshot.traceState == TraceState::Running, "elevated ETW starts");
            expect(snapshot.events > 0 && snapshot.decodeErrors == 0, "owned callback survives initialization and parses live events");
        }
        telemetry.selectAdapter(UINT64_MAX - 10);
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        snapshot = telemetry.snapshot();
        expect(!snapshot.networkError.empty() && snapshot.total.down == 0, "disconnected selection reports error");
        expect(snapshot.cpuPercent && snapshot.memory, "resource usage survives an unavailable network interface");
        const auto start = std::chrono::steady_clock::now();
        telemetry.stop(); telemetry.stop();
        expect(std::chrono::steady_clock::now() - start < std::chrono::seconds(5), "shutdown is bounded and repeatable");
    }
    if (SUCCEEDED(com)) CoUninitialize();
    if (!failures) std::cout << "All core checks passed.\n";
    std::cerr.rdbuf(originalError);
    return failures ? 1 : 0;
}
