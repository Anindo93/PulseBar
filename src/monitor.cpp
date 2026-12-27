// See monitor.h.
#include "monitor.h"

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "metrics.h"

namespace monitor {
namespace {

using settings_window::Group;
using settings_window::Option;
using settings_window::Row;

constexpr wchar_t kKey[] = L"Software\\PulseBar";

enum HardwareGroup { kNet, kCpu, kGpu, kRam, kDrive, kGroups };
enum Value : unsigned {  // bits of g_show
    kDown = 1, kUp = 2, kCpuLoad = 4, kCpuTemp = 8, kCpuClock = 16, kGpuLoad = 32, kGpuTemp = 64, kGpuMemory = 128, kGpuClock = 256,
    kRamPart = 512, kRamUsed = 1024, kDriveBusy = 2048, kDriveTemp = 4096
};
constexpr unsigned kOf[kGroups] = { kDown | kUp, kCpuLoad | kCpuTemp | kCpuClock, kGpuLoad | kGpuTemp | kGpuMemory | kGpuClock, kRamPart | kRamUsed, kDriveBusy | kDriveTemp };
constexpr unsigned kDefault = kDown | kUp | kCpuLoad | kCpuTemp | kGpuLoad | kGpuTemp | kRamPart | kDriveBusy | kDriveTemp;

const wchar_t* const kNames[] = { L"Network", L"Processor", L"Graphics card", L"Memory", L"Drives", L"Device batteries" };
const wchar_t* const kTags[] = { L"", L"CPU", L"GPU", L"RAM", L"DISK" };
const char* const kIcons[] = { "net", "cpu", "gpu", "ram", "drive" };
constexpr int kDark[] = { 0xfb923c, 0x38bdf8, 0x34d399, 0xc084fc, 0xf472b6 }, kLight[] = { 0xb4470b, 0x0272ad, 0x0b7a55, 0x7e3bc4, 0xbe185d };

constexpr DWORD kByHardware = 0xFFFFFFFF, kPlain = 0xFFFFFFFE;  // else 0xRRGGBB
const std::pair<int, const wchar_t*> kSwatches[] = { { 0x0078D4, L"Blue" }, { 0x00B7C3, L"Teal" }, { 0x16C60C, L"Green" }, { 0xFFB900, L"Yellow" }, { 0xF7630C, L"Orange" }, { 0xE81123, L"Red" }, { 0x8E44AD, L"Purple" } };

std::function<void()> g_changed;
bool g_demo;
metrics::Reading g_now;
metrics::History g_past;
std::wstring g_last;  // what the strip showed

unsigned g_show = kDefault;
std::vector<int> g_order = { kNet, kCpu, kGpu, kRam, kDrive, kBatteries };
bool g_twoLines = true, g_icons = true, g_graphs = false, g_heat = true, g_bits = false;
DWORD g_colour = kByHardware, g_interval = 1000, g_click = 0;  // click: 0 Task Manager, 1 settings, 2 nothing
std::wstring g_adapter;

// ---- the settings ----

DWORD Load(const wchar_t* name, DWORD usual) {
    DWORD v = 0, size = sizeof(v);
    return RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS ? v : usual;
}
std::wstring LoadText(const wchar_t* name) {
    wchar_t buf[256] = {};
    DWORD size = sizeof(buf);
    return RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS ? buf : L"";
}
void Save(const wchar_t* name, DWORD v) { RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, REG_DWORD, &v, sizeof(v)); }
void Save(const wchar_t* name, const std::wstring& v) { RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t))); }

void Apply() {  // after any change
    unsigned want = 0;
    for (int g = 0; g < kGroups; ++g)
        if (g_show & kOf[g]) want |= 1u << g;  // the groups are in the order of metrics::Want
    if (!g_demo) metrics::Configure(want, (int)g_interval, g_adapter);
    g_last.clear();
    if (g_changed) g_changed();
}
template <class T> std::function<void()> Set(T& setting, T value, const wchar_t* name) {
    return [&setting, value, name] { setting = value, Save(name, (DWORD)value), Apply(); };
}

// ---- numbers as text ----

