# Wattage Watch — progress log

## 2026-12-22 — session 1: planning / recon

### Findings
- Project folder contained only `AGENTS.md`.
- Toolchain: no .NET SDK; legacy `csc.exe` present; **VS 2022 Community 17.11.5 + MSVC 14.41 +
  Windows SDK 10 already installed** (`vcvars64.bat`), node v26.14.0, Python 3.9.13.
- **Rust not installed** (no rustc/cargo/rustup) — user chose **C++** for lightness.
- WMI read confirmed working (on battery, 98%):
  `PowerOnline=False, Charging=False, ChargeRate=0, DischargeRate=7438 mW,
   RemainingCapacity=74474 mWh, Voltage=15400 mV`; `FullChargedCapacity=75737`;
  `Win32_Battery.BatteryStatus=1`.
- `Win32_Battery.DesignCapacity` is empty and `BatteryStaticData` throws "Generic failure" →
  design capacity / cycles / chemistry come from **`IOCTL_BATTERY_QUERY_INFORMATION`** on the
  battery device instead: DesignedCapacity=73920, FullCharged=75737, CycleCount=0, Chemistry=LIon,
  name "ASUS Battery". Works unelevated.
- `BatteryTemperature` returns no instances → not shown.
- **Taskbar on this machine is vertical on the left** (48 px wide, `Shell_TrayWnd`
  (0,0)-(48,1080)); `TrayNotifyWnd` is (0,908)-(48,1080) containing chevron, network, volume,
  battery, clock. So the readout sits **above** the tray cluster, centred in the 48 px column.
  Code handles all four taskbar edges (vertical → above tray, horizontal → left of tray).

### Built (v0.1) — all in C++17, Win32 + GDI+ + COM/WMI, static CRT
- `src/common.h`, `src/battery.{h,cpp}`, `src/render.{h,cpp}`, `src/main.cpp`,
  `src/app.manifest`, `build.cmd`, `README.md`.
- `build\WattageWatch.exe` — 211,968 bytes. Build: `build.cmd` (calls vcvars64 + cl).
- Taskbar readout: layered topmost no-activate toolwindow, GDI+ pill with text; modes
  **Wattage** (red discharging / green charging / grey AC) and **Time remaining**
  (`7h12`, `45m`, `12h`); re-renders only when text/colour/DPI changes.
- Panel (click readout / tray): % + Wh, progress bar, time left/to full, draw/charge rate,
  full charge capacity, design capacity, health %, cycles, chemistry, and two mode buttons.
  Persists `%APPDATA%\WattageWatch\settings.ini` (`mode=wattage|time`).
- Hover tooltip on readout (multiline stats) + tray icon with tooltip + context menu
  (Battery info & settings, Wattage, Time remaining, Exit).
- Smoothing: 5-sample median of `DischargeRate`/`ChargeRate`, rings reset on state change.
- Capacity refresh every 60 polls; static IOCTL info refreshed with it.
- Hides overlay when tray rect leaves monitor (auto-hide), full-screen app /
  presentation / lock (`SHQueryUserNotificationState`), or no room.

### Verification (screenshots + measurements, all test artifacts removed)
- Readout renders above tray: `8W` red pill (35x22 at (6,882)), `8h49`/`7h11` time pill (45x22).
- Real click on overlay toggles panel open/close repeatedly (fixed a bug where the click's
  mouse-down auto-hid the panel via WA_INACTIVE and mouse-up re-opened it; now a panel hidden
  by that same click is treated as "closed").
- Escape and click-away hide the panel.
- Panel button click switched mode to time, wrote `settings.ini`, overlay changed to `8h49`;
  deleting settings returned to Wattage default.
- Hover tooltip verified (shows state/%, rate, time, health, cycles, hint).
- Context menu rendered with modern v6 styling.
- Tray icon added (appears in Win11 overflow flyout; tiny at 16 px — overlay is the primary UI).
- Single instance: second launch exits immediately, 1 process remains.
- **Resources after 20 s idle: 31.3 ms CPU ≈ 0.16 % of one core; private 3.4–3.8 MB;
  working set ~20 MB (shared DLLs); 226 handles; 8 threads.**

### Bugs found & fixed along the way
- `WIN32_LEAN_AND_MEAN` drops `winioctl.h` → `CTL_CODE` etc. undeclared in `batclass.h`
  (fixed by including `<winioctl.h>`).
- Tooltip never showed: (1) `TTF_SUBCLASS` doesn't work on a non-child layered window → mouse
  events relayed manually via `TTM_RELAYEVENT` + `TrackMouseEvent`/`TTM_POP`;
  (2) without a comctl32 v6 manifest the tooltip rejects `sizeof(TOOLINFOW)` → use
  `TTTOOLINFOW_V1_SIZE` for `cbSize` (works on v5 and v6).
- Manifest added (`/MANIFEST:EMBED /MANIFESTINPUT:src\app.manifest`) for comctl32 v6:
  modern tooltip and menu styling.

