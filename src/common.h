// Wattage Watch - shared includes, types, small helpers.
#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <dbt.h>
#include <winioctl.h>
#include <batclass.h>
#include <setupapi.h>
#include <devguid.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

// GDI+ headers expect min/max as unqualified names.
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>

enum class DisplayMode { Wattage = 0, TimeLeft = 1 };

enum class PowerState { Unknown = 0, Discharging, Charging, AcIdle };

struct BatteryInfo {
    bool valid = false;
    PowerState state = PowerState::Unknown;
    bool powerOnline = false;        // BATTERY_POWER_ON_LINE
    bool charging = false;           // state == Charging
    bool discharging = false;        // state == Discharging
    bool pluggedInDraining = false;  // AC present but the battery is discharging
    uint32_t chargeRate_mW = 0;      // raw last sample (>= 0, charging only)
    uint32_t dischargeRate_mW = 0;   // raw last sample (>= 0, discharging only)
    uint32_t remaining_mWh = 0;
    uint32_t fullCharged_mWh = 0;    // capacity, refreshed once a minute
    uint32_t design_mWh = 0;
    uint32_t cycleCount = 0;
    bool hasDesign = false;
    bool hasCycles = false;
    wchar_t name[64] = L"";
    wchar_t chemistry[16] = L"";
    int percent = 0;
    uint32_t smooth_mW = 0;          // median of the gauge's rate samples in this state
    uint32_t estimate_mW = 0;        // rate used for the time estimate
    bool estimateFromCapacity = false;  // true when estimate_mW comes from the capacity delta
    int minutes = -1;                // projected time to empty / full; -1 = unknown
};

// Tiny printf-style wide-string formatter.
std::wstring Fmt(const wchar_t* fmt, ...);