std::wstring Text(const wchar_t* format, double v) {
    wchar_t buf[48];
    swprintf_s(buf, format, v);
    return buf;
}
std::wstring Whole(double v) { return Text(L"%.0f", v); }
struct Amount { std::wstring value, unit; };
Amount Speed(double bytes) {  // three digits at most, so the strip keeps its width
    const double v = g_bits ? bytes * 8 : bytes;
    const wchar_t* const units[] = { g_bits ? L"Kb/s" : L"KB/s", g_bits ? L"Mb/s" : L"MB/s", g_bits ? L"Gb/s" : L"GB/s" };
    double n = v / 1000;
    int u = 0;
    while (n >= 999.5 && u < 2) n /= 1000, ++u;
    return { Text(u && n < 99.95 ? L"%.1f" : L"%.0f", n), units[u] };
}
std::wstring Size(double bytes) {
    const double gb = bytes / (1024.0 * 1024 * 1024);
    return gb >= 1 ? Text(L"%.1f GB", gb) : Text(L"%.0f MB", gb * 1024);
}
std::wstring Join(const Amount& a) { return a.value + L" " + a.unit; }

int Heat(double v, double warm, double hot) { return !g_heat || v < warm ? 0 : v < hot ? 1 : 2; }
int DriveHeat(const metrics::Drive& d) { return d.temp < 0 ? 0 : d.ssd ? Heat(d.temp, 60, 70) : Heat(d.temp, 48, 55); }
const metrics::Drive* Hottest() {  // the one closest to its limit
    const metrics::Drive* best = nullptr;
    const auto part = [](const metrics::Drive& d) { return d.temp / (d.ssd ? 70.0 : 55.0); };
    for (const auto& d : g_now.drives)
        if (d.temp >= 0 && (!best || part(d) > part(*best))) best = &d;
    return best;
}

using Cell = MonitorView::Cell;
std::vector<Cell> Cells(int group) {
    std::vector<Cell> c;
    const auto on = [&](unsigned v) { return (g_show & v) != 0; };
    const auto percent = [&](unsigned v, double x, int heat = 0) { if (on(v)) c.push_back({ x < 0 ? L"\u2013" : Whole(x), L"%", L"100", heat }); };
    const auto degrees = [&](unsigned v, double x, int heat) { if (on(v) && x >= 0) c.push_back({ Whole(x), L"\u00B0", L"100", heat }); };
    const auto clock = [&](unsigned v, double mhz) { if (on(v) && mhz > 0) c.push_back({ Text(L"%.1f", mhz / 1000), L"GHz", L"8.8", 0 }); };
    const metrics::Reading& r = g_now;
    switch (group) {
        case kNet:
            if (on(kDown)) { const Amount a = Speed(r.down); c.push_back({ a.value, a.unit, L"88.8", 0, "netdown" }); }
            if (on(kUp)) { const Amount a = Speed(r.up); c.push_back({ a.value, a.unit, L"88.8", 0, "netup" }); }
            break;
        case kCpu:
            percent(kCpuLoad, r.cpu), degrees(kCpuTemp, r.cpuTemp, Heat(r.cpuTemp, 80, 90)), clock(kCpuClock, r.cpuMhz);
            break;
        case kGpu:
            if (r.gpu < 0 && r.gpuTemp < 0 && r.gpuName.empty()) break;
            percent(kGpuLoad, r.gpu), degrees(kGpuTemp, r.gpuTemp, Heat(r.gpuTemp, 80, 90));
            if (on(kGpuMemory) && r.vram >= 0) c.push_back({ Text(L"%.1f", r.vram / 1073741824.0), L"GB", L"88.8", r.vramTotal > 0 ? Heat(100 * r.vram / r.vramTotal, 90, 97) : 0 });
            clock(kGpuClock, r.gpuMhz);
            break;
        case kRam: {
            const double part = r.ramTotal > 0 ? 100 * r.ram / r.ramTotal : -1;
            percent(kRamPart, part, Heat(part, 85, 95));
            if (on(kRamUsed) && r.ram >= 0) c.push_back({ Text(L"%.1f", r.ram / 1073741824.0), L"GB", L"88.8", Heat(part, 85, 95) });
            break;
        }
        case kDrive:
            percent(kDriveBusy, r.disk);
            if (const auto* d = Hottest()) degrees(kDriveTemp, d->temp, DriveHeat(*d));
            break;
    }
    return c;
}

std::vector<float> Line(const std::deque<float>& d, double top) {
    std::vector<float> out;
    for (float v : d) out.push_back((float)std::clamp(v / top, 0.0, 1.0));
    return out;
}

