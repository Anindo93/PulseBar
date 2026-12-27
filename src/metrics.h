#pragma once
// The system monitor's readings: network speed, processor, graphics card, memory and drives. One thread takes them all
// with Windows' own counters, posts a message when a round is done, and sleeps in between. Nothing here needs
// administrator rights; the processor's temperature comes from the sensor helper (sensor_helper.h) when it is running.
#include <windows.h>

#include <deque>
#include <string>
#include <vector>

namespace metrics {

struct Drive {
    std::wstring name;
    int temp = -1;    // degrees C, -1: not reported
    int health = -1;  // percent of its life left, -1: not reported
    bool ssd = true;
};

struct Reading {  // a value below 0 is not available on this PC
    double down = 0, up = 0;  // bytes per second
    double downTotal = 0, upTotal = 0;  // bytes since the app started
    std::wstring adapter;
    double cpu = -1, cpuTemp = -1, cpuMhz = -1;
    std::wstring cpuName;
    double gpu = -1, gpuTemp = -1, gpuMhz = -1, gpuFan = -1, vram = -1, vramTotal = -1;  // memory in bytes
    std::wstring gpuName;
    double ram = -1, ramTotal = -1;
    double disk = -1;  // percent of the time any drive was busy
    std::vector<Drive> drives;
};

struct History {  // newest last, one value per round
    std::deque<float> down, up, cpu, gpu, ram, disk;
};
constexpr size_t kHistory = 180;

// What to read: groups that are not shown cost nothing.
enum Want : unsigned { kNet = 1, kCpu = 2, kGpu = 4, kRam = 8, kDisk = 16 };

void Start(HWND notify, UINT message);
void Stop();
void Configure(unsigned want, int intervalMs, const std::wstring& adapter);  // adapter: L"" the one in use
void Pause(bool on);  // the screen is off or the session locked
void Get(Reading& reading, History& history);
std::vector<std::wstring> Adapters();  // names of the network adapters that are connected
void Demo(Reading& reading, History& history);  // sample values, for --demo

}  // namespace metrics
