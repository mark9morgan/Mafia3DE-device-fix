#include "WmiShortcut.h"

#include <windows.h>
#include <cfgmgr32.h>  // MAX_DEVICE_ID_LEN
#include <setupapi.h>
#include <wbemidl.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "ImportHook.h"
#include "Log.h"
#include "PerfLog.h"
#include "RealWmi.h"

namespace {

using DeviceIds = std::vector<std::wstring>;

// Fallback only if real WMI cannot be asked. The game uses this query only to identify XInput devices,
// whose DeviceID contains "IG_"; returning the other 200+ IDs only makes its repeated scan slower.
std::shared_ptr<const DeviceIds> readXInputDeviceIds() {
    auto ids = std::make_shared<DeviceIds>();
    HDEVINFO devices = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE) return ids;

    SP_DEVINFO_DATA info{};
    info.cbSize = sizeof(info);
    for (DWORD index = 0; SetupDiEnumDeviceInfo(devices, index, &info); ++index) {
        wchar_t id[MAX_DEVICE_ID_LEN] = {};
        if (SetupDiGetDeviceInstanceIdW(devices, &info, id, MAX_DEVICE_ID_LEN, nullptr) && wcsstr(id, L"IG_")) {
            ids->emplace_back(id);
        }
    }
    SetupDiDestroyDeviceInfoList(devices);
    return ids;
}

// IUnknown for our fake COM objects: a reference count, and QueryInterface for one interface.
// COM objects delete themselves when the last reference is released.
template <class Interface>
class ComObject : public Interface {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(Interface)) {
            AddRef();
            *out = static_cast<Interface*>(this);
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_references; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --m_references;
        if (remaining == 0) delete this;
        return remaining;
    }

protected:
    virtual ~ComObject() = default;

private:
    std::atomic<ULONG> m_references{1};
};

// One "device" of the answer. The game only calls Get(L"DeviceID"); everything else says "not supported".
class FakeDevice final : public ComObject<IWbemClassObject> {
public:
    explicit FakeDevice(std::wstring deviceId) : m_deviceId(std::move(deviceId)) {}

    HRESULT STDMETHODCALLTYPE Get(LPCWSTR name, long, VARIANT* value, CIMTYPE* type, long* flavor) override {
        const uint64_t started = qpcMicroseconds();
        if (!name || _wcsicmp(name, L"DeviceID") != 0) return WBEM_E_NOT_FOUND;
        if (value) {
            value->vt = VT_BSTR;
            value->bstrVal = SysAllocString(m_deviceId.c_str());  // the caller frees it (VariantClear)
        }
        if (type) *type = CIM_STRING;
        if (flavor) *flavor = WBEM_FLAVOR_ORIGIN_LOCAL;
        if (activeEnumBatch) {
            ++activeEnumBatch->wmiGetCalls;
            activeEnumBatch->wmiGetUs += qpcMicroseconds() - started;
        }
        return WBEM_S_NO_ERROR;
    }