Row Toggle(const wchar_t* label, unsigned value, const std::wstring& note = L"", bool enabled = true) {
    Row r;
    r.kind = Row::Switch, r.label = label, r.note = note, r.on = (g_show & value) != 0, r.enabled = enabled;
    r.run = [value] { g_show ^= value, Save(L"MonitorShow", g_show), Apply(); };
    return r;
}
Row Flag(const wchar_t* label, bool& flag, const wchar_t* name, const std::wstring& note = L"") {
    Row r;
    r.kind = Row::Switch, r.label = label, r.note = note, r.on = flag;
    r.run = Set(flag, !flag, name);
    return r;
}
Row Pair(const wchar_t* label, bool& flag, const wchar_t* name, const wchar_t* yes, const wchar_t* no) {
    Row r;
    r.kind = Row::Segments, r.label = label;
    r.options = { { yes, flag, Set(flag, true, name) }, { no, !flag, Set(flag, false, name) } };
    return r;
}
template <class T> Row Pick(const wchar_t* label, T& setting, const wchar_t* name, const std::vector<std::pair<T, std::wstring>>& choices) {
    Row r;
    r.kind = Row::Pick, r.label = label;
    for (const auto& [v, text] : choices) r.options.push_back({ text, setting == v, Set(setting, v, name) });
    return r;
}

void MoveGroup(size_t at, int by) {
    const size_t to = at + by;
    if (to >= g_order.size()) return;
    std::swap(g_order[at], g_order[to]);
    std::wstring s;
    for (int g : g_order) s += (wchar_t)(L'0' + g);
    Save(L"MonitorOrder", s);
    Apply();
}

void OwnColour() {
    HMODULE dlg = LoadLibraryExW(L"comdlg32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto choose = dlg ? reinterpret_cast<BOOL(WINAPI*)(LPCHOOSECOLORW)>(reinterpret_cast<void*>(GetProcAddress(dlg, "ChooseColorW"))) : nullptr;
    static COLORREF custom[16] = {};
    CHOOSECOLORW cc{ sizeof(cc) };
    cc.hwndOwner = settings_window::Handle(), cc.lpCustColors = custom, cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    cc.rgbResult = g_colour <= 0xFFFFFF ? RGB(g_colour >> 16 & 255, g_colour >> 8 & 255, g_colour & 255) : RGB(0, 120, 212);
    if (!choose || !choose(&cc)) return;
    g_colour = (DWORD)GetRValue(cc.rgbResult) << 16 | (DWORD)GetGValue(cc.rgbResult) << 8 | GetBValue(cc.rgbResult);
    Save(L"MonitorColour", g_colour), Apply();
}

}  // namespace

void Init(HWND notify, UINT message, bool demo, std::function<void()> changed) {
    g_demo = demo;
    g_show = Load(L"MonitorShow", kDefault);
    g_twoLines = Load(L"MonitorTwoLines", 1), g_icons = Load(L"MonitorIcons", 1), g_graphs = Load(L"MonitorGraphs", 0), g_heat = Load(L"MonitorHeat", 1), g_bits = Load(L"MonitorBits", 0);
    g_colour = Load(L"MonitorColour", kByHardware), g_interval = std::clamp<DWORD>(Load(L"MonitorInterval", 1000), 500, 60000), g_click = Load(L"MonitorClick", 0);
    g_adapter = LoadText(L"MonitorAdapter");
    const std::wstring order = LoadText(L"MonitorOrder");  // every group once, or the usual order
    std::vector<int> list;
    for (wchar_t c : order)
        if (c >= L'0' && c <= L'0' + kBatteries && std::find(list.begin(), list.end(), c - L'0') == list.end()) list.push_back(c - L'0');
    if (list.size() == g_order.size()) g_order = list;
    Apply();
    g_changed = std::move(changed);
    if (!demo) metrics::Start(notify, message);
}
void Shutdown() { metrics::Stop(); }
void DisplayOff(bool off) { metrics::Pause(off); }

bool Update() {
    if (g_demo) metrics::Demo(g_now, g_past);
    else metrics::Get(g_now, g_past);
    std::wstring now;
    for (int g = 0; g < kGroups; ++g)
        for (const Cell& c : Cells(g)) now += c.value + c.unit + (wchar_t)(L'0' + c.heat);
    const bool same = now == g_last && !g_graphs;
    g_last = now;
    return !same;
}

const std::vector<int>& Order() { return g_order; }

