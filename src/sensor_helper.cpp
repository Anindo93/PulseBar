// See sensor_helper.h.
#include "sensor_helper.h"

#include <sddl.h>

#include <cstring>

#ifdef _MSC_VER
#include <intrin.h>
#else
#include <cpuid.h>
#endif

namespace sensor_helper {
namespace {

constexpr wchar_t kSection[] = L"Local\\PulseBarSensors";
constexpr wchar_t kMutex[] = L"Local\\PulseBarSensorHelper";
constexpr wchar_t kQuit[] = L"Local\\PulseBarSensorQuit";
constexpr DWORD kLoad = 41394u << 16 | 0x821 << 2, kExecute = 41394u << 16 | 0x841 << 2;  // PawnIO's two requests

struct Cpu { int family = 0; bool amd = false; char name[49] = {}; };
Cpu ThisCpu() {
    Cpu c;
    unsigned a = 0, b = 0, cx = 0, d = 0;
    __get_cpuid(0, &a, &b, &cx, &d);
    c.amd = b == 0x68747541 && d == 0x69746e65 && cx == 0x444d4163;  // "AuthenticAMD"
    __get_cpuid(1, &a, &b, &cx, &d);
    c.family = (int)((a >> 8 & 15) + (a >> 20 & 255));
    for (unsigned i = 0; i < 3; ++i) {
        unsigned r[4] = {};
        __get_cpuid(0x80000002 + i, &r[0], &r[1], &r[2], &r[3]);
        memcpy(c.name + i * 16, r, 16);
    }
    return c;
}

// PawnIO with its AMD module, which lets through only a list of harmless registers.
class Pawn {
public:
    ~Pawn() { Close(); }
    void Close() { if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_), h_ = INVALID_HANDLE_VALUE; }
    bool Open() {
        if (h_ != INVALID_HANDLE_VALUE) return true;
        h_ = CreateFileW(L"\\\\?\\GLOBALROOT\\Device\\PawnIO", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) return false;
        HRSRC res = FindResourceW(nullptr, L"AMDFAMILY17", RT_RCDATA);
        DWORD n = 0;
        if (res && DeviceIoControl(h_, kLoad, LockResource(LoadResource(nullptr, res)), SizeofResource(nullptr, res), nullptr, 0, &n, nullptr)) return true;
        Close();
        return false;
    }
    bool ReadSmn(DWORD address, DWORD& value) {
        struct { char name[32]; LONGLONG in; } q{};
        strcpy_s(q.name, "ioctl_read_smn");
        q.in = address;
        LONGLONG out = 0;
        DWORD n = 0;
        if (!DeviceIoControl(h_, kExecute, &q, sizeof(q), &out, sizeof(out), &n, nullptr) || n < sizeof(out)) return false;
        value = (DWORD)out;
        return true;
    }
private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

// Tenths of a degree. The register and its corrections as in Linux' k10temp driver.
int RyzenTemp(Pawn& pawn, const Cpu& cpu, HANDLE pci) {
    if (!pawn.Open()) return -1;
    const DWORD got = WaitForSingleObject(pci, 50);  // monitoring programs take turns with this name
    if (got != WAIT_OBJECT_0 && got != WAIT_ABANDONED) return -1;
    DWORD v = 0;
    const bool ok = pawn.ReadSmn(0x00059800, v);
    ReleaseMutex(pci);
    if (!ok) { pawn.Close(); return -1; }
    int t = (int)(v >> 21) * 125 / 100;
    if (v & 0x80000 || (v & 0x30000) == 0x30000) t -= 490;
    if (strstr(cpu.name, "1600X") || strstr(cpu.name, "1700X") || strstr(cpu.name, "1800X")) t -= 200;
    else if (strstr(cpu.name, "2700X")) t -= 100;
    else if (strstr(cpu.name, "Threadripper 19") || strstr(cpu.name, "Threadripper 29")) t -= 270;
    return t > 0 && t < 1250 ? t : -1;
}

}  // namespace

int Run() {
    HANDLE one = CreateMutexW(nullptr, TRUE, kMutex);
    if (!one || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    // Signed-in users may read the numbers; only administrators and Windows may change them.
    SECURITY_ATTRIBUTES sa{ sizeof(sa) };
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GR;;;IU)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr)) return 1;
    HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(Shared), kSection);
    HANDLE quit = CreateEventW(nullptr, TRUE, FALSE, kQuit);  // set by the uninstaller
    LocalFree(sa.lpSecurityDescriptor);
    auto* s = section ? static_cast<Shared*>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, sizeof(Shared))) : nullptr;
    if (!s) return 1;
    const Cpu cpu = ThisCpu();
    const bool ryzen = cpu.amd && cpu.family >= 0x17;
    HANDLE pci = CreateMutexW(nullptr, FALSE, L"Global\\Access_PCI");
    if (!pci) pci = OpenMutexW(SYNCHRONIZE, FALSE, L"Global\\Access_PCI");
    Pawn pawn;
    Shared now{};
    now.magic = Shared::kMagic;
    ULONGLONG drivesAt = 0;
    do {
        if (!FindWindowW(L"PulseBarWnd", nullptr)) continue;  // nobody is looking
        now.cpuTemp = ryzen && pci ? RyzenTemp(pawn, cpu, pci) : -1;
        if (!drivesAt || GetTickCount64() - drivesAt > 60000) {
            drivesAt = GetTickCount64();
            for (int i = 0; i < drive_info::kMaxDrives; ++i) {
                drive_info::Info d;
                const bool there = drive_info::Read(i, true, d);
                now.drives[i] = { (short)(there ? d.temp : -1), (short)(there ? d.health : -1) };
            }
        }
        now.tick = GetTickCount64();
        now.round = s->round + 1;
        *s = now;
    } while (WaitForSingleObject(quit, 2000) == WAIT_TIMEOUT);
    return 0;
}

bool Read(Shared& out) {
    static const Shared* s = nullptr;
    if (!s) {
        HANDLE section = OpenFileMappingW(FILE_MAP_READ, FALSE, kSection);
        if (!section) return false;
        s = static_cast<const Shared*>(MapViewOfFile(section, FILE_MAP_READ, 0, 0, sizeof(Shared)));
        CloseHandle(section);
        if (!s) return false;
    }
    out = *s;
    if (out.magic == Shared::kMagic && GetTickCount64() - out.tick < 10000) return true;
    UnmapViewOfFile(s);  // the helper has gone; a new one makes a new section
    s = nullptr;
    return false;
}

}  // namespace sensor_helper
