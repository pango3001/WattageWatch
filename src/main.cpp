// Wattage Watch - taskbar battery readout overlay + tray icon + info/settings panel.
#include <initguid.h>  // define the power/device GUIDs used for notifications
#include "common.h"
#include "battery.h"
#include "render.h"

namespace {

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT_PTR TIMER_TICK = 1;
constexpr UINT TRAY_ID = 1;

enum MenuId {
    IDM_PANEL = 100,
    IDM_MODE_WATTAGE = 101,
    IDM_MODE_TIME = 102,
    IDM_EXIT = 103,
    IDM_STARTUP = 104,
};

// Sub-key under HKCU for the optional "Start with Windows" entry.
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"WattageWatch";

struct TaskbarGeom {
    bool ok = false;
    bool hidden = false;   // auto-hidden taskbar, full-screen app, locked/screensaver
    bool vertical = false;
    int edge = ABE_BOTTOM;
    int dpi = 96;
    RECT taskbar{};
    RECT trayRect{};
    RECT monitor{};
    RECT work{};
};

struct LayeredSurface {
    int w = 0, h = 0, stride = 0;
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HBITMAP oldBitmap = nullptr;
    void* bits = nullptr;

    bool Ensure(int w_, int h_) {
        if (dc && w == w_ && h == h_) return true;
        Destroy();
        if (w_ <= 0 || h_ <= 0) return false;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w_;
        bi.bmiHeader.biHeight = -h_;  // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        HDC screen = GetDC(nullptr);
        dc = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        if (!dc) return false;
        void* p = nullptr;
        bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
        if (!bitmap || !p) {
            Destroy();
            return false;
        }
        oldBitmap = (HBITMAP)SelectObject(dc, bitmap);
        bits = p;
        w = w_;
        h = h_;
        stride = w_ * 4;
        return true;
    }

    void Destroy() {
        if (dc) {
            if (oldBitmap) SelectObject(dc, oldBitmap);
            DeleteDC(dc);
        }
        if (bitmap) DeleteObject(bitmap);
        dc = nullptr;
        bitmap = nullptr;
        oldBitmap = nullptr;
        bits = nullptr;
        w = h = stride = 0;
    }

    void Clear() {
        if (bits) memset(bits, 0, (size_t)stride * h);
    }
};

void PresentLayered(HWND hwnd, LayeredSurface& s, int x, int y) {
    POINT ptDst{x, y};
    POINT ptSrc{0, 0};
    SIZE sz{s.w, s.h};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd, nullptr, &ptDst, &sz, s.dc, &ptSrc, 0, &bf, ULW_ALPHA);
}

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------

HINSTANCE g_inst = nullptr;
HWND g_main = nullptr;
HWND g_overlay = nullptr;
HWND g_panel = nullptr;
HWND g_tooltip = nullptr;
UINT g_msgTaskbarCreated = 0;
HANDLE g_mutex = nullptr;
ULONG_PTR g_gdiToken = 0;
bool g_cleaned = false;

Sampler g_sampler;
DrainAlert g_drainAlert;
DisplayMode g_mode = DisplayMode::Wattage;
TaskbarGeom g_geom;

bool g_paused = false;  // sampling suspended (display off / system suspended)
HPOWERNOTIFY g_acNotify = nullptr;
HPOWERNOTIFY g_displayNotify = nullptr;
HDEVNOTIFY g_devNotify = nullptr;

std::wstring g_tipText;

LayeredSurface g_overlaySurf, g_panelSurf;
PanelLayout g_panelLayout;
int g_hoverBtn = 0;

bool g_overlayShown = false;
bool g_overlayForce = true;
int g_overlayX = 0, g_overlayY = 0;
int g_lastOverlayDpi = 0;
uint32_t g_lastOverlayColor = 0;
std::wstring g_lastOverlayText;

HICON g_trayIcon = nullptr;
std::wstring g_lastTrayText;
uint32_t g_lastTrayColor = 0;
int g_lastTrayPx = 0;
std::wstring g_trayTip;

