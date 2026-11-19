#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>
#include <optional>
#include <vector>

namespace gf {
struct Bytes { uint64_t down = 0, up = 0; };
struct Rate { double down = 0, up = 0; };
struct AppRate {
    DWORD pid = 0;
    std::wstring name, path;
    Rate rate;
};
struct Adapter {
    uint64_t id = 0;
    std::wstring name;
    bool physical = false;
};
enum class TraceState { NeedsAdmin, Starting, Running, Failed, Stopped };
struct CpuTimes { uint64_t idle, kernel, user; };
inline std::optional<double> cpuUsage(CpuTimes before, CpuTimes after) {
    if (after.idle < before.idle || after.kernel < before.kernel || after.user < before.user)
        return std::nullopt;
    const auto idle = after.idle - before.idle;
    const auto kernel = after.kernel - before.kernel;
    // Windows includes idle time in kernel time.
    if (idle > kernel) return std::nullopt;
    const double user = static_cast<double>(after.user - before.user);
    const double total = static_cast<double>(kernel) + user;
    if (total == 0) return std::nullopt;
    return 100.0 * (static_cast<double>(kernel - idle) + user) / total;
}
struct MemoryUsage {
    uint64_t used, total;
    double percent() const { return 100.0 * static_cast<double>(used) / static_cast<double>(total); }
};
struct Snapshot {
    std::optional<double> cpuPercent;
    std::optional<MemoryUsage> memory;
    Rate total;
    std::vector<AppRate> downloads, uploads;
    std::vector<Adapter> adapters;
    std::wstring adapterLabel = L"正在读取网络接口";
    std::wstring networkError, traceError;
    TraceState traceState = TraceState::NeedsAdmin;
    uint64_t events = 0, decodeErrors = 0, lostEvents = 0;
    std::array<uint64_t, 4> protocolEvents{}; // TCPv4, TCPv6, UDPv4, UDPv6.
    bool sampled = false;
};
struct SpeedText { std::wstring number, unit; };
inline SpeedText formatSpeed(double bytesPerSecond) {
    if (!std::isfinite(bytesPerSecond) || bytesPerSecond < 0) bytesPerSecond = 0;
    constexpr std::array<const wchar_t*, 4> units{L"B/s", L"KB/s", L"MB/s", L"GB/s"};
    size_t unit = bytesPerSecond >= 1024 ? 1 : 0;
    double value = unit ? bytesPerSecond / 1024.0 : bytesPerSecond;
    while (value >= 1024 && unit < units.size() - 1) { value /= 1024; ++unit; }
    wchar_t buffer[64]{};
    swprintf_s(buffer, value >= 100 ? L"%.0f" : L"%.1f", value);
    // Keep the requested KB/s unit for idle and sub-kilobyte traffic.
    if (unit == 0) { unit = 1; swprintf_s(buffer, L"%.1f", bytesPerSecond / 1024); }
    return {buffer, units[unit]};
}
inline Rate calculateRate(Bytes previous, Bytes current, double seconds) {
    if (seconds <= 0 || !std::isfinite(seconds)) return {};
    return {current.down >= previous.down ? (current.down - previous.down) / seconds : 0,
            current.up >= previous.up ? (current.up - previous.up) / seconds : 0};
}
inline void sortTop(std::vector<AppRate>& rows, bool download) {
    const auto rate = [download](const AppRate& row) { return download ? row.rate.down : row.rate.up; };
    rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const auto& row) { return rate(row) <= 0; }), rows.end());
    const size_t count = std::min<size_t>(5, rows.size());
    std::partial_sort(rows.begin(), rows.begin() + count, rows.end(), [&](const auto& a, const auto& b) {
        return rate(a) == rate(b) ? a.name < b.name : rate(a) > rate(b);
    });
    rows.resize(count);
}
}
