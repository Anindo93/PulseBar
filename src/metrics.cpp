// See metrics.h.
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>

#include "metrics.h"

#include <dxgi1_2.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <map>
#include <memory>

#include "drive_info.h"
#include "sensor_helper.h"

namespace metrics {
namespace {

HWND g_notify;
UINT g_message;
HANDLE g_thread, g_wake;
SRWLOCK g_lock = SRWLOCK_INIT;
Reading g_reading;  // these, under g_lock
History g_history;
unsigned g_want = kNet | kCpu | kGpu | kRam | kDisk;
int g_interval = 1000;
std::wstring g_adapter;
bool g_paused = false, g_stop = false;

double Ticks(const FILETIME& f) { return (double)((ULONGLONG)f.dwHighDateTime << 32 | f.dwLowDateTime); }
void Keep(std::deque<float>& d, double v) {
    d.push_back((float)std::max(0.0, v));
    while (d.size() > kHistory) d.pop_front();
}
std::wstring RegText(const wchar_t* key, const wchar_t* value) {
    wchar_t buf[256] = {};
    DWORD size = sizeof(buf);
    RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_SZ, nullptr, buf, &size);
    std::wstring s = buf;
    while (!s.empty() && s.back() == L' ') s.pop_back();
    return s;
}

// ---- network ----

class Net {
public:
    void Read(Reading& r, const std::wstring& wanted, ULONGLONG now) {
        if (!now_ || now - lookedAt_ > 5000 || wanted != wanted_) Look(wanted), lookedAt_ = now, wanted_ = wanted;
        MIB_IF_ROW2 row{};
        row.InterfaceIndex = index_;
        r.down = r.up = 0;
        if (!index_ || GetIfEntry2(&row) != NO_ERROR) { now_ = now, last_ = 0; return; }
        r.adapter = row.Alias;
        if (last_ == index_ && now > now_) {
            const double s = (now - now_) / 1000.0;
            const double in = row.InOctets >= in_ ? (double)(row.InOctets - in_) : 0, out = row.OutOctets >= out_ ? (double)(row.OutOctets - out_) : 0;
            r.down = in / s, r.up = out / s, r.downTotal += in, r.upTotal += out;
        }
        last_ = index_, now_ = now, in_ = row.InOctets, out_ = row.OutOctets;
    }
private:
    NET_IFINDEX index_ = 0, last_ = 0;
    ULONGLONG now_ = 0, lookedAt_ = 0, in_ = 0, out_ = 0;
    std::wstring wanted_;
    void Look(const std::wstring& wanted) {
        index_ = 0;
        if (!wanted.empty()) {
            MIB_IF_TABLE2* t = nullptr;
            if (GetIfTable2(&t) == NO_ERROR) {
                for (ULONG i = 0; i < t->NumEntries; ++i)
                    if (wanted == t->Table[i].Alias && t->Table[i].OperStatus == IfOperStatusUp) index_ = t->Table[i].InterfaceIndex;
                FreeMibTable(t);
            }
        }
        DWORD best = 0;  // the adapter Windows would use for the internet
        if (!index_ && GetBestInterface(0x01010101, &best) == NO_ERROR) index_ = best;
    }
};

// ---- Windows' performance counters ----

class Counter {
public:
    explicit Counter(const wchar_t* path) {
        if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) { query_ = nullptr; return; }
        if (PdhAddEnglishCounterW(query_, path, 0, &counter_) != ERROR_SUCCESS) PdhCloseQuery(query_), query_ = nullptr;
        else PdhCollectQueryData(query_);
    }
    ~Counter() { if (query_) PdhCloseQuery(query_); }
    Counter(const Counter&) = delete;
    Counter& operator=(const Counter&) = delete;
    double One() {
        PDH_FMT_COUNTERVALUE v{};
        if (!query_ || PdhCollectQueryData(query_) != ERROR_SUCCESS || PdhGetFormattedCounterValue(counter_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &v) != ERROR_SUCCESS) return -1;
        return v.doubleValue;
    }
    template <class F> bool Each(F use) {
        DWORD size = 0, n = 0;
        if (!query_ || PdhCollectQueryData(query_) != ERROR_SUCCESS) return false;
        if (PdhGetFormattedCounterArrayW(counter_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &n, nullptr) != (PDH_STATUS)PDH_MORE_DATA) return false;
        buf_.resize((size + 7) / 8);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf_.data());
        if (PdhGetFormattedCounterArrayW(counter_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &n, items) != ERROR_SUCCESS) return false;
        for (DWORD i = 0; i < n; ++i)
            if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA) use(items[i].szName, items[i].FmtValue.doubleValue);
        return true;
    }
private:
    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER counter_ = nullptr;
    std::vector<std::uint64_t> buf_;
};