bool g_panelShown = false;
wchar_t g_settingsPath[MAX_PATH] = L"";
DWORD g_lastToggleTick = 0;
DWORD g_panelAutoHideTick = 0;

// ---------------------------------------------------------------------------
// Settings (a single line in %APPDATA%\WattageWatch\settings.ini)
// ---------------------------------------------------------------------------

void InitSettingsPath() {
    wchar_t dir[MAX_PATH] = L"";
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, dir)))
        swprintf_s(g_settingsPath, L"%s\\WattageWatch\\settings.ini", dir);
}

DisplayMode LoadMode() {
    if (g_settingsPath[0]) {
        FILE* f = nullptr;
        if (_wfopen_s(&f, g_settingsPath, L"rb") == 0 && f) {
            char buf[128]{};
            fread(buf, 1, sizeof(buf) - 1, f);
            fclose(f);
            if (strstr(buf, "time")) return DisplayMode::TimeLeft;
        }
    }
    return DisplayMode::Wattage;
}

void SaveMode(DisplayMode m) {
    if (!g_settingsPath[0]) return;
    wchar_t dir[MAX_PATH];
    wcsncpy_s(dir, g_settingsPath, _TRUNCATE);
    wchar_t* slash = wcsrchr(dir, L'\\');
    if (slash) {
        *slash = 0;
        CreateDirectoryW(dir, nullptr);
    }
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_settingsPath, L"wb") == 0 && f) {
        const char* s = m == DisplayMode::Wattage ? "mode=wattage\n" : "mode=time\n";
        fwrite(s, 1, strlen(s), f);
        fclose(f);
    }
}

// ---------------------------------------------------------------------------
// DPI + taskbar geometry
// ---------------------------------------------------------------------------

void EnableDpiAwareness() {
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    auto pSetCtx = (BOOL(WINAPI*)(HANDLE))GetProcAddress(u32, "SetProcessDpiAwarenessContext");
    if (pSetCtx) {
        if (pSetCtx((HANDLE)(intptr_t)-4)) return;  // PER_MONITOR_AWARE_V2
        if (pSetCtx((HANDLE)(intptr_t)-3)) return;  // PER_MONITOR_AWARE
    }
    SetProcessDPIAware();
}

int QueryDpi(HWND hwnd) {
    static auto pGetDpiForWindow =
        (UINT(WINAPI*)(HWND))GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    if (pGetDpiForWindow && hwnd) {
        UINT d = pGetDpiForWindow(hwnd);
        if (d) return (int)d;
    }
    HDC dc = GetDC(nullptr);
    int d = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return d ? d : 96;
}

TaskbarGeom GetTaskbarGeometry() {
    TaskbarGeom g;
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray || !IsWindowVisible(tray)) return g;

    RECT tb{};
    if (!GetWindowRect(tray, &tb) || IsRectEmpty(&tb)) return g;

    HWND notify = FindWindowExW(tray, nullptr, L"TrayNotifyWnd", nullptr);
    RECT tr{};
    if (!notify || !GetWindowRect(notify, &tr) || IsRectEmpty(&tr)) tr = tb;

    MONITORINFO mi{sizeof(mi)};
    HMONITOR mon = MonitorFromWindow(tray, MONITOR_DEFAULTTONEAREST);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        g.monitor = mi.rcMonitor;
        g.work = mi.rcWork;
    } else {
        g.monitor = tb;
        g.work = tb;
    }

    g.taskbar = tb;
    g.trayRect = tr;
    g.vertical = (tb.bottom - tb.top) > (tb.right - tb.left);
    if (g.vertical)
        g.edge = (tb.left - g.monitor.left) < (g.monitor.right - tb.right) ? ABE_LEFT : ABE_RIGHT;
    else
        g.edge = (tb.top - g.monitor.top) < (g.monitor.bottom - tb.bottom) ? ABE_TOP : ABE_BOTTOM;
    g.dpi = QueryDpi(tray);
    g.ok = true;

    // Auto-hidden taskbar: the tray rect slides off the monitor.
    RECT inter{};
    if (!IntersectRect(&inter, &g.trayRect, &g.monitor)) g.hidden = true;

    // Full-screen app, presentation mode, locker/screensaver: stay out of the way.
    QUERY_USER_NOTIFICATION_STATE q = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&q))) {
        if (q == QUNS_NOT_PRESENT || q == QUNS_BUSY || q == QUNS_RUNNING_D3D_FULL_SCREEN ||
            q == QUNS_PRESENTATION_MODE || q == QUNS_QUIET_TIME)
            g.hidden = true;
    }
    return g;
}

