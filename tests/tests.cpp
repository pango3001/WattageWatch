// Unit tests for the pure model logic in battery.cpp (no battery hardware needed).
#include "battery.h"

#include <cstdio>

static int g_pass = 0, g_fail = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (cond) {                                                        \
            ++g_pass;                                                      \
        } else {                                                           \
            ++g_fail;                                                      \
            printf("FAIL line %d: %s\n", __LINE__, #cond);                 \
        }                                                                  \
    } while (0)

#define CHECKW(actual, expected)                                           \
    do {                                                                   \
        std::wstring a_ = (actual), e_ = (expected);                       \
        if (a_ == e_) {                                                    \
            ++g_pass;                                                      \
        } else {                                                           \
            ++g_fail;                                                      \
            printf("FAIL line %d: got '%ls', expected '%ls'\n", __LINE__,  \
                   a_.c_str(), e_.c_str());                                \
        }                                                                  \
    } while (0)

static void TestMedian() {
    CHECK(MedianOf(nullptr, 0) == 0);
    const uint32_t one[] = {5};
    CHECK(MedianOf(one, 1) == 5);
    const uint32_t three[] = {7, 3, 9};
    CHECK(MedianOf(three, 3) == 7);
    const uint32_t four[] = {7, 3, 9, 1};
    CHECK(MedianOf(four, 4) == 7);  // upper median for even count
    const uint32_t five[] = {100, 1, 90, 2, 80};
    CHECK(MedianOf(five, 5) == 80);
}

static void TestSmoother() {
    // Single spike is ignored while 4 of 5 samples carry the steady value.
    RateSmoother s;
    for (int i = 0; i < 5; i++) CHECK(s.Push(7400) == 7400);
    CHECK(s.Push(12000) == 7400);
    CHECK(s.Push(7400) == 7400);
    CHECK(s.Push(7400) == 7400);
    CHECK(s.Push(7400) == 7400);
    CHECK(s.Push(7400) == 7400);
    CHECK(s.Push(7400) == 7400);  // spike flushed out of the window
    CHECK(s.Median() == 7400);

    // Step change to 9500: median flips once 3 of 5 samples carry the new value.
    RateSmoother t;
    for (int i = 0; i < 5; i++) t.Push(7400);
    t.Push(9500);
    CHECK(t.Median() == 7400);
    t.Push(9500);
    CHECK(t.Median() == 7400);
    CHECK(t.Push(9500) == 9500);
    CHECK(t.Push(9500) == 9500);

    // Reset drops history.
    t.Reset();
    CHECK(t.Push(5000) == 5000);
    CHECK(t.Median() == 5000);
}

static void TestPowerState() {
    // On battery.
    CHECK(DerivePowerState(false, false, true, -7400) == PowerState::Discharging);
    CHECK(DerivePowerState(false, false, false, 0) == PowerState::Discharging);
    // Charging on AC.
    CHECK(DerivePowerState(true, true, false, 35000) == PowerState::Charging);
    CHECK(DerivePowerState(true, true, false, 0) == PowerState::Charging);
    CHECK(DerivePowerState(true, false, false, 5000) == PowerState::Charging);  // rate-only EC
    // Full / idle on AC, including the real-world quirk POWER_ON_LINE|DISCHARGING + Rate 0.
    CHECK(DerivePowerState(true, false, true, 0) == PowerState::AcIdle);
    CHECK(DerivePowerState(true, false, false, 0) == PowerState::AcIdle);
    CHECK(DerivePowerState(true, true, true, 0) == PowerState::AcIdle);
    // Plugged in but actually draining: AC present and a negative rate.
    CHECK(DerivePowerState(true, false, true, -12000) == PowerState::Discharging);
    CHECK(DerivePowerState(true, false, false, -12000) == PowerState::Discharging);
    CHECK(DerivePowerState(true, true, true, -5000) == PowerState::Discharging);
}

