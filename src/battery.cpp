#include "battery.h"

std::wstring Fmt(const wchar_t* fmt, ...) {
    wchar_t buf[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, 512, _TRUNCATE, fmt, ap);
    va_end(ap);
    return std::wstring(buf);
}

// ---------------------------------------------------------------------------
// Pure helpers
// ---------------------------------------------------------------------------

uint32_t MedianOf(const uint32_t* values, int n) {
    if (!values || n <= 0) return 0;
    if (n > 5) n = 5;
    uint32_t t[5];
    for (int i = 0; i < n; i++) t[i] = values[i];
    std::sort(t, t + n);
    return t[n / 2];
}

void RateSmoother::Reset() {
    n_ = 0;
    pos_ = 0;
    for (uint32_t& v : ring_) v = 0;
}

uint32_t RateSmoother::Median() const {
    return MedianOf(ring_, n_);
}

uint32_t RateSmoother::Push(uint32_t mW) {
    ring_[pos_] = mW;
    pos_ = (pos_ + 1) % 5;
    if (n_ < 5) n_++;
    return Median();
}

PowerState DerivePowerState(bool online, bool chargingFlag, bool dischargingFlag, int32_t rate_mW) {
    if (!online) return PowerState::Discharging;  // on battery
    // Flags say charging and nothing contradicts it.
    if (chargingFlag && !dischargingFlag) return PowerState::Charging;
    // Otherwise the signed rate is the most reliable signal (some ECs only report it).
    if (rate_mW > 0) return PowerState::Charging;
    if (rate_mW < 0) return PowerState::Discharging;  // AC connected but the pack drains
    // No current flow while on AC: full, charge-limited or idle. Drivers often set
    // BATTERY_DISCHARGING for a full pack on AC with Rate == 0 - that is still AC idle.
    return PowerState::AcIdle;
}

uint32_t CapacityDeltaRate(const CapacitySample* samples, size_t n, bool charging) {
    if (!samples || n < 2) return 0;
    const CapacitySample& a = samples[0];
    const CapacitySample& b = samples[n - 1];
    if (b.tickMs <= a.tickMs) return 0;
    uint64_t span = b.tickMs - a.tickMs;
    if (span < kMinEstimateSpanMs) return 0;
    if (span > kEstimateWindowMs * 2) return 0;  // stale window, not a continuous run

    int64_t delta_mWh = (int64_t)b.remaining_mWh - (int64_t)a.remaining_mWh;
    if (charging) {
        if (delta_mWh <= 0) return 0;
    } else {
        if (delta_mWh >= 0) return 0;
        delta_mWh = -delta_mWh;
    }
    uint64_t mW = (uint64_t)delta_mWh * 3600000ULL / span;
    if (mW > 0xFFFFFFFFULL) return 0;
    return (uint32_t)mW;
}

void DrainAlert::Reset() {
    streak_ = 0;
    active_ = false;
    lastNotifiedPercent_ = 100;
}