bool ComputePanelPos(const TaskbarGeom& g, int pw, int ph, int* outX, int* outY) {
    if (!g.ok) return false;
    int gap = (int)lroundf(8.0f * g.dpi / 96.0f);
    switch (g.edge) {
        case ABE_LEFT:
            *outX = g.taskbar.right + gap;
            *outY = g.trayRect.bottom - ph - gap;
            break;
        case ABE_RIGHT:
            *outX = g.taskbar.left - gap - pw;
            *outY = g.trayRect.bottom - ph - gap;
            break;
        case ABE_TOP:
            *outX = g.trayRect.right - pw;
            *outY = g.taskbar.bottom + gap;
            break;
        default:  // ABE_BOTTOM
            *outX = g.trayRect.right - pw;
            *outY = g.taskbar.top - gap - ph;
            break;
    }
    if (*outX + pw > g.work.right - gap) *outX = g.work.right - gap - pw;
    if (*outX < g.work.left + gap) *outX = g.work.left + gap;
    if (*outY + ph > g.work.bottom - gap) *outY = g.work.bottom - gap - ph;
    if (*outY < g.work.top + gap) *outY = g.work.top + gap;
    return true;
}

// ---------------------------------------------------------------------------
// Tray icon + overlay + panel updates
// ---------------------------------------------------------------------------

void AddTrayIcon() {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_main;
    nid.uID = TRAY_ID;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = g_trayIcon ? g_trayIcon : LoadIconW(nullptr, IDI_APPLICATION);
    wcsncpy_s(nid.szTip, g_trayTip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_ADD, &nid);
}

int TrayIconPx() {
    int dpi = g_geom.ok ? g_geom.dpi : 96;
    return std::max(8, (int)lroundf(16.0f * dpi / 96.0f));
}

// While the taskbar readout overlay is on screen the tray slot stays blank (invisible
// placeholder, so its promoted position is kept) - never two readouts at once. The tray
// glyph only appears when the overlay cannot show (full-screen app, auto-hidden taskbar,
// lock screen, or no usable taskbar geometry).
void UpdateTray(bool force, bool overlayVisible) {
    const BatteryInfo& info = g_sampler.Info();
    std::wstring text = overlayVisible ? L"" : OverlayText(info, g_mode);
    uint32_t col = StateColor(info.state);
    int px = TrayIconPx();

    if (force || !g_trayIcon || text != g_lastTrayText || px != g_lastTrayPx ||
        (!text.empty() && col != g_lastTrayColor)) {
        HICON icon = text.empty() ? MakeBlankIcon(px) : MakeTrayIcon(text.c_str(), col, px);
        if (icon) {
            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = g_main;
            nid.uID = TRAY_ID;
            nid.uFlags = NIF_ICON;
            nid.hIcon = icon;
            Shell_NotifyIconW(NIM_MODIFY, &nid);
            if (g_trayIcon) DestroyIcon(g_trayIcon);
            g_trayIcon = icon;
        }
        g_lastTrayText = text;
        g_lastTrayColor = col;
        g_lastTrayPx = px;
    }

    std::wstring tip = TrayTooltip(info, g_mode);
    if (force || tip != g_trayTip) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = g_main;
        nid.uID = TRAY_ID;
        nid.uFlags = NIF_TIP;
        wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &nid);
        g_trayTip = tip;
    }
}

