// Battery sampling (battery driver IOCTLs) and pure, unit-tested model helpers.
#pragma once

#include "common.h"

// ---------------------------------------------------------------------------
// Pure helpers (covered by tests/tests.cpp)
// ---------------------------------------------------------------------------

// Median of n values (upper median for even n); 0 when n <= 0.
uint32_t MedianOf(const uint32_t* values, int n);

// 5-sample median smoother for the quantised gauge rate.
struct RateSmoother {
    uint32_t Push(uint32_t mW);  // returns the new median
    void Reset();
    uint32_t Median() const;

    uint32_t ring_[5]{};
    int n_ = 0, pos_ = 0;
};

// Power state from the driver flags + signed rate (positive = charging, negative =
// discharging). Handles the common quirk that a full pack on AC reports
// POWER_ON_LINE | DISCHARGING with Rate == 0: that is idle on AC, not discharging.
PowerState DerivePowerState(bool online, bool chargingFlag, bool dischargingFlag, int32_t rate_mW);

struct CapacitySample {
    uint64_t tickMs;
    uint32_t remaining_mWh;
};

// Time estimate from the remaining-capacity delta. Needs a continuous window of at
// least kMinEstimateSpanMs (4 min) and the capacity moving in the expected direction
// (falling while discharging, rising while charging). Returns 0 otherwise.
static constexpr uint64_t kMinEstimateSpanMs = 4 * 60 * 1000;
static constexpr uint64_t kEstimateWindowMs = 10 * 60 * 1000;
uint32_t CapacityDeltaRate(const CapacitySample* samples, size_t n, bool charging);

// "Plugged in but draining" policy (online + discharging at a negative rate): must
// persist for 3 samples to confirm, fires
// once on confirmation and again when the charge crosses 20 % and 10 %.
struct DrainAlert {
    bool Feed(bool pluggedInDraining, int percent);  // true => show a notification now
    void Reset();

    int streak_ = 0;
    bool active_ = false;
    int lastNotifiedPercent_ = 100;
};

// ---------------------------------------------------------------------------
// Sampler: talks to the battery driver directly (no WMI, no COM)
// ---------------------------------------------------------------------------

class Sampler {
public:
    bool Init();        // discover battery devices, read static info
    void Shutdown();
    bool Poll();        // one status IOCTL per battery + smoothing + estimate
    void Reconnect();   // device/power change: re-enumerate handles and tags
    const BatteryInfo& Info() const { return info_; }

private:
    struct Device {
        HANDLE handle = INVALID_HANDLE_VALUE;
        ULONG tag = 0;
        uint32_t full_mWh = 0;
    };

    bool Discover();
    void CloseDevices();
    void RefreshInfo();  // BatteryInformation: full capacity (+ design/cycles for pack 0)
    bool QueryStatus(Device& d, BATTERY_STATUS* out);

    std::vector<Device> devs_;
    HANDLE ioEvent_ = nullptr;
    OVERLAPPED ov_{};
    BATTERY_WAIT_STATUS wait_{};
    BATTERY_STATUS status_{};
    bool ioBroken_ = false;

    BatteryInfo info_;
    RateSmoother smoothDis_, smoothChg_;
    std::vector<CapacitySample> hist_;
    int pollCount_ = 0;
};

// ---------------------------------------------------------------------------
// Presentation helpers
// ---------------------------------------------------------------------------

uint32_t StateColor(PowerState st);
const wchar_t* StateLabel(PowerState st);
int HealthPercent(const BatteryInfo& i);

std::wstring FormatWh(uint32_t mWh);
std::wstring FormatRate(uint32_t mW);
std::wstring FormatMinutesLong(int minutes);
std::wstring FormatMinutesShort(int minutes);

std::wstring OverlayText(const BatteryInfo& i, DisplayMode mode);  // "9W" / "36W" / "AC" / "7h12"
std::wstring TooltipText(const BatteryInfo& i, DisplayMode mode);  // multi-line hover text
std::wstring TrayTooltip(const BatteryInfo& i, DisplayMode mode);  // single line, < 128 chars