bool Item(int group, WidgetItem& out) {
    std::vector<Cell> cells = Cells(group);
    if (cells.empty()) return false;
    auto view = std::make_shared<MonitorView>();
    MonitorView& v = *view;
    const metrics::Reading& r = g_now;
    v.cells = std::move(cells);
    v.icon = kIcons[group], v.tag = kTags[group];
    v.head = group != kNet, v.icons = g_icons, v.twoLines = g_twoLines, v.graph = g_graphs;
    v.dark = g_colour == kByHardware ? kDark[group] : g_colour == kPlain ? -1 : (int)g_colour;
    v.light = g_colour == kByHardware ? kLight[group] : v.dark;
    v.cardDark = kDark[group], v.cardLight = kLight[group];
    const auto tile = [&](const wchar_t* label, const std::wstring& value, const wchar_t* unit, int heat = 0) { v.tiles.push_back({ label, value, unit, heat }); };
    const auto row = [&](const std::wstring& label, const std::wstring& value) { out.rows.push_back({ label, value }); };
    out.name = kNames[group];
    v.top = L"100%";
    switch (group) {
        case kNet: {
            out.via = r.adapter;
            const Amount down = Speed(r.down), up = Speed(r.up);
            tile(L"Download", down.value, down.unit.c_str()), tile(L"Upload", up.value, up.unit.c_str());
            double most = 12500;  // 100 Kb/s: below that the chart stays flat
            for (float x : g_past.down) most = std::max(most, (double)x);
            for (float x : g_past.up) most = std::max(most, (double)x);
            v.series = { Line(g_past.down, most), Line(g_past.up, most) };
            v.top = Join(Speed(most));
            row(L"Received since start", Size(r.downTotal)), row(L"Sent since start", Size(r.upTotal));
            break;
        }
        case kCpu:
            out.via = r.cpuName;
            tile(L"Load", r.cpu < 0 ? L"\u2013" : Whole(r.cpu), L"%");
            if (r.cpuTemp >= 0) tile(L"Temperature", Whole(r.cpuTemp), L"\u00B0C", Heat(r.cpuTemp, 80, 90));
            if (r.cpuMhz > 0) tile(L"Clock", Text(L"%.2f", r.cpuMhz / 1000), L"GHz");
            v.series = { Line(g_past.cpu, 100) };
            if (r.cpuTemp < 0) row(L"Temperature", L"Needs the sensor helper");
            break;
        case kGpu:
            out.via = r.gpuName;
            tile(L"Load", r.gpu < 0 ? L"\u2013" : Whole(r.gpu), L"%");
            if (r.gpuTemp >= 0) tile(L"Temperature", Whole(r.gpuTemp), L"\u00B0C", Heat(r.gpuTemp, 80, 90));
            if (r.gpuMhz > 0) tile(L"Clock", Text(L"%.2f", r.gpuMhz / 1000), L"GHz");
            v.series = { Line(g_past.gpu, 100) };
            if (r.vram >= 0) row(L"Video memory", r.vramTotal > 0 ? Size(r.vram) + L" of " + Size(r.vramTotal) : Size(r.vram));
            if (r.gpuFan >= 0) row(L"Fan", r.gpuFan > 0 ? Whole(r.gpuFan) + L" RPM" : L"Stopped");
            break;
        case kRam:
            tile(L"In use", r.ram < 0 ? L"\u2013" : Text(L"%.1f", r.ram / 1073741824.0), L"GB"), tile(L"Free", r.ram < 0 ? L"\u2013" : Text(L"%.1f", (r.ramTotal - r.ram) / 1073741824.0), L"GB");
            if (r.ramTotal > 0) out.via = Size(r.ramTotal);
            v.series = { Line(g_past.ram, 100) };
            break;
        case kDrive:
            tile(L"Busy", r.disk < 0 ? L"\u2013" : Whole(r.disk), L"%");
            v.series = { Line(g_past.disk, 100) };
            for (const auto& d : r.drives) {
                std::wstring s;
                if (d.temp >= 0) s = std::to_wstring(d.temp) + L"\u00B0C";
                if (d.health >= 0) s += (s.empty() ? L"" : L" \u00B7 ") + std::to_wstring(d.health) + L"% health";
                row(d.name.empty() ? L"Drive" : d.name, s);
            }
            break;
    }
    const DWORD seconds = (DWORD)(metrics::kHistory * g_interval / 1000);
    v.span = seconds < 120 ? std::to_wstring(seconds) + L" s ago" : std::to_wstring(seconds / 60) + L" min ago";
    v.points = metrics::kHistory;
    out.clickId = kClickId;
    out.mon = std::move(view);
    return true;
}

std::wstring Summary() {
    std::wstring s;
    for (int g : g_order) {
        if (g == kBatteries) continue;
        const auto cells = Cells(g);
        if (cells.empty()) continue;
        s += (s.empty() ? L"" : L"\n") + std::wstring(kNames[g]) + L":";
        for (const Cell& c : cells) s += (c.mark ? std::wstring(c.mark[3] == L'd' ? L" down " : L" up ") : std::wstring(L" ")) + c.value + L" " + c.unit;
    }
    return s;
}