    HRESULT STDMETHODCALLTYPE GetQualifierSet(IWbemQualifierSet**) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE Put(LPCWSTR, long, VARIANT*, CIMTYPE) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE Delete(LPCWSTR) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetNames(LPCWSTR, long, VARIANT*, SAFEARRAY**) override {
        return WBEM_E_NOT_SUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE BeginEnumeration(long) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE Next(long, BSTR*, VARIANT*, CIMTYPE*, long*) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE EndEnumeration() override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetPropertyQualifierSet(LPCWSTR, IWbemQualifierSet**) override {
        return WBEM_E_NOT_SUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE Clone(IWbemClassObject** copy) override {
        if (!copy) return WBEM_E_INVALID_PARAMETER;
        *copy = new FakeDevice(m_deviceId);
        return WBEM_S_NO_ERROR;
    }
    HRESULT STDMETHODCALLTYPE GetObjectText(long, BSTR*) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE SpawnDerivedClass(long, IWbemClassObject**) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE SpawnInstance(long, IWbemClassObject**) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE CompareTo(long, IWbemClassObject*) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetPropertyOrigin(LPCWSTR, BSTR*) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE InheritsFrom(LPCWSTR) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetMethod(LPCWSTR, long, IWbemClassObject**, IWbemClassObject**) override {
        return WBEM_E_NOT_SUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE PutMethod(LPCWSTR, long, IWbemClassObject*, IWbemClassObject*) override {
        return WBEM_E_NOT_SUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE DeleteMethod(LPCWSTR) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE BeginMethodEnumeration(long) override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE NextMethod(long, BSTR*, IWbemClassObject**, IWbemClassObject**) override {
        return WBEM_E_NOT_SUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE EndMethodEnumeration() override { return WBEM_E_NOT_SUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetMethodQualifierSet(LPCWSTR, IWbemQualifierSet**) override {
        return WBEM_E_NOT_SUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE GetMethodOrigin(LPCWSTR, BSTR*) override { return WBEM_E_NOT_SUPPORTED; }

private:
    std::wstring m_deviceId;
};

// Hands out the devices in batches, as the game asks for them (Next(timeout, 20, ...) in a loop).
class FakeDeviceEnum final : public ComObject<IEnumWbemClassObject> {
public:
    FakeDeviceEnum(std::shared_ptr<const DeviceIds> ids, size_t position)
        : m_ids(std::move(ids)), m_position(position) {}

    HRESULT STDMETHODCALLTYPE Next(long, ULONG count, IWbemClassObject** objects, ULONG* returned) override {
        const uint64_t started = qpcMicroseconds();
        if (!objects || !returned) return WBEM_E_INVALID_PARAMETER;
        ULONG given = 0;
        while (given < count && m_position < m_ids->size()) {
            objects[given++] = new FakeDevice((*m_ids)[m_position++]);
        }
        *returned = given;
        if (activeEnumBatch) {
            ++activeEnumBatch->wmiNextCalls;
            activeEnumBatch->wmiNextUs += qpcMicroseconds() - started;
            activeEnumBatch->wmiRows += given;
        }
        // WBEM_S_FALSE = "fewer than you asked for": the list is finished.
        return given == count ? WBEM_S_NO_ERROR : WBEM_S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Reset() override {
        m_position = 0;
        return WBEM_S_NO_ERROR;
    }

    HRESULT STDMETHODCALLTYPE Skip(long, ULONG count) override {
        m_position = (std::min)(m_position + static_cast<size_t>(count), m_ids->size());
        return m_position < m_ids->size() ? WBEM_S_NO_ERROR : WBEM_S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Clone(IEnumWbemClassObject** copy) override {
        if (!copy) return WBEM_E_INVALID_PARAMETER;
        *copy = new FakeDeviceEnum(m_ids, m_position);
        return WBEM_S_NO_ERROR;
    }

    HRESULT STDMETHODCALLTYPE NextAsync(ULONG, IWbemObjectSink*) override { return WBEM_E_NOT_SUPPORTED; }

private:
    std::shared_ptr<const DeviceIds> m_ids;
    size_t m_position;
};

CoCreateInstanceFn g_realCoCreateInstance = nullptr;
std::atomic<bool> g_logDevices{false};

// DeviceIDs relevant to the game's XInput check, read via the exact query on a worker thread. Using real
// WMI retains in-process virtual devices such as Steam Input's pad.
// Never make the game thread wait for this background WMI read.
class WmiCache {
public:
    void startBackgroundRead() {
        m_started = true;
        std::thread([this] { readAndStore("first list"); }).detach();  // lives until the game exits, like us
    }

    // Reads the list again and replaces the kept one, on a background worker.
    void refresh() {
        if (m_started) readAndStore("refresh");
    }

    // Return immediately; use SetupAPI until the first background read completes.
    std::shared_ptr<const DeviceIds> latest() {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_ids;
    }

private:
    // Never on the game's thread: only on our own worker threads.
    void readAndStore(const char* reason) {
        // One read at a time: otherwise an older read finishing last could overwrite a newer list.
        // A separate mutex from m_mutex, so the game is never kept waiting by a read in progress.
        std::lock_guard<std::mutex> readLock(m_readMutex);
        // COM is set up per thread; a new thread starts without it. Multithreaded: we own no window.
        // If the thread already has it (S_FALSE), this just counts one more use, undone below.
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        DeviceIds ids;
        const ULONGLONG start = GetTickCount64();
        if (readXInputIdsFromWmi(g_realCoCreateInstance, ids)) {
            logLine("WMI cache: real WMI (%s), %zu XInput DeviceID(s) in %llu ms", reason, ids.size(),
                    GetTickCount64() - start);
        } else {
            // Fall back to the current system device list if WMI cannot be read.
            ids = *readXInputDeviceIds();
            logLine("WMI cache: real WMI failed, using SetupAPI instead, %zu XInput DeviceID(s)", ids.size());
        }
        if (g_logDevices.load()) {
            for (const auto& id : ids) logLine("  %ls", id.c_str());
        }
        {
            // Swapping the pointer is enough: an answer the game is still reading keeps its own
            // shared_ptr to the old list, which is freed when the last of them lets it go.
            std::lock_guard<std::mutex> lock(m_mutex);
            m_ids = std::make_shared<const DeviceIds>(std::move(ids));
        }
        if (SUCCEEDED(com)) CoUninitialize();
    }

    std::atomic<bool> m_started{false};
    std::mutex m_readMutex;
    std::mutex m_mutex;
    std::shared_ptr<const DeviceIds> m_ids;
};

WmiCache g_wmiCache;
// Cache one query only. The real IWbemServices vtable is cloned and only ExecQuery is replaced;
// every other method remains the exact original function pointer.
using ExecQueryFn = HRESULT(STDMETHODCALLTYPE*)(IWbemServices*, const BSTR, const BSTR, long,
                                                IWbemContext*, IEnumWbemClassObject**);
constexpr size_t kExecQueryVtableSlot = 20; // IUnknown(3) + IWbemServices::ExecQuery (17th method)
std::mutex g_servicesMutex;
struct ServiceHook { ExecQueryFn original = nullptr; void** clonedTable = nullptr; };
std::unordered_map<IWbemServices*, ServiceHook> g_originalExecQuery;
std::atomic<unsigned long long> g_interceptions{0};

IEnumWbemClassObject* answerWithXInputDevices(size_t& count) {
    std::shared_ptr<const DeviceIds> ids = g_wmiCache.latest();
    if (!ids) {
        ids = readXInputDeviceIds();
        logLine("WMI shortcut: cache unavailable, answered from SetupAPI");
    }
    count = ids ? ids->size() : 0;
    return new FakeDeviceEnum(std::move(ids), 0);
}

HRESULT STDMETHODCALLTYPE shortcutExecQuery(IWbemServices* services, const BSTR language, const BSTR query,
                                             long flags, IWbemContext* context,
                                             IEnumWbemClassObject** result) {
    ExecQueryFn original = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_servicesMutex);
        const auto found = g_originalExecQuery.find(services);
        if (found != g_originalExecQuery.end()) original = found->second.original;
    }
    if (!original) return E_UNEXPECTED;
    if (!language || !query || _wcsicmp(language, L"WQL") != 0 ||
        _wcsicmp(query, L"SELECT DeviceID FROM Win32_PNPEntity") != 0) {
        return original(services, language, query, flags, context, result);
    }
    if (!result) return E_POINTER;
    const uint64_t start = qpcMicroseconds();
    size_t deviceCount = 0;
    *result = answerWithXInputDevices(deviceCount);
    const uint64_t elapsedUs = qpcMicroseconds() - start;
    const auto count = ++g_interceptions;
    if (activeEnumBatch) {
        ++activeEnumBatch->wmiExecCalls;
        activeEnumBatch->wmiExecUs += elapsedUs;
    }
    if (g_logDevices.load()) {
        const uint64_t logStart = qpcMicroseconds();
        logLine("WMI cached query #%llu: %llu us, %zu XInput DeviceID(s)", count, elapsedUs, deviceCount);
        if (activeEnumBatch) activeEnumBatch->wmiLogUs += qpcMicroseconds() - logStart;
    }
    return WBEM_S_NO_ERROR;
}

bool patchServices(IWbemServices* services) {
    if (!services) return false;
    std::lock_guard<std::mutex> lock(g_servicesMutex);
    auto** originalTable = *reinterpret_cast<void***>(services);
    const auto existing = g_originalExecQuery.find(services);
    if (existing != g_originalExecQuery.end() && existing->second.clonedTable == originalTable) return true;
    auto* table = new (std::nothrow) void*[26];
    if (!table) return false;
    std::copy_n(originalTable, 26, table);
    auto original = reinterpret_cast<ExecQueryFn>(table[kExecQueryVtableSlot]);
    table[kExecQueryVtableSlot] = reinterpret_cast<void*>(&shortcutExecQuery);
    g_originalExecQuery[services] = ServiceHook{original, table};
    *reinterpret_cast<void***>(services) = table;
    return true;
}

class HidWatcher {
public:
    bool start() {
        m_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!m_wake) return false;
        static const GUID hidInterface = {0x4D1E55B2, 0xF16F, 0x11CF, {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};
        CM_NOTIFY_FILTER filter{};
        filter.cbSize = sizeof(filter);
        filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
        filter.u.DeviceInterface.ClassGuid = hidInterface;
        const CONFIGRET rc = CM_Register_Notification(&filter, this, &HidWatcher::onChange, &m_notification);
        if (rc != CR_SUCCESS) {
            logLine("WMI cache: device notifications unavailable (%lu); background refresh every 30 s", rc);
            std::thread([this] { loop(false); }).detach();
            return true;
        }
        std::thread([this] { loop(true); }).detach();
        logLine("WMI cache: watching HID device changes");
        return true;
    }

private:
    static DWORD CALLBACK onChange(HCMNOTIFICATION, PVOID context, CM_NOTIFY_ACTION action,
                                   PCM_NOTIFY_EVENT_DATA, DWORD) {
        if (action == CM_NOTIFY_ACTION_DEVICEINTERFACEARRIVAL ||
            action == CM_NOTIFY_ACTION_DEVICEINTERFACEREMOVAL)
            SetEvent(static_cast<HidWatcher*>(context)->m_wake);
        return ERROR_SUCCESS;
    }
    void loop(bool notifications) {
        for (;;) {
            const DWORD wait = WaitForSingleObject(m_wake, notifications ? INFINITE : 30000);
            if (wait == WAIT_OBJECT_0) Sleep(500); // collapse a burst of plug/unplug notifications
            refreshXInputDeviceList();
        }
    }
    HANDLE m_wake = nullptr;
    HCMNOTIFICATION m_notification = nullptr;
};
HidWatcher g_hidWatcher;

// The object the game creates first (CoCreateInstance(CLSID_WbemLocator)), to "connect" to WMI.
class FakeWbemLocator final : public ComObject<IWbemLocator> {
public:
    explicit FakeWbemLocator(IWbemLocator* real) : m_real(real) {}
    ~FakeWbemLocator() override { if (m_real) m_real->Release(); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IWbemLocator))
            return ComObject<IWbemLocator>::QueryInterface(riid, out);
        return m_real->QueryInterface(riid, out);
    }

    HRESULT STDMETHODCALLTYPE ConnectServer(const BSTR resource, const BSTR user, const BSTR password,
                                            const BSTR locale, long flags, const BSTR authority,
                                            IWbemContext* context, IWbemServices** services) override {
        if (!services) return E_POINTER;
        const HRESULT hr = m_real->ConnectServer(resource, user, password, locale, flags, authority, context, services);
        if (SUCCEEDED(hr) && *services && !patchServices(*services)) {
            (*services)->Release();
            *services = nullptr;
            return E_OUTOFMEMORY;
        }
        return hr;
    }

private:
    IWbemLocator* m_real;
};

// Diagnostic: logs each kind of COM object the game creates, once. Shows whether it reaches DirectInput
// or WMI by some other way than the one we wrap.
void logFirstRequest(REFCLSID clsid) {
    static std::mutex mutex;
    static std::vector<CLSID> seen;
    std::lock_guard<std::mutex> lock(mutex);
    if (std::find(seen.begin(), seen.end(), clsid) != seen.end()) return;
    seen.push_back(clsid);
    wchar_t text[40] = {};
    StringFromGUID2(clsid, text, 40);
    logLine("CoCreateInstance from the game: %ls", text);
}

// Replaces CoCreateInstance for the game's exe only. WMI requests get the fake; everything else goes
// to the real function untouched.
HRESULT WINAPI shortcutCoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD context, REFIID riid,
                                        LPVOID* out) {
    logFirstRequest(clsid);
    if (clsid != __uuidof(WbemLocator) || outer ||
        (riid != __uuidof(IWbemLocator) && riid != __uuidof(IUnknown)))
        return g_realCoCreateInstance(clsid, outer, context, riid, out);
    if (!out) return E_POINTER;
    *out = nullptr;
    IWbemLocator* realLocator = nullptr;
    const HRESULT createHr = g_realCoCreateInstance(clsid, nullptr, context, __uuidof(IWbemLocator),
                                                     reinterpret_cast<void**>(&realLocator));
    if (FAILED(createHr)) return createHr;
    auto* locator = new (std::nothrow) FakeWbemLocator(realLocator);
    if (!locator) { realLocator->Release(); return E_OUTOFMEMORY; }
    const HRESULT hr = locator->QueryInterface(riid, out);  // takes its own reference...
    locator->Release();                                     // ...so drop the one from "new"
    return hr;
}

// Diagnostic: the DLL the game's CoCreateInstance really lives in (combase.dll, or one of Steam's if it
// put itself in between).
void logModuleOf(const void* function) {
    HMODULE owner = nullptr;
    wchar_t path[MAX_PATH] = L"(unknown)";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(function), &owner)) {
        GetModuleFileNameW(owner, path, MAX_PATH);
    }
    logLine("WMI shortcut: the game's CoCreateInstance is in %ls", path);
}

}  // namespace

bool installWmiShortcut(bool watchDeviceChanges, bool logDevices) {
    void* original = hookImport(GetModuleHandleW(nullptr), "ole32.dll", "CoCreateInstance",
                                reinterpret_cast<void*>(&shortcutCoCreateInstance));
    if (!original) {
        logLine("WMI shortcut: CoCreateInstance not found in the game's imports, NOT installed");
        return false;
    }
    g_realCoCreateInstance = reinterpret_cast<CoCreateInstanceFn>(original);
    g_logDevices = logDevices;
    logLine("WMI shortcut: installed");
    logModuleOf(original);
    g_wmiCache.startBackgroundRead();
    if (watchDeviceChanges) g_hidWatcher.start();
    return true;
}

void refreshXInputDeviceList() {
    g_wmiCache.refresh();
}
