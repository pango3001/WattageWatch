#include "render.h"

using namespace Gdiplus;

namespace {

enum { AlignLeft = 0, AlignCenter = 1, AlignRight = 2 };

inline Color C(uint32_t argb) { return Color(argb); }

// The Win11 taskbar clock uses Segoe UI Variable Small (fall back to Segoe UI).
const FontFamily& Family() {
    static FontFamily* ff = []() -> FontFamily* {
        FontFamily* f = new FontFamily(L"Segoe UI Variable Small");
        if (f->GetLastStatus() == Ok) return f;
        delete f;
        return new FontFamily(L"Segoe UI");
    }();
    return *ff;
}

Font MkFont(float px, int style) {
    return Font(&Family(), px, style, UnitPixel);
}

void AddRoundRect(GraphicsPath& p, float x, float y, float w, float h, float r) {
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    float d = r * 2;
    p.AddArc(x, y, d, d, 180, 90);
    p.AddArc(x + w - d, y, d, d, 270, 90);
    p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    p.AddArc(x, y + h - d, d, d, 90, 90);
    p.CloseFigure();
}

void DrawStr(Graphics& g, const Font& f, uint32_t argb, const wchar_t* s, float x, float y,
             float w, float h, int align) {
    SolidBrush br(C(argb));
    StringFormat sf;
    sf.SetAlignment(align == AlignCenter ? StringAlignmentCenter
                                         : (align == AlignRight ? StringAlignmentFar
                                                                : StringAlignmentNear));
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    sf.SetTrimming(StringTrimmingNone);
    g.DrawString(s, -1, &f, RectF(x, y, w, h), &sf, &br);
}

float MeasureStr(Graphics& g, const Font& f, const wchar_t* s) {
    StringFormat sf(StringFormat::GenericTypographic());
    sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces);
    RectF r;
    g.MeasureString(s, -1, &f, RectF(0, 0, 4000, 400), &sf, &r);
    return r.Width;
}

// Shared chrome: dark rounded pill with a faint border.
void DrawPill(Graphics& g, float w, float h, float radius, uint32_t bg, uint32_t border) {
    GraphicsPath p;
    AddRoundRect(p, 0.5f, 0.5f, w - 1.0f, h - 1.0f, radius);
    SolidBrush b(C(bg));
    g.FillPath(&b, &p);
    Pen pen(C(border), 1.0f);
    g.DrawPath(&pen, &p);
}

void InitGraphics(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
}

}  // namespace

// ---------------------------------------------------------------------------
// Taskbar readout pill
// ---------------------------------------------------------------------------

// Readout text: matches the taskbar clock (12 px regular Segoe UI Variable Small, no background).
static constexpr float kOverlayFontPx = 12.0f;

OverlayMetrics ComputeOverlay(const wchar_t* text, int dpi) {
    float s = dpi / 96.0f;
    OverlayMetrics m;
    m.fontPx = kOverlayFontPx * s;
    m.h = (int)lroundf(22.0f * s);
    m.padX = (int)lroundf(3.0f * s);

    Bitmap tmp(1, 1, PixelFormat32bppPARGB);
    Graphics g(&tmp);
    Font f = MkFont(m.fontPx, FontStyleRegular);
    float tw = MeasureStr(g, f, text);
    m.w = (int)ceilf(tw) + 2 * m.padX;
    return m;
}

void DrawOverlay(void* bits, int w, int h, const wchar_t* text, uint32_t textColor, int dpi) {
    float s = dpi / 96.0f;
    Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
    Graphics g(&bmp);
    InitGraphics(g);

    Font f = MkFont(kOverlayFontPx * s, FontStyleRegular);
    DrawStr(g, f, textColor, text, 0, 0, (float)w, (float)h, AlignCenter);
}

// ---------------------------------------------------------------------------
// Battery info / settings panel
// ---------------------------------------------------------------------------

PanelLayout ComputePanelLayout(int dpi) {
    float s = dpi / 96.0f;
    auto S = [s](float v) { return (int)lroundf(v * s); };

    PanelLayout L;
    L.dpi = dpi;
    L.pad = S(16);
    L.w = S(320);
    L.rowH = S(22);

    int y = S(16);
    L.headerY = y;
    y += S(20) + S(6);
    L.bigY = y;
    y += S(38) + S(8);
    L.barY = y;
    y += S(8) + S(14);
    L.rowsY = y;
    y += L.rowH * kPanelRows;
    y += S(8);
    L.sepY = y;
    y += 1 + S(12);
    L.footLabelY = y;
    y += S(16) + S(6);
    L.btnY = y;
    L.btnH = S(32);
    int gap = S(8);
    L.btnW = (L.w - 2 * L.pad - gap) / 2;
    L.btnX1 = L.pad;
    L.btnX2 = L.pad + L.btnW + gap;
    y += L.btnH + S(16);
    L.h = y;

    L.btnWattage = {L.btnX1, L.btnY, L.btnX1 + L.btnW, L.btnY + L.btnH};
    L.btnTime = {L.btnX2, L.btnY, L.btnX2 + L.btnW, L.btnY + L.btnH};
    return L;
}

