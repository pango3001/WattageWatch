// GDI+ drawing into 32bpp premultiplied ARGB buffers (layered windows + tray icon).
#pragma once

#include "common.h"
#include "battery.h"

struct OverlayMetrics {
    int w = 0;
    int h = 0;
    int padX = 0;
    float fontPx = 13.0f;
};

OverlayMetrics ComputeOverlay(const wchar_t* text, int dpi);
void DrawOverlay(void* bits, int w, int h, const wchar_t* text, uint32_t textColor, int dpi);

struct PanelLayout {
    int dpi = 96;
    int w = 0;
    int h = 0;
    int pad = 0;
    int headerY = 0;
    int bigY = 0;
    int barY = 0;
    int rowsY = 0;
    int rowH = 0;
    int sepY = 0;
    int footLabelY = 0;
    int btnX1 = 0, btnX2 = 0, btnY = 0, btnW = 0, btnH = 0;
    RECT btnWattage{};
    RECT btnTime{};
};

static constexpr int kPanelRows = 7;

PanelLayout ComputePanelLayout(int dpi);
void DrawPanel(void* bits, const PanelLayout& layout, const BatteryInfo& info,
               DisplayMode mode, int hoverBtn);

// Tray icon (px x px): readout text only, same font/colours as the taskbar readout,
// transparent background. MakeBlankIcon is the invisible placeholder used while the
// taskbar readout itself is on screen (avoids showing two readouts at once).
HICON MakeTrayIcon(const wchar_t* text, uint32_t textColor, int px);
HICON MakeBlankIcon(int px);