void Clicked() {
    if (g_click == 0) ShellExecuteW(nullptr, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
    else if (g_click == 1) settings_window::Show(settings_window::kMonitor);
}

settings_window::Content Page() {
    settings_window::Content c;
    const bool noTemp = g_now.cpuTemp < 0 && g_now.cpu >= 0;
    c.left = {
        { L"Network", { Toggle(L"Download speed", kDown), Toggle(L"Upload speed", kUp) }, L"" },
        { L"Processor", { Toggle(L"Load", kCpuLoad), Toggle(L"Temperature", kCpuTemp, noTemp ? L"Not available: run setup again and tick Processor temperature (AMD Ryzen)" : L""), Toggle(L"Clock speed", kCpuClock) }, L"" },
        { L"Graphics card", { Toggle(L"Load", kGpuLoad), Toggle(L"Temperature", kGpuTemp), Toggle(L"Video memory", kGpuMemory), Toggle(L"Clock speed", kGpuClock, g_now.gpuMhz < 0 && !g_now.gpuName.empty() ? L"Your graphics driver does not report it" : L"") }, L"" },
        { L"Memory", { Toggle(L"Percentage in use", kRamPart), Toggle(L"Gigabytes in use", kRamUsed) }, L"" },
        { L"Drives", { Toggle(L"Busy time", kDriveBusy), Toggle(L"Temperature", kDriveTemp, L"The hottest drive. Rest the mouse on it to see all of them") }, L"" },
    };
    Group order{ L"Order on the taskbar", {}, L"" };
    for (size_t i = 0; i < g_order.size(); ++i) {
        Row r;
        r.label = kNames[g_order[i]];
        r.buttons = { { L"\u2191", [i] { MoveGroup(i, -1); }, i > 0 }, { L"\u2193", [i] { MoveGroup(i, 1); }, i + 1 < g_order.size() } };
        order.rows.push_back(std::move(r));
    }
    Row colours;
    colours.kind = Row::Colours, colours.label = L"One colour";
    colours.options.push_back({ L"None", g_colour == kPlain, [] { g_colour = kPlain, Save(L"MonitorColour", g_colour), Apply(); } });
    bool preset = g_colour == kPlain || g_colour == kByHardware;
    for (const auto& [rgb, name] : kSwatches) {
        const DWORD v = (DWORD)rgb;
        colours.options.push_back({ name, g_colour == v, [v] { g_colour = v, Save(L"MonitorColour", g_colour), Apply(); }, kui::X(v) });
        preset |= g_colour == v;
    }
    colours.options.push_back({ L"Your own", !preset, OwnColour });
    Row each;
    each.kind = Row::Switch, each.label = L"A colour for each kind", each.on = g_colour == kByHardware;
    each.run = [] { g_colour = g_colour == kByHardware ? kPlain : kByHardware, Save(L"MonitorColour", g_colour), Apply(); };
    Group look{ L"Look", { Pair(L"Rows", g_twoLines, L"MonitorTwoLines", L"Two", L"One"), Pair(L"Labels", g_icons, L"MonitorIcons", L"Icons", L"Text"),
                           Flag(L"Small graphs", g_graphs, L"MonitorGraphs"), Flag(L"Warn with amber and red", g_heat, L"MonitorHeat", L"High temperatures, and memory that is nearly full"), each, colours }, L"" };
    std::vector<std::pair<std::wstring, std::wstring>> adapters = { { L"", L"Automatic" } };
    for (const auto& a : metrics::Adapters()) adapters.push_back({ a, a });
    Row adapter;
    adapter.kind = Row::Pick, adapter.label = L"Network adapter";
    for (const auto& [v, text] : adapters) adapter.options.push_back({ text, g_adapter == v, [v = v] { g_adapter = v, Save(L"MonitorAdapter", v), Apply(); } });
    if (!g_adapter.empty()) adapter.value = g_adapter;
    Group reading{ L"Reading", { Pick<DWORD>(L"Update every", g_interval, L"MonitorInterval", { { 500, L"0.5 s" }, { 1000, L"1 s" }, { 2000, L"2 s" }, { 3000, L"3 s" }, { 5000, L"5 s" }, { 10000, L"10 s" } }),
                                 Pair(L"Network speed in", g_bits, L"MonitorBits", L"Mb/s", L"MB/s"), adapter,
                                 Pick<DWORD>(L"A click opens", g_click, L"MonitorClick", { { 0, L"Task Manager" }, { 1, L"These settings" }, { 2, L"Nothing" } }) }, L"" };
    c.right = { std::move(look), std::move(order), std::move(reading) };
    return c;
}

}  // namespace monitor