void DrawPanel(void* bits, const PanelLayout& L, const BatteryInfo& info, DisplayMode mode,
               int hoverBtn) {
    float s = L.dpi / 96.0f;
    auto S = [s](float v) { return (int)lroundf(v * s); };
    const int w = L.w, h = L.h;
    const int pad = L.pad;

    constexpr uint32_t kTxt = 0xFFE9EDF3;
    constexpr uint32_t kDim = 0xFF98A2B3;

    Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
    Graphics g(&bmp);
    InitGraphics(g);

    DrawPill(g, (float)w, (float)h, 12.0f * s, 0xFA161A21, 0x33FFFFFF);

    const uint32_t stateCol = StateColor(info.state);
    const int lineH = S(20);

    // Header: battery name (left) + state (right, state colour).
    {
        Font fName = MkFont(14.0f * s, FontStyleBold);
        Font fState = MkFont(12.5f * s, FontStyleBold);
        const wchar_t* name = info.name[0] ? info.name : L"Battery";
        DrawStr(g, fName, kTxt, name, (float)pad, (float)L.headerY, (float)(w - 2 * pad),
                (float)lineH, AlignLeft);
        DrawStr(g, fState, stateCol, StateLabel(info.state), (float)pad, (float)L.headerY,
                (float)(w - 2 * pad), (float)lineH, AlignRight);
    }

    // Big percent (left) + energy (right).
    {
        Font fBig = MkFont(34.0f * s, FontStyleBold);
        Font fMed = MkFont(13.0f * s, FontStyleRegular);
        wchar_t pct[16];
        swprintf_s(pct, L"%d%%", info.valid ? info.percent : 0);
        DrawStr(g, fBig, kTxt, pct, (float)(pad - S(3)), (float)L.bigY, (float)(w - 2 * pad),
                (float)S(38), AlignLeft);
        std::wstring energy = Fmt(L"%.1f / %.1f Wh", info.remaining_mWh / 1000.0,
                                  info.fullCharged_mWh / 1000.0);
        DrawStr(g, fMed, kDim, energy.c_str(), (float)pad, (float)L.bigY + S(6),
                (float)(w - 2 * pad), (float)S(38), AlignRight);
    }

    // Progress bar.
    {
        const float bx = (float)pad;
        const float bw = (float)(w - 2 * pad);
        const float bh = (float)S(8);
        const float br = bh / 2;
        GraphicsPath bgp;
        AddRoundRect(bgp, bx, (float)L.barY, bw, bh, br);
        SolidBrush barBg(C(0x26FFFFFF));
        g.FillPath(&barBg, &bgp);

        int pct = std::max(0, std::min(100, info.percent));
        float fw = bw * pct / 100.0f;
        if (fw > 0.5f) {
            if (fw < bh) fw = bh;
            GraphicsPath fgp;
            AddRoundRect(fgp, bx, (float)L.barY, fw, bh, br);
            SolidBrush fb(C((stateCol & 0x00FFFFFFu) | 0xFF000000u));
            g.FillPath(&fb, &fgp);
        }
    }

    // Stat rows.
    {
        Font fLab = MkFont(13.0f * s, FontStyleRegular);
        Font fVal = MkFont(13.0f * s, FontStyleRegular);

        struct Row {
            std::wstring label;
            std::wstring value;
            uint32_t color;
        };
        Row rows[kPanelRows];
        int n = 0;

        // Time remaining / to full.
        {
            bool charging = info.state == PowerState::Charging;
            std::wstring val = L"-";
            if (info.state == PowerState::Discharging && info.minutes >= 0)
                val = FormatMinutesLong(info.minutes);
            else if (charging && info.minutes > 0)
                val = FormatMinutesLong(info.minutes);
            rows[n++] = {charging ? L"Time to full" : L"Time left", val, kTxt};
        }
        // Rate.
        {
            const wchar_t* lab = info.state == PowerState::Charging
                                     ? L"Charge rate"
                                     : (info.state == PowerState::Discharging ? L"Draw rate"
                                                                              : L"Rate");
            rows[n++] = {lab, info.valid ? FormatRate(info.smooth_mW) : L"-", kTxt};
        }
        // Capacities.
        rows[n++] = {L"Full charge capacity",
                     info.fullCharged_mWh ? FormatWh(info.fullCharged_mWh) : L"-", kTxt};
        rows[n++] = {L"Design capacity",
                     info.hasDesign ? FormatWh(info.design_mWh) : L"-", kTxt};
        // Health.
        {
            int hp = HealthPercent(info);
            uint32_t col = kTxt;
            if (hp >= 0) col = hp >= 90 ? 0xFF3DDC6A : (hp >= 70 ? 0xFFFFB020 : 0xFFFF5A4F);
            rows[n++] = {L"Health", hp >= 0 ? Fmt(L"%d%%", hp) : L"-", col};
        }
        // Cycles.
        rows[n++] = {L"Cycles", info.hasCycles ? Fmt(L"%u", info.cycleCount) : L"-", kTxt};
        // Chemistry.
        rows[n++] = {L"Chemistry", info.chemistry[0] ? info.chemistry : L"-", kTxt};

        for (int i = 0; i < n; i++) {
            float y = (float)(L.rowsY + i * L.rowH);
            DrawStr(g, fLab, kDim, rows[i].label.c_str(), (float)pad, y - S(1),
                    (float)(w - 2 * pad), (float)L.rowH, AlignLeft);
            DrawStr(g, fVal, rows[i].color, rows[i].value.c_str(), (float)pad, y - S(1),
                    (float)(w - 2 * pad), (float)L.rowH, AlignRight);
        }
    }

    // Separator.
    {
        SolidBrush sep(C(0x1FFFFFFF));
        g.FillRectangle(&sep, (float)pad, (float)L.sepY, (float)(w - 2 * pad),
                        (float)std::max(1.0f, s));
    }

    // Footer label.
    {
        Font fSmall = MkFont(12.0f * s, FontStyleRegular);
        DrawStr(g, fSmall, kDim, L"Show on taskbar", (float)pad, (float)L.footLabelY,
                (float)(w - 2 * pad), (float)S(16), AlignLeft);
    }

    // Mode buttons.
    auto drawBtn = [&](const RECT& rc, const wchar_t* label, bool selected, bool hover) {
        float bx = (float)rc.left + 0.5f, by = (float)rc.top + 0.5f;
        float bw = (float)(rc.right - rc.left) - 1.0f, bh = (float)(rc.bottom - rc.top) - 1.0f;
        GraphicsPath p;
        AddRoundRect(p, bx, by, bw, bh, 6.0f * s);
        if (selected) {
            SolidBrush bg(C((stateCol & 0x00FFFFFFu) | 0x33000000u));
            g.FillPath(&bg, &p);
            Pen pen(C((stateCol & 0x00FFFFFFu) | 0xCC000000u), 1.0f);
            g.DrawPath(&pen, &p);
            Font fb = MkFont(13.0f * s, FontStyleBold);
            DrawStr(g, fb, 0xFFFFFFFF, label, (float)rc.left, (float)rc.top,
                    (float)(rc.right - rc.left), (float)(rc.bottom - rc.top), AlignCenter);
        } else {
            SolidBrush bg(C(hover ? 0x22FFFFFFu : 0x12FFFFFFu));
            g.FillPath(&bg, &p);
            Pen pen(C(hover ? 0x44FFFFFFu : 0x26FFFFFFu), 1.0f);
            g.DrawPath(&pen, &p);
            Font fb = MkFont(13.0f * s, FontStyleRegular);
            DrawStr(g, fb, hover ? 0xFFE9EDF3u : 0xFFC4CCD8u, label, (float)rc.left,
                    (float)rc.top, (float)(rc.right - rc.left), (float)(rc.bottom - rc.top),
                    AlignCenter);
        }
    };
    drawBtn(L.btnWattage, L"Wattage", mode == DisplayMode::Wattage, hoverBtn == 1);
    drawBtn(L.btnTime, L"Time remaining", mode == DisplayMode::TimeLeft, hoverBtn == 2);
}