bool DrainAlert::Feed(bool pluggedInDraining, int percent) {
    if (!pluggedInDraining) {
        Reset();
        return false;
    }
    if (streak_ < 3) streak_++;
    if (streak_ < 3) return false;  // wait for confirmation
    if (!active_) {
        active_ = true;
        lastNotifiedPercent_ = percent;
        return true;
    }
    if ((percent <= 20 && lastNotifiedPercent_ > 20) ||
        (percent <= 10 && lastNotifiedPercent_ > 10)) {
        lastNotifiedPercent_ = percent;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Sampler (battery driver IOCTLs, no WMI)
// ---------------------------------------------------------------------------

static void StoreChemistry(const UCHAR c[4], wchar_t* out, size_t outCount) {
    char s[5] = {(char)c[0], (char)c[1], (char)c[2], (char)c[3], 0};
    if (!strcmp(s, "LIon")) wcsncpy_s(out, outCount, L"Li-ion", _TRUNCATE);
    else if (!strcmp(s, "NiMH")) wcsncpy_s(out, outCount, L"NiMH", _TRUNCATE);
    else if (!strcmp(s, "NiCd")) wcsncpy_s(out, outCount, L"NiCd", _TRUNCATE);
    else if (!strcmp(s, "LIPb")) wcsncpy_s(out, outCount, L"LiPo", _TRUNCATE);
    else if (!strcmp(s, "PbAc")) wcsncpy_s(out, outCount, L"Lead-acid", _TRUNCATE);
    else if (c[0] >= 32 && c[0] < 127) wcsncpy_s(out, outCount, L"Unknown", _TRUNCATE);
    else out[0] = 0;
}

static void StoreStatic(BatteryInfo& info, const BATTERY_INFORMATION& bi) {
    info.design_mWh = bi.DesignedCapacity;
    info.hasDesign = bi.DesignedCapacity > 0;
    info.cycleCount = bi.CycleCount;
    info.hasCycles = true;
    StoreChemistry(bi.Chemistry, info.chemistry, 16);
}

void Sampler::CloseDevices() {
    for (auto& d : devs_) {
        if (d.handle != INVALID_HANDLE_VALUE) CloseHandle(d.handle);
        d.handle = INVALID_HANDLE_VALUE;
    }
    devs_.clear();
}

bool Sampler::Discover() {
    CloseDevices();
    HDEVINFO hdev = SetupDiGetClassDevsW(&GUID_DEVCLASS_BATTERY, nullptr, nullptr,
                                         DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (hdev == INVALID_HANDLE_VALUE) return false;

    for (DWORD index = 0;; index++) {
        SP_DEVICE_INTERFACE_DATA did{sizeof(did)};
        if (!SetupDiEnumDeviceInterfaces(hdev, nullptr, &GUID_DEVCLASS_BATTERY, index, &did)) break;

        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(hdev, &did, nullptr, 0, &need, nullptr);
        if (need == 0) continue;
        auto* pd = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)new BYTE[need];
        pd->cbSize = sizeof(*pd);
        bool okDetail = SetupDiGetDeviceInterfaceDetailW(hdev, &did, pd, need, &need, nullptr) != FALSE;
        wchar_t path[MAX_PATH] = L"";
        if (okDetail) wcsncpy_s(path, pd->DevicePath, _TRUNCATE);
        delete[] (BYTE*)pd;
        if (!okDetail) continue;

        HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;

        DWORD wait = 0, tag = 0, bytes = 0;
        if (!DeviceIoControl(h, IOCTL_BATTERY_QUERY_TAG, &wait, sizeof(wait), &tag, sizeof(tag),
                             &bytes, nullptr)) {
            CloseHandle(h);
            continue;
        }

        BATTERY_QUERY_INFORMATION bqi{};
        bqi.BatteryTag = tag;
        bqi.InformationLevel = BatteryInformation;
        BATTERY_INFORMATION bi{};
        bool haveInfo = DeviceIoControl(h, IOCTL_BATTERY_QUERY_INFORMATION, &bqi, sizeof(bqi), &bi,
                                        sizeof(bi), &bytes, nullptr) != FALSE;
        if (haveInfo && (bi.Capabilities & BATTERY_IS_SHORT_TERM)) {
            // UPS / short-term backup packs are not the laptop battery.
            CloseHandle(h);
            continue;
        }

        Device d;
        d.handle = h;
        d.tag = tag;
        if (haveInfo) {
            d.full_mWh = bi.FullChargedCapacity;
            if (devs_.empty()) StoreStatic(info_, bi);
        }
        if (devs_.empty()) {
            bqi.InformationLevel = BatteryDeviceName;
            wchar_t nm[64]{};
            if (DeviceIoControl(h, IOCTL_BATTERY_QUERY_INFORMATION, &bqi, sizeof(bqi), nm,
                                sizeof(nm) - 2, &bytes, nullptr))
                wcsncpy_s(info_.name, nm, _TRUNCATE);
        }
        devs_.push_back(d);
    }
    SetupDiDestroyDeviceInfoList(hdev);

    uint32_t totalFull = 0;
    for (const auto& d : devs_) totalFull += d.full_mWh;
    if (totalFull) info_.fullCharged_mWh = totalFull;
    return !devs_.empty();
}

void Sampler::RefreshInfo() {
    uint32_t totalFull = 0;
    bool first = true;
    for (auto& d : devs_) {
        if (d.handle == INVALID_HANDLE_VALUE) continue;
        BATTERY_QUERY_INFORMATION bqi{};
        bqi.BatteryTag = d.tag;
        bqi.InformationLevel = BatteryInformation;
        BATTERY_INFORMATION bi{};
        DWORD bytes = 0;
        if (DeviceIoControl(d.handle, IOCTL_BATTERY_QUERY_INFORMATION, &bqi, sizeof(bqi), &bi,
                            sizeof(bi), &bytes, nullptr)) {
            if (bi.FullChargedCapacity > 0) d.full_mWh = bi.FullChargedCapacity;
            if (first) StoreStatic(info_, bi);
        }
        totalFull += d.full_mWh;
        first = false;
    }
    if (totalFull) info_.fullCharged_mWh = totalFull;
}

bool Sampler::Init() {
    if (!ioEvent_) ioEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ioEvent_) return false;
    ioBroken_ = false;
    if (devs_.empty()) Discover();
    return !devs_.empty();
}

void Sampler::Shutdown() {
    CloseDevices();
    if (ioEvent_) {
        CloseHandle(ioEvent_);
        ioEvent_ = nullptr;
    }
}

void Sampler::Reconnect() {
    CloseDevices();
    ioBroken_ = false;
    Discover();
}

// Overlapped status query with a short deadline: a wedged driver must never freeze the UI.
// The input/output buffers are members so they stay valid even if a driver ignores cancellation.
bool Sampler::QueryStatus(Device& d, BATTERY_STATUS* out) {
    if (d.handle == INVALID_HANDLE_VALUE || ioBroken_ || !ioEvent_) return false;

    wait_.BatteryTag = d.tag;
    wait_.Timeout = 0;
    wait_.PowerState = 0;
    wait_.LowCapacity = 0;
    wait_.HighCapacity = 0;
    ResetEvent(ioEvent_);
    ov_ = OVERLAPPED{};
    ov_.hEvent = ioEvent_;
    status_ = BATTERY_STATUS{};
    DWORD bytes = 0;

    BOOL ok = DeviceIoControl(d.handle, IOCTL_BATTERY_QUERY_STATUS, &wait_, sizeof(wait_), &status_,
                              sizeof(status_), &bytes, &ov_);
    if (!ok) {
        DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) return false;
        if (WaitForSingleObject(ioEvent_, 500) != WAIT_OBJECT_0) {
            CancelIoEx(d.handle, &ov_);
            if (WaitForSingleObject(ioEvent_, 300) != WAIT_OBJECT_0) {
                // Driver ignored cancellation; stop touching the shared buffers until Reconnect().
                ioBroken_ = true;
            }
            return false;
        }
        if (!GetOverlappedResult(d.handle, &ov_, &bytes, FALSE)) return false;
    }
    if (bytes < sizeof(BATTERY_STATUS)) return false;
    *out = status_;
    return true;
}