void HideOverlay() {
    if (g_overlayShown) {
        ShowWindow(g_overlay, SW_HIDE);
        g_overlayShown = false;
    }
}

void UpdateOverlay() {
    const BatteryInfo& info = g_sampler.Info();
    std::wstring text = OverlayText(info, g_mode);
    uint32_t col = StateColor(info.state);

    if (!g_geom.ok || g_geom.hidden) {
        HideOverlay();
        return;
    }

    const int dpi = g_geom.dpi;
    bool recontent = g_overlayForce || g_lastOverlayDpi != dpi || col != g_lastOverlayColor ||
                     text != g_lastOverlayText || !g_overlaySurf.dc;
    if (recontent) {
        OverlayMetrics m = ComputeOverlay(text.c_str(), dpi);
        if (!g_overlaySurf.Ensure(m.w, m.h)) return;
        g_overlaySurf.Clear();
        // Layered windows only accept the mouse where alpha > 0. The readout has no
        // background, so give the invisible backdrop alpha 1/255 (imperceptible) to keep
        // the whole rect hoverable/clickable instead of just the glyph pixels.
        {
            uint32_t* px = (uint32_t*)g_overlaySurf.bits;
            const size_t n = (size_t)g_overlaySurf.w * g_overlaySurf.h;
            for (size_t i = 0; i < n; i++) px[i] = 0x01000000u;
        }
        DrawOverlay(g_overlaySurf.bits, m.w, m.h, text.c_str(), col, dpi);
        g_lastOverlayText = text;
        g_lastOverlayColor = col;
        g_lastOverlayDpi = dpi;
        g_overlayForce = false;
    }

    const float s = dpi / 96.0f;
    const int margin = (int)lroundf(4.0f * s);
    const int w = g_overlaySurf.w, h = g_overlaySurf.h;
    int x = 0, y = 0;
    if (g_geom.vertical) {
        x = g_geom.trayRect.left + ((g_geom.trayRect.right - g_geom.trayRect.left) - w) / 2;
        y = g_geom.trayRect.top - margin - h;
        if (y < g_geom.taskbar.top + 1) {
            HideOverlay();
            return;
        }
    } else {
        y = g_geom.taskbar.top + ((g_geom.taskbar.bottom - g_geom.taskbar.top) - h) / 2;
        x = g_geom.trayRect.left - margin - w;
        if (x < g_geom.taskbar.left + 1) {
            HideOverlay();
            return;
        }
    }

    if (recontent || !g_overlayShown || x != g_overlayX || y != g_overlayY) {
        PresentLayered(g_overlay, g_overlaySurf, x, y);
        g_overlayX = x;
        g_overlayY = y;
        if (!g_overlayShown) {
            ShowWindow(g_overlay, SW_SHOWNOACTIVATE);
            g_overlayShown = true;
        }
    }

    // The taskbar shares the topmost band and Explorer raises it whenever the tray is used,
    // which would bury the readout behind an opaque taskbar. Re-assert top position (cheap,
    // no repaint, no activation).
    SetWindowPos(g_overlay, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
}

void RenderAndShowPanel() {
    int dpi = g_geom.ok ? g_geom.dpi : 96;
    g_panelLayout = ComputePanelLayout(dpi);
    if (!g_panelSurf.Ensure(g_panelLayout.w, g_panelLayout.h)) return;
    g_panelSurf.Clear();
    DrawPanel(g_panelSurf.bits, g_panelLayout, g_sampler.Info(), g_mode, g_hoverBtn);
    int px = 100, py = 100;
    if (g_geom.ok) ComputePanelPos(g_geom, g_panelLayout.w, g_panelLayout.h, &px, &py);
    PresentLayered(g_panel, g_panelSurf, px, py);
}

void ShowPanel() {
    g_hoverBtn = 0;
    RenderAndShowPanel();
    g_panelShown = true;
    ShowWindow(g_panel, SW_SHOWNORMAL);
    SetForegroundWindow(g_panel);
    SetFocus(g_panel);
}

void HidePanel() {
    if (!g_panelShown) return;
    g_panelShown = false;
    ShowWindow(g_panel, SW_HIDE);
}

void TogglePanel() {
    if (g_panelShown)
        HidePanel();
    else
        ShowPanel();
}

void TogglePanelTimed() {
    DWORD now = GetTickCount();
    if (now - g_lastToggleTick < 250) return;
    g_lastToggleTick = now;
    // Clicking the (no-activate) overlay deactivates the open panel on mouse-down, which
    // auto-hides it a moment before this mouse-up arrives. That click means "close".
    if (!g_panelShown && g_panelAutoHideTick && now - g_panelAutoHideTick < 400) {
        g_panelAutoHideTick = 0;
        return;
    }
    TogglePanel();
}

void SetMode(DisplayMode m) {
    if (m == g_mode) return;
    g_mode = m;
    SaveMode(m);
    g_overlayForce = true;
}

void RefreshOutputs(bool force) {
    g_tipText = TooltipText(g_sampler.Info(), g_mode);
    g_geom = GetTaskbarGeometry();
    UpdateOverlay();
    UpdateTray(force, g_overlayShown);
    if (g_panelShown) RenderAndShowPanel();
}

// ---- sampling schedule: coalescable 1 s timer, paused while the display is off or the
// system is suspended, refreshed immediately on power-source / battery-device events ----

void ArmTimer() {
    // 100 ms tolerance lets Windows batch the wake-up with other work (battery friendly).
    if (!SetCoalescableTimer(g_main, TIMER_TICK, 1000, nullptr, 100))
        SetTimer(g_main, TIMER_TICK, 1000, nullptr);
}

void ShowBalloon(const wchar_t* title, const wchar_t* text) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_main;
    nid.uID = TRAY_ID;
    nid.uFlags = NIF_INFO;
    wcsncpy_s(nid.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(nid.szInfo, text, _TRUNCATE);
    nid.dwInfoFlags = NIIF_WARNING;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

// Feed the plugged-in-but-draining policy with a fresh sample and notify if it fires.
void FeedAlert() {
    const BatteryInfo& info = g_sampler.Info();
    if (!info.valid) return;
    if (g_drainAlert.Feed(info.pluggedInDraining, info.percent)) {
        ShowBalloon(L"Charger connected, battery draining",
                    Fmt(L"The battery is discharging at %s while AC is connected (%d%%). "
                        L"Check the adapter and cable.",
                        FormatRate(info.smooth_mW).c_str(), info.percent)
                        .c_str());
    }
}

void AfterPoll() {
    FeedAlert();
    RefreshOutputs(false);
}

void PollNow() {
    if (g_paused) return;
    if (g_sampler.Poll()) AfterPoll();
}

void OnTick() {
    if (g_paused) return;
    if (g_sampler.Poll()) AfterPoll();
}

void PauseSampling() {
    if (g_paused) return;
    g_paused = true;
    KillTimer(g_main, TIMER_TICK);
}

void ResumeSampling() {
    if (g_paused) {
        g_paused = false;
    } else {
        KillTimer(g_main, TIMER_TICK);
    }
    ArmTimer();
    g_sampler.Poll();
    AfterPoll();
}

// ---- optional run-at-startup entry (HKCU\...\Run, per-user, no elevation) ----

bool StartWithWindowsEnabled() {
    DWORD type = 0, size = 0;
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, &type, nullptr,
                        &size) == ERROR_SUCCESS;
}

void SetStartWithWindows(bool on) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t exe[MAX_PATH] = L"";
        if (GetModuleFileNameW(nullptr, exe, MAX_PATH) > 0) {
            std::wstring quoted = L"\"" + std::wstring(exe) + L"\"";
            RegSetValueExW(key, kRunValue, 0, REG_SZ, (const BYTE*)quoted.c_str(),
                           (DWORD)((quoted.size() + 1) * sizeof(wchar_t)));
        }
    } else {
        RegDeleteValueW(key, kRunValue);
    }
    RegCloseKey(key);
}

