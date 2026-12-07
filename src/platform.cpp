#include "platform.h"
#include <shellapi.h>
#include <sddl.h>
#include <taskschd.h>
#include <wrl/client.h>
#include <vector>
#include <array>
#include <stdexcept>

using Microsoft::WRL::ComPtr;
namespace gf {
namespace {
constexpr wchar_t runKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
std::wstring userSid() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> bytes(size);
    std::wstring sid;
    if (GetTokenInformation(token, TokenUser, bytes.data(), size, &size)) {
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid, &text)) {
            sid = text;
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return sid;
}
struct Bstr {
    BSTR value;
    explicit Bstr(const std::wstring& text) : value(SysAllocString(text.c_str())) {
        if (!value) throw std::bad_alloc();
    }
    ~Bstr() { SysFreeString(value); }
    operator BSTR() const { return value; }
};
std::wstring taskName() { return L"GlassFlow-" + userSid(); }
HRESULT taskFolder(ComPtr<ITaskService>& service, ComPtr<ITaskFolder>& folder) {
    HRESULT hr = CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service));
    VARIANT empty{};
    if (SUCCEEDED(hr)) hr = service->Connect(empty, empty, empty, empty);
    if (SUCCEEDED(hr)) hr = service->GetFolder(Bstr(L"\\"), &folder);
    return hr;
}
}
std::wstring executablePath() {
    std::wstring buffer(32768, L'\0');
    DWORD size = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!size || size >= buffer.size()) throw std::runtime_error("Cannot resolve executable path");
    buffer.resize(size);
    return buffer;
}
std::wstring errorMessage(DWORD code) {
    wchar_t* buffer = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring result = buffer ? buffer : L"系统错误 " + std::to_wstring(code);
    if (buffer) LocalFree(buffer);
    while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n')) result.pop_back();
    return result;
}
std::string toUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const auto length = static_cast<int>(value.size());
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length, nullptr, 0, nullptr, nullptr);
    if (!size) throw std::runtime_error("Cannot encode UTF-8 text");
    std::string result(size, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length, result.data(), size, nullptr, nullptr))
        throw std::runtime_error("Cannot encode UTF-8 text");
    return result;
}
std::wstring exceptionText(const std::exception& error) {
    const char* text = error.what();
    const int size = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (size <= 1) return L"未知错误";
    std::wstring result(size, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, 0, text, -1, result.data(), size)) return L"未知错误";
    result.resize(size - 1);
    return result;
}
bool isElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = sizeof(elevation);
    const bool result = GetTokenInformation(token, TokenElevation, &elevation, size, &size) && elevation.TokenIsElevated;
    CloseHandle(token);
    return result;
}
bool systemLightTheme() {
    DWORD value = 0, size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return value != 0;
}
bool systemTransparency() {
    DWORD value = 1, size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &value, &size);
    HIGHCONTRASTW contrast{sizeof(contrast)};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0);
    return value && !(contrast.dwFlags & HCF_HIGHCONTRASTON);
}
Settings loadSettings(const wchar_t* registryKey) {
    Settings s;
    auto read = [&](const wchar_t* name, DWORD fallback) {
        DWORD value = fallback, size = sizeof(value);
        if (RegGetValueW(HKEY_CURRENT_USER, registryKey, name, RRF_RT_REG_DWORD,
            nullptr, &value, &size) != ERROR_SUCCESS) return fallback;
        return value;
    };
    s.x = static_cast<int>(read(L"x", static_cast<DWORD>(INT_MIN)));
    s.y = static_cast<int>(read(L"y", static_cast<DWORD>(INT_MIN)));
    s.topmost = read(L"topmost", 1) != 0; s.locked = read(L"locked", 0) != 0;
    s.light = read(L"light", 0) != 0; s.autoTheme = read(L"autoTheme", 1) != 0;
    s.opaque = read(L"opaque", 0) != 0;
    DWORD size = sizeof(s.adapter);
    if (RegGetValueW(HKEY_CURRENT_USER, registryKey, L"adapter", RRF_RT_REG_QWORD,
        nullptr, &s.adapter, &size) != ERROR_SUCCESS) s.adapter = 0;
    return s;
}
void saveSettings(const Settings& s, const wchar_t* registryKey) {
    HKEY key = nullptr;
    auto status = RegCreateKeyExW(HKEY_CURRENT_USER, registryKey, 0, nullptr, 0, KEY_SET_VALUE,
        nullptr, &key, nullptr);
    if (status != ERROR_SUCCESS) { logError(L"保存偏好失败：" + errorMessage(status)); return; }
    struct Value { const wchar_t* name; DWORD data; };
    const std::array<Value, 7> values{{
        {L"x", static_cast<DWORD>(s.x)}, {L"y", static_cast<DWORD>(s.y)},
        {L"topmost", s.topmost}, {L"locked", s.locked}, {L"light", s.light},
        {L"autoTheme", s.autoTheme}, {L"opaque", s.opaque}}};
    for (const auto& value : values) {
        const auto result = RegSetValueExW(key, value.name, 0, REG_DWORD,
            reinterpret_cast<const BYTE*>(&value.data), sizeof(value.data));
        if (result != ERROR_SUCCESS) status = result;
    }
    const auto result = RegSetValueExW(key, L"adapter", 0, REG_QWORD,
        reinterpret_cast<const BYTE*>(&s.adapter), sizeof(s.adapter));
    if (result != ERROR_SUCCESS) status = result;
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) logError(L"保存偏好失败：" + errorMessage(status));
}
bool startupEnabled() {
    DWORD size = 0;
    return RegGetValueW(HKEY_CURRENT_USER, runKey, L"GlassFlow", RRF_RT_REG_SZ, nullptr, nullptr, &size) == ERROR_SUCCESS;
}
bool setStartup(bool enabled, std::wstring& error) {
    HKEY key = nullptr;
    LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER, runKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (status == ERROR_SUCCESS) {
        const auto command = L"\"" + executablePath() + L"\" --startup";
        status = enabled ? RegSetValueExW(key, L"GlassFlow", 0, REG_SZ,
            reinterpret_cast<const BYTE*>(command.c_str()), static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)))
            : RegDeleteValueW(key, L"GlassFlow");
        RegCloseKey(key);
    }
    if (status == ERROR_FILE_NOT_FOUND && !enabled) return true;
    if (status != ERROR_SUCCESS) { error = errorMessage(status); return false; }
    return true;
}
bool elevatedStartupEnabled() {
    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> folder;
    if (FAILED(taskFolder(service, folder))) return false;
    ComPtr<IRegisteredTask> task;
    VARIANT_BOOL enabled = VARIANT_FALSE;
    return SUCCEEDED(folder->GetTask(Bstr(taskName()), &task)) && SUCCEEDED(task->get_Enabled(&enabled)) && enabled;
}
bool setElevatedStartup(bool enabled, std::wstring& error) {
    if (!isElevated()) { error = L"需要管理员授权才能配置含应用排行的启动项。"; return false; }
    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> folder;
    HRESULT hr = taskFolder(service, folder);
    if (FAILED(hr)) { error = errorMessage(hr); return false; }
    if (!enabled) {
        hr = folder->DeleteTask(Bstr(taskName()), 0);
        if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) return true;
    } else {
        const auto sid = userSid();
        if (sid.empty()) { error = L"无法读取当前用户身份。"; return false; }
        ComPtr<ITaskDefinition> task;
        ComPtr<IPrincipal> principal;
        ComPtr<ITaskSettings> settings;
        ComPtr<ITriggerCollection> triggers;
        ComPtr<ITrigger> trigger;
        ComPtr<ILogonTrigger> logon;
        ComPtr<IActionCollection> actions;
        ComPtr<IAction> action;
        ComPtr<IExecAction> exec;
        // Every dependent COM call is guarded; no partially configured task is registered.
        hr = service->NewTask(0, &task);
        if (SUCCEEDED(hr)) hr = task->get_Principal(&principal);
        if (SUCCEEDED(hr)) hr = principal->put_UserId(Bstr(sid));
        if (SUCCEEDED(hr)) hr = principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
        if (SUCCEEDED(hr)) hr = principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST);
        if (SUCCEEDED(hr)) hr = task->get_Settings(&settings);
        if (SUCCEEDED(hr)) hr = settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
        if (SUCCEEDED(hr)) hr = settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
        if (SUCCEEDED(hr)) hr = settings->put_ExecutionTimeLimit(Bstr(L"PT0S"));
        if (SUCCEEDED(hr)) hr = settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
        if (SUCCEEDED(hr)) hr = task->get_Triggers(&triggers);
        if (SUCCEEDED(hr)) hr = triggers->Create(TASK_TRIGGER_LOGON, &trigger);
        if (SUCCEEDED(hr)) hr = trigger.As(&logon);
        if (SUCCEEDED(hr)) hr = logon->put_UserId(Bstr(sid));
        if (SUCCEEDED(hr)) hr = logon->put_Delay(Bstr(L"PT5S"));
        if (SUCCEEDED(hr)) hr = task->get_Actions(&actions);
        if (SUCCEEDED(hr)) hr = actions->Create(TASK_ACTION_EXEC, &action);
        if (SUCCEEDED(hr)) hr = action.As(&exec);
        if (SUCCEEDED(hr)) hr = exec->put_Path(Bstr(executablePath()));
        if (SUCCEEDED(hr)) hr = exec->put_Arguments(Bstr(L"--startup"));
        ComPtr<IRegisteredTask> registered;
        VARIANT empty{};
        if (SUCCEEDED(hr)) hr = folder->RegisterTaskDefinition(Bstr(taskName()), task.Get(), TASK_CREATE_OR_UPDATE,
            empty, empty, TASK_LOGON_INTERACTIVE_TOKEN, empty, &registered);
    }
    if (FAILED(hr)) { error = errorMessage(hr); return false; }
    return true;
}
bool launchElevated(HWND owner, const wchar_t* arguments, std::wstring& error) {
    SHELLEXECUTEINFOW info{sizeof(info)};
    const auto path = executablePath();
    info.hwnd = owner; info.lpVerb = L"runas"; info.lpFile = path.c_str();
    info.lpParameters = arguments; info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info)) {
        const auto code = GetLastError();
        error = code == ERROR_CANCELLED ? L"已取消管理员授权，仍可查看总网速。" : errorMessage(code);
        return false;
    }
    return true;
}
void logError(const std::wstring& message) {
    OutputDebugStringW((L"GlassFlow: " + message + L"\n").c_str());
}
}