bool Sampler::Poll() {
    if (!ioEvent_ && !Init()) return false;
    if (devs_.empty() && !Discover()) return false;

    // Full-charge capacity and static info move slowly: refresh once a minute.
    if (pollCount_ > 0 && (pollCount_ % 60) == 0) RefreshInfo();
    pollCount_++;

    ULONG powerFlags = 0;
    uint64_t capacity = 0;
    int64_t rate = 0;
    bool any = false;
    for (auto& d : devs_) {
        BATTERY_STATUS st{};
        if (!QueryStatus(d, &st)) continue;
        any = true;
        powerFlags |= st.PowerState & (BATTERY_POWER_ON_LINE | BATTERY_CHARGING | BATTERY_DISCHARGING);
        capacity += st.Capacity;
        rate += (int64_t)st.Rate;  // signed mW: positive charging, negative discharging
    }
    if (!any) return false;

    const bool online = (powerFlags & BATTERY_POWER_ON_LINE) != 0;
    const bool chargingFlag = (powerFlags & BATTERY_CHARGING) != 0;
    const bool dischargingFlag = (powerFlags & BATTERY_DISCHARGING) != 0;
    const int32_t rate32 = (int32_t)std::max<int64_t>(-2147483647LL, std::min<int64_t>(2147483647LL, rate));
    const PowerState st = DerivePowerState(online, chargingFlag, dischargingFlag, rate32);

    const uint32_t absRate = (uint32_t)(rate < 0 ? -rate : rate);

    if (st != info_.state) {
        // New state: start fresh so stale samples from the old state do not leak in.
        smoothDis_.Reset();
        smoothChg_.Reset();
        hist_.clear();
    }
    info_.state = st;
    info_.powerOnline = online;
    info_.charging = st == PowerState::Charging;
    info_.discharging = st == PowerState::Discharging;
    info_.pluggedInDraining = online && st == PowerState::Discharging;
    info_.remaining_mWh = (uint32_t)std::min<uint64_t>(capacity, 0xFFFFFFFFULL);
    info_.chargeRate_mW = st == PowerState::Charging ? absRate : 0;
    info_.dischargeRate_mW = st == PowerState::Discharging ? absRate : 0;

    // Gauge rate is quantised and steps: 5-sample median kills single-sample glitches.
    if (st == PowerState::Charging) info_.smooth_mW = smoothChg_.Push(absRate);
    else if (st == PowerState::Discharging) info_.smooth_mW = smoothDis_.Push(absRate);
    else info_.smooth_mW = 0;

    // Capacity history for the delta-based time estimate (continuous 10-minute window).
    uint64_t now = GetTickCount64();
    if (st == PowerState::Charging || st == PowerState::Discharging) {
        hist_.push_back({now, info_.remaining_mWh});
        while (hist_.size() >= 2 && now - hist_[1].tickMs > kEstimateWindowMs)
            hist_.erase(hist_.begin());
    }

    uint32_t deltaRate = 0;
    if (st == PowerState::Charging || st == PowerState::Discharging) {
        // The oldest sample may sit just before the window edge; the span limit tolerates that.
        deltaRate = CapacityDeltaRate(hist_.data(), hist_.size(), st == PowerState::Charging);
    }
    info_.estimateFromCapacity = deltaRate > 0;
    info_.estimate_mW = deltaRate > 0 ? deltaRate : info_.smooth_mW;

    if (info_.fullCharged_mWh > 0) {
        uint64_t p = ((uint64_t)info_.remaining_mWh * 100 + info_.fullCharged_mWh / 2) /
                     info_.fullCharged_mWh;
        info_.percent = (int)std::min<uint64_t>(100, p);
    } else {
        info_.percent = 0;
    }

    if (st == PowerState::Discharging) {
        if (info_.estimate_mW > 0) {
            uint64_t m = (uint64_t)info_.remaining_mWh * 60 / info_.estimate_mW;
            info_.minutes = (int)std::min<uint64_t>(m, 99 * 60);
        } else {
            info_.minutes = -1;
        }
    } else if (st == PowerState::Charging) {
        if (info_.fullCharged_mWh > info_.remaining_mWh && info_.estimate_mW > 0)
            info_.minutes =
                (int)((uint64_t)(info_.fullCharged_mWh - info_.remaining_mWh) * 60 / info_.estimate_mW);
        else
            info_.minutes = info_.fullCharged_mWh <= info_.remaining_mWh ? 0 : -1;
    } else {
        info_.minutes = -1;
    }

    info_.valid = true;
    return true;
}

