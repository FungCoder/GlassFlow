#include "telemetry.h"
#include "platform.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <krabs.hpp>
#include <condition_variable>
#include <thread>
#include <mutex>
#include <unordered_map>
#include <chrono>
#include <atomic>
#include <cwctype>

namespace gf {
using Clock = std::chrono::steady_clock;
namespace {
struct ProcessInfo { std::wstring name, path; Clock::time_point checked; };
ProcessInfo resolveProcess(DWORD pid) {
    ProcessInfo info{L"PID " + std::to_wstring(pid), L"", Clock::now()};
    if (pid == 0 || pid == 4) { info.name = L"System"; return info; }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return info;
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    if (QueryFullProcessImageNameW(process, 0, path.data(), &size)) {
        path.resize(size); info.path = path;
        const auto separator = path.find_last_of(L"\\/");
        info.name = path.substr(separator == std::wstring::npos ? 0 : separator + 1);
    }
    CloseHandle(process);
    return info;
}
std::wstring exceptionText(const std::exception& error) {
    const char* text = error.what();
    const int size = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (size <= 0) return L"未知采集错误";
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, result.data(), size);
    result.resize(size - 1);
    return result;
}
}
struct Telemetry::Impl {
    mutable std::mutex viewMutex;
    Snapshot view;
    std::mutex eventMutex;
    std::unordered_map<DWORD, Bytes> pending;
    std::unordered_map<DWORD, ProcessInfo> processes;
    std::unordered_map<uint64_t, Bytes> previous;
    std::atomic<uint64_t> adapter{0}, events{0}, decodeErrors{0};
    std::array<std::atomic<uint64_t>, 4> protocolEvents{};
    std::atomic<bool> stopping{false};
    std::thread sampler, consumer;
    std::mutex sleepMutex;
    std::condition_variable wake;
    std::unique_ptr<krabs::kernel_trace> trace;
    krabs::kernel::network_tcpip_provider tcp;
    krabs::kernel_provider udp{EVENT_TRACE_FLAG_NETWORK_TCPIP, krabs::guids::udp_ip};
    Clock::time_point lastSample = Clock::now();
    std::optional<CpuTimes> previousCpu;
    uint64_t lastAdapter = UINT64_MAX - 1;

