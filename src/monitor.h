#pragma once
// The system monitor on the taskbar: which readings are shown and how (kept under HKCU\Software\PulseBar), the strip's
// items made of them, and the settings window's page about them. metrics.h does the reading.
#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "settings_window.h"
#include "widget.h"

namespace monitor {

constexpr int kBatteries = 5;  // the devices' place in the order, beside the five hardware groups (0 to 4)
constexpr int kClickId = 0x20000;

// `changed`: called after a setting changed, to draw the strip again. `demo`: sample values instead of this PC's.
void Init(HWND notify, UINT message, bool demo, std::function<void()> changed);
void Shutdown();
void DisplayOff(bool off);  // nothing is read while the screen is off

// Fetches the newest readings; false when the strip would look the same as before.
bool Update();
// The groups in the user's order; the caller puts the devices where kBatteries stands.
const std::vector<int>& Order();
bool Item(int group, WidgetItem& out);  // false: the group is switched off or has nothing to show
std::wstring Summary();                 // one line per group, for the strip's name
void Clicked();

settings_window::Content Page();

}  // namespace monitor
