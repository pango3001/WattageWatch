# Wattage Watch — Agent Instructions

## Goal

A small Windows app that shows **live battery charge/discharge wattage next to the battery icon
on the taskbar** (on this laptop, an ASUS ZenBook UX533FD, Windows 11 26H2).

Target behaviour:
- Always-visible readout like `9W` (discharging) / `36W` (charging) / `AC` (on AC, idle) sitting
  next to the system-tray battery icon.
- Hover → tooltip with the full numbers: %, Wh remaining, charge vs discharge rate, projected
  time to full / time to empty.
- Colour coding: green = charging, amber/orange = on battery, grey = on AC idle.
- Optional: tiny hover graph of the last few minutes, CSV logging, start with Windows.

This is a **separate project** from `C:\dev\laptop_fix` (laptop troubleshooting) — don't edit that
project unless asked. Nothing here is system-level without asking first.

## Environment (this machine)

| | |
|---|---|
| Laptop | ASUS ZenBook UX533FD, i7-8565U, Win11 **26H2** build 26300.9974 |
| Shell | Git Bash + PowerShell 5.1 (`powershell`), **not elevated** by default |
| Dev tools (checked 2026-12-22) | **No .NET SDK** — `dotnet --list-sdks` is empty (only runtimes: .NETCore.App + WindowsDesktop.App **10.0.10**). Legacy **`C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe`** (C# 5, .NET Framework 4.8) exists and works for WinForms. `node` **v26.14.0**, `python` **3.9.13** (at `C:\Users\Jesse\AppData\Local\Programs\Python\Python39`), PowerShell 5.1. No msbuild on PATH. |
| Battery | ASUS C41N1814 (fitted 2026-12-22): design 73,920 mWh, full charge 75,737 mWh, 0 cycles |
| PSU | Original ASUS 90 W barrel (19 V / 4.74 A), **has an intermittent dropout fault** — see below |

## Data source (the important part)

Windows exposes the EC's values through WMI in `root\wmi`:

```powershell
$b = Get-CimInstance -Namespace root\wmi -ClassName BatteryStatus
$f = (Get-CimInstance -Namespace root\wmi -ClassName BatteryFullChargedCapacity).FullChargedCapacity
Get-CimInstance Win32_Battery | Select BatteryStatus, EstimatedChargeRemaining
```

`BatteryStatus` fields:
- `PowerOnline` (bool) — AC present
- `Charging` (bool)
- `ChargeRate` (**mW**, 0 when not charging)
- `DischargeRate` (**mW**, 0 when on AC)
- `RemainingCapacity` (mWh), `Voltage` (mV)
- `BatteryFullChargedCapacity.FullChargedCapacity` (mWh) — 75,737 on the new pack

`Win32_Battery.BatteryStatus`: **1 = discharging, 2 = on AC (idle/full), 6 = charging**.

### Known quirks — design around these

- **`Voltage` is pinned at 15,600 mV** on this machine (the EC reports nominal, not terminal
  voltage). Do **not** compute W = V×I or use voltage as evidence; use `ChargeRate` /
  `DischargeRate` directly (they are already mW → ÷1000 = W).
- **`DischargeRate` is quantised and only refreshes every ~15–20 s.** Single readings are noisy;
  poll every 1 s and smooth (e.g. 3–5 sample moving average), and expect step changes not a
  smooth line. Observed idle draws: 6.4 W (post-driver-fix baseline) to ~9.5 W (screen on, light
  use).
- **On AC at 100 %:** `PowerOnline=True, Charging=False, ChargeRate=0, DischargeRate=0` — show
  `AC` / `0W`, not "not charging!".
- **Charging:** ChargeRate ~35–40 W at 50–70 %, tapering down near 100 %.
- `BatteryCycleCount` → 0 (powercfg / battery report shows `-` for cycle count; WMI does report it).
- `BatteryStaticData` throws "Generic failure" — don't rely on it.
- **Adapter fault:** the original 90 W adapter intermittently latches off (AC disappears,
  `PowerOnline=False`, laptop runs on battery) until it's unplugged at the wall. If the readout
  suddenly drops to battery while plugged in, that's the known adapter, not your bug.
  A reference sampler that already handles all this: `C:\dev\laptop_fix\scripts\charger_watch.ps1`
  (CSV columns: `timestamp,ac_present,battery_status,charge_mW,discharge_mW,remaining_mWh,full_mWh,percent,voltage_mV`),
  live data in `C:\dev\laptop_fix\charger_watch.csv`.

## Where to put it "next to the battery"

Options, simplest first — **decide with the user before building the hard one**:

1. **Tray icon with drawn text** (v1). A `NotifyIcon` whose icon bitmap is rendered text (`9W`,
   `36W`). Zero positioning code, but Win11 puts new tray icons in the overflow flyout; the user
   has to drag it out to pin it to the taskbar.
2. **Overlay window parked left of the tray** (v2, closest to the ask). Borderless top-level
   window, `WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST` (or a layered window), placed on
   the taskbar just left of the tray area:
   `FindWindow("Shell_TrayWnd")` → child `TrayNotifyWnd` → its screen rect → our window at
   `(trayRect.Left - width, taskbarTop)`. Re-position on `WM_TASKBARCREATED`, display/DPI change,
   taskbar auto-hide, multi-monitor. Per-monitor DPI aware. This is the usual TrafficMonitor-style
   trick — do not use DeskBands/IDeskBand (dead on Win11).
3. Taskbar band / Win11 widgets — no; not "next to the battery".

## Suggested stack

- **C# WinForms** — single small exe, `NotifyIcon`, `System.Windows.Forms.Timer` at 1 s,
  `System.Management` for the WMI query, GDI+ for the drawn icon/text and the overlay window via
  P/Invoke. Build with the legacy `csc.exe` (C# 5, .NET Framework 4.8) — no SDK needed:
  `csc.exe /target:winexe /out:WattageWatch.exe /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:System.Management.dll Program.cs`.
  (Installing the .NET 8/10 SDK is an option but is a system-level change — ask first.)
  Start menu → Startup shortcut or a per-user scheduled task for "start with Windows".
- Quick prototype alternative with zero build step: **PowerShell + `System.Windows.Forms.NotifyIcon`**
  (draws the icon bitmap with GDI+). Good for proving the WMI read + the drawn-text icon
  before committing to C#.
- Also available: Node 26 and Python 3.9 (e.g. pystray + Pillow via pip) if the user prefers,
  but a tray app in C# needs no runtime install and is the lightest to ship.
- Query cost: `Get-CimInstance` / `ManagementObject` poll every 1 s is fine (~ms). Cache the
  `FullChargedCapacity` read; only re-read it every minute or on AC change.

## First steps checklist (new session)

1. Read this file. Check `dotnet --list-sdks` / `csc` / `node --version` to pick the stack;
   ask the user if it matters.
2. Confirm the WMI read works: run the snippet above on battery and on AC, note the values.
3. Prototype the 1 s sampler + smoothing in a console app; print `W`, %, AC state, Wh.
4. Build the tray icon with drawn text (v1) — ship that, then add tooltip.
5. Then the overlay window next to the tray (v2) — verify against taskbar position changes,
   DPI, and auto-hide.
6. Optional: hover sparkline, CSV log (reuse the `charger_watch.csv` schema), run-at-startup.
7. Keep `progress.md` in this folder once the project is under way.

## Rules

1. Always update `progress.md` in this folder after actions/findings (create it when the
   project starts).
2. Reversible changes only; record undo.
3. Confirm before system-level changes (run-at-startup task, registry, installs).
4. The agent shell is not elevated. `Start-Process powershell -Verb RunAs -Wait` if needed (it
   can't redirect stdout — have the child write its own log).
5. Git Bash quirks: `/flags` get mangled — use `-flags` for `powercfg` etc.; prefix
   `schtasks`/`reg` with `MSYS_NO_PATHCONV=1`.
6. Do **not** flash BIOS or touch the OS power/sleep configuration (that's `C:\dev\laptop_fix`'s
   job, and it's already sorted: S3 only, no Modern Standby, no Fast Startup).