static void TestCapacityDelta() {
    const uint64_t MIN = 60 * 1000;
    CHECK(CapacityDeltaRate(nullptr, 0, false) == 0);

    // Single sample: nothing to compare.
    const CapacitySample one[] = {{0, 70000}};
    CHECK(CapacityDeltaRate(one, 1, false) == 0);

    // Window shorter than 4 minutes: not trustworthy yet.
    const CapacitySample shortWin[] = {{0, 70000}, {60 * MIN / 60, 69000}};
    CHECK(CapacityDeltaRate(shortWin, 2, false) == 0);

    // Discharging: 1000 mWh lost over 4 minutes = 15 W.
    const CapacitySample dis[] = {{0, 70000}, {MIN, 69750}, {4 * MIN, 69000}};
    CHECK(CapacityDeltaRate(dis, 3, false) == 15000);
    CHECK(CapacityDeltaRate(dis, 3, true) == 0);  // falling while "charging" -> reject

    // Charging: 1000 mWh gained over 4 minutes = 15 W.
    const CapacitySample chg[] = {{0, 60000}, {4 * MIN, 61000}};
    CHECK(CapacityDeltaRate(chg, 2, true) == 15000);
    CHECK(CapacityDeltaRate(chg, 2, false) == 0);  // rising while "discharging" -> reject

    // No movement -> no estimate.
    const CapacitySample flat[] = {{0, 60000}, {4 * MIN, 60000}};
    CHECK(CapacityDeltaRate(flat, 2, false) == 0);
    CHECK(CapacityDeltaRate(flat, 2, true) == 0);

    // 10-minute window: 500 mWh over 10 minutes = 3 W.
    const CapacitySample ten[] = {{0, 70000}, {5 * MIN, 69750}, {10 * MIN, 69500}};
    CHECK(CapacityDeltaRate(ten, 3, false) == 3000);

    // Zero or reversed time span.
    const CapacitySample bad[] = {{4 * MIN, 70000}, {4 * MIN, 69000}};
    CHECK(CapacityDeltaRate(bad, 2, false) == 0);
    const CapacitySample rev[] = {{4 * MIN, 70000}, {0, 69000}};
    CHECK(CapacityDeltaRate(rev, 2, false) == 0);
}

static void TestFormatting() {
    CHECKW(FormatWh(75737), L"75.7 Wh");
    CHECKW(FormatWh(0), L"0.0 Wh");
    CHECKW(FormatRate(0), L"0.0 W");
    CHECKW(FormatRate(9400), L"9.4 W");
    CHECKW(FormatRate(12340), L"12.3 W");

    CHECKW(FormatMinutesShort(-1), L"--");
    CHECKW(FormatMinutesShort(0), L"0m");
    CHECKW(FormatMinutesShort(5), L"5m");
    CHECKW(FormatMinutesShort(59), L"59m");
    CHECKW(FormatMinutesShort(60), L"1h00");
    CHECKW(FormatMinutesShort(65), L"1h05");
    CHECKW(FormatMinutesShort(599), L"9h59");
    CHECKW(FormatMinutesShort(600), L"10 h");
    CHECKW(FormatMinutesShort(725), L"12 h");

    CHECKW(FormatMinutesLong(-1), L"-");
    CHECKW(FormatMinutesLong(0), L"< 1 min");
    CHECKW(FormatMinutesLong(45), L"45 min");
    CHECKW(FormatMinutesLong(60), L"1 h 00 min");
    CHECKW(FormatMinutesLong(725), L"12 h 05 min");
}

static void TestOverlayText() {
    BatteryInfo i;
    CHECKW(OverlayText(i, DisplayMode::Wattage), L"--");  // invalid

    i.valid = true;
    i.state = PowerState::Discharging;
    i.smooth_mW = 9400;
    i.minutes = 432;
    CHECKW(OverlayText(i, DisplayMode::Wattage), L"9W");
    CHECKW(OverlayText(i, DisplayMode::TimeLeft), L"7h12");

    i.smooth_mW = 9600;
    CHECKW(OverlayText(i, DisplayMode::Wattage), L"10W");
    i.smooth_mW = 4449;
    CHECKW(OverlayText(i, DisplayMode::Wattage), L"4W");
    i.smooth_mW = 4500;
    CHECKW(OverlayText(i, DisplayMode::Wattage), L"5W");

    i.minutes = -1;
    CHECKW(OverlayText(i, DisplayMode::TimeLeft), L"--");

    i.state = PowerState::Charging;
    i.smooth_mW = 35750;
    i.minutes = 48;
    CHECKW(OverlayText(i, DisplayMode::Wattage), L"36W");
    CHECKW(OverlayText(i, DisplayMode::TimeLeft), L"48m");

    i.state = PowerState::AcIdle;
    CHECKW(OverlayText(i, DisplayMode::Wattage), L"AC");
    CHECKW(OverlayText(i, DisplayMode::TimeLeft), L"AC");
}

