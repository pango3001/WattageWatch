# Wattage Watch

A tiny native Win32 app that shows live battery charge/discharge info **on the taskbar next to
the tray**:

- a small readout above the tray cluster (vertical taskbar) or left of it (horizontal),
  drawn in the taskbar clock font (Segoe UI Variable Small 12 px regular) with no background,
- `9W` / `36W` in **red** (discharging) / **green** (charging), `AC` when plugged in idle,
- or `7h12` / `45m` / `12h` (time remaining / time to full), switchable,
- hover it for the full numbers,
- click it (or the tray icon) for a compact battery info + settings panel:
  % / Wh, time left, draw or charge rate, full-charge capacity, design capacity, health,
  cycle count, chemistry — and two buttons to pick what the taskbar readout shows.

Built with C++17 (Win32 + GDI+ + battery-driver IOCTLs), static CRT, no runtime installs,
no WMI/COM, no network.

## Features

- **Taskbar readout** — always on top of the taskbar, no focus stealing, hidden during
  full-screen apps, presentation mode, lock screen, and when the taskbar is auto-hidden.
- **Two modes** — live wattage (red discharging / green charging / grey `AC` idle) or
  projected time remaining / time to full (`7h12`, `45m`, `12h`).
- **Time estimate from capacity delta** — once 4+ minutes of continuous charge/discharge are
  recorded, the estimate averages the remaining-capacity change over a 10-minute window
  (falls back to the instantaneous gauge rate before that). The gauge rate itself is
  median-smoothed over 5 samples.
- **Charger-connected-but-draining alert** — if AC is present yet the battery discharges,
  a tray notification fires (confirmed over 3 samples) and again when the charge crosses
  20 % and 10 %. Clicking the notification opens the battery panel.
- **Low overhead** — battery status is read straight from the battery driver with
  `IOCTL_BATTERY_QUERY_STATUS` (overlapped I/O with a deadline), sampling pauses while the
  display is off or the system is suspended, and refreshes immediately on AC plug/unplug and
  battery device changes. One coalescable 1 s timer (100 ms tolerance). No WMI, no polling
  threads.
- **Battery details** — design capacity, full-charge capacity, health %, cycle count and
  chemistry come from `IOCTL_BATTERY_QUERY_INFORMATION` (no admin needed).
- **Start with Windows** — optional, from the right-click menu (writes only
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\WattageWatch`).
- **Tray icon** — the tray slot stays blank (invisible placeholder) while the taskbar readout
  is on screen, so only one readout is ever visible. When the readout can't show (full-screen
  app, auto-hidden taskbar, lock screen) the slot shows the same coloured text without a
  background. Hovering it shows the battery tooltip; clicking toggles the panel.

## Build

```bat
build.cmd
```

Calls the VS 2022 `vcvars64.bat`, builds `build\WattageWatch.exe` (~215 KB), then builds and
runs the unit tests (`build\tests.exe`, 121 checks on the pure model logic). Requires MSVC +
Windows SDK — no .NET, no external libraries.

## Run

`build\WattageWatch.exe` (single instance; a second launch exits silently).

- **Left-click readout / tray icon**: toggle the battery panel.
- **Right-click readout / tray icon**: menu — Battery info & settings, Wattage, Time remaining,
  Start with Windows, Exit.
- **Hover readout**: tooltip with state, %, Wh, rate, time estimate, health, cycles.

### Settings

The readout mode is stored in `%APPDATA%\WattageWatch\settings.ini`
(`mode=wattage` or `mode=time`; default is `wattage`). Delete the file to reset.
"Start with Windows" (off by default) is the `WattageWatch` value under
`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`.

## Data sources

| What | Source |
|---|---|
| Power state, signed rate, remaining mWh | `IOCTL_BATTERY_QUERY_STATUS` on the battery device (per battery, summed; UPS/short-term packs skipped) |
| Full charge capacity, design capacity, cycle count, chemistry, name | `IOCTL_BATTERY_QUERY_INFORMATION` (`BatteryInformation`, `BatteryDeviceName`); capacities refreshed once a minute |
| AC / display / battery-device events | `RegisterPowerSettingNotification` (`GUID_ACDC_POWER_SOURCE`, `GUID_CONSOLE_DISPLAY_STATE`), `RegisterDeviceNotification` (`GUID_DEVICE_BATTERY`) |

Voltage is not used (the EC pins it near nominal). No temperature was available on the dev
machine (`root\wmi\BatteryTemperature` returned nothing). A full pack on AC is reported by
the driver as `POWER_ON_LINE | DISCHARGING` with `Rate = 0`; that is treated as AC idle.

## Resource use (measured on the dev laptop, 100 % charge on AC)

- ~0.08 % of one core at the 1 s poll rate (60 s sample: 46.9 ms CPU total)
- ~3.6 MB private working set
- ~215 KB executable, 2 threads, no COM/WMI connections

## Files

```
src/common.h     shared includes, BatteryInfo struct, small helpers
src/battery.*    battery-driver sampler, smoothing/estimate/alert logic, formatting
src/render.*     GDI+ drawing (readout pill, info panel, tray glyph) into 32bpp ARGB buffers
src/main.cpp     windows, message loop, tray icon, overlay positioning, panel, settings,
                 power/device notifications, start-with-Windows
src/app.manifest comctl32 v6 dependency (modern tooltip + menu styling)
tests/tests.cpp  unit tests for the pure model logic (no battery hardware needed)
build.cmd        build script (app + tests + run tests)
```