// ---- processor ----

class Cpu {
public:
    Cpu() : clock_(L"\\Processor Information(_Total)\\% Processor Performance") {
        const wchar_t* key = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
        DWORD size = sizeof(base_);
        RegGetValueW(HKEY_LOCAL_MACHINE, key, L"~MHz", RRF_RT_REG_DWORD, nullptr, &base_, &size);
        name_ = RegText(key, L"ProcessorNameString");
        for (const wchar_t* cut : { L" 8-Core Processor", L" 6-Core Processor", L" 12-Core Processor", L" 16-Core Processor", L" CPU @", L"(R)", L"(TM)" })
            if (const size_t at = name_.find(cut); at != std::wstring::npos) {
                if (cut[0] == L'(') name_.erase(at, wcslen(cut));
                else name_.resize(at);
            }
    }
    void Read(Reading& r) {
        r.cpuName = name_;
        FILETIME idle, kernel, user;
        if (GetSystemTimes(&idle, &kernel, &user)) {
            const double i = Ticks(idle), all = Ticks(kernel) + Ticks(user);  // kernel time includes the idle time
            if (all_ > 0 && all > all_) r.cpu = std::clamp(100 * (1 - (i - idle_) / (all - all_)), 0.0, 100.0);
            idle_ = i, all_ = all;
        }
        const double part = clock_.One();
        r.cpuMhz = part > 0 && base_ ? base_ * part / 100 : -1;
    }
private:
    Counter clock_;
    DWORD base_ = 0;
    std::wstring name_;
    double idle_ = 0, all_ = 0;
};

// ---- graphics card ----

// Windows' graphics kernel tells what Task Manager shows. These are not in the public headers of every compiler, so the
// two calls are looked up and their data laid out here, as in d3dkmthk.h.
struct OpenFromLuid { LUID luid; UINT adapter; };
struct QueryInfo { UINT adapter; UINT type; void* data; UINT size; };
struct CloseAdapter { UINT adapter; };
struct AdapterPerf {  // type 62
    UINT physical;
    alignas(8) ULONGLONG memoryHz, maxMemoryHz, maxMemoryHzOc, memoryBandwidth, pcieBandwidth;
    ULONG fanRpm, power, temperature;  // temperature: tenths of a degree C
    UCHAR stateOverride;
};
struct NodePerf {  // type 61
    UINT node, physical;
    alignas(8) ULONGLONG hz, maxHz, maxHzOc;
    ULONG mv, maxMv, maxMvOc;
    alignas(8) ULONGLONG latency;
};
static_assert(sizeof(AdapterPerf) == 64 && sizeof(NodePerf) == 56, "as Windows lays them out");