static void TestHealthAndColours() {
    BatteryInfo i;
    CHECK(HealthPercent(i) == -1);
    i.hasDesign = true;
    i.design_mWh = 73920;
    i.fullCharged_mWh = 75737;
    CHECK(HealthPercent(i) == 102);
    i.fullCharged_mWh = 50000;
    CHECK(HealthPercent(i) == 68);
    i.design_mWh = 0;
    CHECK(HealthPercent(i) == -1);

    CHECK(StateColor(PowerState::Charging) == 0xFF3DDC6A);
    CHECK(StateColor(PowerState::Discharging) == 0xFFFF5A4F);
    CHECK(StateColor(PowerState::AcIdle) == 0xFFAEB6C2);
    CHECK(wcscmp(StateLabel(PowerState::Charging), L"Charging") == 0);
    CHECK(wcscmp(StateLabel(PowerState::Discharging), L"Discharging") == 0);
    CHECK(wcscmp(StateLabel(PowerState::AcIdle), L"On AC, idle") == 0);
}

static void TestTooltips() {
    BatteryInfo i;
    CHECK(TrayTooltip(i, DisplayMode::Wattage).find(L"no battery") != std::wstring::npos);

    i.valid = true;
    i.state = PowerState::Discharging;
    i.smooth_mW = 9400;
    i.percent = 87;
    i.minutes = 432;
    i.remaining_mWh = 65900;
    i.fullCharged_mWh = 75737;
    i.hasDesign = true;
    i.design_mWh = 73920;
    i.hasCycles = true;
    i.cycleCount = 3;
    i.chemistry[0] = L'\0';
    wcscpy_s(i.name, L"ASUS Battery");

    std::wstring tip = TrayTooltip(i, DisplayMode::Wattage);
    CHECK(!tip.empty());
    CHECK(tip.size() <= 120);
    CHECK(tip.find(L"9W") != std::wstring::npos);
    CHECK(tip.find(L"87%") != std::wstring::npos);
    CHECK(tip.find(L"7 h 12 min") != std::wstring::npos);

    std::wstring hover = TooltipText(i, DisplayMode::Wattage);
    CHECK(hover.find(L"9.4 W") != std::wstring::npos);
    CHECK(hover.find(L"health 102%") != std::wstring::npos);
    CHECK(hover.find(L"3 cycles") != std::wstring::npos);
    CHECK(hover.find(L"draining!") == std::wstring::npos);

    i.pluggedInDraining = true;
    CHECK(TooltipText(i, DisplayMode::Wattage).find(L"AC connected but battery is draining!") !=
          std::wstring::npos);
    CHECK(TrayTooltip(i, DisplayMode::Wattage).find(L"AC connected but draining") !=
          std::wstring::npos);
    CHECK(TrayTooltip(i, DisplayMode::Wattage).size() <= 120);
}

static void TestDrainAlert() {
    DrainAlert a;
    // Needs 3 consecutive plugged-in-but-draining samples to confirm.
    CHECK(!a.Feed(true, 80));
    CHECK(!a.Feed(true, 80));
    CHECK(a.Feed(true, 80));
    CHECK(!a.Feed(true, 79));

    // Threshold crossings: 20 % and 10 %.
    CHECK(a.Feed(true, 20));
    CHECK(!a.Feed(true, 19));
    CHECK(!a.Feed(true, 15));
    CHECK(a.Feed(true, 10));
    CHECK(!a.Feed(true, 9));

    // Condition clears and comes back: needs re-confirmation and notifies again.
    CHECK(!a.Feed(false, 9));
    CHECK(!a.Feed(true, 50));
    CHECK(!a.Feed(true, 50));
    CHECK(a.Feed(true, 50));

    // Streak interrupted before confirmation resets.
    DrainAlert b;
    CHECK(!b.Feed(true, 90));
    CHECK(!b.Feed(true, 90));
    CHECK(!b.Feed(false, 90));
    CHECK(!b.Feed(true, 90));
    CHECK(!b.Feed(true, 90));
    CHECK(b.Feed(true, 90));

    // Jump straight from 90 % to 8 %: only one notification (10 % threshold).
    DrainAlert c;
    c.Feed(true, 90);
    c.Feed(true, 90);
    CHECK(c.Feed(true, 90));
    CHECK(c.Feed(true, 8));
    CHECK(!c.Feed(true, 7));
}

int main() {
    TestMedian();
    TestSmoother();
    TestPowerState();
    TestCapacityDelta();
    TestFormatting();
    TestOverlayText();
    TestHealthAndColours();
    TestTooltips();
    TestDrainAlert();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