// ---------------------------------------------------------------------------
// Context menu (tray icon + right-click on overlay)
// ---------------------------------------------------------------------------

void ShowContextMenu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, IDM_PANEL, L"Battery info && settings...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (g_mode == DisplayMode::Wattage ? MF_CHECKED : 0),
                IDM_MODE_WATTAGE, L"Wattage (red / green)");
    AppendMenuW(menu, MF_STRING | (g_mode == DisplayMode::TimeLeft ? MF_CHECKED : 0),
                IDM_MODE_TIME, L"Time remaining");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (StartWithWindowsEnabled() ? MF_CHECKED : 0), IDM_STARTUP,
                L"Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(g_main);
    int cmd = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y,
                               g_main, nullptr);
    PostMessageW(g_main, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd) {
        case IDM_PANEL: ShowPanel(); break;
        case IDM_MODE_WATTAGE: SetMode(DisplayMode::Wattage); RefreshOutputs(false); break;
        case IDM_MODE_TIME: SetMode(DisplayMode::TimeLeft); RefreshOutputs(false); break;
        case IDM_STARTUP: SetStartWithWindows(!StartWithWindowsEnabled()); break;
        case IDM_EXIT: DestroyWindow(g_main); break;
        default: break;
    }
}

// ---------------------------------------------------------------------------
// Window procedures
// ---------------------------------------------------------------------------