// ---------------------------------------------------------------------------
// Formatting / presentation helpers
// ---------------------------------------------------------------------------

uint32_t StateColor(PowerState st) {
    switch (st) {
        case PowerState::Charging: return 0xFF3DDC6A;     // green
        case PowerState::Discharging: return 0xFFFF5A4F;  // red
        case PowerState::AcIdle: return 0xFFAEB6C2;       // grey
        default: return 0xFF7F8894;
    }
}

const wchar_t* StateLabel(PowerState st) {
    switch (st) {
        case PowerState::Charging: return L"Charging";
        case PowerState::Discharging: return L"Discharging";
        case PowerState::AcIdle: return L"On AC, idle";
        default: return L"Unknown";
    }
}

int HealthPercent(const BatteryInfo& i) {
    if (!i.hasDesign || i.design_mWh == 0 || i.fullCharged_mWh == 0) return -1;
    return (int)(((uint64_t)i.fullCharged_mWh * 100 + i.design_mWh / 2) / i.design_mWh);
}

std::wstring FormatWh(uint32_t mWh) {
    return Fmt(L"%.1f Wh", mWh / 1000.0);
}

std::wstring FormatRate(uint32_t mW) {
    return Fmt(L"%.1f W", mW / 1000.0);
}

std::wstring FormatMinutesLong(int minutes) {
    if (minutes < 0) return L"-";
    if (minutes < 1) return L"< 1 min";
    if (minutes < 60) return Fmt(L"%d min", minutes);
    return Fmt(L"%d h %02d min", minutes / 60, minutes % 60);
}