// ---------------------------------------------------------------------------
// Tray icon
// ---------------------------------------------------------------------------

HICON MakeTrayIcon(const wchar_t* text, uint32_t textColor, int px) {
    if (px < 8) px = 8;
    Bitmap bmp(px, px, PixelFormat32bppPARGB);
    Graphics g(&bmp);
    InitGraphics(g);
    g.Clear(C(0x00000000));

    // No background chip: transparent icon, coloured text in the taskbar font.
    // Start at the clock's 12 px (scaled) and shrink only as far as needed to fit the cell.
    float maxW = (float)px - 1.0f;
    float chosen = 6.0f;
    for (float size = 12.0f * px / 16.0f; size >= 5.0f; size -= 0.25f) {
        Font f = MkFont(size, FontStyleRegular);
        if (MeasureStr(g, f, text) <= maxW) {
            chosen = size;
            break;
        }
    }
    Font f = MkFont(chosen, FontStyleRegular);
    DrawStr(g, f, textColor, text, 0, 0, (float)px, (float)px, AlignCenter);

    HICON icon = nullptr;
    bmp.GetHICON(&icon);
    return icon;
}

HICON MakeBlankIcon(int px) {
    if (px < 8) px = 8;
    Bitmap bmp(px, px, PixelFormat32bppPARGB);
    HICON icon = nullptr;
    bmp.GetHICON(&icon);
    return icon;
}
