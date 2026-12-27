<p align="center"><img src="docs/icon.png" alt="PulseBar icon" width="112"></p>
<h1 align="center">PulseBar</h1>

Network speed, processor, graphics card, memory, drives and wireless device batteries on one Windows taskbar strip.

![The taskbar strip: dark, light, with graphs and text labels, and in one row](docs/screenshots/strips.png)

The same strip on a dark and a light taskbar, with small graphs and text labels, and in one row.

## What it shows

- **Network:** download and upload speed
- **Processor and graphics card:** load and temperature, optionally clock speed and video memory
- **Memory:** percentage or gigabytes in use
- **Drives:** busy time and the hottest drive; the hover card lists every drive's temperature and SSD health
- **Batteries:** wireless mice, headsets, keyboards and controllers ([supported devices](docs/BatteryHub-README.md#supported-devices))

Rest the mouse on a reading for its card. Right-click for the settings: what is shown, order, colours, icons or text, one or two
rows, small graphs and how often it updates.

## Screenshots

All screenshots show sample values (`PulseBar.exe --demo`). The font on your PC may look slightly different.

### Hover cards

![Cards for network, processor, graphics card, memory, drives and a headset](docs/screenshots/cards.png)

### System monitor settings

![Choosing the readings, their look and their order](docs/screenshots/settings-monitor.png)

### Devices and dashboard

| Devices | Dashboard |
| --- | --- |
| ![Settings for one device](docs/screenshots/settings-devices.png) | ![All devices with their levels](docs/screenshots/dashboard.png) |

### More settings

| Look | Position |
| --- | --- |
| ![Battery styles and colours](docs/screenshots/settings-look.png) | ![Where the strip sits on the taskbar](docs/screenshots/settings-position.png) |

| Alerts and history | Right-click menu |
| --- | --- |
| ![Low battery and charging alerts](docs/screenshots/settings-alerts.png) | <img src="docs/screenshots/menu.png" alt="The right-click menu" width="320"> |

## Install

Windows 10 or 11, 64-bit. Run `PulseBar-Setup.exe`. It is not signed, so Windows may ask first. PulseBar starts with Windows
unless you turn that off under Settings, General.

**Processor temperature** is optional and needs an AMD Ryzen. It installs the signed [PawnIO](https://pawnio.eu) driver and a small
background task with administrator rights. PulseBar itself runs without them.

This is version 1.0.0. It has been tested mostly on a simulated Windows desktop, so expect rough edges on real hardware.

## Build

You need a MinGW-w64 toolchain with recent headers, for example [llvm-mingw](https://github.com/mstorsjo/llvm-mingw), GNU make, and
NSIS 3 for the setup:

    make CXX=x86_64-w64-mingw32-clang++ WINDRES=x86_64-w64-mingw32-windres
    setup/get-third-party.sh
    makensis setup/PulseBar.nsi

`PulseBar.exe --demo` shows sample values, and `PulseBar.exe --dump` lists what it sees of every device.

## Credits and licence

PulseBar is a modified version of [BatteryHub](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor) 1.1.5 by krisgfx9 and
contributors, who wrote the device drivers and the taskbar strip. It is not made or supported by them. The choice of system
readings follows [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor); none of its code is used.

[GNU General Public License, version 3](LICENSE). See [NOTICE.txt](NOTICE.txt) for what was changed and what is included.
