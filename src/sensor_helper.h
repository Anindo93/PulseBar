#pragma once
// The only part that runs with administrator rights, and it is optional: `PulseBar.exe --sensors`, started by a
// scheduled task that setup creates. It reads the temperature of an AMD Ryzen processor through the signed PawnIO
// driver and the SMART data of SATA drives, and shares the numbers with PulseBar read-only. It takes no commands.
#include <windows.h>

#include "drive_info.h"

namespace sensor_helper {

struct Shared {
    static constexpr DWORD kMagic = 0x31534250;  // "PBS1"
    DWORD magic;
    volatile LONG round;     // changes with every update
    ULONGLONG tick;          // GetTickCount64 of the last update
    int cpuTemp;             // tenths of a degree C, -1: not available
    struct { short temp, health; } drives[drive_info::kMaxDrives];
};

int Run();  // the helper's whole life; returns the exit code
bool Read(Shared& out);  // for the app; false while no helper is running

}  // namespace sensor_helper