### Undo / cleanup
- App writes only `%APPDATA%\WattageWatch\settings.ini`; delete folder to reset.
- Remove the app: delete `build\` and `src\` (or whole folder). No registry keys, no startup
  entry, no services, nothing outside this folder.
- Left running at end of session (1 instance, default Wattage mode); exit via right-click
  readout or tray → Exit.

## 2026-12-22 — session 1 follow-up: taskbar readout styling (user request)
- User wanted the readout font to match the taskbar clock and no background around the numbers.
- `src/render.cpp`: overlay text now uses **Segoe UI Variable Small, 12 px, regular** (same as
  the Win11 clock; falls back to Segoe UI if the family is missing), the dark pill/background
  was removed, width = text width + 3 px padding, height stays 22 px for a comfortable click/
  hover target. Rebuilt (`build\WattageWatch.exe`, 211,968 bytes).
- Verified by screenshot: green "12m" (charging on AC) sits above the chevron with no pill,
  same size/weight as the clock text ("5:06" / "12/22").
- Tray icon keeps its dark chip + bold text (icon needs its own background).

## 2026-12-22 — session 1 follow-up 2: tray icon + readout z-order

### User report
- Promoted the tray icon via Settings (Other system tray icons). Tray icon looked wrong
  (small, dark background chip with shrunken text); clicking seemed to "fix" it but then two
  readouts were visible.

### Root causes found
1. **Tray icon** was a 32x32 GDI+ bitmap with a dark rounded chip + bold text, auto-shrunk to
   fit 27 px. Rendered at 16x16 on the taskbar it became a tiny dark blob.
2. **Overlay buried behind the taskbar**: after any taskbar/tray interaction (Settings toggle,
   tray click) Explorer raises `Shell_TrayWnd` (it is WS_EX_TOPMOST) above other topmost
   windows; `Shell_TrayWnd` stays above our layered overlay until focus moves to another app
   (or until we re-assert). The overlay was drawn correctly but covered.
3. Duplicate: promoted tray glyph + taskbar readout showed the same value at once.

### Fixes (`src/render.cpp`, `src/main.cpp`)
- Tray icon redrawn like the readout: transparent background, taskbar font (Segoe UI Variable
  Small, regular), coloured text, auto-fit, rendered natively at the tray size
  (`16 * dpi/96` px); `MakeBlankIcon()` for the invisible placeholder.
- While the overlay is shown, the tray slot is set to the blank icon (slot stays registered, so
  the Windows promoted-icon setting is kept). Tray glyph appears only when the overlay is
  hidden (full-screen, auto-hidden taskbar, lock, no geometry) - one readout at a time.
- `UpdateOverlay` now calls `SetWindowPos(g_overlay, HWND_TOPMOST, 0,0,0,0,
  SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOSENDCHANGING)` every tick, so the readout climbs
  back above the taskbar within ~1 s of any tray/taskbar interaction.

### Verification
- Scratch test confirmed the mechanism: topmost layered windows are painted under
  `Shell_TrayWnd` while the taskbar is the active topmost window, and back on top after
  re-assertion / another window gets focus. `CreateWindowInBand` (band 10) is Access Denied
  unelevated - not used.
- Overlay visible above the chevron with taskbar focused (`fg=Shell_TrayWnd`) and after
  clicking terminal (`fg=CASCADIA...`); tray slot blank meanwhile (screenshots).
- Tray click toggles panel: fg -> WattageWatchPanel; click elsewhere: panel hides, overlay
  still visible.
- Tray glyph preview (forced): green "8W", no background, same size as taskbar text.
- Resource check: 20 s idle = < 15 ms CPU (below 15.6 ms tick resolution), private ~4.1 MB.

## 2026-12-22 — session 1 follow-up 3: the five "steal from the others" improvements

User asked for all five (compare with Notmanik/power-tracker, pmudry/wattbar, Pwrbrett/PwrMon):

### 1. Battery-driver IOCTLs instead of WMI (`src/battery.cpp`)
- Removed WMI/COM completely (`wbemidl`, `oleaut32`, `wbemuuid`, `objbase`); `common.h` now pulls
  `poclass.h`/`batclass.h`/`winioctl.h`/`dbt.h`.
- `Sampler` discovers battery devices via SetupAPI (cached handles + tags), skips
  `BATTERY_IS_SHORT_TERM` packs, sums capacity/rate across packs.
- Status read with `IOCTL_BATTERY_QUERY_STATUS` (input `BATTERY_WAIT_STATUS`, Timeout 0) using
  overlapped I/O + 500 ms deadline + `CancelIoEx`; buffers are members so a wedged driver can't
  corrupt memory; on un-cancellable timeout the sampler parks until `Reconnect()`.
- `IOCTL_BATTERY_QUERY_INFORMATION` gives full capacity (refreshed every 60 polls), design
  capacity, cycles, chemistry, name.
- **Quirk found**: a full pack on AC reports `PowerState = 0x3` (POWER_ON_LINE | DISCHARGING)
  with `Rate = 0`. `DerivePowerState(online, chargingFlag, dischargingFlag, rate)` now decides
  from flags + signed rate: online + rate 0 → AC idle; online + rate < 0 → discharging
  (= charger connected but draining); handled + unit-tested.

### 2. Event-driven + paused sampling (`src/main.cpp`)
- `RegisterPowerSettingNotification` for `GUID_ACDC_POWER_SOURCE` (plug/unplug → PollNow) and
  `GUID_CONSOLE_DISPLAY_STATE` (display off / suspended → pause timer; on → resume + fresh poll).
- `WM_POWERBROADCAST` PBT_APMSUSPEND/APMRESUMEAUTOMATIC handled; `WM_DEVICECHANGE` with
  `RegisterDeviceNotification(GUID_DEVICE_BATTERY)` re-enumerates handles and resets the alert.
- Timer armed with `SetCoalescableTimer(..., 1000, nullptr, 100)` (fallback `SetTimer`).

### 3. Plugged-in-but-draining alert
- `DrainAlert` (pure, tested): needs 3 consecutive online+discharging samples, fires a tray
  toast (`NIM_MODIFY` + `NIF_INFO`/`NIIF_WARNING`), again at 20 % and 10 %; resets when the
  condition clears. Clicking the toast opens the panel (`NIN_BALLOONUSERCLICK`).
- Tooltip/tray text say "AC connected but battery is draining!".

### 4. Capacity-delta time estimate
- `CapacityDeltaRate` (pure, tested): rate = Δremaining / Δt over the continuous window
  (oldest sample within 10 min, minimum span 4 min, direction must match the state).
- `Sampler::Poll` keeps a rolling `CapacitySample` history (reset on state change) and uses the
  delta rate for `minutes`/`estimate_mW` when available, else the median gauge rate.

### 5. Start with Windows + unit tests
- Menu item "Start with Windows" toggles `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\WattageWatch`
  (per-user, no admin, off by default). Verified: menu shows the checkmark, clicking writes the
  quoted exe path, clicking again deletes it (registry left clean).
- `tests/tests.cpp`: 121 checks (median/smoother, state derivation, capacity delta, formatting,
  overlay text, health/colours, tooltips, drain-alert policy). `build.cmd` builds the app, builds
  `build\tests.exe`, runs it. All pass.
- Test expectation fix during bring-up: single 12 W spike leaves the median at 7.4 W for 5
  pushes (window length), test updated accordingly.

### Verification
- Panel: "On AC, idle", 100 %, 75.7/75.7 Wh, Rate 0.0 W, design 73.9 Wh, health 102 %, cycles 1,
  Li-ion (from IOCTL). Overlay shows grey `AC`.
- Suspend/resume + power-status broadcast round trip: process survives, overlay intact.
- Resources after 60 s idle: 46.9 ms CPU = **0.078 % of one core** (was 0.16 % with WMI),
  private ~3.6 MB (was 4.1), 2 threads, 215 KB exe.
- `build.cmd` clean: `121 passed, 0 failed`.

### Undo
- Remove `HKCU\...\Run\WattageWatch` (menu toggle or `reg delete`) - currently deleted.
- Delete `%APPDATA%\WattageWatch\settings.ini` to reset the readout mode.

## 2026-12-22 — session 1 follow-up 4: repo polish, screenshots, docs

### Bug found while taking screenshots
- After the pill background was removed the readout was only hit-testable on the opaque
  glyph pixels (layered windows pass the mouse through at alpha 0) - hover/click was flaky.
- Fix in `UpdateOverlay`: the invisible overlay backdrop is filled with alpha `0x01000000`
  (1/255, imperceptible) before drawing, so the whole readout rect receives the mouse again.
  Verified: tooltip appears within 600 ms of hovering anywhere on the readout.

### Added to the repo
- `docs/preview-readout.png` - strip of the five readout states rendered with the app's own
  `DrawOverlay` at 2x DPI using sample values (throwaway generator, not committed).
- `docs/screenshot-{taskbar,panel,tooltip,menu}.png` - real captures from this laptop
  (vertical taskbar, 100 % on AC).
- `README.md` rewritten: badges, preview + screenshot table, features, build/run, data sources,
  resources, layout, credits, license.
- `LICENSE` (MIT, 2026 pango3001), `.gitattributes`, `.editorconfig`, `CHANGELOG.md` (v0.1.0),
  `.github/workflows/build.yml` (windows-latest: build.cmd + tests + upload exe artifact),
  `.github/ISSUE_TEMPLATE/{bug_report,feature_request}.yml`.
- `build.cmd` now locates `vcvars64.bat` via `vswhere` (any VS edition, works on CI) with the
  old Community path as fallback. `.gitignore` no longer ignores `*.png` (docs images tracked).
- Rebuilt + tests: 121 passed, app running.
- Later retook the taskbar/panel/tooltip screenshots on battery (7W red, 99 %, Draw rate 7.5 W,
  Time left 11 h 53 min) after the charger was unplugged; README caption updated.

### Not possible from here
- GitHub repo description/topics need the web UI or `gh`/a token (no gh CLI, no HTTPS
  credential stored; SSH only): prepared text handed to the user in chat.

### Next steps (ask first)
- Start with Windows: shortcut in `shell:startup` (system-level → needs user OK).
- Optional: hover sparkline, CSV logging, tray icon legibility tweaks, horizontal-taskbar
  verification on another display setup.