std::wstring FormatMinutesShort(int minutes) {
    if (minutes < 0) return L"--";
    if (minutes >= 600) return Fmt(L"%d h", minutes / 60);
    if (minutes >= 60) return Fmt(L"%dh%02d", minutes / 60, minutes % 60);
    return Fmt(L"%dm", minutes);
}

std::wstring OverlayText(const BatteryInfo& i, DisplayMode mode) {
    if (!i.valid) return L"--";
    if (i.state == PowerState::AcIdle) return L"AC";
    if (mode == DisplayMode::TimeLeft) {
        if (i.minutes < 0) return L"--";
        return FormatMinutesShort(i.minutes);
    }
    return Fmt(L"%uW", (i.smooth_mW + 500) / 1000);
}

std::wstring TrayTooltip(const BatteryInfo& i, DisplayMode mode) {
    if (!i.valid) return L"Wattage Watch - no battery data";
    std::wstring s = OverlayText(i, mode) + Fmt(L" - %d%% - ", i.percent);
    switch (i.state) {
        case PowerState::Discharging:
            if (i.pluggedInDraining) s += L"AC connected but draining ";
            else s += L"discharging ";
            s += FormatRate(i.smooth_mW);
            if (i.minutes >= 0) s += L", ~" + FormatMinutesLong(i.minutes) + L" left";
            break;
        case PowerState::Charging:
            s += L"charging " + FormatRate(i.smooth_mW);
            if (i.minutes > 0) s += L", full in ~" + FormatMinutesLong(i.minutes);
            break;
        case PowerState::AcIdle:
            s += L"on AC, idle";
            break;
        default:
            break;
    }
    if (s.size() > 120) s.resize(120);
    return s;
}

std::wstring TooltipText(const BatteryInfo& i, DisplayMode /*mode*/) {
    if (!i.valid) return L"No battery information";
    std::wstring s = StateLabel(i.state);
    s += Fmt(L" - %d%%  (%.1f / %.1f Wh)\n", i.percent, i.remaining_mWh / 1000.0,
             i.fullCharged_mWh / 1000.0);
    if (i.pluggedInDraining) s += L"AC connected but battery is draining!\n";
    if (i.state == PowerState::Discharging) {
        s += L"Draw " + FormatRate(i.smooth_mW);
        if (i.minutes >= 0) s += L" - about " + FormatMinutesLong(i.minutes) + L" left";
    } else if (i.state == PowerState::Charging) {
        s += L"Charge " + FormatRate(i.smooth_mW);
        if (i.minutes > 0) s += L" - full in about " + FormatMinutesLong(i.minutes);
    } else {
        s += L"Plugged in - 0.0 W";
    }
    s += L"\n";
    s += Fmt(L"Full %.1f Wh - design %.1f Wh", i.fullCharged_mWh / 1000.0, i.design_mWh / 1000.0);
    int hp = HealthPercent(i);
    if (hp >= 0) s += Fmt(L" - health %d%%", hp);
    if (i.hasCycles) s += Fmt(L" - %u cycles", i.cycleCount);
    s += L"\nClick for battery info & settings";
    return s;
}
