// See drive_info.h.
#include "drive_info.h"

#include <winioctl.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace drive_info {
namespace {

struct Handle {
    HANDLE h;
    ~Handle() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};

bool Query(HANDLE h, STORAGE_PROPERTY_ID id, void* out, DWORD size, DWORD* got = nullptr) {
    STORAGE_PROPERTY_QUERY q{};
    q.PropertyId = id, q.QueryType = PropertyStandardQuery;
    DWORD n = 0;
    const bool ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), out, size, &n, nullptr);
    if (got) *got = n;
    return ok;
}

// The NVMe health log (page 2): temperature in kelvin at 1, percentage of its life used at 5.
bool Nvme(HANDLE h, Info& out) {
    constexpr DWORD kLog = 512, kHead = offsetof(STORAGE_PROPERTY_QUERY, AdditionalParameters);
    BYTE buf[kHead + sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA) + kLog] = {};
    auto* q = reinterpret_cast<STORAGE_PROPERTY_QUERY*>(buf);
    q->PropertyId = StorageDeviceProtocolSpecificProperty, q->QueryType = PropertyStandardQuery;
    auto* p = reinterpret_cast<STORAGE_PROTOCOL_SPECIFIC_DATA*>(q->AdditionalParameters);
    p->ProtocolType = ProtocolTypeNvme, p->DataType = NVMeDataTypeLogPage;
    p->ProtocolDataRequestValue = 2, p->ProtocolDataOffset = sizeof(*p), p->ProtocolDataLength = kLog;
    DWORD n = 0;
    if (!DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, buf, sizeof(buf), buf, sizeof(buf), &n, nullptr)) return false;
    const auto* d = reinterpret_cast<const STORAGE_PROTOCOL_DATA_DESCRIPTOR*>(buf);
    const DWORD at = offsetof(STORAGE_PROTOCOL_DATA_DESCRIPTOR, ProtocolSpecificData) + d->ProtocolSpecificData.ProtocolDataOffset;
    if (d->ProtocolSpecificData.ProtocolDataLength < 16 || at + 16 > n) return false;
    const BYTE* log = buf + at;
    const int kelvin = log[1] | log[2] << 8;
    if (kelvin > 273 && kelvin < 400) out.temp = kelvin - 273;
    out.health = 100 - std::min<int>(log[5], 100);
    return true;
}

// The SMART table of a SATA drive (administrators only): the same request CrystalDiskInfo and the like send.
void Smart(int index, Info& out) {
    Handle h{ CreateFileW((L"\\\\.\\PhysicalDrive" + std::to_wstring(index)).c_str(), GENERIC_READ | GENERIC_WRITE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr) };
    if (h.h == INVALID_HANDLE_VALUE) return;
    SENDCMDINPARAMS in{};
    in.cBufferSize = READ_ATTRIBUTE_BUFFER_SIZE;
    in.irDriveRegs.bFeaturesReg = READ_ATTRIBUTES;
    in.irDriveRegs.bSectorCountReg = 1, in.irDriveRegs.bSectorNumberReg = 1;
    in.irDriveRegs.bCylLowReg = SMART_CYL_LOW, in.irDriveRegs.bCylHighReg = SMART_CYL_HI;
    in.irDriveRegs.bDriveHeadReg = 0xA0, in.irDriveRegs.bCommandReg = SMART_CMD;
    in.bDriveNumber = (BYTE)index;
    BYTE buf[sizeof(SENDCMDOUTPARAMS) - 1 + READ_ATTRIBUTE_BUFFER_SIZE] = {};
    DWORD n = 0;
    if (!DeviceIoControl(h.h, SMART_RCV_DRIVE_DATA, &in, sizeof(in) - 1, buf, sizeof(buf), &n, nullptr)) return;
    const BYTE* table = reinterpret_cast<SENDCMDOUTPARAMS*>(buf)->bBuffer + 2;
    for (int i = 0; i < 30; ++i) {  // 12 bytes each: id, flags (2), value, worst, raw (6), reserved
        const BYTE* a = table + i * 12;
        const int raw = a[5];
        switch (a[0]) {
            case 194: if (raw > 0 && raw < 100) out.temp = raw; break;
            case 190: if (out.temp < 0 && raw > 0 && raw < 100) out.temp = raw; break;
            // SSD life left, as the makers count it: the value goes from 100 to 0.
            case 231: case 233: case 202: case 177: case 173: case 169:
                if (out.ssd && a[3] <= 100) out.health = out.health < 0 ? a[3] : std::min<int>(out.health, a[3]);
                break;
        }
    }
}

}  // namespace

bool Read(int index, bool elevated, Info& out) {
    out = {};
    Handle h{ CreateFileW((L"\\\\.\\PhysicalDrive" + std::to_wstring(index)).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                          OPEN_EXISTING, 0, nullptr) };
    if (h.h == INVALID_HANDLE_VALUE) return false;
    alignas(8) BYTE buf[1024] = {};
    DWORD got = 0;
    STORAGE_BUS_TYPE bus = BusTypeUnknown;
    if (Query(h.h, StorageDeviceProperty, buf, sizeof(buf) - 1, &got)) {
        const auto* d = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(buf);
        bus = d->BusType;
        if (d->ProductIdOffset && d->ProductIdOffset < got)
            for (const char* c = reinterpret_cast<const char*>(buf) + d->ProductIdOffset; *c; ++c) out.name += (wchar_t)(unsigned char)*c;
        while (!out.name.empty() && out.name.back() == L' ') out.name.pop_back();
    }
    if (bus == BusTypeUsb || bus == BusTypeSd || bus == BusTypeVirtual || bus == BusTypeFileBackedVirtual) return true;  // sticks and disk images: nothing to read
    DEVICE_SEEK_PENALTY_DESCRIPTOR seek{};
    if (Query(h.h, StorageDeviceSeekPenaltyProperty, &seek, sizeof(seek))) out.ssd = !seek.IncursSeekPenalty;
    BOOL awake = TRUE;
    if (GetDevicePowerState(h.h, &awake) && !awake) return true;
    if (bus == BusTypeNvme && Nvme(h.h, out)) return true;
    memset(buf, 0, sizeof(buf));
    if (Query(h.h, StorageDeviceTemperatureProperty, buf, sizeof(buf), &got)) {
        const auto* t = reinterpret_cast<const STORAGE_TEMPERATURE_DATA_DESCRIPTOR*>(buf);
        if (t->InfoCount && got >= sizeof(*t) && t->TemperatureInfo[0].Temperature > 0 && t->TemperatureInfo[0].Temperature < 125) out.temp = t->TemperatureInfo[0].Temperature;
    }
    if (elevated && (bus == BusTypeSata || bus == BusTypeAta)) Smart(index, out);
    return true;
}

}  // namespace drive_info