class Gpu {
public:
    Gpu() : load_(L"\\GPU Engine(*)\\Utilization Percentage"), memory_(L"\\GPU Adapter Memory(*)\\Dedicated Usage") {
        HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto create = dxgi ? reinterpret_cast<HRESULT(WINAPI*)(REFIID, void**)>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) : nullptr;
        IDXGIFactory1* factory = nullptr;
        if (create && SUCCEEDED(create(__uuidof(IDXGIFactory1), (void**)&factory))) {
            IDXGIAdapter1* a = nullptr;
            for (UINT i = 0; factory->EnumAdapters1(i, &a) == S_OK; ++i) {  // the card with the most memory of its own
                DXGI_ADAPTER_DESC1 d{};
                if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && (name_.empty() || d.DedicatedVideoMemory > total_))
                    name_ = d.Description, total_ = d.DedicatedVideoMemory, luid_ = d.AdapterLuid;
                a->Release();
            }
            factory->Release();
        }
        if (dxgi) FreeLibrary(dxgi);
        for (const wchar_t* maker : { L"AMD ", L"NVIDIA ", L"Intel(R) " })
            if (name_.rfind(maker, 0) == 0) name_.erase(0, wcslen(maker));
        if (name_.empty()) return;
        swprintf_s(id_, L"luid_0x%08X_0x%08X_", (unsigned)luid_.HighPart, (unsigned)luid_.LowPart);
        HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
        auto open = reinterpret_cast<LONG(WINAPI*)(OpenFromLuid*)>(reinterpret_cast<void*>(GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid")));
        query_ = reinterpret_cast<LONG(WINAPI*)(QueryInfo*)>(reinterpret_cast<void*>(GetProcAddress(gdi, "D3DKMTQueryAdapterInfo")));
        close_ = reinterpret_cast<LONG(WINAPI*)(CloseAdapter*)>(reinterpret_cast<void*>(GetProcAddress(gdi, "D3DKMTCloseAdapter")));
        OpenFromLuid o{ luid_, 0 };
        if (open && query_ && open(&o) >= 0) adapter_ = o.adapter;
    }
    ~Gpu() {
        CloseAdapter c{ adapter_ };
        if (adapter_ && close_) close_(&c);
    }
    bool Lost() const { return lost_; }  // the driver was restarted or updated: start over
    void Read(Reading& r) {
        r.gpuName = name_, r.gpu = r.gpuTemp = r.gpuMhz = r.gpuFan = r.vram = -1;
        r.vramTotal = total_ ? (double)total_ : -1;
        if (name_.empty()) return;
        // Every process's use of an engine adds up to that engine's load; the busiest engine is the card's, as in
        // Task Manager. "pid_4_luid_0x..._0x..._phys_0_eng_0_engtype_3D"
        engines_.clear();
        const bool ok = load_.Each([&](const wchar_t* name, double v) {
            const wchar_t* at = wcsstr(name, id_);
            if (!at) return;
            const wchar_t* type = wcsstr(at, L"_engtype_");
            engines_[std::wstring(at, type ? (size_t)(type - at) : wcslen(at))] += v;
        });
        if (ok) {
            r.gpu = 0;
            for (const auto& e : engines_) r.gpu = std::max(r.gpu, std::min(e.second, 100.0));
        }
        memory_.Each([&](const wchar_t* name, double v) { if (wcsstr(name, id_)) r.vram = std::max(r.vram, 0.0) + v; });
        if (!adapter_) return;
        AdapterPerf p{};
        QueryInfo q{ adapter_, 62, &p, sizeof(p) };
        const LONG status = query_(&q);
        lost_ = (ULONG)status == 0xC00002B6;  // STATUS_DEVICE_REMOVED
        if (status >= 0) {
            if (p.temperature > 0 && p.temperature < 1500) r.gpuTemp = p.temperature / 10.0;
            if (p.temperature > 0) r.gpuFan = p.fanRpm;
        }
        NodePerf n{};
        q = { adapter_, 61, &n, sizeof(n) };
        if (query_(&q) >= 0 && n.hz > 0) r.gpuMhz = n.hz / 1e6;
    }
private:
    Counter load_, memory_;
    std::wstring name_;
    size_t total_ = 0;
    LUID luid_{};
    wchar_t id_[40] = {};
    UINT adapter_ = 0;
    bool lost_ = false;
    LONG(WINAPI* query_)(QueryInfo*) = nullptr;
    LONG(WINAPI* close_)(CloseAdapter*) = nullptr;
    std::map<std::wstring, double> engines_;
};

// ---- the thread ----

void ReadDrives(std::vector<Drive>& out) {
    sensor_helper::Shared s;
    const bool helped = sensor_helper::Read(s);
    out.clear();
    for (int i = 0; i < drive_info::kMaxDrives; ++i) {
        drive_info::Info d;
        if (!drive_info::Read(i, false, d)) continue;
        if (helped && d.temp < 0 && s.drives[i].temp > 0) d.temp = s.drives[i].temp;
        if (helped && d.health < 0 && s.drives[i].health >= 0) d.health = s.drives[i].health;
        if (d.temp >= 0 || d.health >= 0) out.push_back({ d.name, d.temp, d.health, d.ssd });
    }
}

DWORD WINAPI Worker(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    SetErrorMode(SEM_FAILCRITICALERRORS);
    Net net;
    std::unique_ptr<Cpu> cpu;
    std::unique_ptr<Gpu> gpu;
    std::unique_ptr<Counter> disk;
    ULONGLONG drivesAt = 0;
    Reading r;
    for (;;) {
        AcquireSRWLockShared(&g_lock);
        const unsigned want = g_want;
        const int interval = g_interval;
        const std::wstring adapter = g_adapter;
        const bool paused = g_paused, stop = g_stop;
        ReleaseSRWLockShared(&g_lock);
        if (stop) break;
        if (paused) { WaitForSingleObject(g_wake, INFINITE); continue; }
        const ULONGLONG now = GetTickCount64();
        if (want & kNet) net.Read(r, adapter, now);
        if (want & kCpu) {
            if (!cpu) cpu = std::make_unique<Cpu>();
            cpu->Read(r);
            sensor_helper::Shared s;
            r.cpuTemp = sensor_helper::Read(s) && s.cpuTemp > 0 ? s.cpuTemp / 10.0 : -1;
        } else {
            cpu.reset();
        }
        if (want & kGpu) {
            if (!gpu || gpu->Lost()) gpu.reset(), gpu = std::make_unique<Gpu>();
            gpu->Read(r);
        } else {
            gpu.reset();
        }
        if (want & kRam) {
            MEMORYSTATUSEX m{ sizeof(m) };
            if (GlobalMemoryStatusEx(&m)) r.ramTotal = (double)m.ullTotalPhys, r.ram = (double)(m.ullTotalPhys - m.ullAvailPhys);
        }
        if (want & kDisk) {
            if (!disk) disk = std::make_unique<Counter>(L"\\PhysicalDisk(_Total)\\% Idle Time");
            const double idle = disk->One();
            r.disk = idle < 0 ? -1 : std::clamp(100 - idle, 0.0, 100.0);
            if (!drivesAt || now - drivesAt > 30000) ReadDrives(r.drives), drivesAt = now;
        } else {
            disk.reset(), drivesAt = 0;
        }
        AcquireSRWLockExclusive(&g_lock);
        g_reading = r;
        if (want & kNet) Keep(g_history.down, r.down), Keep(g_history.up, r.up);
        if (want & kCpu) Keep(g_history.cpu, r.cpu);
        if (want & kGpu) Keep(g_history.gpu, r.gpu);
        if (want & kRam) Keep(g_history.ram, r.ramTotal > 0 ? 100 * r.ram / r.ramTotal : 0);
        if (want & kDisk) Keep(g_history.disk, r.disk);
        ReleaseSRWLockExclusive(&g_lock);
        PostMessageW(g_notify, g_message, 0, 0);
        WaitForSingleObject(g_wake, (DWORD)interval);
    }
    return 0;
}

}  // namespace

