#pragma once
// Temperature and remaining life of the PC's drives. NVMe drives answer without administrator rights; most SATA drives
// only tell an elevated process (the sensor helper).
#include <windows.h>

#include <string>

namespace drive_info {

struct Info {
    std::wstring name;
    int temp = -1, health = -1;
    bool ssd = true;
};
constexpr int kMaxDrives = 16;

// Drive `index` (PhysicalDrive0...); false when there is none. A sleeping hard drive is not woken: it keeps -1.
bool Read(int index, bool elevated, Info& out);

}  // namespace drive_info