    void event(const EVENT_RECORD& record, const krabs::trace_context& context) noexcept {
        const auto opcode = record.EventHeader.EventDescriptor.Opcode;
        const bool download = opcode == 11 || opcode == 27;
        if (!download && opcode != 10 && opcode != 26) return;
        try {
            krabs::schema schema(record, context.schema_locator);
            krabs::parser parser(schema);
            // The payload PID, not EventHeader.ProcessId, attributes receive events correctly.
            const auto pid = parser.parse<uint32_t>(L"PID");
            const auto size = parser.parse<uint32_t>(L"size");
            std::lock_guard lock(eventMutex);
            if (pending.size() >= 8192 && pending.find(pid) == pending.end()) { ++decodeErrors; return; }
            auto& bytes = pending[pid];
            (download ? bytes.down : bytes.up) += size;
            ++events;
            const size_t protocol = (IsEqualGUID(record.EventHeader.ProviderId, krabs::guids::udp_ip) ? 2 : 0)
                + (opcode >= 26 ? 1 : 0);
            ++protocolEvents[protocol];
        } catch (...) { ++decodeErrors; }
    }
    void startTrace() {
        if (!isElevated()) return;
        try {
            trace = std::make_unique<krabs::kernel_trace>(L"GlassFlow-Network-" + std::to_wstring(GetCurrentProcessId()));
            EVENT_TRACE_PROPERTIES properties{};
            properties.BufferSize = 64;
            properties.MinimumBuffers = 4;
            properties.MaximumBuffers = 32;
            properties.FlushTimer = 1;
            trace->set_trace_properties(&properties);
            // krabsetw retains non-const lvalues by reference. Const selects its
            // owning overload so callbacks remain alive after startTrace returns.
            const auto callback = [this](const EVENT_RECORD& record, const krabs::trace_context& context) { event(record, context); };
            tcp.add_on_event_callback(callback); udp.add_on_event_callback(callback);
            trace->enable(tcp); trace->enable(udp);
            trace->open();
            { std::lock_guard lock(viewMutex); view.traceState = TraceState::Running; }
            consumer = std::thread([this] {
                try {
                    trace->process();
                    if (!stopping) throw std::runtime_error("ETW session stopped unexpectedly");
                } catch (const std::exception& error) { failTrace(exceptionText(error)); }
            });
        } catch (const std::exception& error) { failTrace(exceptionText(error)); }
    }
    void failTrace(const std::wstring& message) {
        logError(L"ETW: " + message);
        std::lock_guard lock(viewMutex);
        view.traceState = TraceState::Failed; view.traceError = message;
    }
    void sampleAdapters(Snapshot& next, double seconds) {
        MIB_IF_TABLE2* table = nullptr;
        const auto status = GetIfTable2(&table);
        if (status != NO_ERROR) { next.networkError = errorMessage(status); previous.clear(); return; }
        const auto selection = adapter.load();
        const bool changed = selection != lastAdapter;
        if (changed) previous.clear();
        lastAdapter = selection;
        size_t selected = 0;
        std::unordered_map<uint64_t, Bytes> current;
        for (ULONG index = 0; index < table->NumEntries; ++index) {
            const auto& row = table->Table[index];
            if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK || row.OperStatus != IfOperStatusUp || row.InterfaceAndOperStatusFlags.FilterInterface) continue;
            const uint64_t id = row.InterfaceLuid.Value;
            const bool physical = row.InterfaceAndOperStatusFlags.HardwareInterface != 0;
            next.adapters.push_back({id, row.Alias, physical});
            const bool include = selection == UINT64_MAX || (selection == 0 ? physical : selection == id);
            if (!include) continue;
            ++selected;
            if (selection != 0 && selection != UINT64_MAX) next.adapterLabel = row.Alias;
            const Bytes bytes{row.InOctets, row.OutOctets};
            current[id] = bytes;
            if (const auto old = previous.find(id); old != previous.end()) {
                const auto rate = calculateRate(old->second, bytes, seconds);
                next.total.down += rate.down; next.total.up += rate.up;
            }
        }
        FreeMibTable(table);
        previous = std::move(current);
        next.sampled = !changed;
        if (selection == 0) next.adapterLabel = L"物理网卡 · " + std::to_wstring(selected) + L" 个已连接";
        if (selection == UINT64_MAX) next.adapterLabel = L"全部网卡 · 可能包含重复流量";
        if (!selected) next.networkError = L"所选网卡未连接；右键可切换统计网卡";
    }
    void sampleApps(Snapshot& next, double seconds) {
        std::unordered_map<DWORD, Bytes> bytes;
        { std::lock_guard lock(eventMutex); bytes.swap(pending); }
        if (seconds <= 0 || next.traceState != TraceState::Running) return;
        std::unordered_map<std::wstring, AppRate> grouped;
        const auto now = Clock::now();
        for (const auto& [pid, count] : bytes) {
            auto found = processes.find(pid);
            if (found == processes.end() || now - found->second.checked > std::chrono::seconds(10))
                found = processes.insert_or_assign(pid, resolveProcess(pid)).first;
            const auto& info = found->second;
            auto key = info.path.empty() ? L"#" + std::to_wstring(pid) : info.path;
            std::transform(key.begin(), key.end(), key.begin(), towlower);
            auto& row = grouped[key];
            row.pid = pid; row.name = info.name; row.path = info.path;
            row.rate.down += count.down / seconds; row.rate.up += count.up / seconds;
        }
        // Bound metadata retention without invalidating current snapshots.
        std::erase_if(processes, [&](const auto& entry) { return now - entry.second.checked > std::chrono::minutes(2); });
        for (auto& [key, row] : grouped) next.downloads.push_back(std::move(row));
        next.uploads = next.downloads;
        sortTop(next.downloads, true); sortTop(next.uploads, false);
    }
    void sampleResources(Snapshot& next, double seconds) {
        FILETIME idle{}, kernel{}, user{};
        if (GetSystemTimes(&idle, &kernel, &user)) {
            const auto ticks = [](FILETIME time) {
                return (static_cast<uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
            };
            const CpuTimes current{ticks(idle), ticks(kernel), ticks(user)};
            if (previousCpu && seconds > 0 && seconds <= 10)
                next.cpuPercent = cpuUsage(*previousCpu, current);
            previousCpu = current;
        } else {
            previousCpu.reset();
        }
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        if (GlobalMemoryStatusEx(&memory) && memory.ullTotalPhys > 0 &&
            memory.ullAvailPhys <= memory.ullTotalPhys) {
            next.memory = MemoryUsage{memory.ullTotalPhys - memory.ullAvailPhys, memory.ullTotalPhys};
        }
    }
    void sample() {
        const auto now = Clock::now();
        const double seconds = std::chrono::duration<double>(now - lastSample).count();
        lastSample = now;
        Snapshot next;
        { std::lock_guard lock(viewMutex); next.traceState = view.traceState; next.traceError = view.traceError; }
        // Long suspend gaps get a fresh baseline rather than a misleading rate spike.
        if (seconds > 10) previous.clear();
        sampleResources(next, seconds);
        sampleAdapters(next, seconds);
        sampleApps(next, seconds);
        next.events = events.load(); next.decodeErrors = decodeErrors.load();
        for (size_t i = 0; i < next.protocolEvents.size(); ++i) next.protocolEvents[i] = protocolEvents[i].load();
        if (trace && next.traceState == TraceState::Running) {
            try { next.lostEvents = trace->query_stats().eventsLost; }
            catch (const std::exception& error) { next.traceError = exceptionText(error); }
        }
        std::lock_guard lock(viewMutex);
        // Preserve a failure reported concurrently by the consumer.
        if (view.traceState == TraceState::Failed) { next.traceState = view.traceState; next.traceError = view.traceError; }
        view = std::move(next);
    }
};
Telemetry::Telemetry() : impl_(std::make_unique<Impl>()) {}
Telemetry::~Telemetry() { stop(); }
void Telemetry::start(uint64_t adapter) {
    if (impl_->sampler.joinable()) return;
    impl_->adapter = adapter; impl_->stopping = false;
    impl_->startTrace();
    impl_->sampler = std::thread([this] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        while (!impl_->stopping) {
            try { impl_->sample(); }
            catch (const std::exception& error) {
                logError(exceptionText(error));
                std::lock_guard lock(impl_->viewMutex);
                impl_->view.networkError = L"采样异常，请重启软件重试";
            }
            std::unique_lock lock(impl_->sleepMutex);
            impl_->wake.wait_for(lock, std::chrono::seconds(1), [this] { return impl_->stopping.load(); });
        }
        if (SUCCEEDED(com)) CoUninitialize();
    });
}
void Telemetry::stop() {
    impl_->stopping = true; impl_->wake.notify_all();
    if (impl_->sampler.joinable()) impl_->sampler.join();
    if (impl_->trace) {
        try { impl_->trace->stop(); } catch (const std::exception& error) { logError(exceptionText(error)); }
    }
    if (impl_->consumer.joinable()) impl_->consumer.join();
    impl_->trace.reset();
}
void Telemetry::selectAdapter(uint64_t adapter) { impl_->adapter = adapter; }
Snapshot Telemetry::snapshot() const { std::lock_guard lock(impl_->viewMutex); return impl_->view; }
}
