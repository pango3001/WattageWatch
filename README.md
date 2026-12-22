# Wattage Watch

[![build](https://github.com/pango3001/WattageWatch/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/pango3001/WattageWatch/actions/workflows/build.yml)
![platform](https://img.shields.io/badge/platform-Windows%2010%2F11%20x64-0078D6)
![language](https://img.shields.io/badge/C%2B%2B17-Win32-0059b3)
![size](https://img.shields.io/badge/exe-215%20KB-lightgrey)
[![license](https://img.shields.io/badge/license-MIT-green)](LICENSE)

Live battery **wattage** (or time remaining) **on the taskbar, next to the tray** — drawn in
the taskbar clock font, with no background.

![Readout states: 9W discharging, 36W charging, AC on AC idle, 7h12 time left, 48m time to full](docs/preview-readout.png)

*Rendered with the app's own drawing code using sample values.*

## Features

- **Taskbar readout** — `9W` / `36W` in **red** (discharging) / **green** (charging),
  `AC` when plugged in and idle, or the projected time: `7h12` / `45m` / `12h`.
  Sits above the tray cluster (vertical taskbar) or left of it (horizontal), always on top of
  the taskbar, no focus stealing, hidden during full-screen apps, presentation mode, the lock
  screen and with an auto-hidden taskbar.
- **Two modes you can switch** — live wattage or time remaining, remembered between runs.
- **Hover** for the full numbers: state, %, Wh, rate, time estimate, full/design capacity,
  health %, cycles.
- **Click** (readout or tray icon) for the battery panel: % / Wh, progress bar, time left or
  time to full, rate, full-charge capacity, design capacity, health, cycle count, chemistry,
  and the two mode buttons.
- **Charger-connected-but-draining alert** — if AC is present yet the battery discharges, a
  tray notification fires (confirmed over 3 samples) and again at 20 % and 10 %.
- **Time estimate from capacity delta** — averages the remaining-capacity change over a
  rolling 10-minute window (from 4 minutes of data; falls back to the instantaneous gauge
  rate before that). The gauge rate itself is median-smoothed over 5 samples.
- **Quiet and small** — battery status comes straight from the battery driver
  (`IOCTL_BATTERY_QUERY_STATUS`), no WMI/COM, no network, no runtime to install. Sampling
  pauses while the display is off or the system is suspended and refreshes immediately on
  AC plug/unplug and battery device changes. One coalescable 1 s timer.
  ~0.08 % of one core, ~3.6 MB private memory, ~215 KB exe.
- **Start with Windows** — optional, from the right-click menu (per-user `HKCU\...\Run`
  entry, off by default).
- **Tray icon** — stays blank while the readout is on screen so you never see two readouts
  at once; shows the same coloured text when the readout can't (full-screen, auto-hide,
  lock screen). Hover for a tooltip, click to toggle the panel.

## Screenshots

Taken on the development laptop (Windows 11 26H2, vertical taskbar on the left, battery at
100 % on AC):

| Taskbar readout | Battery panel |
|:---:|:---:|
| <img src="docs/screenshot-taskbar.png" width="112" alt="Taskbar readout above the tray icons"> | <img src="docs/screenshot-panel.png" width="320" alt="Battery info and settings panel"> |
| **Hover tooltip** | **Right-click menu** |
| <img src="docs/screenshot-tooltip.png" width="370" alt="Hover tooltip"> | <img src="docs/screenshot-menu.png" width="340" alt="Context menu"> |

## Build

```bat
build.cmd
```

Needs Visual Studio 2022 (or newer) with the C++ toolset and Windows SDK.
`build.cmd` finds `vcvars64.bat` through `vswhere`, builds `build\WattageWatch.exe` (~215 KB),
then builds and runs the unit tests (`build\tests.exe`, 121 checks on the pure model logic).
No .NET, no external libraries.

## Run

`build\WattageWatch.exe` (single instance; a second launch exits silently). No installer.

- **Left-click readout / tray icon**: toggle the battery panel.
- **Right-click readout / tray icon**: menu — Battery info & settings, Wattage, Time
  remaining, Start with Windows, Exit.
- **Hover readout**: tooltip with state, %, Wh, rate, time estimate, health, cycles.

### Settings

The readout mode is stored in `%APPDATA%\WattageWatch\settings.ini`
(`mode=wattage` or `mode=time`; default `wattage`). Delete the file to reset.
"Start with Windows" (off by default) is the `WattageWatch` value under
`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`.

## Data sources

| What | Source |
|---|---|
| Power state, signed rate, remaining mWh | `IOCTL_BATTERY_QUERY_STATUS` on the battery device (per battery, summed; UPS/short-term packs skipped) |
| Full charge capacity, design capacity, cycle count, chemistry, name | `IOCTL_BATTERY_QUERY_INFORMATION` (`BatteryInformation`, `BatteryDeviceName`); capacities refreshed once a minute |
| AC / display / battery-device events | `RegisterPowerSettingNotification` (`GUID_ACDC_POWER_SOURCE`, `GUID_CONSOLE_DISPLAY_STATE`), `RegisterDeviceNotification` (`GUID_DEVICE_BATTERY`) |

Notes: voltage is not used (the EC pins it near nominal). A full pack on AC is reported by
the driver as `POWER_ON_LINE | DISCHARGING` with `Rate = 0`; that is treated as AC idle.

## Resource use

Measured on the dev laptop (100 % charge on AC, 60 s idle sample):

- **0.08 %** of one core (46.9 ms CPU in 60 s at the 1 s poll rate)
- **~3.6 MB** private working set
- **~215 KB** executable, 2 threads, no COM/WMI connections

## Project layout

```
src/common.h     shared includes, BatteryInfo struct, small helpers
src/battery.*    battery-driver sampler, smoothing/estimate/alert logic, formatting
src/render.*     GDI+ drawing (readout, info panel, tray glyph) into 32bpp ARGB buffers
src/main.cpp     windows, message loop, tray icon, overlay positioning, panel, settings,
                 power/device notifications, start-with-Windows
src/app.manifest comctl32 v6 dependency (modern tooltip + menu styling)
tests/tests.cpp  unit tests for the pure model logic (no battery hardware needed)
docs/            screenshots and preview images used in this README
build.cmd        build script (app + tests + run tests)
```

## Credits

- [pmudry/wattbar](https://github.com/pmudry/wattbar),
  [Notmanik/power-tracker](https://github.com/Notmanik/power-tracker) and
  [brettkcherry/PwrMon](https://github.com/brettkcherry/PwrMon) showed what a battery-wattage
  tool can do well; some of their ideas (direct driver IOCTLs, capacity-delta estimate,
  draining alert) are borrowed here.
- [zhongyang219/TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) — the classic
  reference for parking a window over the taskbar.

## License

[MIT](LICENSE)