void Start(HWND notify, UINT message) {
    g_notify = notify, g_message = message;
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
}

void Stop() {
    if (!g_thread) return;
    AcquireSRWLockExclusive(&g_lock);
    g_stop = true;
    ReleaseSRWLockExclusive(&g_lock);
    SetEvent(g_wake);
    WaitForSingleObject(g_thread, 3000);
    CloseHandle(g_thread);
    g_thread = nullptr;
}

void Configure(unsigned want, int intervalMs, const std::wstring& adapter) {
    AcquireSRWLockExclusive(&g_lock);
    g_want = want, g_interval = intervalMs, g_adapter = adapter;
    ReleaseSRWLockExclusive(&g_lock);
}

void Pause(bool on) {
    AcquireSRWLockExclusive(&g_lock);
    const bool changed = g_paused != on;
    g_paused = on;
    ReleaseSRWLockExclusive(&g_lock);
    if (changed && g_wake) SetEvent(g_wake);
}

void Get(Reading& reading, History& history) {
    AcquireSRWLockShared(&g_lock);
    reading = g_reading, history = g_history;
    ReleaseSRWLockShared(&g_lock);
}

std::vector<std::wstring> Adapters() {
    std::vector<std::wstring> out;
    MIB_IF_TABLE2* t = nullptr;
    if (GetIfTable2(&t) != NO_ERROR) return out;
    for (ULONG i = 0; i < t->NumEntries; ++i) {
        const auto& row = t->Table[i];
        if (row.OperStatus == IfOperStatusUp && row.Type != IF_TYPE_SOFTWARE_LOOPBACK && !row.InterfaceAndOperStatusFlags.FilterInterface &&
            row.PhysicalAddressLength) out.push_back(row.Alias);
    }
    FreeMibTable(t);
    return out;
}

void Demo(Reading& r, History& h) {
    static double t = 0;
    const int rounds = h.cpu.empty() ? (int)kHistory : 1;
    for (int i = 0; i < rounds; ++i) {
        t += 1;
        const auto wave = [](double at, double a, double b) { return 0.5 + 0.3 * std::sin(at / a) + 0.2 * std::sin(at / b + 1); };
        r.down = 24.6e6 * wave(t, 9, 3.1), r.up = 1.3e6 * wave(t, 6, 2.3);
        r.cpu = 18 + 40 * wave(t, 11, 2.7), r.gpu = 30 + 60 * wave(t, 17, 4.3), r.disk = 14 * wave(t, 5, 1.9);
        r.ram = 32e9 * (0.55 + 0.03 * wave(t, 31, 9));
        r.ramTotal = 34.2e9;
        Keep(h.down, r.down), Keep(h.up, r.up), Keep(h.cpu, r.cpu), Keep(h.gpu, r.gpu), Keep(h.ram, 100 * r.ram / r.ramTotal), Keep(h.disk, r.disk);
    }
    r.adapter = L"Ethernet", r.downTotal = 8.4e9, r.upTotal = 0.61e9;
    r.cpuName = L"AMD Ryzen 7 5700X", r.cpuTemp = 58, r.cpuMhz = 4450;
    r.gpuName = L"Radeon RX 9070 XT", r.gpuTemp = 61, r.gpuMhz = 2780, r.gpuFan = 1180, r.vram = 6.2e9, r.vramTotal = 17.1e9;
    r.drives = { { L"Samsung SSD 980 PRO 1TB", 44, 97, true }, { L"WDC WD20EZBX-00AYRA0", 36, -1, false } };
}

}  // namespace metrics
