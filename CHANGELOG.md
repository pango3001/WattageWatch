# Changelog

## v0.1.0 — 2026-12-22

Initial release.

### Added
- Taskbar readout next to the tray: live wattage (`9W` / `36W`) or time remaining
  (`7h12` / `45m` / `12h`), red discharging, green charging, grey `AC` idle, drawn in the
  taskbar clock font with no background. Vertical and horizontal taskbars, per-monitor DPI,
  hidden in full-screen apps, on the lock screen and with an auto-hidden taskbar.
- Hover tooltip with state, %, Wh, rate, time estimate, full/design capacity, health, cycles.
- Battery info & settings panel (click the readout or the tray icon): % / Wh, progress bar,
  time left/to full, rate, full charge and design capacity, health %, cycle count, chemistry,
  and the readout mode switch (persisted in `%APPDATA%\WattageWatch\settings.ini`).
- Tray icon that stays blank while the readout is on screen and shows the same text when the
  readout cannot display (full-screen, auto-hide, lock).
- Battery sampling straight from the battery driver (`IOCTL_BATTERY_QUERY_STATUS` /
  `IOCTL_BATTERY_QUERY_INFORMATION`, overlapped I/O with a deadline, multi-pack aggregation,
  UPS packs skipped). No WMI, no COM, no runtime dependencies.
- 5-sample median smoothing of the quantised gauge rate and a time estimate from the
  remaining-capacity delta over a rolling 10-minute window (4-minute minimum).
- Charger-connected-but-draining alert: tray notification after 3 confirming samples and
  again at 20 % and 10 %; clicking it opens the panel.
- Event-driven refresh on AC plug/unplug and battery device changes; sampling pauses while
  the display is off or the system is suspended; coalescable 1 s timer.
- "Start with Windows" option in the right-click menu (per-user `HKCU\...\Run` entry,
  off by default).
- 121 unit tests for the pure model logic (`build\tests.exe`, run by `build.cmd`).