void RelayToTooltip(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (!g_tooltip) return;
    MSG m{};
    m.hwnd = hwnd;
    m.message = msg;
    m.wParam = wp;
    m.lParam = lp;
    m.time = GetMessageTime();
    POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (msg != WM_MOUSEWHEEL) ClientToScreen(hwnd, &p);
    m.pt = p;
    SendMessageW(g_tooltip, TTM_RELAYEVENT, 0, (LPARAM)&m);
}

LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_MOUSEMOVE: {
            // Layered non-child windows are not subclassed by TTF_SUBCLASS, so the
            // mouse events are relayed to the tooltip by hand.
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            RelayToTooltip(hwnd, msg, wp, lp);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_tooltip) SendMessageW(g_tooltip, TTM_POP, 0, 0);
            return 0;
        case WM_LBUTTONDOWN:
            if (g_tooltip) SendMessageW(g_tooltip, TTM_POP, 0, 0);
            SetCapture(hwnd);
            return 0;
        case WM_LBUTTONUP:
            if (GetCapture() == hwnd) ReleaseCapture();
            TogglePanelTimed();
            return 0;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            ShowContextMenu();
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK PanelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && g_panelShown) {
                HidePanel();
                g_panelAutoHideTick = GetTickCount();
            }
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) HidePanel();
            return 0;
        case WM_LBUTTONUP: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (PtInRect(&g_panelLayout.btnWattage, pt))
                SetMode(DisplayMode::Wattage);
            else if (PtInRect(&g_panelLayout.btnTime, pt))
                SetMode(DisplayMode::TimeLeft);
            return 0;
        }
        case WM_MOUSEMOVE: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int hover = PtInRect(&g_panelLayout.btnWattage, pt)
                            ? 1
                            : (PtInRect(&g_panelLayout.btnTime, pt) ? 2 : 0);
            if (hover != g_hoverBtn) {
                g_hoverBtn = hover;
                RenderAndShowPanel();
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_hoverBtn) {
                g_hoverBtn = 0;
                RenderAndShowPanel();
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void Cleanup() {
    if (g_cleaned) return;
    g_cleaned = true;
    if (g_devNotify) {
        UnregisterDeviceNotification(g_devNotify);
        g_devNotify = nullptr;
    }
    if (g_acNotify) {
        UnregisterPowerSettingNotification(g_acNotify);
        g_acNotify = nullptr;
    }
    if (g_displayNotify) {
        UnregisterPowerSettingNotification(g_displayNotify);
        g_displayNotify = nullptr;
    }
    if (g_main) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = g_main;
        nid.uID = TRAY_ID;
        Shell_NotifyIconW(NIM_DELETE, &nid);
    }
    if (g_trayIcon) {
        DestroyIcon(g_trayIcon);
        g_trayIcon = nullptr;
    }
    g_overlaySurf.Destroy();
    g_panelSurf.Destroy();
    g_sampler.Shutdown();
    if (g_gdiToken) {
        Gdiplus::GdiplusShutdown(g_gdiToken);
        g_gdiToken = 0;
    }
    if (g_mutex) {
        ReleaseMutex(g_mutex);
        CloseHandle(g_mutex);
        g_mutex = nullptr;
    }
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_msgTaskbarCreated && msg == g_msgTaskbarCreated) {
        // Explorer restarted: re-add the tray icon and re-layout.
        AddTrayIcon();
        g_overlayForce = true;
        OnTick();
        return 0;
    }
    switch (msg) {
        case WM_TIMER:
            if (wp == TIMER_TICK) OnTick();
            return 0;
        case WM_TRAY: {
            UINT ev = (UINT)lp;
            if (ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK)
                TogglePanelTimed();
            else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU)
                ShowContextMenu();
            else if (ev == NIN_BALLOONUSERCLICK)
                ShowPanel();
            return 0;
        }
        case WM_POWERBROADCAST:
            switch (wp) {
                case PBT_APMPOWERSTATUSCHANGE:  // AC plug/unplug
                    PollNow();
                    return TRUE;
                case PBT_APMSUSPEND:
                    PauseSampling();
                    return TRUE;
                case PBT_APMRESUMEAUTOMATIC:
                case PBT_APMRESUMESUSPEND:
                    ResumeSampling();
                    return TRUE;
                case PBT_POWERSETTINGCHANGE: {
                    auto* ps = (const POWERBROADCAST_SETTING*)lp;
                    if (ps) {
                        if (IsEqualGUID(ps->PowerSetting, GUID_CONSOLE_DISPLAY_STATE)) {
                            // 0 = display off, 1 = on, 2 = dimmed
                            DWORD state = 1;
                            if (ps->DataLength >= sizeof(DWORD)) memcpy(&state, ps->Data, sizeof(DWORD));
                            if (state == 0)
                                PauseSampling();
                            else
                                ResumeSampling();
                        } else if (IsEqualGUID(ps->PowerSetting, GUID_ACDC_POWER_SOURCE)) {
                            PollNow();
                        }
                    }
                    return TRUE;
                }
                default:
                    break;
            }
            return TRUE;
        case WM_DEVICECHANGE:
            if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) {
                g_sampler.Reconnect();
                g_drainAlert.Reset();
                PollNow();
            }
            return TRUE;
        case WM_NOTIFY: {
            NMHDR* nh = (NMHDR*)lp;
            if (nh && nh->hwndFrom == g_tooltip && nh->code == TTN_NEEDTEXTW) {
                auto* di = (NMTTDISPINFOW*)lp;
                di->lpszText = const_cast<wchar_t*>(g_tipText.c_str());
                return TRUE;
            }
            break;
        }
        case WM_DISPLAYCHANGE:
        case WM_SETTINGCHANGE:
            g_overlayForce = true;
            OnTick();
            return 0;
        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            Cleanup();
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool RegisterWindowClasses() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = MainProc;
    wc.lpszClassName = L"WattageWatchMain";
    if (!RegisterClassExW(&wc)) return false;

    WNDCLASSEXW oc{sizeof(oc)};
    oc.hInstance = g_inst;
    oc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    oc.lpfnWndProc = OverlayProc;
    oc.lpszClassName = L"WattageWatchOverlay";
    if (!RegisterClassExW(&oc)) return false;

    WNDCLASSEXW pc{sizeof(pc)};
    pc.hInstance = g_inst;
    pc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pc.lpfnWndProc = PanelProc;
    pc.lpszClassName = L"WattageWatchPanel";
    return RegisterClassExW(&pc) != 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    g_inst = inst;

    // Per-monitor DPI awareness v2 (so taskbar rects and our sizes are in physical pixels).
    EnableDpiAwareness();

    g_mutex = CreateMutexW(nullptr, FALSE, L"Local\\WattageWatch.SingleInstance");
    if (g_mutex && GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);

    Gdiplus::GdiplusStartupInput gsi;
    if (Gdiplus::GdiplusStartup(&g_gdiToken, &gsi, nullptr) != Gdiplus::Ok) return 0;

    InitSettingsPath();
    g_mode = LoadMode();

    if (!RegisterWindowClasses()) {
        Cleanup();
        return 0;
    }

    g_main = CreateWindowExW(WS_EX_TOOLWINDOW, L"WattageWatchMain", L"WattageWatch",
                             WS_OVERLAPPEDWINDOW, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!g_main) {
        Cleanup();
        return 0;
    }

    g_overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                L"WattageWatchOverlay", L"", WS_POPUP, 0, 0, 10, 10, g_main, nullptr,
                                inst, nullptr);
    g_panel = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                              L"WattageWatchPanel", L"", WS_POPUP, 0, 0, 10, 10, g_main, nullptr,
                              inst, nullptr);
    if (!g_overlay || !g_panel) {
        DestroyWindow(g_main);
        Cleanup();
        return 0;
    }

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    // Hover tooltip for the readout (TTN_NEEDTEXTW pulls the current text;
    // mouse events are relayed manually from OverlayProc).
    g_tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX | TTS_NOANIMATE | TTS_NOFADE,
                                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, g_main,
                                nullptr, inst, nullptr);
    if (g_tooltip) {
        SetWindowPos(g_tooltip, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        TOOLINFOW ti{};
        ti.cbSize = TTTOOLINFOW_V1_SIZE;  // accepted by both comctl32 v5 and v6
        ti.uFlags = TTF_IDISHWND;
        ti.hwnd = g_main;
        ti.uId = (UINT_PTR)g_overlay;
        ti.lpszText = LPSTR_TEXTCALLBACKW;
        SendMessageW(g_tooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
        SendMessageW(g_tooltip, TTM_SETMAXTIPWIDTH, 0, (LPARAM)640);
        SendMessageW(g_tooltip, TTM_SETDELAYTIME, TTDT_INITIAL, MAKELPARAM(500, 0));
    }

    // Event-driven refresh: AC source changes, display on/off (pause), battery hot-plug.
    g_acNotify = RegisterPowerSettingNotification(g_main, &GUID_ACDC_POWER_SOURCE,
                                                  DEVICE_NOTIFY_WINDOW_HANDLE);
    g_displayNotify = RegisterPowerSettingNotification(g_main, &GUID_CONSOLE_DISPLAY_STATE,
                                                       DEVICE_NOTIFY_WINDOW_HANDLE);
    {
        DEV_BROADCAST_DEVICEINTERFACE_W filter{};
        filter.dbcc_size = sizeof(filter);
        filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        filter.dbcc_classguid = GUID_DEVICE_BATTERY;
        g_devNotify = RegisterDeviceNotificationW(g_main, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    }

    g_sampler.Init();
    g_sampler.Poll();
    FeedAlert();
    g_tipText = TooltipText(g_sampler.Info(), g_mode);
    g_trayTip = TrayTooltip(g_sampler.Info(), g_mode);
    g_geom = GetTaskbarGeometry();
    {
        int px = TrayIconPx();
        std::wstring txt = OverlayText(g_sampler.Info(), g_mode);
        g_trayIcon = MakeTrayIcon(txt.c_str(), StateColor(g_sampler.Info().state), px);
        g_lastTrayText = txt;
        g_lastTrayColor = StateColor(g_sampler.Info().state);
        g_lastTrayPx = px;
    }
    AddTrayIcon();
    RefreshOutputs(true);

    ArmTimer();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Cleanup();
    return 0;
}
